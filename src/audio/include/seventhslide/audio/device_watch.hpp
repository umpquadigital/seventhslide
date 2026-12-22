#pragma once

// Which sound devices are plugged in, kept up to date off the app's thread.
// One thread lists the playback devices every 2 seconds, on a sound system
// context of its own, and keeps what it found: reading it never lists, so the
// window's thread may. When the devices change (one plugged in or out, the
// sound server restarted) ``generation`` moves on and the watch says so, and
// its owner tries again what was not playing.
//
// Seam: plain C++20 (no Qt); miniaudio stays in the .cpp.

#include "seventhslide/audio/audio_engine.hpp"
#include "seventhslide/audio/device_sink.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace seventhslide::audio {

class DeviceWatch {
public:
    /// Every playback device, or nothing when the listing failed.
    using Lister = std::function<std::optional<std::vector<DeviceInfo>>()>;

    /// Starts watching at once; the first listing comes soon after, on the
    /// watch's thread.
    explicit DeviceWatch(AudioEngine::Backend backend = AudioEngine::Backend::System);
    /// Stops the thread, waiting out a listing in progress.
    ~DeviceWatch();

    DeviceWatch(const DeviceWatch&) = delete;
    DeviceWatch& operator=(const DeviceWatch&) = delete;

    /// The devices the last listing found; none before the first, or when it
    /// failed.
    [[nodiscard]] std::vector<DeviceInfo> devices() const;
    /// Device ``key`` (a ``DeviceInfo::id``), if the last listing found it.
    [[nodiscard]] std::optional<DeviceInfo> find(std::string_view key) const;
    /// Moves on each time the set of devices' ids, or which of them is the
    /// system's default, changes. 0 until the first listing, which counts as
    /// a change. A listing that fails counts as finding none, so a sound
    /// server restarting is two changes: all gone, then back.
    [[nodiscard]] std::uint64_t generation() const;

    /// Called on the watch's thread after each change; a Qt caller posts to
    /// its own thread from it. A change before it is set is not told: read
    /// ``generation`` after setting it. Waits out a call in progress, so the
    /// one replaced is not called after this returns.
    void set_on_change(std::function<void()> on_change);

    // ---- For tests ----
    /// Lists with ``lister`` every ``interval`` rather than the system's
    /// devices.
    DeviceWatch(Lister lister, std::chrono::milliseconds interval);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace seventhslide::audio
