#pragma once

// The video objects on Freeform slides: a player for each one the slides show
// (``Session::object_videos``), started or held on its first picture as its
// slide says, its sound on its stack's strip as a Media item's, and its
// pictures, by ``scene::video_object_key``, to the outputs' ``"video"``
// provider. A picture of an object no slide shows any more stays for its
// slide's change.
//
// A PlaybackController owns one, syncs it with its decks, ticks it on its
// clock (``now_ms``) and takes each picture as it comes.

#include "av_player.hpp"
#include "held_pictures.hpp"
#include "show_resources.hpp"

#include <seventhslide/render/source_frames.hpp>
#include <seventhslide/session/session.hpp>

#include <QtGlobal>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace seventhslide::audio {
class Mixer;
}

namespace seventhslide::render {
class OutputWindowHost;
}

namespace seventhslide::app {

class ObjectVideos {
public:
    /// Sounds go on ``mixer`` as their stacks' sources; it must outlive this.
    /// ``on_frame`` is each player's (MpvMediaPlayer).
    ObjectVideos(const session::Session& session, const IShowResources& resources,
                 audio::Mixer& mixer, std::function<void()> on_frame);
    /// Every sound off the mixer first: its clock may be reading them.
    ~ObjectVideos();
    ObjectVideos(const ObjectVideos&) = delete;
    ObjectVideos& operator=(const ObjectVideos&) = delete;
    ObjectVideos(ObjectVideos&&) = delete;
    ObjectVideos& operator=(ObjectVideos&&) = delete;

    /// The windows the pictures go to; null detaches. They are handed the
    /// pictures at the next one that moves.
    void set_output_host(render::OutputWindowHost* host) noexcept { windows_ = host; }

    /// Give each video object the slides show a player, started or held on
    /// its first picture as the slide says; stop the ones no slide shows.
    /// True when it has something for the ticks to do.
    [[nodiscard]] bool sync(qint64 now_ms);
    /// Whether the ticks go on (an object playing or waiting on a picture, or
    /// a picture held), as it was before this one; then each kept in step with
    /// its sound, ``take_pictures``, and the held pictures whose change is
    /// over let go.
    [[nodiscard]] PlayerTick tick(qint64 now_ms);
    /// Take each player's latest picture, and hand the windows them when one
    /// moved; true when one did.
    bool take_pictures();

    /// The latest pictures, by ``scene::video_object_key``.
    [[nodiscard]] const render::SourceFrames& frames() const noexcept { return frames_; }
    /// Objects with a player right now (tests).
    [[nodiscard]] std::size_t count() const noexcept { return players_.size(); }
    /// Whether the object with source ``key`` is playing (tests).
    [[nodiscard]] bool playing(std::string_view key) const;

private:
    /// One object's player. A muted one stays on its strip at no level: the
    /// mixer reading it is what runs the sound's clock, which the picture
    /// follows.
    struct Player : AvPlayer {
        std::string path;
        std::string stack_id;
        bool muted = false;
        bool loop = false;
        /// ``SceneObjectVideo::run``: another starts the clip over.
        std::uint64_t run = 0;
        bool playing = false;
        /// Tick until a new picture comes, or this passes; 0 when it has
        /// come.
        qint64 picture_due_ms = 0;
    };
    void release(Player& player);
    void give_windows() const;
    /// An object is playing, or waiting on a picture, or a picture is held.
    [[nodiscard]] bool active(qint64 now_ms) const;

    const session::Session& session_;
    const IShowResources& resources_;
    audio::Mixer& mixer_;
    const std::function<void()> on_frame_;
    render::OutputWindowHost* windows_ = nullptr;
    /// By ``scene::video_object_key``.
    std::map<std::string, Player, std::less<>> players_;
    render::SourceFrames frames_;
    /// The pictures of objects no slide shows any more, kept for the
    /// outgoing side of their change.
    HeldPictures held_;
};

}  // namespace seventhslide::app
