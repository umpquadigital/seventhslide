#pragma once

// A theme's background video: the one the first of the frames composed for
// the outputs shows plays, looping. It plays beside a content video for an
// output with something else on top: a video's own frame has a plain
// background.
//
// One that loops with a fade has two players on its file: as the one playing
// nears its end the other, waiting at the start, plays too, and the picture
// is the two blended until the second takes over. The outputs only ever see
// the one picture.
//
// A PlaybackController owns one, ticks it on its clock, takes each picture as
// it comes and hands it to the outputs.

#include "av_player.hpp"
#include "show_resources.hpp"

#include <seventhslide/render/mpv_media_player.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QImage>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {

class BackgroundVideo {
public:
    /// The video's file is looked for under ``resources``' media folder.
    /// ``on_frame`` is its players' (MpvMediaPlayer).
    BackgroundVideo(const IShowResources& resources, std::function<void()> on_frame)
        : resources_(resources)
        , on_frame_(std::move(on_frame))
        , player_(std::make_unique<render::MpvMediaPlayer>(on_frame_))
    {
    }

    /// Play the background video the first of ``frames`` has, shown or blanked,
    /// or stop the one playing when none does. True when one plays: the ticks go on.
    [[nodiscard]] bool sync(const std::vector<scene::SharedSceneFrame>& frames);
    /// Whether one plays, then ``take_picture``.
    [[nodiscard]] PlayerTick tick();
    /// Take its latest picture; true when it is another.
    [[nodiscard]] bool take_picture();

    /// The one playing, and as a loop fades the one going out.
    [[nodiscard]] render::MpvMediaPlayer* player() const noexcept { return player_.get(); }
    [[nodiscard]] const QImage& frame() const noexcept { return frame_; }

private:
    void stop();
    /// ``path`` from ``start_sec``, as ``loop_fade_sec_`` says it loops.
    [[nodiscard]] bool load(const std::string& path, double start_sec);
    /// Start the waiting player as the one playing nears its end, and let it
    /// take over once the fade is done.
    void come_round();
    /// The picture to show now; null while there is no new one.
    [[nodiscard]] QImage latest_picture();
    /// The fade, no longer than a share of the video.
    [[nodiscard]] double fade_sec() const;

    const IShowResources& resources_;
    const std::function<void()> on_frame_;
    std::unique_ptr<render::MpvMediaPlayer> player_;
    /// Paused at the start of the same file; null unless the loop fades.
    std::unique_ptr<render::MpvMediaPlayer> next_;
    std::string loaded_path_;
    double loop_fade_sec_ = 0.0;
    /// ``next_`` is coming in over ``player_``.
    bool fading_ = false;
    /// The picture of ``next_`` last blended.
    qint64 blended_key_ = 0;
    QImage frame_;
};

}  // namespace seventhslide::app
