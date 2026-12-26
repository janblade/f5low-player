#pragma once
// The video's place in the window: enlarged with Lanczos and OptiSharpen (once per picture), made smaller with a box of
// bilinear samples, or copied as it is.
#include "Logic.h"
#include "pipeline/Player.h"
#include "upscale/Resample.h"
#include "upscale/Sharpen.h"

#include <future>
#include <functional>

class Video
{
  public:
    Video(Gpu& gpu, std::wstring sharpenFolder, std::function<void(const std::string&)> log);
    ~Video(); // the GPU must be idle

    // Records into list the picture in its place on target (width x height, RENDER_TARGET state). fence, value: what
    // the caller signals after this list. now: for the wait until a new window size has settled.
    void Draw(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target, const ShownPicture& picture, int width, int height,
              ID3D12Fence* fence, uint64_t value, double now);
    // A Sharpening, and 0..1. From the next Draw on.
    void SetSharpen(int which, float strength);
    // The sharper enlargement cannot run here: plain bilinear instead.
    bool Failed() const { return _failed; }
    // True while the sharp picture is still being built for the current size: draw again soon.
    bool Pending() const { return _pending; }
    // The picture, letterboxed, into a small image (waits for the GPU).
    Image Thumbnail(ShownPicture& picture, uint32_t width, uint32_t height);

  private:
    struct Scaler
    {
        uint32_t width, height, outWidth, outHeight;
        std::unique_ptr<Resample> resample;
        std::unique_ptr<Sharpen> sharpen;
    };
    void Blit(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target, ID3D12Resource* texture, const player::Rect& rect, int rotation,
              const ColorInfo& color);

    Gpu& _gpu;
    std::wstring _folder;
    std::function<void(const std::string&)> _log;
    ComPtr<ID3D12RootSignature> _root;
    ComPtr<ID3D12PipelineState> _pipeline;
    ComPtr<ID3D12DescriptorHeap> _heap, _rtv;
    uint32_t _slot = 0;

    std::unique_ptr<Scaler> _scaler;
    std::future<std::unique_ptr<Scaler>> _building;
    int _sharpen = player::SharpenEnlarged;
    float _strength = 0.4f;
    bool _failed = false, _pending = false;
    uint32_t _wantWidth = 0, _wantHeight = 0;
    double _wantSince = 0;
    ID3D12Resource* _scaled = nullptr; // of _number, _epoch
    uint64_t _number = 0, _epoch = 0;
    ComPtr<ID3D12Fence> _fence;          // the caller's
    uint64_t _scaledAt = 0, _drawnAt = 0; // the scaler's last pass, and the last list that shows its result
};
