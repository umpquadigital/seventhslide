#pragma once

// A test's own NDI receiver, through the runtime the app loaded
// (ndi_runtime.hpp): it finds a source on this machine and takes its sound and
// pictures. And what a test sends: a source name and a tone, on a mixer of its
// own.

#include "test_wait.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/audio_source.hpp>
#include <seventhslide/render/ndi_abi.hpp>
#include <seventhslide/render/ndi_runtime.hpp>

#include <QCoreApplication>
#include <QString>
#include <QUuid>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::test {

/// A source name no other run has: a finder also sees the sources of other
/// machines on the network, which may be running the same test.
inline QString own_source_name(const QString& test)
{
    return QStringLiteral("SeventhSlide %1 %2")
        .arg(test, QUuid::createUuid().toString(QUuid::Id128).first(8));
}

/// The tone's pitch: a block of it ends a quarter of the way through a wave,
/// so where one is lost the sound jumps.
inline constexpr double k_tone_hz = 1025.0;

/// A sine, left at half scale and right at a quarter, so the two channels can
/// be told apart at the far end.
class StereoTone final : public audio::AudioSource {
public:
    void read(float* out, std::size_t frames) override
    {
        for (std::size_t i = 0; i < frames; ++i) {
            const auto v = static_cast<float>(
                std::sin(2.0 * std::numbers::pi * k_tone_hz * static_cast<double>(n_++) / 48000.0));
            out[2 * i] = 0.5f * v;
            out[2 * i + 1] = 0.25f * v;
        }
    }

private:
    std::uint64_t n_ = 0;
};

/// The tone on stack "main", which output "out" carries, in a mixer with no
/// device: it runs once the test starts its timer or renders its blocks.
struct ToneEngine {
    ToneEngine()
    {
        engine.mixer().set_routing({{"main"}, {{"out", {"main"}}}});
        engine.mixer().add_source("main", &tone);
    }
    ~ToneEngine()
    {
        engine.stop();
        engine.mixer().remove_source(&tone);
    }

    audio::AudioEngine engine{audio::AudioEngine::Backend::Null};
    StereoTone tone;
};

/// The largest magnitude of channel ``channel`` in interleaved stereo.
inline float peak(const std::vector<float>& interleaved, int channel)
{
    float p = 0.0f;
    for (std::size_t i = static_cast<std::size_t>(channel); i < interleaved.size(); i += 2) {
        p = std::max(p, std::abs(interleaved[i]));
    }
    return p;
}

class NdiTestReceiver {
public:
    NdiTestReceiver() = default;
    ~NdiTestReceiver()
    {
        if (recv_ != nullptr) {
            api_->recv_destroy(recv_);
        }
        if (find_ != nullptr) {
            api_->find_destroy(find_);
        }
    }

    NdiTestReceiver(const NdiTestReceiver&) = delete;
    NdiTestReceiver& operator=(const NdiTestReceiver&) = delete;

    [[nodiscard]] bool ready() const { return api_ != nullptr && api_->receives; }

    /// Find the source whose name ends "(<source_name>)" and connect to it,
    /// for its sound alone unless ``video``. Runs the event loop while it
    /// waits. False when the source does not appear within ``timeout``.
    bool connect(std::string_view source_name, std::chrono::milliseconds timeout,
                 bool video = false)
    {
        if (!ready()) {
            return false;
        }
        const render::ndi::find_create_t create;
        find_ = api_->find_create_v2(&create);
        if (find_ == nullptr) {
            return false;
        }
        const std::string wanted = "(" + std::string(source_name) + ")";
        const render::ndi::source_t* source = nullptr;
        const bool found = wait_until(
            [&] {
                std::uint32_t count = 0;
                const auto* sources = api_->find_get_current_sources(find_, &count);
                const auto* end = sources + count;
                source = std::find_if(sources, end, [&](const render::ndi::source_t& s) {
                    return s.p_ndi_name != nullptr
                           && std::string_view(s.p_ndi_name).ends_with(wanted);
                });
                return source != end;
            },
            timeout);
        if (!found) {
            return false;
        }
        render::ndi::recv_create_v3_t settings;
        settings.source_to_connect_to = *source;
        settings.color_format = k_color_fastest;
        settings.bandwidth = video ? render::ndi::k_recv_bandwidth_highest : k_bandwidth_audio_only;
        settings.allow_video_fields = true;
        recv_ = api_->recv_create_v3(&settings);
        return recv_ != nullptr;
    }

    /// What one audio frame said about itself, and its samples interleaved.
    struct Audio {
        int sample_rate = 0;
        int channels = 0;
        std::int32_t fourcc = 0;
        std::vector<float> interleaved;
        /// Each frame's length and timecode, in the order they came.
        std::vector<int> frame_samples;
        std::vector<std::int64_t> timecodes;
    };

    /// Audio frames until ``frames`` frames have come or ``timeout`` passes.
    /// The format is the last frame's.
    Audio capture(std::size_t frames, std::chrono::milliseconds timeout)
    {
        Audio out;
        const auto until = std::chrono::steady_clock::now() + timeout;
        while (out.interleaved.size() / 2 < frames && std::chrono::steady_clock::now() < until) {
            render::ndi::audio_frame_v3_t frame;
            const auto type = api_->recv_capture_v3(recv_, nullptr, &frame, nullptr, 100);
            if (type == render::ndi::k_frame_error) {
                break;
            }
            if (type != render::ndi::k_frame_audio) {
                continue;
            }
            out.sample_rate = frame.sample_rate;
            out.channels = frame.no_channels;
            out.fourcc = frame.FourCC;
            out.frame_samples.push_back(frame.no_samples);
            out.timecodes.push_back(frame.timecode);
            if (frame.FourCC == render::ndi::k_fourcc_fltp && frame.no_channels == 2) {
                const auto* data = reinterpret_cast<const float*>(frame.p_data);
                const std::size_t stride = static_cast<std::size_t>(frame.channel_stride_in_bytes)
                                           / sizeof(float);
                for (int i = 0; i < frame.no_samples; ++i) {
                    out.interleaved.push_back(data[i]);
                    out.interleaved.push_back(data[stride + static_cast<std::size_t>(i)]);
                }
            }
            api_->recv_free_audio_v3(recv_, &frame);
        }
        return out;
    }

    /// What came in over a while: frames of each kind, and the last
    /// picture's size and the frame rate it says it is one of.
    struct Seen {
        int video_frames = 0;
        int width = 0;
        int height = 0;
        double frame_rate = 0.0;
        int audio_frames = 0;
    };

    /// Every frame for ``duration`` (connected with ``video`` for pictures),
    /// running the event loop, which sends the pictures, after each short
    /// wait.
    Seen watch(std::chrono::milliseconds duration)
    {
        Seen out;
        const auto until = std::chrono::steady_clock::now() + duration;
        while (std::chrono::steady_clock::now() < until) {
            render::ndi::video_frame_v2_t video;
            render::ndi::audio_frame_v3_t audio;
            const auto type = api_->recv_capture_v3(recv_, &video, &audio, nullptr, 10);
            if (type == render::ndi::k_frame_error) {
                break;
            }
            if (type == render::ndi::k_frame_video) {
                ++out.video_frames;
                out.width = video.xres;
                out.height = video.yres;
                out.frame_rate = double(video.frame_rate_N) / std::max(video.frame_rate_D, 1);
                api_->recv_free_video_v2(recv_, &video);
            } else if (type == render::ndi::k_frame_audio) {
                ++out.audio_frames;
                api_->recv_free_audio_v3(recv_, &audio);
            }
            QCoreApplication::processEvents();
        }
        return out;
    }

private:
    /// ``NDIlib_recv_color_format_fastest`` and ``NDIlib_recv_bandwidth_audio_only``.
    static constexpr std::int32_t k_color_fastest = 100;
    static constexpr std::int32_t k_bandwidth_audio_only = 10;

    const render::ndi::Api* api_ = render::ndi_api();
    render::ndi::find_instance_t find_ = nullptr;
    render::ndi::recv_instance_t recv_ = nullptr;
};

}  // namespace seventhslide::test
