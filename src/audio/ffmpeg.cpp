#include "seventhslide/audio/ffmpeg.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/buffer.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/log.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <mutex>

namespace seventhslide::audio {

void quiet_ffmpeg()
{
    static std::once_flag once;
    std::call_once(once, [] {
        if (av_log_get_level() > AV_LOG_ERROR) {
            av_log_set_level(AV_LOG_ERROR);
        }
    });
}

std::string av_error_text(int code)
{
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    return text;
}

void FormatClose::operator()(AVFormatContext* f) const noexcept
{
    avformat_close_input(&f);
}

void CodecFree::operator()(AVCodecContext* c) const noexcept
{
    avcodec_free_context(&c);
}

void BsfFree::operator()(AVBSFContext* f) const noexcept
{
    av_bsf_free(&f);
}

void BufferFree::operator()(AVBufferRef* b) const noexcept
{
    av_buffer_unref(&b);
}

void FrameFree::operator()(AVFrame* f) const noexcept
{
    av_frame_free(&f);
}

void PacketFree::operator()(AVPacket* p) const noexcept
{
    av_packet_free(&p);
}

void SwsFree::operator()(SwsContext* s) const noexcept
{
    sws_freeContext(s);
}

void SwrFree::operator()(SwrContext* s) const noexcept
{
    swr_free(&s);
}

}  // namespace seventhslide::audio
