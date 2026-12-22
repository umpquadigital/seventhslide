#pragma once

// Sound device destination sink: an output's mix from the Audio Mixer on a
// sound card or audio interface of its own (audio::DeviceSink), and no
// picture: it is never given its output's presenter, and draws nothing.
// Seam: Qt Gui, as OffscreenSink. The device is miniaudio's, inside audio::DeviceSink.

#include "seventhslide/render/offscreen_sink.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/device_sink.hpp>
#include <seventhslide/audio/sound_layout.hpp>

#include <QImage>
#include <QSize>

#include <string>

namespace seventhslide::render {

/**
 * The output's mix on sound device ``target()`` (an ``audio::playback_devices``
 * id), placed and delayed as its layout says.
 *
 * It starts whether or not the device is there: one unplugged stays started
 * and silent, so its destination stays on, and ``retry`` plays on it once it
 * is back. It never falls back to another device.
 */
class SoundDeviceSink final : public OffscreenSink {
    Q_OBJECT

public:
    /// Its device opens on ``backend``'s sound system (the null device in
    /// tests).
    explicit SoundDeviceSink(audio::AudioEngine::Backend backend, QObject* parent = nullptr);
    ~SoundDeviceSink() override;

    /// Where the mix lands on the device's channels, and how late. Takes
    /// effect at the next start.
    void set_layout(const audio::SoundLayout& layout) { layout_ = layout; }

    /// The mix it plays. Taken back (null, or ``on`` false), it plays
    /// nothing until given one.
    void set_audio(audio::Mixer* mixer, std::string output_id, bool on) override;
    /// Its device is playing: there, and asking for sound.
    [[nodiscard]] bool sending_audio() const override { return device_.running(); }

    /// Live and given a mix, but its device not playing (unplugged, or its
    /// sound server restarted): open it again. True when it plays.
    bool retry();
    /// The device's own channel count while it is open; 0 when not.
    [[nodiscard]] int device_channels() const noexcept { return device_.device_channels(); }
    /// The layout's channels are on the device, or it is not open.
    [[nodiscard]] bool layout_fits() const noexcept { return device_.layout_fits(); }
    /// The device's name while it is open; empty when not.
    [[nodiscard]] QString device_name() const;

    // ---- For tests ----
    /// Stop its device as the system would when it is unplugged.
    void stop_device_for_tests() { device_.stop_device_for_tests(); }

protected:
    bool on_start(QSize size) override;
    void on_stop() override;
    /// Nothing: it has no picture.
    void deliver(const QImage& image, bool changed) override;

private:
    /// Open the device on the mix it has, when it has one.
    void play();

    audio::DeviceSink device_;
    audio::Mixer* mixer_ = nullptr;
    std::string output_id_;
    audio::SoundLayout layout_;
};

}  // namespace seventhslide::render
