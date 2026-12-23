#pragma once

// The clock the Audio Mixer runs on and the device Listen plays on.
//
// Every 10 ms the engine has the mixer make one block: each output's mix goes
// to its sinks, and the Listen mix to this computer's headphones or speakers.
// The Listen device's own clock drives it, so the device runs even when
// nothing is on Listen (it plays silence) and the outputs keep their sound.
// With no device that will open, a timer keeps the same time instead; and
// should the device stop (unplugged, its sound server gone) the timer takes
// over once its callback has been quiet a while, so the outputs' sound never
// stops with the headphones.
//
// Listen plays on the system's default device, on one chosen, or nowhere
// (``ListenDevice``). A chosen device that is not there leaves Listen
// silent and the timer keeping time; it never falls back to the default.
// Changing the device while the engine runs hands the time to the timer and
// back, so the outputs' sound never stops; the two overlap by at most the one
// block the device was making as it was handed over.
//
// The engine's own mixer is the show that plays on this computer's outputs.
// Any other show running beside it has a mixer of its own, Listen only
// (``Mixer::Feeds::ListenOnly``), which the engine runs on the same clock
// while it is added: the Listen device plays the sum of every show's.
//
// Seam: plain C++20 (no Qt); miniaudio stays in the .cpp.

#include "seventhslide/audio/mixer.hpp"

#include <cstddef>
#include <memory>
#include <string>

namespace seventhslide::audio {

/// Where Listen plays.
struct ListenDevice {
    /// Nowhere: the engine keeps time on its timer.
    bool off = false;
    /// The device (a ``playback_devices`` id); empty for the system's
    /// default.
    std::string key;
};

class AudioEngine {
public:
    enum class Backend {
        /// The system's sound (PulseAudio / PipeWire, ALSA, ... on Linux).
        System,
        /// miniaudio's null device: real time, no sound. For tests.
        Null,
    };

    /// Nothing runs and no sound system is opened until ``start`` or
    /// ``start_timer``.
    explicit AudioEngine(Backend backend = Backend::System);
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    /// The mixer of the show that plays on this computer's outputs.
    [[nodiscard]] Mixer& mixer() noexcept { return mixer_; }

    /// Run ``mixer`` (another show's) from the next block on, its Listen
    /// summed with the others'. Once ``remove_mixer`` returns, no block reads
    /// it, and the caller may destroy it.
    void add_mixer(Mixer& mixer);
    void remove_mixer(Mixer& mixer);

    /// Start the clock on ``listen``'s device, or on the timer when it is
    /// off or will not open. True when a device plays; false on the timer.
    bool start(const ListenDevice& listen = {});
    /// Start the clock on the timer, with no device: the outputs get their
    /// sound and Listen is heard nowhere (Listen off). What the app runs on
    /// until it asks for a device, and what tests run on.
    void start_timer();
    void stop();
    [[nodiscard]] bool running() const noexcept;
    /// The device playing, or empty on the timer.
    [[nodiscard]] std::string device_name() const;

    /// Play Listen on ``listen`` from now. While the engine runs the device
    /// changes at once and the outputs' sound carries on; stopped, it does
    /// nothing (``start`` names the device).
    void set_listen_device(const ListenDevice& listen);
    /// Open the wanted device again when it is not playing (it came back,
    /// its sound server restarted), unless Listen is off or the engine
    /// stopped. True when a device plays.
    bool retry_listen_device();

    /// Without a clock: mix ``frames`` frames into ``listen`` as the device
    /// would. For tests and tools; not while started.
    void render(float* listen, std::size_t frames);

    // ---- For tests ----
    /// A device plays Listen: open, and its callback ran lately. False once
    /// it is unplugged or its sound server has gone.
    [[nodiscard]] bool listen_playing() const;
    /// Stop the device as the system would when it is unplugged, leaving the
    /// engine started.
    void stop_device_for_tests();

private:
    struct Impl;
    Mixer mixer_;
    std::unique_ptr<Impl> impl_;
};

} // namespace seventhslide::audio
