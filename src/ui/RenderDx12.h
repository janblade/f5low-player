#pragma once
// RmlUi's drawing, recorded into the caller's D3D12 command list. Premultiplied alpha, no layers, filters or clip
// masks (the style sheet uses none; asking for one is logged and drawing goes on).
#include "media/Gpu.h"

#include <RmlUi/Core/RenderInterface.h>

#include <functional>
#include <map>
#include <set>

class RenderDx12 : public Rml::RenderInterface
{
  public:
    RenderDx12(ID3D12Device* device, DXGI_FORMAT target, std::function<void(const std::string&)> log);

    void SetViewport(int width, int height);
    // Around Rml::Context::Render.
    void Begin(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target, uint64_t submit, uint64_t completed);
    void End() { _list = nullptr; }
    // "name" of a texture source "thumb:name".
    void SetImage(const std::string& name, std::shared_ptr<const Image> image) // null: gone
    {
        if (image)
            _images[name] = std::move(image);
        else
            _images.erase(name);
    }

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices, Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
    Rml::TextureHandle LoadTexture(Rml::Vector2i& size, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> pixels, Rml::Vector2i size) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;
    void EnableScissorRegion(bool enable) override { _scissorOn = enable; }
    void SetScissorRegion(Rml::Rectanglei region) override;

    void EnableClipMask(bool enable) override;
    void SetTransform(const Rml::Matrix4f* transform) override;
    Rml::LayerHandle PushLayer() override;
    Rml::CompiledFilterHandle CompileFilter(const Rml::String& name, const Rml::Dictionary&) override;
    Rml::CompiledShaderHandle CompileShader(const Rml::String& name, const Rml::Dictionary&) override;

    float IconScale = 1; // pixels per dp: icon textures are drawn at their shown size

  private:
    struct Geometry
    {
        std::vector<Rml::Vertex> vertices;
        std::vector<int> indices;
    };
    struct Texture
    {
        ComPtr<ID3D12Resource> resource;
        std::vector<uint8_t> pending; // pixels not yet copied to the GPU
        std::shared_ptr<const Image> image; // the same, of a picture that is there anyway
        UINT slot = 0;
        uint64_t used = 0;
    };
    struct Page // upload memory, free again once the GPU passed its fence value
    {
        ComPtr<ID3D12Resource> buffer;
        uint8_t* mapped = nullptr;
        uint64_t size = 0, filled = 0, fence = 0;
    };

    uint8_t* Upload(uint64_t bytes, uint64_t align, D3D12_GPU_VIRTUAL_ADDRESS& address, ID3D12Resource*& buffer, uint64_t& offset);
    bool Prepare(Texture& texture);
    void Unsupported(const std::string& what);

    ComPtr<ID3D12Device> _device;
    ComPtr<ID3D12RootSignature> _root;
    ComPtr<ID3D12PipelineState> _pipeline;
    ComPtr<ID3D12DescriptorHeap> _heap;
    std::function<void(const std::string&)> _log;
    std::set<std::string> _logged;
    std::vector<std::unique_ptr<Page>> _pages;
    std::vector<std::unique_ptr<Texture>> _released;
    std::vector<UINT> _freeSlots;
    std::map<std::string, std::shared_ptr<const Image>> _images;
    std::unique_ptr<Texture> _white;
    ID3D12GraphicsCommandList* _list = nullptr;
    uint64_t _submit = 0, _completed = 0;
    int _width = 1, _height = 1;
    bool _scissorOn = false;
    D3D12_RECT _scissor {};
};
