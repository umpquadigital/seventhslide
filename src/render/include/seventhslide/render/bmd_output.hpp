#pragma once

// Blackmagic DeckLink sender sink. Works wherever the operator has installed
// Desktop Video (see bmd_runtime.hpp). SeventhSlide never ships any part of it.
// Seam: Qt Gui + the vendored DeckLink SDK, which stays behind the pimpl -
// no SDK type appears in this header.

#include "seventhslide/render/bmd_runtime.hpp"
#include "seventhslide/render/offscreen_sink.hpp"

#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/audio/mixer_link.hpp>

#include <QString>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <string>

namespace seventhslide::render {

/// What a DeckLink card keeps of its output's sound buffered: two of its
/// frames, and never under 40 ms, so a picture that is late by a frame does
/// not leave the sound short.
[[nodiscard]] std::uint32_t bmd_audio_target_frames(const BmdDisplayModeInfo& mode) noexcept;

/// How many sound frames to write so a card holding ``buffered`` holds
/// ``target`` again; none while it holds that much.
[[nodiscard]] std::uint32_t bmd_audio_top_up(std::uint32_t buffered, std::uint32_t target) noexcept;

/// ``samples`` floats (full scale at 1) as the card's signed 32-bit samples,
/// clipped.
void bmd_audio_pack(const float* in, std::size_t samples, std::int32_t* out) noexcept;

/**
 * Offscreen SceneFrame -> DeckLink output.
 *
 * Unlike NDI, a DeckLink output is locked to a broadcast video mode rather than
 * carrying the canvas size per frame. The mode is chosen by the operator and
 * the canvas is letterboxed into its raster, so ``negotiate_size`` returns the
 * mode and ``on_resize`` refuses: a canvas change must never drop a live SDI
 * feed mid-service.
 *
 * Threading: ``DisplayVideoFrameSync`` can block until the frame is displayed,
 * so every DeckLink object is created and driven on a private writer thread -
 * which on Windows doubles as the MTA apartment those objects want. The
 * presenter's worker composites the picture, and the writer thread packs it
 * into the card's frame and shows it.
 *
 * Sound: the card embeds its output's mix from the Audio Mixer (``set_audio``)
 * as 48 kHz, 32-bit, two-channel audio. The mixer's clock pushes into a
 * DriftBuffer; after each picture the writer thread tops the card's own
 * buffer up to ``bmd_audio_target_frames``, so the card's clock decides how
 * much is taken and the buffer follows it. Without a mixer, or switched off,
 * the card plays silence.
 */
class BmdSink final : public OffscreenSink, public audio::OutputAudioSink {
    Q_OBJECT

public:
    explicit BmdSink(QObject* parent = nullptr);
    ~BmdSink() override;

    /// Video mode key from ``bmd_list_display_modes``. Empty picks the
    /// device's most usual one: 1080p at 59.94, 60, 50, 29.97, 30 or 25, in
    /// that order, then the first 1080p it lists, then its first mode. Set
    /// before ``start()``; changing it on a live sink does nothing until the
    /// next start.
    void set_mode_key(QString key);

    /// The mode this sink resolved to. Valid once the device has been seen,
    /// even before ``start()``.
    [[nodiscard]] BmdDisplayModeInfo active_mode() const;

    /// Key the picture with the card's keyer: over its own input, or as
    /// fill and key (``set_external_key``). Takes effect at once on a live
    /// sink, without opening the card again: the writer turns the keyer on
    /// over a clear frame and keys only pictures painted over a transparent
    /// letterbox, so the program never shows an opaque frame keyed over it.
    /// Where the card or its mode cannot key so, the picture is sent over
    /// black and ``status`` says why.
    void set_alpha_enabled(bool on) override;
    /// Key as fill and key on two connectors, for a switcher's keyer
    /// (external keying), rather than over the card's input. Off at first.
    /// Live: the keyer turns to the other kind over a clear frame.
    void set_external_key(bool on);
    /// Fill and key's fill is premultiplied ("shaped"), else straight. On at
    /// first. Over the card's input the fill is always straight. Live.
    void set_premultiplied_fill(bool on);

    [[nodiscard]] Status status() const override;

    void set_audio(audio::Mixer* mixer, std::string output_id, bool on) override;
    /// The card must also have taken audio output.
    [[nodiscard]] bool sending_audio() const override { return link_.joined(); }
    /// The mixer's clock thread: ``count`` interleaved stereo frames.
    void push(const float* frames, std::size_t count) override;

    // ---- For tests ----------------------------------------------------
    /// The card's keyer is on now: alpha is asked for, the card and its mode
    /// can key, and the keyer turned on.
    [[nodiscard]] bool keying_active() const noexcept;

protected:
    bool on_start(QSize size) override;
    void on_stop() override;
    void deliver(const QImage& image, bool changed) override;
    bool on_resize(QSize size) override;
    [[nodiscard]] QSize negotiate_size(QSize want) const override;
    [[nodiscard]] QColor letterbox_color() const override;
    [[nodiscard]] std::chrono::nanoseconds tick_interval() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
    /// After d_: it leaves the mixer before d_'s buffer goes.
    audio::MixerLink link_{*this};

    /// The writer thread. ``opened`` is told once why the card could not be
    /// opened, or an empty text when it was.
    void worker_loop(BmdDisplayModeInfo mode, std::promise<QString> opened);
};

}  // namespace seventhslide::render
