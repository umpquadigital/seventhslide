#pragma once

// A steady sound to put on an Audio Mixer, a sink that keeps what an output
// sends it, and one block through the mixer.

#include <seventhslide/audio/audio_format.hpp>
#include <seventhslide/audio/audio_source.hpp>
#include <seventhslide/audio/mixer.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <thread>
#include <vector>

namespace seventhslide::test {

/// The samples of one block, both sides.
inline constexpr std::size_t k_block_samples = audio::k_block_frames * audio::k_channels;

/// Writes a constant frame and counts its reads. ``gone`` marks it removed,
/// so a read after that counts as late; ``gate`` holds a read until opened.
/// Declared before an engine that runs: a REQUIRE that fails then stops the
/// engine before the source it reads goes.
class TestSource final : public audio::AudioSource {
public:
    TestSource(float left, float right) : left_(left), right_(right) {}
    void read(float* out, std::size_t frames) override
    {
        if (gone.load()) {
            ++late_reads;
        }
        if (gate != nullptr) {
            gate->inside = true;
            while (!gate->open.load()) {
                std::this_thread::yield();
            }
        }
        ++reads;
        for (std::size_t f = 0; f < frames; ++f) {
            out[f * audio::k_channels] = left_;
            out[f * audio::k_channels + 1] = right_;
        }
    }
    struct Gate {
        std::atomic<bool> inside{false};
        std::atomic<bool> open{false};
    };
    Gate* gate = nullptr;
    std::atomic<int> reads{0};
    std::atomic<bool> gone{false};
    std::atomic<int> late_reads{0};

private:
    float left_;
    float right_;
};

/// Keeps the last block an output sends it, and counts them.
class TestSink final : public audio::OutputAudioSink {
public:
    void push(const float* frames, std::size_t count) override
    {
        if (gone.load()) {
            ++late_pushes;
        }
        last.assign(frames, frames + count * audio::k_channels);
        ++pushes;
    }
    std::vector<float> last;
    std::atomic<int> pushes{0};
    std::atomic<bool> gone{false};
    std::atomic<int> late_pushes{0};
};

/// One block through the mixer; the Listen mix.
inline std::vector<float> mix_block(audio::Mixer& mixer)
{
    std::vector<float> listen(k_block_samples, 0.0f);
    mixer.process(listen.data(), audio::k_block_frames);
    return listen;
}

/// How much of a sound fading out across a block is left at frame ``f``.
inline float fade_out(std::size_t f)
{
    return 1.0f - static_cast<float>(f + 1) / static_cast<float>(audio::k_block_frames);
}

inline bool all_are(const std::vector<float>& frames, float value)
{
    return !frames.empty() && std::ranges::all_of(frames, [value](float v) { return v == value; });
}

}  // namespace seventhslide::test
