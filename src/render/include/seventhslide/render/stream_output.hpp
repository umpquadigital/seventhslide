#pragma once

// SRT, RTMP and recording destinations' sink: an output's pictures and its mix
// as one stream.

#include "seventhslide/render/latest_frame.hpp"
#include "seventhslide/render/offscreen_sink.hpp"

#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/audio/mixer_link.hpp>
#include <seventhslide/stream/stream_settings.hpp>
#include <seventhslide/stream/streamer.hpp>

#include <QImage>
#include <QSize>

#include <cstddef>
#include <string>
#include <thread>

namespace seventhslide::render {

/// The certificates this system trusts, as the path of a PEM file, for an
/// FFmpeg whose TLS library has none of its own (OpenSSL, on a Mac without
/// Homebrew). Written once a run; empty when that failed. Any thread; the
/// first call reads and writes files.
[[nodiscard]] std::string system_certificates_file();

/**
 * SceneFrame -> SRT or RTMP stream, or a recording.
 *
 * Each changed picture is handed to the streamer, which sends the newest at
 * the stream's frame rate by its own clock; a keepalive tick hands over
 * nothing. The stream's format is fixed while it runs, so a new size or frame
 * rate starts it again (a receiver reconnects, a recording goes on in a new
 * file). Its sound is the output's mix, joined to the mixer while live; with
 * Send audio off the stream carries silence, so a receiver keeps its sound
 * track.
 */
class StreamSink final : public OffscreenSink, public audio::OutputAudioSink {
    Q_OBJECT

public:
    StreamSink();
    ~StreamSink() override;

    /// How to stream. Takes effect at the next start.
    void set_settings(stream::StreamSettings settings) { settings_ = std::move(settings); }

    /// Where the stream is, and with what encoder.
    [[nodiscard]] Status status() const override;

    void set_audio(audio::Mixer* mixer, std::string output_id, bool on) override;
    [[nodiscard]] bool sending_audio() const override { return link_.joined(); }

    /// The mixer's clock thread: the output's mix.
    void push(const float* frames, std::size_t count) override;

protected:
    bool on_start(QSize size) override;
    void on_stop() override;
    void deliver(const QImage& image, bool changed) override;
    void on_resize(QSize size) override;
    void on_frame_rate() override;

private:
    /// Stream at ``size`` from now on; false when the stream cannot start.
    bool stream_at(QSize size);
    /// The copier's thread: each picture handed over, given to the streamer.
    void copy_loop();

    stream::StreamSettings settings_;
    stream::Streamer streamer_;
    audio::MixerLink link_{*this};
    /// The newest picture, from the window's thread to the copier's.
    LatestFrame frames_;
    std::thread copier_;
};

}  // namespace seventhslide::render
