#pragma once
// One D3D12 device, and per thread a context on it: a direct queue of its own, command lists and a fence.
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

inline void Check(HRESULT hr, const char* what)
{
    if (FAILED(hr))
    {
        char text[160];
        snprintf(text, sizeof(text), "%s failed (0x%08X)", what, static_cast<unsigned>(hr));
        throw std::runtime_error(text);
    }
}

struct Image
{
    std::vector<uint8_t> pixels; // tightly packed rows
    uint32_t width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};

// Waits for a fence on the CPU, at most ms (a removed device counts as reached). Callable from any thread.
void WaitFence(ID3D12Fence* fence, uint64_t value, const char* who = "the GPU", DWORD ms = 10000);

// A context. The device is shared by all of them; everything else is this one's, so one thread at a time uses one
// context. Each has its own queue: a wait queued for another context's (or the decoder's) fence holds back only this
// one, and a presenter is not behind the generator's backlog in one FIFO. What one context writes, another reads only
// after WaitFor (on the GPU) or Wait (on the CPU).
class Gpu
{
  public:
    // adapter: index in DXGI's high-performance order.
    explicit Gpu(bool debugLayer, unsigned adapter = 0);
    ~Gpu();
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;
    // Another context on this device, for another thread. It may outlive this one.
    std::unique_ptr<Gpu> NewContext() const;

    ID3D12Device* Device() const { return _device.Get(); }
    ID3D12CommandQueue* Queue() const { return _queue.Get(); }
    const std::wstring& Name() const { return _name; }

    // One command list at a time: Begin, record, then Submit or Run. A list left open by an exception is dropped by
    // the next Begin. Waits are bounded and throw; nothing is reset or freed that the GPU may still use.
    ID3D12GraphicsCommandList* Begin(); // waits while all the allocators are in flight
    uint64_t Submit();                  // does not wait; the value of Fence() that means done
    void Run() { Wait(Submit()); }
    void Wait(uint64_t value) const; // on the CPU; any thread
    void WaitIdle();                 // everything this context's queue was given
    void WaitFor(const Gpu& other, uint64_t value); // the queue (not the CPU) waits for another context's Submit
    ID3D12Fence* Fence() const { return _fence.Get(); }

    ComPtr<ID3D12Resource> Texture(uint32_t width, uint32_t height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags) const;
    ComPtr<ID3D12Resource> Buffer(uint64_t bytes, D3D12_HEAP_TYPE heap) const;
    static void Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to);
    // A texture read back (waits). state: the one it is in and stays in.
    Image Read(ID3D12Resource* texture, D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON);
    // Fills a texture in the COMMON state (waits).
    void Write(ID3D12Resource* texture, const Image& image);
    // An R32_FLOAT texture in COMMON with every pixel at value: the flat depth a video stands for.
    ComPtr<ID3D12Resource> Filled(uint32_t width, uint32_t height, float value);

    // Messages of the debug layer since the start (errors and corruption only); 0 without the layer.
    uint64_t DebugErrors() const;

  private:
    static constexpr uint32_t kAllocators = 8; // lists in flight before Begin waits

    Gpu() = default;
    void CreateContext();
    // A staging buffer of at least bytes, kept for the next call: never freed under the GPU.
    ID3D12Resource* Staging(ComPtr<ID3D12Resource>& buffer, uint64_t bytes, D3D12_HEAP_TYPE type);

    ComPtr<ID3D12Device> _device;
    ComPtr<ID3D12InfoQueue> _info;
    std::wstring _name;

    ComPtr<ID3D12CommandQueue> _queue;
    ComPtr<ID3D12CommandAllocator> _allocators[kAllocators];
    uint64_t _values[kAllocators] {};
    uint32_t _slot = 0;
    ComPtr<ID3D12GraphicsCommandList> _list;
    bool _open = false;
    ComPtr<ID3D12Fence> _fence;
    uint64_t _value = 0;
    ComPtr<ID3D12Resource> _upload, _readback;
};

// Textures of one size and format for hand-over between threads: taken, and given back with the fence value after which
// the GPU is done with them. Thread safe. Every texture taken is to be given back before the pool goes; its destructor
// waits for the fences.
class TexturePool
{
  public:
    TexturePool(const Gpu& gpu, uint32_t width, uint32_t height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags);
    ~TexturePool();

    ComPtr<ID3D12Resource> Take(); // a free one, else a new one; in the state it was given back in (COMMON for new)
    // fence null: the GPU is done with it already.
    void Give(ComPtr<ID3D12Resource> texture, ID3D12Fence* fence = nullptr, uint64_t value = 0);

  private:
    struct Returned
    {
        ComPtr<ID3D12Resource> texture;
        ComPtr<ID3D12Fence> fence;
        uint64_t value;
    };
    ComPtr<ID3D12Device> _device; // no context of its own: the pool may outlive the one it was made from
    uint32_t _width, _height;
    DXGI_FORMAT _format;
    D3D12_RESOURCE_FLAGS _flags;
    std::mutex _mutex;
    std::vector<Returned> _free;
};
