#include "Jpeg.h"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <memory>

Image DecodeJpeg(const std::string& data, uint32_t maxWidth, uint32_t maxHeight, uint32_t fitWidth, uint32_t fitHeight)
{
    if (data.size() < 4 || data.compare(0, 3, "\xFF\xD8\xFF") != 0 || data.size() > 1u << 20)
        return {};
    const auto freeContext = [](AVCodecContext* c) { avcodec_free_context(&c); };
    const auto freePacket = [](AVPacket* p) { av_packet_free(&p); };
    const auto freeFrame = [](AVFrame* f) { av_frame_free(&f); };
    const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_MJPEG);
    const std::unique_ptr<AVCodecContext, decltype(freeContext)> context(avcodec_alloc_context3(codec), freeContext);
    const std::unique_ptr<AVPacket, decltype(freePacket)> packet(av_packet_alloc(), freePacket);
    const std::unique_ptr<AVFrame, decltype(freeFrame)> frame(av_frame_alloc(), freeFrame);
    if (!codec || !context || !packet || !frame || av_new_packet(packet.get(), static_cast<int>(data.size())) < 0)
        return {};
    memcpy(packet->data, data.data(), data.size());
    context->max_pixels = int64_t(maxWidth) * maxHeight; // refused before memory is taken for it
    context->thread_count = 1;
    context->err_recognition = AV_EF_EXPLODE;
    if (avcodec_open2(context.get(), codec, nullptr) < 0 || avcodec_send_packet(context.get(), packet.get()) < 0 ||
        avcodec_send_packet(context.get(), nullptr) < 0 || avcodec_receive_frame(context.get(), frame.get()) < 0 || frame->width <= 0 ||
        frame->height <= 0 || frame->width > static_cast<int>(maxWidth) || frame->height > static_cast<int>(maxHeight))
        return {};
    double scale = 1;
    if (fitWidth && fitHeight)
        scale = (std::min)({ 1.0, double(fitWidth) / frame->width, double(fitHeight) / frame->height });
    const int width = (std::max)(1, static_cast<int>(frame->width * scale + 0.5)), height = (std::max)(1, static_cast<int>(frame->height * scale + 0.5));
    SwsContext* scaler = sws_getContext(frame->width, frame->height, static_cast<AVPixelFormat>(frame->format), width, height,
                                        AV_PIX_FMT_RGBA, SWS_BILINEAR | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
    if (!scaler)
        return {};
    Image image;
    image.width = width, image.height = height;
    image.format = DXGI_FORMAT_R8G8B8A8_UNORM;
    const int row = width * 4;
    // swscale may write some bytes past a row
    std::vector<uint8_t> room(size_t(row) * height + 64);
    uint8_t* const out[4] = { room.data() }; // swscale reads four of each
    const int strides[4] = { row };
    const int rows = sws_scale(scaler, frame->data, frame->linesize, 0, frame->height, out, strides);
    sws_freeContext(scaler);
    if (rows != height)
        return {};
    image.pixels.assign(room.begin(), room.end() - 64); // no more than its size
    return image;
}
