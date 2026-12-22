#pragma once

// Where an output's mix lands on a sound device's channels, and how late.
// A pair (channels 1-2, 3-4, ... of a multi-channel interface) carries left
// and right, or both sides summed when mono; a single channel always carries
// both sides summed. The delay holds the sound back, to meet a picture that
// reaches the screen late. The default is stereo on the first pair, on time.
// Seam: plain C++20 (no Qt).

namespace seventhslide::audio {

struct SoundLayout {
    static constexpr int k_max_delay_ms = 1000;

    /// The first channel it plays on, from 0.
    int first_channel = 0;
    /// 1 (one channel, both sides summed) or 2 (a pair).
    int channels = 2;
    /// A pair carrying (left + right) / 2 on both.
    bool mono = false;
    /// 0 to ``k_max_delay_ms``.
    int delay_ms = 0;

    [[nodiscard]] bool operator==(const SoundLayout&) const = default;

    /// Stereo on the first two channels, on time.
    [[nodiscard]] bool is_default() const;
    /// Each field brought into its range: a channel the sound system could
    /// have, a pair or one, and a delay up to the most. A single channel is
    /// never ``mono``: it is so already.
    [[nodiscard]] SoundLayout normalized() const;
};

} // namespace seventhslide::audio
