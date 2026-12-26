#pragma once

// What every user of FFmpeg shares: how much FFmpeg says, its words for an
// error, and an owner for each of its objects. The audio module, the stream
// module and the app use it. FFmpeg's own headers stay out of it, so it
// declares the objects by name only.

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

/// Closes an input opened with ``avformat_open_input``; an output (a muxer's
/// context) is freed with ``avformat_free_context`` instead, so it is not one
/// of these.
struct FormatClose {
    void operator()(AVFormatContext* f) const noexcept;
};
struct CodecFree {
    void operator()(AVCodecContext* c) const noexcept;
};
struct BsfFree {
    void operator()(AVBSFContext* f) const noexcept;
};
struct BufferFree {
    void operator()(AVBufferRef* b) const noexcept;
};
struct FrameFree {
    void operator()(AVFrame* f) const noexcept;
};
struct PacketFree {
    void operator()(AVPacket* p) const noexcept;
};
struct SwsFree {
    void operator()(SwsContext* s) const noexcept;
};
struct SwrFree {
    void operator()(SwrContext* s) const noexcept;
};

using FormatPtr = std::unique_ptr<AVFormatContext, FormatClose>;
using CodecPtr = std::unique_ptr<AVCodecContext, CodecFree>;
using BsfPtr = std::unique_ptr<AVBSFContext, BsfFree>;
using BufferPtr = std::unique_ptr<AVBufferRef, BufferFree>;
using FramePtr = std::unique_ptr<AVFrame, FrameFree>;
using PacketPtr = std::unique_ptr<AVPacket, PacketFree>;
using SwsPtr = std::unique_ptr<SwsContext, SwsFree>;
using SwrPtr = std::unique_ptr<SwrContext, SwrFree>;

}  // namespace seventhslide::audio
