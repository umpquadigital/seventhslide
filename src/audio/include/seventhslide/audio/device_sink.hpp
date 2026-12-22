#pragma once

// An output's sound on a sound device of its own: a projector's or TV's
// HDMI audio, a USB interface feeding the room's desk. The mixer pushes the
// output's mix on its clock; the device pulls on its own through a
// DriftBuffer, so the two never drift apart.
//
// A device that is not there stays silent; it never falls back to the
// system's default, as Listen plays on: an unplugged projector's sound must
// not come out of the operator's speakers.
//
// A SoundLayout puts the mix on a pair or a single channel of a
// multi-channel interface, mono or not, and holds it back by a delay (a ring
// after the DriftBuffer, which keeps its own 40 ms). A layout on the first
// pair opens the device in stereo, as the default does, and the system maps
// it to the device's channels; any other opens it with all its own channels
// and writes silence to the rest.
//
// Seam: plain C++20 (no Qt); miniaudio stays in the .cpp.

#include "seventhslide/audio/audio_engine.hpp"
#include "seventhslide/audio/drift_buffer.hpp"
#include "seventhslide/audio/mixer.hpp"
#include "seventhslide/audio/mixer_link.hpp"
#include "seventhslide/audio/sound_layout.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::audio {

/// A playback device.
struct DeviceInfo {
    /// What a setting stores to find it again: the system's own id for it
    /// (a PulseAudio sink's name, an ALSA device, a WASAPI endpoint id).
    std::string id;
    /// What people see.
    std::string name;
    bool is_default = false;
};

/// The sound devices an output can play on.
[[nodiscard]] std::vector<DeviceInfo> playback_devices(
    AudioEngine::Backend backend = AudioEngine::Backend::System);

class DeviceSink final : public OutputAudioSink {
public:
    explicit DeviceSink(AudioEngine::Backend backend = AudioEngine::Backend::System);
    ~DeviceSink() override;

    DeviceSink(const DeviceSink&) = delete;
    DeviceSink& operator=(const DeviceSink&) = delete;

    /// Play output ``output_id``'s mix from ``mixer`` on device
    /// ``device_id`` (a ``playback_devices`` id), placed and delayed as
    /// ``layout`` (normalized here) says. Starting again moves it, or changes
    /// its layout. False, and silent, when the device is not there or will
    /// not open.
    bool start(Mixer& mixer, std::string output_id, std::string_view device_id,
               SoundLayout layout = {});
    /// Leave the mixer, then close the device.
    void stop();
    /// Open, and its device asked for sound lately. False once it is
    /// unplugged or its sound server has gone; ``start`` again to play once
    /// it is back.
    [[nodiscard]] bool running() const noexcept;
    /// The device playing; empty when stopped.
    [[nodiscard]] std::string device_name() const;
    /// The device's own channel count once open; 0 when not open.
    [[nodiscard]] int device_channels() const noexcept;
    /// Whether the layout's channels are on the device. One that reaches
    /// past them plays silence on all of them. True when not open.
    [[nodiscard]] bool layout_fits() const noexcept;

    /// The mixer's clock thread.
    void push(const float* frames, std::size_t count) override;

    // ---- For tests ----
    /// Frames the device has taken since it started.
    [[nodiscard]] std::uint64_t frames_played() const noexcept;
    [[nodiscard]] const DriftBuffer& buffer() const noexcept { return drift_; }
    /// Stop the device as the system would when it is unplugged, leaving
    /// the sink started.
    void stop_device_for_tests();

private:
    struct Impl;
    DriftBuffer drift_;
    std::unique_ptr<Impl> impl_;
    /// Last: it leaves the mixer before the rest goes.
    MixerLink link_{*this};
};

} // namespace seventhslide::audio
