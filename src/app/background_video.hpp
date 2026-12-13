#pragma once

// A theme's background video: the one the first of the frames composed for
// the outputs shows plays, looping, and its latest picture goes to the
// windows as their background video frame. It plays beside a content video
// for an output with something else on top: a video's own frame has a plain
// background.
//
// A PlaybackController owns one, and ticks it on its clock.

#include "av_player.hpp"
#include "show_resources.hpp"

#include <seventhslide/render/mpv_media_player.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QImage>

#include <memory>
#include <string>
#include <vector>

namespace seventhslide::render {
class OutputWindowHost;
}

namespace seventhslide::app {

class BackgroundVideo {
public:
    /// The video's file is looked for under ``resources``' media folder.
    explicit BackgroundVideo(const IShowResources& resources) : resources_(resources) {}

    /// The windows the picture goes to; null detaches. They are handed it at
    /// the next tick.
    void set_output_host(render::OutputWindowHost* host) noexcept { windows_ = host; }

    /// Play the background video the first of ``frames`` shows, or stop the
    /// one playing when none does. True when one plays: the ticks pull its
    /// pictures.
    [[nodiscard]] bool sync(const std::vector<scene::SharedSceneFrame>& frames);
    /// Whether one plays, then its latest picture pulled and handed to the
    /// windows.
    [[nodiscard]] PlayerTick tick();

    /// Null until the first ``sync``.
    [[nodiscard]] render::MpvMediaPlayer* player() const noexcept { return player_.get(); }
    [[nodiscard]] const QImage& frame() const noexcept { return frame_; }

private:
    void stop();

    const IShowResources& resources_;
    render::OutputWindowHost* windows_ = nullptr;
    std::unique_ptr<render::MpvMediaPlayer> player_;
    std::string loaded_path_;
    QImage frame_;
};

}  // namespace seventhslide::app
