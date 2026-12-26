#include "RtxVideo.h"

#include <d3d11_4.h>
#include <d3d11sdklayers.h>

#include <chrono>

namespace
{
const GUID kNvidiaPpe = { 0xd43ce1b3, 0x1f4b, 0x48ac, { 0xba, 0xee, 0xc3, 0xc2, 0x53, 0x75, 0xe6, 0xf7 } };
struct NvidiaExtension
{
    unsigned version, method, enable;
};

double Now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct Processor
{
    ComPtr<ID3D11VideoProcessor> processor;
    ComPtr<ID3D11Texture2D> out, staging;
    ComPtr<ID3D11VideoProcessorInputView> inView;
    ComPtr<ID3D11VideoProcessorOutputView> outView;
};
} // namespace

struct RtxVideo::Impl
{
    Gpu& gpu;
    uint32_t width, height, outWidth, outHeight;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VideoDevice> video;
    ComPtr<ID3D11VideoContext1> videoContext;
    ComPtr<ID3D11VideoProcessorEnumerator> enumerator;
    ComPtr<ID3D11Texture2D> input, upload;
    ComPtr<ID3D11Query> disjoint, begin, end, done;
    ComPtr<ID3D11InfoQueue> info;
    Processor on, off;
    HRESULT extension = E_FAIL;
    ComPtr<ID3D12Resource> readback; // the decoder's picture on its way to D3D11

    Impl(Gpu& g, uint32_t w, uint32_t h, uint32_t ow, uint32_t oh) : gpu(g), width(w), height(h), outWidth(ow), outHeight(oh) {}

    void Make(Processor& p)
    {
        Check(video->CreateVideoProcessor(enumerator.Get(), 0, &p.processor), "CreateVideoProcessor");
        D3D11_TEXTURE2D_DESC desc {};
        desc.Width = outWidth;
        desc.Height = outHeight;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        Check(device->CreateTexture2D(&desc, nullptr, &p.out), "creating the D3D11 output");
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Check(device->CreateTexture2D(&desc, nullptr, &p.staging), "creating the D3D11 read-back");
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC in {};
        in.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        Check(video->CreateVideoProcessorInputView(input.Get(), enumerator.Get(), &in, &p.inView), "video processor input view");
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC out {};
        out.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        Check(video->CreateVideoProcessorOutputView(p.out.Get(), enumerator.Get(), &out, &p.outView), "video processor output view");

        ID3D11VideoProcessor* v = p.processor.Get();
        const RECT from { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
        const RECT to { 0, 0, static_cast<LONG>(outWidth), static_cast<LONG>(outHeight) };
        videoContext->VideoProcessorSetStreamFrameFormat(v, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        videoContext->VideoProcessorSetStreamAutoProcessingMode(v, 0, FALSE); // none of the driver's other touch-ups
        videoContext->VideoProcessorSetStreamSourceRect(v, 0, TRUE, &from);
        videoContext->VideoProcessorSetStreamDestRect(v, 0, TRUE, &to);
        videoContext->VideoProcessorSetOutputTargetRect(v, TRUE, &to);
        videoContext->VideoProcessorSetOutputColorSpace1(v, DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    }

    // The visible NV12 planes of the decoder's picture, into the D3D11 input.
    void Upload(const Picture& in)
    {
        const D3D12_RESOURCE_DESC desc = in.texture->GetDesc();
        if (desc.Format != DXGI_FORMAT_NV12)
            throw std::runtime_error("RTX Video: only 8-bit SDR video here");
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot[2] {};
        UINT64 total = 0;
        for (UINT plane = 0; plane < 2; ++plane)
        {
            const UINT sub = in.slice + plane * desc.DepthOrArraySize * desc.MipLevels;
            UINT64 bytes = 0;
            gpu.Device()->GetCopyableFootprints(&desc, sub, 1, total, &foot[plane], nullptr, nullptr, &bytes);
            total = (total + bytes + 511) & ~UINT64 { 511 };
        }
        if (!readback || readback->GetDesc().Width < total)
            readback = gpu.Buffer(total, D3D12_HEAP_TYPE_READBACK);
        ID3D12GraphicsCommandList* list = gpu.Begin();
        for (UINT plane = 0; plane < 2; ++plane)
        {
            D3D12_TEXTURE_COPY_LOCATION from { in.texture, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {} };
            from.SubresourceIndex = in.slice + plane * desc.DepthOrArraySize * desc.MipLevels;
            D3D12_TEXTURE_COPY_LOCATION to { readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {} };
            to.PlacedFootprint = foot[plane];
            list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr); // COMMON promotes to COPY_SOURCE and decays back
        }
        gpu.Run();

        const uint8_t* source = nullptr;
        Check(readback->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&source))), "Map");
        D3D11_MAPPED_SUBRESOURCE mapped {};
        Check(context->Map(upload.Get(), 0, D3D11_MAP_WRITE, 0, &mapped), "Map (D3D11)");
        uint8_t* target = static_cast<uint8_t*>(mapped.pData);
        for (uint32_t y = 0; y < height; ++y)
            memcpy(target + size_t { y } * mapped.RowPitch, source + foot[0].Offset + size_t { y } * foot[0].Footprint.RowPitch, width);
        target += size_t { height } * mapped.RowPitch; // NV12: the chroma rows follow the luma rows
        for (uint32_t y = 0; y < height / 2; ++y)
            memcpy(target + size_t { y } * mapped.RowPitch, source + foot[1].Offset + size_t { y } * foot[1].Footprint.RowPitch, width);
        context->Unmap(upload.Get(), 0);
        readback->Unmap(0, nullptr);
        context->CopyResource(input.Get(), upload.Get());
    }

    void Blit(Processor& p, DXGI_COLOR_SPACE_TYPE from)
    {
        videoContext->VideoProcessorSetStreamColorSpace1(p.processor.Get(), 0, from);
        D3D11_VIDEO_PROCESSOR_STREAM stream {};
        stream.Enable = TRUE;
        stream.pInputSurface = p.inView.Get();
        Check(videoContext->VideoProcessorBlt(p.processor.Get(), p.outView.Get(), 0, 1, &stream), "VideoProcessorBlt");
    }

    template <typename T> T Wait(ID3D11Query* query)
    {
        T data {};
        const double until = Now() + 10000;
        for (;;)
        {
            const HRESULT hr = context->GetData(query, &data, sizeof(data), 0);
            if (hr == S_OK)
                return data;
            Check(hr, "D3D11 query");
            if (Now() > until)
                throw std::runtime_error("the GPU did not finish within 10 s");
        }
    }

    Image Read(const Processor& p)
    {
        context->CopyResource(p.staging.Get(), p.out.Get());
        D3D11_MAPPED_SUBRESOURCE mapped {};
        Check(context->Map(p.staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Map (D3D11)");
        Image image { std::vector<uint8_t>(size_t { 4 } * outWidth * outHeight), outWidth, outHeight, DXGI_FORMAT_R8G8B8A8_UNORM };
        for (uint32_t y = 0; y < outHeight; ++y)
            memcpy(&image.pixels[size_t { 4 } * outWidth * y], static_cast<const uint8_t*>(mapped.pData) + size_t { y } * mapped.RowPitch,
                   size_t { 4 } * outWidth);
        context->Unmap(p.staging.Get(), 0);
        return image;
    }
};

RtxVideo::RtxVideo(Gpu& gpu, uint32_t width, uint32_t height, uint32_t outWidth, uint32_t outHeight, bool debug)
    : _impl(std::make_unique<Impl>(gpu, width, height, outWidth, outHeight))
{
    Impl& m = *_impl;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
    Check(factory->EnumAdapterByLuid(gpu.Device()->GetAdapterLuid(), IID_PPV_ARGS(&adapter)), "finding the GPU");
    const UINT flags = D3D11_CREATE_DEVICE_VIDEO_SUPPORT | (debug ? D3D11_CREATE_DEVICE_DEBUG : 0);
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    Check(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels, 2, D3D11_SDK_VERSION, &m.device, nullptr, &m.context),
          "D3D11CreateDevice");
    if (debug)
    {
        Check(m.device.As(&m.info), "D3D11 debug layer");
        Check(m.info->SetMessageCountLimit(UINT64_MAX), "D3D11 debug layer"); // a full queue drops the new messages
    }
    Check(m.device.As(&m.video), "D3D11 video device");
    Check(m.context.As(&m.videoContext), "D3D11 video context");

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC content {};
    content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    content.InputWidth = width;
    content.InputHeight = height;
    content.OutputWidth = outWidth;
    content.OutputHeight = outHeight;
    content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    Check(m.video->CreateVideoProcessorEnumerator(&content, &m.enumerator), "CreateVideoProcessorEnumerator");

    D3D11_TEXTURE2D_DESC desc {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_NV12;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    Check(m.device->CreateTexture2D(&desc, nullptr, &m.input), "creating the NV12 input");
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    Check(m.device->CreateTexture2D(&desc, nullptr, &m.upload), "creating the NV12 upload");

    const D3D11_QUERY_DESC disjoint { D3D11_QUERY_TIMESTAMP_DISJOINT, 0 }, stamp { D3D11_QUERY_TIMESTAMP, 0 }, event { D3D11_QUERY_EVENT, 0 };
    Check(m.device->CreateQuery(&disjoint, &m.disjoint), "CreateQuery");
    Check(m.device->CreateQuery(&stamp, &m.begin), "CreateQuery");
    Check(m.device->CreateQuery(&stamp, &m.end), "CreateQuery");
    Check(m.device->CreateQuery(&event, &m.done), "CreateQuery");

    m.Make(m.on);
    m.Make(m.off);
    const NvidiaExtension enable { 1, 2, 1 };
    m.extension = m.videoContext->VideoProcessorSetStreamExtension(m.on.processor.Get(), 0, &kNvidiaPpe, sizeof(enable),
                                                                   const_cast<NvidiaExtension*>(&enable));
}

RtxVideo::~RtxVideo() = default;

RtxVideo::Result RtxVideo::Next(const Picture& in)
{
    Impl& m = *_impl;
    if (in.color.pq || in.color.bits > 8)
        throw std::runtime_error("RTX Video: only 8-bit SDR video here");
    m.Upload(in);
    const bool sd = in.color.kr > 0.28f; // BT.601 (0.299); BT.2020 (0.2627) is nearer 709
    const DXGI_COLOR_SPACE_TYPE from = in.color.fullRange
                                           ? (sd ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601 : DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709)
                                           : (sd ? DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709);
    m.context->Begin(m.disjoint.Get()); // the upload is waited for first, so it is not counted
    m.context->End(m.done.Get());
    m.Wait<BOOL>(m.done.Get());
    const double start = Now();
    m.context->End(m.begin.Get());
    m.Blit(m.on, from);
    m.context->End(m.end.Get());
    m.context->End(m.done.Get());
    m.Wait<BOOL>(m.done.Get());
    const double wall = Now() - start;
    m.context->End(m.disjoint.Get());
    const auto clock = m.Wait<D3D11_QUERY_DATA_TIMESTAMP_DISJOINT>(m.disjoint.Get());
    const UINT64 a = m.Wait<UINT64>(m.begin.Get()), b = m.Wait<UINT64>(m.end.Get());
    Result result;
    result.gpuMs = clock.Disjoint || clock.Frequency == 0 ? 0 : static_cast<double>(b - a) * 1000.0 / static_cast<double>(clock.Frequency);
    result.wallMs = wall;
    m.Blit(m.off, from);
    result.enhanced = m.Read(m.on);
    result.plain = m.Read(m.off);
    return result;
}

long RtxVideo::ExtensionResult() const { return _impl->extension; }

uint64_t RtxVideo::DebugErrors() const
{
    if (!_impl->info)
        return 0;
    uint64_t errors = 0;
    for (UINT64 i = 0; i < _impl->info->GetNumStoredMessages(); ++i)
    {
        SIZE_T bytes = 0;
        _impl->info->GetMessage(i, nullptr, &bytes);
        std::vector<uint8_t> raw(bytes);
        auto* message = reinterpret_cast<D3D11_MESSAGE*>(raw.data());
        if (FAILED(_impl->info->GetMessage(i, message, &bytes)) || message->Severity > D3D11_MESSAGE_SEVERITY_ERROR)
            continue;
        if (++errors <= 5)
            fprintf(stderr, "D3D11 debug layer: %s\n", message->pDescription);
    }
    return errors;
}
