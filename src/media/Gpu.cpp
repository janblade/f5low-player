#include "Gpu.h"

#include <cstdio>

namespace
{
ComPtr<ID3D12Resource> NewTexture(ID3D12Device* device, uint32_t width, uint32_t height, DXGI_FORMAT format,
                                  D3D12_RESOURCE_FLAGS flags)
{
    D3D12_HEAP_PROPERTIES heap { D3D12_HEAP_TYPE_DEFAULT };
    D3D12_RESOURCE_DESC desc {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    ComPtr<ID3D12Resource> r;
    Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&r)), "creating a texture");
    return r;
}
} // namespace

Gpu::Gpu(bool debugLayer, unsigned adapterIndex)
{
    if (debugLayer)
    {
        ComPtr<ID3D12Debug> debug;
        Check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)), "D3D12 debug layer (Windows' Graphics Tools feature)");
        debug->EnableDebugLayer();
    }
    ComPtr<IDXGIFactory6> factory;
    Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
    // The fastest one that can: a laptop's old card may not, while the processor's own graphics can
    for (unsigned k = adapterIndex; !_device; ++k)
    {
        ComPtr<IDXGIAdapter1> adapter;
        Check(factory->EnumAdapterByGpuPreference(k, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)), "finding a GPU with Direct3D 12");
        DXGI_ADAPTER_DESC1 desc {};
        adapter->GetDesc1(&desc);
        _name = desc.Description;
        if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&_device));
    }
    if (debugLayer && SUCCEEDED(_device.As(&_info)))
    {
        // Errors and corruption only, and all of them: a full queue drops the new messages
        D3D12_MESSAGE_SEVERITY drop[] = { D3D12_MESSAGE_SEVERITY_WARNING, D3D12_MESSAGE_SEVERITY_INFO, D3D12_MESSAGE_SEVERITY_MESSAGE };
        D3D12_INFO_QUEUE_FILTER filter {};
        filter.DenyList.NumSeverities = static_cast<UINT>(std::size(drop));
        filter.DenyList.pSeverityList = drop;
        Check(_info->AddStorageFilterEntries(&filter), "debug layer filter");
        Check(_info->SetMessageCountLimit(UINT64_MAX), "debug layer message limit");
    }
    CreateContext();
}

std::unique_ptr<Gpu> Gpu::NewContext() const
{
    std::unique_ptr<Gpu> context(new Gpu());
    context->_device = _device;
    context->_info = _info;
    context->_name = _name;
    context->CreateContext();
    return context;
}

void Gpu::CreateContext()
{
    D3D12_COMMAND_QUEUE_DESC queue {};
    Check(_device->CreateCommandQueue(&queue, IID_PPV_ARGS(&_queue)), "CreateCommandQueue");
    for (auto& allocator : _allocators)
        Check(_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "CreateCommandAllocator");
    Check(_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, _allocators[0].Get(), nullptr, IID_PPV_ARGS(&_list)), "CreateCommandList");
    Check(_list->Close(), "Close");
    Check(_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_fence)), "CreateFence");
}

Gpu::~Gpu()
{
    if (!_fence) // a constructor that threw
        return;
    try
    {
        WaitIdle();
    }
    catch (const std::exception&)
    {
        if (SUCCEEDED(_device->GetDeviceRemovedReason())) // stuck, not gone: leak what it may still use
        {
            _queue.Detach();
            _list.Detach();
            _upload.Detach();
            _readback.Detach();
            for (auto& allocator : _allocators)
                allocator.Detach();
        }
    }
}

void WaitFence(ID3D12Fence* fence, uint64_t value, const char* who, DWORD ms)
{
    if (fence->GetCompletedValue() >= value)
        return;
    const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (event == nullptr)
        throw std::runtime_error("CreateEvent failed");
    const HRESULT hr = fence->SetEventOnCompletion(value, event);
    if (SUCCEEDED(hr) && WaitForSingleObject(event, ms) != WAIT_OBJECT_0)
    {
        // The fence keeps the registration and may still set the event: closing it could hit a reused handle
        throw std::runtime_error(std::string(who) + " did not finish within " + std::to_string(ms / 1000) + " s");
    }
    CloseHandle(event);
    Check(hr, "SetEventOnCompletion");
}

ID3D12GraphicsCommandList* Gpu::Begin()
{
    if (_open) // an exception left it recording; nothing of it was submitted
    {
        _list.Reset();
        Check(_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, _allocators[_slot].Get(), nullptr, IID_PPV_ARGS(&_list)),
              "CreateCommandList");
        Check(_list->Close(), "Close");
        _open = false;
    }
    const uint32_t next = (_slot + 1) % kAllocators;
    Wait(_values[next]);
    _slot = next;
    Check(_allocators[_slot]->Reset(), "allocator Reset");
    Check(_list->Reset(_allocators[_slot].Get(), nullptr), "list Reset");
    _open = true;
    return _list.Get();
}

uint64_t Gpu::Submit()
{
    Check(_list->Close(), "Close"); // on failure it stays "open": the next Begin drops it
    _open = false;
    ID3D12CommandList* lists[] = { _list.Get() };
    _queue->ExecuteCommandLists(1, lists);
    Check(_queue->Signal(_fence.Get(), ++_value), "Signal");
    return _values[_slot] = _value;
}

void Gpu::Wait(uint64_t value) const
{
    WaitFence(_fence.Get(), value);
    Check(_device->GetDeviceRemovedReason(), "the GPU device");
}

void Gpu::WaitIdle()
{
    Check(_queue->Signal(_fence.Get(), ++_value), "Signal");
    Wait(_value);
}

void Gpu::WaitFor(const Gpu& other, uint64_t value) { Check(_queue->Wait(other._fence.Get(), value), "queue Wait"); }

ID3D12Resource* Gpu::Staging(ComPtr<ID3D12Resource>& buffer, uint64_t bytes, D3D12_HEAP_TYPE type)
{
    if (!buffer || buffer->GetDesc().Width < bytes)
    {
        WaitIdle(); // an earlier call that timed out may still have the old one in flight
        buffer = Buffer(bytes, type);
    }
    return buffer.Get();
}

ComPtr<ID3D12Resource> Gpu::Filled(uint32_t width, uint32_t height, float value)
{
    ComPtr<ID3D12Resource> texture = Texture(width, height, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE);
    Image flat { std::vector<uint8_t>(size_t { 4 } * width * height), width, height, DXGI_FORMAT_R32_FLOAT };
    for (size_t i = 0; i < flat.pixels.size(); i += 4)
        memcpy(&flat.pixels[i], &value, 4);
    Write(texture.Get(), flat);
    return texture;
}

TexturePool::TexturePool(const Gpu& gpu, uint32_t width, uint32_t height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags)
    : _device(gpu.Device()), _width(width), _height(height), _format(format), _flags(flags)
{
}

TexturePool::~TexturePool()
{
    for (Returned& r : _free)
    {
        try
        {
            if (r.fence)
                WaitFence(r.fence.Get(), r.value, "a pooled texture's GPU work");
        }
        catch (const std::exception&)
        {
            if (SUCCEEDED(_device->GetDeviceRemovedReason()))
                r.texture.Detach(); // stuck: better leaked than freed under the GPU
        }
    }
}

ComPtr<ID3D12Resource> TexturePool::Take()
{
    {
        std::lock_guard lock(_mutex);
        for (size_t i = 0; i < _free.size(); ++i) // oldest first: the likeliest to be done
            if (!_free[i].fence || _free[i].fence->GetCompletedValue() >= _free[i].value)
            {
                ComPtr<ID3D12Resource> texture = std::move(_free[i].texture);
                _free.erase(_free.begin() + static_cast<ptrdiff_t>(i));
                return texture;
            }
    }
    return NewTexture(_device.Get(), _width, _height, _format, _flags);
}

void TexturePool::Give(ComPtr<ID3D12Resource> texture, ID3D12Fence* fence, uint64_t value)
{
    std::lock_guard lock(_mutex);
    _free.push_back({ std::move(texture), fence, value });
}

ComPtr<ID3D12Resource> Gpu::Texture(uint32_t width, uint32_t height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) const
{
    return NewTexture(_device.Get(), width, height, format, flags);
}

ComPtr<ID3D12Resource> Gpu::Buffer(uint64_t bytes, D3D12_HEAP_TYPE type) const
{
    D3D12_HEAP_PROPERTIES heap { type };
    D3D12_RESOURCE_DESC desc {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    const auto state = type == D3D12_HEAP_TYPE_UPLOAD     ? D3D12_RESOURCE_STATE_GENERIC_READ
                       : type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST
                                                          : D3D12_RESOURCE_STATE_COMMON;
    ComPtr<ID3D12Resource> r;
    Check(_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&r)), "creating a buffer");
    return r;
}

void Gpu::Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER b {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = { r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to };
    list->ResourceBarrier(1, &b);
}

Image Gpu::Read(ID3D12Resource* texture, D3D12_RESOURCE_STATES state)
{
    const D3D12_RESOURCE_DESC desc = texture->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot {};
    UINT64 rowBytes = 0, total = 0;
    _device->GetCopyableFootprints(&desc, 0, 1, 0, &foot, nullptr, &rowBytes, &total);
    ID3D12Resource* buffer = Staging(_readback, total, D3D12_HEAP_TYPE_READBACK);
    ID3D12GraphicsCommandList* list = Begin();
    D3D12_TEXTURE_COPY_LOCATION from { texture, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {} };
    D3D12_TEXTURE_COPY_LOCATION to { buffer, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {} };
    to.PlacedFootprint = foot;
    if (state != D3D12_RESOURCE_STATE_COMMON) // COMMON promotes to COPY_SOURCE and decays back
        Barrier(list, texture, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    if (state != D3D12_RESOURCE_STATE_COMMON)
        Barrier(list, texture, D3D12_RESOURCE_STATE_COPY_SOURCE, state);
    Run();
    Image image;
    image.width = static_cast<uint32_t>(desc.Width);
    image.height = desc.Height;
    image.format = desc.Format;
    image.pixels.resize(rowBytes * desc.Height);
    void* mapped = nullptr;
    Check(buffer->Map(0, nullptr, &mapped), "Map");
    for (uint32_t y = 0; y < desc.Height; ++y)
        memcpy(image.pixels.data() + y * rowBytes, static_cast<const uint8_t*>(mapped) + y * foot.Footprint.RowPitch, rowBytes);
    buffer->Unmap(0, nullptr);
    return image;
}

void Gpu::Write(ID3D12Resource* texture, const Image& image)
{
    const D3D12_RESOURCE_DESC desc = texture->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot {};
    UINT64 rowBytes = 0, total = 0;
    _device->GetCopyableFootprints(&desc, 0, 1, 0, &foot, nullptr, &rowBytes, &total);
    if (image.pixels.size() != rowBytes * desc.Height)
        throw std::runtime_error("Write: the picture has another size than the texture");
    ID3D12Resource* buffer = Staging(_upload, total, D3D12_HEAP_TYPE_UPLOAD);
    uint8_t* mapped = nullptr;
    Check(buffer->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Map");
    for (uint32_t y = 0; y < desc.Height; ++y)
        memcpy(mapped + static_cast<size_t>(y) * foot.Footprint.RowPitch, image.pixels.data() + y * rowBytes, rowBytes);
    buffer->Unmap(0, nullptr);
    ID3D12GraphicsCommandList* list = Begin();
    D3D12_TEXTURE_COPY_LOCATION from { buffer, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {} };
    from.PlacedFootprint = foot;
    D3D12_TEXTURE_COPY_LOCATION to { texture, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {} };
    list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Barrier(list, texture, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    Run();
}

uint64_t Gpu::DebugErrors() const
{
    if (!_info)
        return 0;
    uint64_t errors = 0;
    for (UINT64 i = 0; i < _info->GetNumStoredMessages(); ++i)
    {
        SIZE_T bytes = 0;
        _info->GetMessage(i, nullptr, &bytes);
        std::vector<uint8_t> raw(bytes);
        auto* m = reinterpret_cast<D3D12_MESSAGE*>(raw.data());
        if (FAILED(_info->GetMessage(i, m, &bytes)) || m->Severity > D3D12_MESSAGE_SEVERITY_ERROR)
            continue;
        if (++errors <= 5)
            fprintf(stderr, "debug layer: %s\n", m->pDescription);
    }
    return errors;
}
