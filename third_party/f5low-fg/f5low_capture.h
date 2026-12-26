// f5low_capture.h - "capture mode" of f5low.dll's present sink: the frames Intel XeFG (Generator=intel) and DLSS-G (Generator=dlssg)
// present are handed to the host as textures instead of being shown. docs/GENERATORS.md "Capture mode".
//
// Set the callback BEFORE xefgSwapChainD3D12InitFromSwapChainDesc: a swap chain made while a callback is set is a capture chain for its
// whole life. It never presents on the real swap chain, does no pacing and never sleeps between frames. With no callback set nothing
// changes.
//
// The callback runs on a thread of the chain's own, once per frame the library presents, in order, with no f5low lock held. It must
// return promptly and must not call Destroy, ResizeBuffers or Release on the chain. The library blocks while the host is behind: no
// frame is dropped silently. The host releases a texture through F5LowCaptureRelease; its fence must reach its value without the
// host's own Present / Destroy / ResizeBuffers call having to return first, or the wait runs into its bound (counted; the chain then
// refuses to present; 10 s).
//
// DLSS-G: in the no-game tests it generated only while the chain's top-level window was the foreground window (a visible child of
// it did as well; a hidden window did not). Without that, each of the host's Presents hands over one frame of kind UNKNOWN and
// takes about 50 ms longer. maxHeld is small there (the chain's buffer count - 1): copy a frame out rather than keep it.
#pragma once

#include <stdint.h>

#include <d3d12.h>
#include <dxgiformat.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define F5LOW_CAPTURE_API_VERSION 1u

// Results (int32_t)
#define F5LOW_CAPTURE_OK 0
#define F5LOW_CAPTURE_STILL_RUNNING 1   // cleared or replaced, but a call of the old callback has not returned (waited 2 s)
#define F5LOW_CAPTURE_ERROR_ARGUMENT (-1)

#ifdef F5LOW_FRAMES_EXPORTS
#define F5LOW_CAPTURE_API __declspec(dllexport)
#else
#define F5LOW_CAPTURE_API __declspec(dllimport)
#endif

// F5LowCaptureFrame::kind
#define F5LOW_CAPTURE_FRAME_UNKNOWN 0u   // f5low cannot tell (never guessed)
#define F5LOW_CAPTURE_FRAME_GENERATED 1u // a generated frame, between the source frame before and sourceFrame
#define F5LOW_CAPTURE_FRAME_SOURCE 2u    // the host's own frame

#define F5LOW_CAPTURE_NO_FRAME UINT64_MAX

typedef struct F5LowCaptureFrame
{
    uint32_t structSize;          // sizeof of this struct as f5low knows it
    uint32_t kind;                // F5LOW_CAPTURE_FRAME_*
    ID3D12Resource* texture;      // valid until the release fence below is reached (AddRef it to keep the object past the chain)
    D3D12_RESOURCE_STATES state;  // the state it is in, and must be in again when released (COMMON)
    uint32_t width;
    uint32_t height;
    DXGI_FORMAT format;
    ID3D12Fence* readyFence;      // the content is complete once readyFence reaches readyValue
    uint64_t readyValue;
    uint64_t sequence;            // 1, 2, ... for every frame the library presented on this chain; a gap is a lost frame
    uint64_t sourceFrame;         // the XeFG frame id of the source frame it belongs to; F5LOW_CAPTURE_NO_FRAME unknown
    uint64_t sourcePresent;       // the host's Present call it belongs to (1, 2, ...); 0 unknown
    uint32_t index;               // position in its batch, 1..count; 0 unknown
    uint32_t count;               // batch size: the generated frames and the source frame; 0 unknown
    uint32_t maxHeld;             // hold at most this many textures at once, or the library stops until one is released
} F5LowCaptureFrame;

// Zeroed by f5low before the call. fence null: the host is done with the texture when the callback returns. Else f5low takes a
// reference on the fence and does not let the library write the texture again before the fence reaches value.
typedef struct F5LowCaptureRelease
{
    ID3D12Fence* fence;
    uint64_t value;
} F5LowCaptureRelease;

typedef void(__cdecl* F5LowCaptureCallback)(void* user, const F5LowCaptureFrame* frame, F5LowCaptureRelease* release);

typedef struct F5LowCaptureInfo
{
    uint32_t apiVersion;           // F5LOW_CAPTURE_API_VERSION
    uint32_t structSize;           // sizeof(F5LowCaptureInfo)
    F5LowCaptureCallback callback; // null: clear
    void* user;
} F5LowCaptureInfo;

// Totals for the process, over all capture chains
typedef struct F5LowCaptureStats
{
    uint32_t structSize;           // set by the host: sizeof(F5LowCaptureStats)
    uint32_t reserved;
    uint64_t presented;            // frames the library presented
    uint64_t delivered;            // frames handed to the callback
    uint64_t lost;                 // presented - delivered so far, except those still queued (callback cleared, chain destroyed, timeout)
    uint64_t timeouts;             // waits for the host that took 2 s (and each further 2 s), teardowns that found a texture held
    uint64_t deviceRemoved;        // chains that saw the device removed
    uint64_t unknown;              // frames delivered with kind unknown
    uint64_t mismatches;           // batches that had another number of frames than the library said
} F5LowCaptureStats;

// Sets or (info null, or info->callback null) clears the callback, for chains made afterwards. Clearing or replacing also ends the
// calls on the chains made before (their frames count as lost) and waits up to 2 s for a call in progress, unless made from inside
// the callback.
F5LOW_CAPTURE_API int32_t f5lowCaptureSet(const F5LowCaptureInfo* info);
F5LOW_CAPTURE_API int32_t f5lowCaptureGetStats(F5LowCaptureStats* stats);

#ifdef __cplusplus
}
#endif
