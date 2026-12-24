#pragma once

// A theme's background video: the one the first of the frames composed for
// the outputs shows plays, looping, and its latest picture goes to the
// windows as their background video frame. It plays beside a content video
// for an output with something else on top: a video's own frame has a plain
// background.
//
// A PlaybackController owns one, ticks it on its clock and takes each picture
// as it comes.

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

namespace seventhslide::render {
class OutputWindowHost;
}

namespace seventhslide::app {

class BackgroundVideo {
public:
    /// The video's file is looked for under ``resources``' media folder.
    /// ``on_frame`` is its player's (MpvMediaPlayer).
    BackgroundVideo(const IShowResources& resources, std::function<void()> on_frame)
        : resources_(resources)
        , on_frame_(std::move(on_frame))
    {
    }

    /// The windows the picture goes to; null detaches. They are handed it when
    /// it is next taken.
    void set_output_host(render::OutputWindowHost* host) noexcept { windows_ = host; }

    /// Play the background video the first of ``frames`` has, shown or blanked,
    /// or stop the one playing when none does. True when one plays: the ticks go on.
    [[nodiscard]] bool sync(const std::vector<scene::SharedSceneFrame>& frames);
    /// Whether one plays, then ``take_picture``.
    [[nodiscard]] PlayerTick tick();
    /// Take its latest picture and hand it to the windows; true when it is
    /// another.
    bool take_picture();

    /// Null until the first ``sync``.
    [[nodiscard]] render::MpvMediaPlayer* player() const noexcept { return player_.get(); }
    [[nodiscard]] const QImage& frame() const noexcept { return frame_; }

private:
    void stop();

    const IShowResources& resources_;
    const std::function<void()> on_frame_;
    render::OutputWindowHost* windows_ = nullptr;
    std::unique_ptr<render::MpvMediaPlayer> player_;
    std::string loaded_path_;
    QImage frame_;
};

}  // namespace seventhslide::app
