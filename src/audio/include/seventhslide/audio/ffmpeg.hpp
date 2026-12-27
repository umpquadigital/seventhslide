#pragma once

// What every user of FFmpeg shares: how much FFmpeg says, its words for an
// error, and an owner for each of its objects. The audio module, the stream
// module and the app use it. FFmpeg's own headers stay out of the public
// headers, so this one declares the objects by name only.

#include <memory>
#include <string>

struct AVBSFContext;
struct AVBufferRef;
struct AVCodecContext;
struct AVFormatContext;
struct AVFrame;
struct AVPacket;
struct SwrContext;
struct SwsContext;

namespace seventhslide::audio {

/// FFmpeg says only what is really wrong: its log level is lowered to
/// ``AV_LOG_ERROR`` once, and a quieter level already set is kept.
void quiet_ffmpeg();

/// FFmpeg's words for error ``code``.
[[nodiscard]] std::string av_error_text(int code);

/// ``avformat_open_input`` for a file of the library: only as one of
/// ``media::k_media_containers``.
[[nodiscard]] int open_media_file(AVFormatContext** context, const std::string& path);

struct FfmpegFree {
    /// For an input only: an output (a muxer's context) is freed with
    /// ``avformat_free_context``.
    void operator()(AVFormatContext* f) const noexcept;
    void operator()(AVCodecContext* c) const noexcept;
    void operator()(AVBSFContext* f) const noexcept;
    void operator()(AVBufferRef* b) const noexcept;
    void operator()(AVFrame* f) const noexcept;
    void operator()(AVPacket* p) const noexcept;
    void operator()(SwsContext* s) const noexcept;
    void operator()(SwrContext* s) const noexcept;
};

using FormatPtr = std::unique_ptr<AVFormatContext, FfmpegFree>;
using CodecPtr = std::unique_ptr<AVCodecContext, FfmpegFree>;
using BsfPtr = std::unique_ptr<AVBSFContext, FfmpegFree>;
using BufferPtr = std::unique_ptr<AVBufferRef, FfmpegFree>;
using FramePtr = std::unique_ptr<AVFrame, FfmpegFree>;
using PacketPtr = std::unique_ptr<AVPacket, FfmpegFree>;
using SwsPtr = std::unique_ptr<SwsContext, FfmpegFree>;
using SwrPtr = std::unique_ptr<SwrContext, FfmpegFree>;

}  // namespace seventhslide::audio
