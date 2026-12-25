#pragma once

// Decoded sound in the engine's format (audio_format.hpp), for a file and for
// a live stream alike. FFmpeg's own headers stay out of it.
// Seam: FFmpeg.

#include "seventhslide/audio/ffmpeg.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace seventhslide::audio {

/// Turns FFmpeg's decoded frames into interleaved stereo at the engine's
/// rate. Mono plays at full level on both sides, not 3 dB down as a mix to
/// stereo would put it; more channels are mixed to stereo.
class StereoResampler {
public:
    /// Ready for frames like ``frame``: set up again when the format, the
    /// rate or the channel count changes, as in a stream that switches
    /// programs. False when that sound cannot be converted.
    [[nodiscard]] bool set_up(const AVFrame& frame);

    /// The sound of ``frame``, which it was set up for. Empty when none has
    /// come out yet; nullopt when the conversion failed. The samples stand
    /// until the next call.
    [[nodiscard]] std::optional<std::span<const float>> convert(const AVFrame& frame);

    /// What is still held back when the sound has ended: empty when nothing
    /// is, or when none was ever converted. The samples stand until the next
    /// call.
    [[nodiscard]] std::span<const float> flush();

private:
    std::optional<std::span<const float>> take(const std::uint8_t** in, int count);

    SwrPtr swr_;
    int format_ = -1;
    int rate_ = 0;
    int channels_ = 0;
    std::vector<float> samples_;
};

} // namespace seventhslide::audio
