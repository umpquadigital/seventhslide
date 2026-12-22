#include "seventhslide/audio/sound_layout.hpp"

#include <miniaudio.h>

#include <algorithm>

namespace seventhslide::audio {

bool SoundLayout::is_default() const
{
    return *this == SoundLayout{};
}

SoundLayout SoundLayout::normalized() const
{
    SoundLayout out;
    out.channels = std::clamp(channels, 1, 2);
    out.first_channel = std::clamp(first_channel, 0, MA_MAX_CHANNELS - out.channels);
    out.mono = out.channels == 2 && mono;
    out.delay_ms = std::clamp(delay_ms, 0, k_max_delay_ms);
    return out;
}

} // namespace seventhslide::audio
