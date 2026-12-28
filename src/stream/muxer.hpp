#pragma once

// A stream's packets put into a container (MPEG-TS, FLV, MP4, Matroska) and
// written to a connection or a file. Private to the stream module.
//
// A container that keeps the video's parameter sets in its header is begun
// with the first picture, which has them. The encoder's own copy
// (AV_CODEC_FLAG_GLOBAL_HEADER) would not have the crop VideoEncoder writes.

#include <seventhslide/audio/ffmpeg.hpp>

#include <string>
#include <utility>
#include <vector>

struct AVIOContext;
struct AVRational;
struct AVStream;

namespace seventhslide::stream {

class Muxer {
public:
    /// FFmpeg's name for a container, and what to set on it.
    struct Container {
        const char* name = "";
        std::vector<std::pair<std::string, std::string>> options;
    };

    /// Writes to ``io``, which it closes.
    explicit Muxer(AVIOContext* io) noexcept : io_(io) {}
    ~Muxer();
    Muxer(const Muxer&) = delete;
    Muxer& operator=(const Muxer&) = delete;

    /// Once, before the rest. As they, false when it fails: ``error``.
    bool open(Container container, const AVCodecContext& video, const AVCodecContext& sound);
    /// A packet in its encoder's time base. Sound before a header still to be
    /// written is dropped.
    bool write_video(AVPacket* packet);
    bool write_sound(AVPacket* packet);
    /// End the container, unless writing to it failed.
    void finish();

    /// FFmpeg's code for the last step that failed; 0 while none has.
    [[nodiscard]] int error() const noexcept { return error_; }

private:
    bool begin();
    /// The parameter sets in ``first`` become the video's in the header.
    bool take_parameter_sets(const AVPacket* first);
    bool write(AVPacket* packet, AVStream* to, const AVRational& from);

    AVIOContext* io_;
    AVFormatContext* ctx_ = nullptr;
    Container container_;
    const AVCodecContext* video_codec_ = nullptr;
    const AVCodecContext* sound_codec_ = nullptr;
    AVStream* video_ = nullptr;
    AVStream* sound_ = nullptr;
    bool begun_ = false;
    int error_ = 0;
};

}  // namespace seventhslide::stream
