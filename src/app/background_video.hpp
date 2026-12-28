#pragma once

// The themes' background videos: each one a frame composed for the outputs
// has plays, looping, once however many show it. It plays beside a content
// video for an output with something else on top: a video's own frame has a
// plain background.
//
// One that loops with a fade has two players on its file: as the one playing
// nears its end the other, waiting at the start, plays too, and the picture
// is the two blended until the second takes over. The outputs only ever see
// the one picture.
//
// A PlaybackController owns them, ticks them on its clock, takes each picture
// as it comes and hands it to the outputs.

#include "av_player.hpp"
#include "show_resources.hpp"

#include <seventhslide/render/mpv_media_player.hpp>
#include <seventhslide/render/source_frames.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QImage>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

/// One file, looping.
class BackgroundVideo {
public:
    /// ``on_frame`` is its players' (MpvMediaPlayer).
    BackgroundVideo(std::string path, std::function<void()> on_frame)
        : path_(std::move(path))
        , on_frame_(std::move(on_frame))
        , player_(std::make_unique<render::MpvMediaPlayer>(on_frame_))
    {
    }

    /// Play it, each end fading into its start over ``loop_fade_sec`` (0 cuts).
    /// False when it cannot load.
    [[nodiscard]] bool play(double loop_fade_sec);
    /// Take its latest picture; true when it is another.
    [[nodiscard]] bool take_picture();

    /// The one playing, and as a loop fades the one going out.
    [[nodiscard]] const render::MpvMediaPlayer& player() const noexcept { return *player_; }
    [[nodiscard]] const QImage& frame() const noexcept { return frame_; }

private:
    /// The file from ``start_sec``, as ``loop_fade_sec_`` says it loops.
    [[nodiscard]] bool load(double start_sec);
    /// Start the waiting player as the one playing nears its end, and let it
    /// take over once the fade is done.
    void come_round();
    /// The picture to show now; null while there is no new one.
    [[nodiscard]] QImage latest_picture();
    /// The fade, no longer than a share of the video.
    [[nodiscard]] double fade_sec() const;

    const std::string path_;
    const std::function<void()> on_frame_;
    std::unique_ptr<render::MpvMediaPlayer> player_;
    /// Paused at the start of the same file; null unless the loop fades.
    std::unique_ptr<render::MpvMediaPlayer> next_;
    double loop_fade_sec_ = 0.0;
    /// ``next_`` is coming in over ``player_``.
    bool fading_ = false;
    /// The picture of ``next_`` last blended.
    qint64 blended_key_ = 0;
    QImage frame_;
};

class BackgroundVideos {
public:
    /// The files are looked for under ``resources``' media folder.
    /// ``on_frame`` is each player's (MpvMediaPlayer).
    BackgroundVideos(const IShowResources& resources, std::function<void()> on_frame)
        : resources_(resources)
        , on_frame_(std::move(on_frame))
    {
    }

    /// Play the background videos ``frames`` have, shown or blanked, and stop
    /// the others. A file in several loops as the first says. True when one
    /// plays: the ticks go on.
    [[nodiscard]] bool sync(const std::vector<scene::SharedSceneFrame>& frames);
    /// Whether one plays, then ``take_pictures``.
    [[nodiscard]] PlayerTick tick();
    /// Take each one's latest picture; true when one is another.
    [[nodiscard]] bool take_pictures();

    /// The latest pictures, by ``scene::background_video_key``: one for each
    /// that plays, null until its first.
    [[nodiscard]] const render::SourceFrames& frames() const noexcept { return frames_; }
    /// The player of the one with source ``key``; null when it is not playing
    /// (tests).
    [[nodiscard]] const render::MpvMediaPlayer* player(std::string_view key) const;

private:
    const IShowResources& resources_;
    const std::function<void()> on_frame_;
    /// By ``scene::background_video_key``, as ``frames_``.
    std::map<std::string, BackgroundVideo, std::less<>> videos_;
    render::SourceFrames frames_;
};

}  // namespace seventhslide::app
