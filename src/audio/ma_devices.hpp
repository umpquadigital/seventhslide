#pragma once

// miniaudio's view of the playback devices, shared by the engine (the Listen
// device), the device sinks (an output's sound) and the device watch.
// Private to src/audio: miniaudio stays out of the public headers.

#include "seventhslide/audio/device_sink.hpp"

#include <miniaudio.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::audio::ma {

/// How a playback device opens on ``context``: the mixer's format, and a
/// buffer the backend plays without dropouts. The callback may ask for any
/// number of frames. ``channels``: the device's own count when 0.
ma_device_config playback_config(const ma_context& context, ma_uint32 channels = k_channels);

/// A sound system kept open between devices, opened when first wanted. Once
/// its sound server has gone (restarted) it lists nothing again, so a listing
/// that fails opens it afresh, on the backend it first opened on: one that
/// fell back to ALSA while PulseAudio restarted would never see Pulse's
/// devices again. Its callers reopen it only with no device open on it.
class Context {
public:
    explicit Context(AudioEngine::Backend backend);
    ~Context();

    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    /// The open context; null when the sound system will not open.
    [[nodiscard]] ma_context* get();

    /// Every playback device; nothing when the listing fails, and the next
    /// call opens the sound system afresh.
    [[nodiscard]] std::optional<std::vector<DeviceInfo>> list();

    /// Device ``key``'s id; false when it is not there. A listing that fails
    /// is tried once more on the sound system opened afresh.
    bool find(std::string_view key, ma_device_id& out);

private:
    /// The devices as the sound system lists them, good until it is asked
    /// again or closed; nothing when the listing fails.
    [[nodiscard]] std::optional<std::span<const ma_device_info>> devices();
    bool list_ids(std::string_view key, ma_device_id& out, bool& listed);
    void close();

    const AudioEngine::Backend backend_;
    ma_context context_{};
    bool open_ = false;
    /// The backend it first opened on.
    std::optional<ma_backend> first_;
};

/// Now on the steady clock, in ns: when a device's callback last ran.
std::int64_t now_ns();

/// How long ``device``'s callback may be quiet before it counts as stopped
/// (unplugged, its sound server gone): 100 ms, or three of the device's own
/// periods for one that asks seldom (Bluetooth, a large ALSA buffer).
/// PulseAudio says nothing when a device it was told not to move goes; it
/// only stops asking, so a stall is the one sign that works everywhere.
std::int64_t stall_ns(const ma_device& device);

} // namespace seventhslide::audio::ma
