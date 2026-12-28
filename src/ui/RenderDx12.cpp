#include "RenderDx12.h"
#include "Art.h"

#include <d3dcompiler.h>

#include <cstring>
#include <map>

namespace
{
constexpr UINT Slots = 1024; // a front page may have 20 rows of 20 pictures, beside the fonts

const char* Shader = R"(
cbuffer C : register(b0) { float2 scale; float2 move; };
Texture2D tex : register(t0);
SamplerState linearClamp : register(s0);
struct V { float4 pos : SV_Position; float4 colour : COLOR; float2 uv : TEXCOORD; };
V vs(float2 pos : POSITION, float4 colour : COLOR, float2 uv : TEXCOORD)
{
    V v;
    v.pos = float4((pos + move) * scale + float2(-1, 1), 0, 1);
    v.colour = colour;
    v.uv = uv;
    return v;
}
float4 ps(V v) : SV_Target { return v.colour * tex.Sample(linearClamp, v.uv); }
)";

ComPtr<ID3DBlob> Compile(const char* entry, const char* model)
{
    ComPtr<ID3DBlob> code, errors;
    if (FAILED(D3DCompile(Shader, strlen(Shader), "ui", nullptr, nullptr, entry, model, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)))
        throw std::runtime_error(std::string("UI shader: ") + (errors ? static_cast<const char*>(errors->GetBufferPointer()) : ""));
    return code;
}
} // namespace

RenderDx12::RenderDx12(ID3D12Device* device, DXGI_FORMAT target, std::function<void(const std::string&)> log)
    : _device(device), _log(std::move(log))
{
    D3D12_DESCRIPTOR_RANGE range { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 };
    D3D12_ROOT_PARAMETER params[2] {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants = { 0, 0, 4 };
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = { 1, &range };
    D3D12_STATIC_SAMPLER_DESC sampler {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rootDesc { 2, params, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT };
    ComPtr<ID3DBlob> blob, errors;
    Check(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors), "UI root signature");
    Check(_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&_root)), "CreateRootSignature");

    const ComPtr<ID3DBlob> vs = Compile("vs", "vs_5_0"), ps = Compile("ps", "ps_5_0");
    const D3D12_INPUT_ELEMENT_DESC layout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Rml::Vertex, position), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, offsetof(Rml::Vertex, colour), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Rml::Vertex, tex_coord), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso {};
    pso.pRootSignature = _root.Get();
    pso.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
    pso.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
    pso.BlendState.RenderTarget[0] = { TRUE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE,
                                       D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL };
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.InputLayout = { layout, 3 };
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = target;
    pso.SampleDesc.Count = 1;
    Check(_device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&_pipeline)), "UI pipeline");

    D3D12_DESCRIPTOR_HEAP_DESC heap { D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, Slots, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0 };
    Check(_device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&_heap)), "UI descriptor heap");
    for (UINT slot = Slots; slot-- > 0;)
        _freeSlots.push_back(slot);
    const Rml::byte white[4] = { 255, 255, 255, 255 };
    _white.reset(reinterpret_cast<Texture*>(GenerateTexture({ white, 4 }, { 1, 1 })));
}

void RenderDx12::SetViewport(int width, int height)
{
    _width = width;
    _height = height;
}

void RenderDx12::Begin(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target, uint64_t submit, uint64_t completed)
{
    _list = list;
    _submit = submit;
    _completed = completed;
    std::erase_if(_released, [&](const std::unique_ptr<Texture>& t) {
        if (t->used > completed)
            return false;
        _freeSlots.push_back(t->slot);
        return true;
    });
    // what many pictures at once needed is given back when no frame used it for a while
    std::erase_if(_pages, [&](const std::unique_ptr<Page>& page) { return page->fence <= completed && page->fence + 120 < submit; });
    for (auto& page : _pages)
        if (page->fence <= completed)
            page->filled = 0;
    _scissorOn = false;
    const float constants[4] = { 2.0f / _width, -2.0f / _height, 0, 0 };
    const D3D12_VIEWPORT viewport { 0, 0, static_cast<float>(_width), static_cast<float>(_height), 0, 1 };
    ID3D12DescriptorHeap* heaps[] = { _heap.Get() };
    list->SetDescriptorHeaps(1, heaps);
    list->SetGraphicsRootSignature(_root.Get());
    list->SetPipelineState(_pipeline.Get());
    list->SetGraphicsRoot32BitConstants(0, 4, constants, 0);
    list->RSSetViewports(1, &viewport);
    list->OMSetRenderTargets(1, &target, FALSE, nullptr);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

uint8_t* RenderDx12::Upload(uint64_t bytes, uint64_t align, D3D12_GPU_VIRTUAL_ADDRESS& address, ID3D12Resource*& buffer, uint64_t& offset)
{
    Page* found = nullptr;
    for (auto& page : _pages)
    {
        // a page of an earlier list is only reused from its start, once the GPU is done with it (Begin)
        const bool mine = page->filled == 0 || page->fence == _submit;
        const uint64_t at = (page->filled + align - 1) & ~(align - 1);
        if (mine && at + bytes <= page->size)
        {
            found = page.get();
            break;
        }
    }
    if (!found)
    {
        auto page = std::make_unique<Page>();
        page->size = (std::max<uint64_t>)(bytes, 1 << 20);
        D3D12_HEAP_PROPERTIES heap { D3D12_HEAP_TYPE_UPLOAD };
        D3D12_RESOURCE_DESC desc {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = page->size;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Check(_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                               IID_PPV_ARGS(&page->buffer)),
              "UI upload buffer");
        const D3D12_RANGE none {};
        Check(page->buffer->Map(0, &none, reinterpret_cast<void**>(&page->mapped)), "Map");
        found = page.get();
        _pages.push_back(std::move(page));
    }
    offset = (found->filled + align - 1) & ~(align - 1);
    found->filled = offset + bytes;
    found->fence = _submit;
    buffer = found->buffer.Get();
    address = buffer->GetGPUVirtualAddress() + offset;
    return found->mapped + offset;
}

Rml::CompiledGeometryHandle RenderDx12::CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices)
{
    auto* g = new Geometry { { vertices.begin(), vertices.end() }, { indices.begin(), indices.end() } };
    return reinterpret_cast<Rml::CompiledGeometryHandle>(g);
}

void RenderDx12::ReleaseGeometry(Rml::CompiledGeometryHandle geometry)
{
    delete reinterpret_cast<Geometry*>(geometry); // copied into upload memory at every draw: nothing of it is on the GPU
}

bool RenderDx12::Prepare(Texture& t)
{
    if (t.pending.empty() && !t.image)
        return t.resource != nullptr;
    const D3D12_RESOURCE_DESC desc = t.resource->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT foot {};
    UINT64 rowBytes = 0, total = 0;
    _device->GetCopyableFootprints(&desc, 0, 1, 0, &foot, nullptr, &rowBytes, &total);
    D3D12_GPU_VIRTUAL_ADDRESS address = 0;
    ID3D12Resource* buffer = nullptr;
    uint64_t offset = 0;
    uint8_t* to = Upload(total, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, address, buffer, offset);
    for (UINT y = 0; y < desc.Height; ++y)
        memcpy(to + static_cast<size_t>(y) * foot.Footprint.RowPitch, (t.image ? t.image->pixels : t.pending).data() + y * rowBytes, rowBytes);
    foot.Offset = offset;
    D3D12_TEXTURE_COPY_LOCATION from { buffer, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT, {} };
    from.PlacedFootprint = foot;
    D3D12_TEXTURE_COPY_LOCATION dest { t.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {} };
    _list->CopyTextureRegion(&dest, 0, 0, 0, &from, nullptr);
    Gpu::Barrier(_list, t.resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    t.pending = {}; // the memory too
    t.image.reset();
    return true;
}

void RenderDx12::RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle texture)
{
    const Geometry& g = *reinterpret_cast<Geometry*>(geometry);
    Texture& t = texture ? *reinterpret_cast<Texture*>(texture) : *_white;
    if (!_list || g.indices.empty() || !Prepare(t))
        return;
    t.used = _submit;
    D3D12_RECT scissor { 0, 0, _width, _height };
    if (_scissorOn)
        scissor = _scissor;
    if (scissor.right <= scissor.left || scissor.bottom <= scissor.top)
        return;
    const size_t vertexBytes = g.vertices.size() * sizeof(Rml::Vertex), indexBytes = g.indices.size() * sizeof(int);
    D3D12_GPU_VIRTUAL_ADDRESS address = 0;
    ID3D12Resource* buffer = nullptr;
    uint64_t offset = 0;
    uint8_t* to = Upload(vertexBytes + indexBytes, 4, address, buffer, offset);
    memcpy(to, g.vertices.data(), vertexBytes);
    memcpy(to + vertexBytes, g.indices.data(), indexBytes);
    const D3D12_VERTEX_BUFFER_VIEW vertices { address, static_cast<UINT>(vertexBytes), sizeof(Rml::Vertex) };
    const D3D12_INDEX_BUFFER_VIEW indices { address + vertexBytes, static_cast<UINT>(indexBytes), DXGI_FORMAT_R32_UINT };
    D3D12_GPU_DESCRIPTOR_HANDLE view = _heap->GetGPUDescriptorHandleForHeapStart();
    view.ptr += static_cast<UINT64>(t.slot) * _device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    _list->SetGraphicsRootDescriptorTable(1, view);
    _list->SetGraphicsRoot32BitConstants(0, 2, &translation, 2);
    _list->RSSetScissorRects(1, &scissor);
    _list->IASetVertexBuffers(0, 1, &vertices);
    _list->IASetIndexBuffer(&indices);
    _list->DrawIndexedInstanced(static_cast<UINT>(g.indices.size()), 1, 0, 0, 0);
}

Rml::TextureHandle RenderDx12::GenerateTexture(Rml::Span<const Rml::byte> pixels, Rml::Vector2i size)
{
    if (size.x <= 0 || size.y <= 0 || size.x > 16384 || size.y > 16384 || _freeSlots.empty())
    {
        Unsupported("a texture (too large, empty, or too many)");
        return {};
    }
    auto t = std::make_unique<Texture>();
    D3D12_HEAP_PROPERTIES heap { D3D12_HEAP_TYPE_DEFAULT };
    D3D12_RESOURCE_DESC desc {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = size.x;
    desc.Height = size.y;
    desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    if (FAILED(_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                IID_PPV_ARGS(&t->resource))))
    {
        Unsupported("a texture (no memory)");
        return {};
    }
    t->pending.assign(pixels.begin(), pixels.end());
    t->slot = _freeSlots.back();
    _freeSlots.pop_back();
    D3D12_CPU_DESCRIPTOR_HANDLE view = _heap->GetCPUDescriptorHandleForHeapStart();
    view.ptr += static_cast<SIZE_T>(t->slot) * _device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    _device->CreateShaderResourceView(t->resource.Get(), nullptr, view);
    return reinterpret_cast<Rml::TextureHandle>(t.release());
}

Rml::TextureHandle RenderDx12::LoadTexture(Rml::Vector2i& size, const Rml::String& source)
{
    if (source.rfind("icon:", 0) == 0)
    {
        const Image icon = DrawIcon(source.substr(5), IconScale);
        size = { static_cast<int>(icon.width), static_cast<int>(icon.height) };
        return GenerateTexture({ icon.pixels.data(), icon.pixels.size() }, size);
    }
    const auto found = source.rfind("thumb:", 0) == 0 ? _images.find(source.substr(6)) : _images.end();
    if (found == _images.end() || !found->second)
    {
        Unsupported("the picture " + source);
        return {};
    }
    const Image& image = *found->second;
    size = { static_cast<int>(image.width), static_cast<int>(image.height) };
    if (image.format != DXGI_FORMAT_R8G8B8A8_UNORM || image.pixels.size() != size_t(image.width) * image.height * 4)
    {
        Unsupported("a thumbnail that is not R8G8B8A8");
        return {};
    }
    const Rml::TextureHandle handle = GenerateTexture({ image.pixels.data(), image.pixels.size() }, size);
    if (Texture* const t = reinterpret_cast<Texture*>(handle))
        t->pending = {}, t->image = found->second;
    return handle;
}

void RenderDx12::ReleaseTexture(Rml::TextureHandle texture)
{
    if (texture)
        _released.emplace_back(reinterpret_cast<Texture*>(texture)); // freed in Begin once the GPU passed its last use
}

void RenderDx12::SetScissorRegion(Rml::Rectanglei r)
{
    _scissor = { (std::max)(r.Left(), 0), (std::max)(r.Top(), 0), (std::min)(r.Right(), _width), (std::min)(r.Bottom(), _height) };
}

void RenderDx12::Unsupported(const std::string& what)
{
    if (_logged.insert(what).second)
        _log("UI: cannot draw " + what);
}

void RenderDx12::EnableClipMask(bool enable)
{
    if (enable)
        Unsupported("a clip mask");
}

void RenderDx12::SetTransform(const Rml::Matrix4f* transform)
{
    if (transform)
        Unsupported("a transform");
}

Rml::LayerHandle RenderDx12::PushLayer()
{
    Unsupported("a layer");
    return {};
}

Rml::CompiledFilterHandle RenderDx12::CompileFilter(const Rml::String& name, const Rml::Dictionary&)
{
    Unsupported("the filter " + name);
    return {};
}

Rml::CompiledShaderHandle RenderDx12::CompileShader(const Rml::String& name, const Rml::Dictionary&)
{
    Unsupported("the effect " + name);
    return {};
}
