#pragma once

// A test's own receiver, through FFmpeg as OBS, a decoder or an RTMP server
// would read a stream.

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/pixdesc.h>
}

#include <seventhslide/audio/ffmpeg.hpp>

#include <QHostAddress>
#include <QTcpServer>
#include <QUdpSocket>

#include <chrono>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace seventhslide::test {

/// A UDP port free on every address now (SRT is UDP), so tests running side
/// by side each stream on their own. 0 when none can be had.
[[nodiscard]] inline int free_udp_port()
{
    QUdpSocket socket;
    return socket.bind(QHostAddress::AnyIPv4, 0) ? socket.localPort() : 0;
}

/// A TCP port free on this computer now (RTMP is TCP); 0 when none can be had.
[[nodiscard]] inline int free_tcp_port()
{
    QTcpServer server;
    return server.listen(QHostAddress::LocalHost) ? server.serverPort() : 0;
}

class StreamTestReceiver {
public:
    struct Info {
        std::string video_codec;  // "h264", "hevc"
        int width = 0;
        int height = 0;
        /// Pictures a second, as the stream's timing says.
        double frame_rate = 0.0;
        std::string audio_codec;  // "aac"
        int sample_rate = 0;
        int channels = 0;
        /// A file's length in seconds; 0 for a stream, which has none.
        double seconds = 0.0;
    };
    struct Counts {
        int video = 0;
        int audio = 0;
    };

    StreamTestReceiver() = default;
    ~StreamTestReceiver() { avformat_close_input(&ctx_); }
    StreamTestReceiver(const StreamTestReceiver&) = delete;
    StreamTestReceiver& operator=(const StreamTestReceiver&) = delete;

    /// Open ``url`` with FFmpeg ``options`` ("mode", "passphrase", ...) and read
    /// what the stream carries; false when that does not happen within
    /// ``timeout``.
    bool open(const std::string& url, const std::map<std::string, std::string>& options,
              std::chrono::milliseconds timeout)
    {
        deadline_ = std::chrono::steady_clock::now() + timeout;
        ctx_ = avformat_alloc_context();
        ctx_->interrupt_callback = AVIOInterruptCB{&StreamTestReceiver::interrupted, this};
        AVDictionary* dict = nullptr;
        for (const auto& [key, value] : options) {
            av_dict_set(&dict, key.c_str(), value.c_str(), 0);
        }
        const int ret = avformat_open_input(&ctx_, url.c_str(), nullptr, &dict);
        av_dict_free(&dict);
        if (ret < 0) {
            return false;  // avformat_open_input freed the context
        }
        if (avformat_find_stream_info(ctx_, nullptr) < 0) {
            return false;
        }
        for (unsigned i = 0; i < ctx_->nb_streams; ++i) {
            const AVCodecParameters* p = ctx_->streams[i]->codecpar;
            if (p->codec_type == AVMEDIA_TYPE_VIDEO) {
                video_ = static_cast<int>(i);
                info_.video_codec = avcodec_get_name(p->codec_id);
                info_.width = p->width;
                info_.height = p->height;
                info_.frame_rate = av_q2d(ctx_->streams[i]->r_frame_rate);
            } else if (p->codec_type == AVMEDIA_TYPE_AUDIO) {
                audio_ = static_cast<int>(i);
                info_.audio_codec = avcodec_get_name(p->codec_id);
                info_.sample_rate = p->sample_rate;
                info_.channels = p->ch_layout.nb_channels;
            }
        }
        info_.seconds =
            ctx_->duration > 0 ? static_cast<double>(ctx_->duration) / AV_TIME_BASE : 0.0;
        return true;
    }

    [[nodiscard]] const Info& info() const noexcept { return info_; }

    /// Packets read until ``video`` pictures and ``audio`` sound packets have
    /// come, or ``timeout`` passes.
    Counts read_until(int video, int audio, std::chrono::milliseconds timeout)
    {
        Counts out;
        deadline_ = std::chrono::steady_clock::now() + timeout;
        const seventhslide::audio::PacketPtr packet(av_packet_alloc());
        while ((out.video < video || out.audio < audio) && std::chrono::steady_clock::now() < deadline_
               && av_read_frame(ctx_, packet.get()) >= 0) {
            out.video += packet->stream_index == video_ ? 1 : 0;
            out.audio += packet->stream_index == audio_ ? 1 : 0;
            av_packet_unref(packet.get());
        }
        return out;
    }

    /// The brightness (8-bit luma) at the middle of the first picture read
    /// from here on, decoded; none when no picture comes within ``timeout``,
    /// it cannot be decoded, or it is not 8-bit YUV. One decoder reads them
    /// all: a new one would wait for a keyframe, or make up what came before.
    std::optional<int> first_picture_luma(std::chrono::milliseconds timeout)
    {
        deadline_ = std::chrono::steady_clock::now() + timeout;
        if (video_ < 0) {
            return std::nullopt;
        }
        if (!decoder_) {
            const AVCodecParameters* params = ctx_->streams[video_]->codecpar;
            const AVCodec* codec = avcodec_find_decoder(params->codec_id);
            if (codec == nullptr) {
                return std::nullopt;
            }
            seventhslide::audio::CodecPtr decoder(avcodec_alloc_context3(codec));
            if (!decoder || avcodec_parameters_to_context(decoder.get(), params) < 0
                || avcodec_open2(decoder.get(), codec, nullptr) < 0) {
                return std::nullopt;
            }
            decoder_ = std::move(decoder);
        }
        seventhslide::audio::PacketPtr packet(av_packet_alloc());
        seventhslide::audio::FramePtr picture(av_frame_alloc());
        if (!packet || !picture) {
            return std::nullopt;
        }
        while (std::chrono::steady_clock::now() < deadline_ && av_read_frame(ctx_, packet.get()) >= 0) {
            const bool sent = packet->stream_index != video_
                              || avcodec_send_packet(decoder_.get(), packet.get()) >= 0;
            av_packet_unref(packet.get());
            if (!sent) {
                continue;
            }
            // The decoder may want several packets before its first picture.
            if (avcodec_receive_frame(decoder_.get(), picture.get()) < 0) {
                continue;
            }
            const AVPixFmtDescriptor* desc =
                av_pix_fmt_desc_get(static_cast<AVPixelFormat>(picture->format));
            if (desc == nullptr || (desc->flags & AV_PIX_FMT_FLAG_RGB) != 0
                || desc->comp[0].depth != 8) {
                return std::nullopt;
            }
            // Luma is the first plane of every planar YUV format.
            const int x = picture->width / 2;
            const int y = picture->height / 2;
            return picture->data[0][static_cast<std::ptrdiff_t>(y) * picture->linesize[0] + x];
        }
        return std::nullopt;
    }

private:
    static int interrupted(void* opaque)
    {
        return std::chrono::steady_clock::now() > static_cast<StreamTestReceiver*>(opaque)->deadline_
                   ? 1
                   : 0;
    }

    AVFormatContext* ctx_ = nullptr;
    seventhslide::audio::CodecPtr decoder_;
    std::chrono::steady_clock::time_point deadline_;
    Info info_;
    int video_ = -1;
    int audio_ = -1;
};

}  // namespace seventhslide::test
