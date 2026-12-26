#pragma once
// Draws a SubtitlePicture over the shown picture, in the caller's command list. The texture is only written when the
// picture changed, and never while a list that reads it may still run.
#include "Subtitles.h"
#include "media/Gpu.h"

class SubtitleOverlay
{
  public:
    SubtitleOverlay(Gpu& gpu, DXGI_FORMAT targetFormat);
    ~SubtitleOverlay(); // waits for the submitted lists
    // target: in RENDER_TARGET, of targetFormat, the output's size. white: brightness of the text's white (1 = SDR).
    // Sets its own root signature, pipeline, heap, viewport and render target on the list.
    void Record(ID3D12GraphicsCommandList* list, ID3D12Resource* target, const SubtitlePicture& picture, float white = 1);
    // After the list went to the queue: it is done when fence reaches value. Required after every Record.
    void Submitted(ID3D12Fence* fence, uint64_t value);

  private:
    static constexpr int kSlots = 8; // lists in flight that may show different subtitles
    struct Slot
    {
        ComPtr<ID3D12Resource> texture, upload;
        uint8_t* mapped = nullptr;
        uint32_t width = 0, height = 0; // of the texture
        uint64_t version = 0;
        ComPtr<ID3D12Fence> fence;
        uint64_t value = 0;
        bool recorded = false; // in a list not yet Submitted
    };
    Slot& Upload(ID3D12GraphicsCommandList* list, const SubtitlePicture& picture);

    Gpu& _gpu;
    ComPtr<ID3D12RootSignature> _root;
    ComPtr<ID3D12PipelineState> _pipeline;
    ComPtr<ID3D12DescriptorHeap> _textures, _target;
    Slot _slots[kSlots];
    int _current = 0;
};
