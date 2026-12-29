#pragma once

// An audio item's player as the session drives it: its sound, but the
// transport's Play and Pause go to ``hook`` (PlaybackController), which fades
// them on each output when the item's fades say so (``on_play_pause``), or
// passes them straight to the sound. A Pause that fades leaves the sound
// playing until the fade is over; meanwhile it says it is paused, so the
// session's clock and the wells show what was asked, and a seek waits for the
// fade's end. What the controller does itself (loading, taking, cueing) goes
// to the sound directly.

#include <seventhslide/audio/audio_file_player.hpp>
#include <seventhslide/media/media_player.hpp>

#include <QtGlobal>

#include <algorithm>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>

namespace seventhslide::app {

class AudioTransport final : public media::IMediaPlayer {
public:
    /// ``true`` for Play, ``false`` for Pause.
    using Hook = std::function<void(bool play)>;

    /// ``sound`` must outlive this.
    AudioTransport(audio::AudioFilePlayer& sound, Hook hook)
        : sound_(sound)
        , hook_(std::move(hook))
    {
    }

    void play() override { hook_(true); }
    void pause() override { hook_(false); }
    void seek(double position_sec) override
    {
        if (pause_at_ms == 0) {
            sound_.seek(position_sec);
            return;
        }
        const double length = sound_.duration_sec();
        seek_after_pause_ = length > 0.0 ? std::min(position_sec, length) : position_sec;
    }
    void unload() override
    {
        forget_pause();
        sound_.unload();
    }

    [[nodiscard]] bool has_media() const override { return sound_.has_media(); }
    /// Playing, and not fading out to a Pause.
    [[nodiscard]] bool is_playing() const override { return sound_.is_playing() && pause_at_ms == 0; }
    [[nodiscard]] bool ended() const override { return !seek_after_pause_ && sound_.ended(); }
    [[nodiscard]] double position_sec() const override { return seek_after_pause_.value_or(sound_.position_sec()); }
    [[nodiscard]] double duration_sec() const override { return sound_.duration_sec(); }
    [[nodiscard]] bool loop() const override { return sound_.loop(); }

    /// A Pause is fading out: when it pauses, by the controller's clock; 0 for
    /// none.
    qint64 pause_at_ms = 0;
    /// The fade is over, or given up: go where it was told to meanwhile.
    void end_pause()
    {
        const auto to = seek_after_pause_;
        forget_pause();
        if (to) {
            sound_.seek(*to);
        }
    }

private:
    void forget_pause()
    {
        pause_at_ms = 0;
        seek_after_pause_.reset();
    }
    bool do_load(std::string_view path, bool loop, double start_sec) override
    {
        forget_pause();
        return sound_.load(path, loop, start_sec);
    }

    audio::AudioFilePlayer& sound_;
    Hook hook_;
    std::optional<double> seek_after_pause_;
};

} // namespace seventhslide::app
