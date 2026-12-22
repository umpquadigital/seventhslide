#pragma once

// The sound device code's own steps that the tests reach, without
// miniaudio: what a device sink's callback does between its DriftBuffer and
// the device (device_sink.cpp), and a WASAPI endpoint id read as text
// (ma_devices.cpp). Private to src/audio.

#include "seventhslide/audio/sound_layout.hpp"
#include "seventhslide/util/text_encoding.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace seventhslide::audio {

/// UTF-16 text of at most ``most`` units, ending at the first 0, as UTF-8.
/// miniaudio keeps a WASAPI endpoint id so on every system: as ``wchar_t``
/// on Windows, as 16-bit numbers elsewhere.
template <class Unit>
std::string utf8_of_utf16(const Unit* units, std::size_t most)
{
    std::u16string text;
    for (std::size_t i = 0; i < most && units[i] != 0; ++i) {
        text.push_back(static_cast<char16_t>(units[i]));
    }
    return util::utf8_of_utf16(text);
}

/// ``frames`` stereo frames written into ``out``, ``out_channels`` to a
/// frame, where ``layout`` (normalized) puts them, with silence on every
/// other channel; all silence when the layout reaches past the device's
/// channels.
void write_layout(const float* stereo, std::size_t frames, float* out, int out_channels,
                  const SoundLayout& layout);

/// Holds stereo sound back a fixed number of frames, silence first.
class DelayLine {
public:
    /// Hold back ``frames``, from silence. Allocates: before the device runs.
    void reset(std::size_t frames);
    /// ``frames`` frames, in place, each the one given that many frames
    /// earlier.
    void process(float* stereo, std::size_t frames) noexcept;

private:
    std::vector<float> ring_;
    std::size_t at_ = 0;
};

} // namespace seventhslide::audio
