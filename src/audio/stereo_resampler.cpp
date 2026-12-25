#include "seventhslide/audio/stereo_resampler.hpp"

#include "seventhslide/audio/audio_format.hpp"

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libswresample/swresample.h>
}

#include <cstddef>
#include <utility>

namespace seventhslide::audio {

bool StereoResampler::set_up(const AVFrame& frame)
{
    const int channels = frame.ch_layout.nb_channels;
    if (swr_ != nullptr && frame.format == format_ && frame.sample_rate == rate_
        && channels == channels_) {
        return true;
    }
    swr_.reset();
    if (channels <= 0 || frame.sample_rate <= 0) {
        return false;
    }
    AVChannelLayout in{};
    if (frame.ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
        av_channel_layout_default(&in, channels);
    } else if (av_channel_layout_copy(&in, &frame.ch_layout) < 0) {
        return false;
    }
    // Mono stays mono here; take() puts it on both sides.
    AVChannelLayout out{};
    av_channel_layout_default(&out, channels == 1 ? 1 : k_channels);
    SwrContext* raw = nullptr;
    const int set = swr_alloc_set_opts2(&raw, &out, AV_SAMPLE_FMT_FLT, k_sample_rate, &in,
                                        static_cast<AVSampleFormat>(frame.format),
                                        frame.sample_rate, 0, nullptr);
    SwrPtr swr(raw);
    av_channel_layout_uninit(&in);
    av_channel_layout_uninit(&out);
    if (set < 0 || swr_init(swr.get()) < 0) {
        return false;
    }
    swr_ = std::move(swr);
    format_ = frame.format;
    rate_ = frame.sample_rate;
    channels_ = channels;
    return true;
}

std::optional<std::span<const float>> StereoResampler::convert(const AVFrame& frame)
{
    return take(const_cast<const std::uint8_t**>(frame.extended_data), frame.nb_samples);
}

std::span<const float> StereoResampler::flush()
{
    if (swr_ == nullptr) {
        return {};
    }
    return take(nullptr, 0).value_or(std::span<const float>{});
}

std::optional<std::span<const float>> StereoResampler::take(const std::uint8_t** in, int count)
{
    const int room = swr_get_out_samples(swr_.get(), count);
    if (room <= 0) {
        return std::span<const float>{};
    }
    samples_.resize(static_cast<std::size_t>(room) * k_channels);
    auto* dst = reinterpret_cast<std::uint8_t*>(samples_.data());
    const int got = swr_convert(swr_.get(), &dst, room, in, count);
    if (got < 0) {
        return std::nullopt;
    }
    const auto frames = static_cast<std::size_t>(got);
    if (channels_ == 1) {
        // From the back, so no sample is written over before it is read.
        for (std::size_t i = frames; i-- > 0;) {
            samples_[i * 2] = samples_[i * 2 + 1] = samples_[i];
        }
    }
    return std::span<const float>(samples_).first(frames * k_channels);
}

} // namespace seventhslide::audio
