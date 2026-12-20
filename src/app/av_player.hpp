#pragma once

// What plays one video or sound file live: a video's picture (mpv) and its
// sound joined (VideoWithSound), or a sound alone, and the Audio Mixer strip
// the sound is on. A media item's deck and a video object's player are each
// one (PlaybackController, ObjectVideos).

#include "video_with_sound.hpp"

#include <seventhslide/audio/audio_file_player.hpp>
#include <seventhslide/render/mpv_media_player.hpp>

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace seventhslide::audio {
class Mixer;
}

namespace seventhslide::app {

struct AvPlayer {
    std::unique_ptr<render::MpvMediaPlayer> picture;  ///< a video's only
    std::unique_ptr<audio::AudioFilePlayer> sound;
    std::unique_ptr<VideoWithSound> av;               ///< a video's only
    /// The stack whose strip ``sound`` is on; empty while off the mixer.
    std::string strip;

    /// A video's: its picture and its sound, joined. ``on_frame`` is the
    /// picture's (MpvMediaPlayer).
    [[nodiscard]] static AvPlayer make_video(std::function<void()> on_frame);
    /// A sound alone.
    [[nodiscard]] static AvPlayer make_sound();

    /// Put the sound on stack ``stack_id``'s strip, as a video's when there is
    /// a picture and an audio item's otherwise (empty: off the mixer).
    void place(audio::Mixer& mixer, std::string_view stack_id);
};

/// What one tick of a part of playback did (ObjectVideos, BackgroundVideo).
struct PlayerTick {
    /// It still has something to move or to wait on: the ticks go on.
    bool active = false;
    /// A picture it shows changed.
    bool moved = false;
};

}  // namespace seventhslide::app
