#pragma once
// An orange JPEG of any size, made by Windows. COM has to be there.
#include "media/Gpu.h"

#include <wincodec.h>

inline std::string MakeJpeg(UINT width, UINT height)
{
    ComPtr<IWICImagingFactory> wic;
    Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)), "WIC");
    ComPtr<IStream> stream;
    Check(CreateStreamOnHGlobal(nullptr, TRUE, &stream), "stream");
    ComPtr<IWICBitmapEncoder> encoder;
    Check(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder), "encoder");
    Check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "encoder");
    ComPtr<IWICBitmapFrameEncode> frame;
    Check(encoder->CreateNewFrame(&frame, nullptr), "frame");
    Check(frame->Initialize(nullptr), "frame");
    Check(frame->SetSize(width, height), "size");
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    Check(frame->SetPixelFormat(&format), "format");
    std::vector<BYTE> pixels(size_t(width) * height * 3);
    for (size_t k = 0; k < pixels.size(); k += 3)
        pixels[k] = 20, pixels[k + 1] = 120, pixels[k + 2] = 220; // orange
    Check(frame->WritePixels(height, width * 3, UINT(pixels.size()), pixels.data()), "pixels");
    Check(frame->Commit(), "Commit");
    Check(encoder->Commit(), "Commit");
    HGLOBAL memory = nullptr;
    Check(GetHGlobalFromStream(stream.Get(), &memory), "memory");
    STATSTG stat {};
    Check(stream->Stat(&stat, STATFLAG_NONAME), "size");
    const std::string out(static_cast<const char*>(GlobalLock(memory)), stat.cbSize.LowPart);
    GlobalUnlock(memory);
    return out;
}
