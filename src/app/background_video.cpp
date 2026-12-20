#include "background_video.hpp"

#include <seventhslide/layout/background_fill.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/static_assets.hpp>

#include <filesystem>
#include <utility>

namespace seventhslide::app {

void BackgroundVideo::stop()
{
    if (player_->has_media()) {
        player_->unload();
    }
    loaded_path_.clear();
    frame_ = {};
    if (windows_ != nullptr) {
        windows_->set_background_video_frame({});
    }
}

bool BackgroundVideo::sync(const std::vector<scene::SharedSceneFrame>& frames)
{
    if (!player_) {
        player_ = std::make_unique<render::MpvMediaPlayer>(on_frame_);
    }
    std::string url;
    for (const auto& frame : frames) {
        if (frame && frame->background.type == layout::BackgroundType::Video
            && !frame->background.video.empty()) {
            url = frame->background.video;
            break;
        }
    }
    if (url.empty()) {
        stop();
        return false;
    }

    std::filesystem::path path;
    const auto root = resources_.media_root();
    if (!root.empty()) {
        if (const auto resolved = render::resolve_static_asset(url, root)) {
            path = *resolved;
        }
    }
    const std::string load_path = path.empty() ? std::string() : path.string();
    if (load_path.empty()) {
        stop();
        return false;
    }
    if (!player_->has_media() || loaded_path_ != load_path) {
        if (!player_->load(load_path, true)) {
            loaded_path_.clear();
            return false;
        }
        loaded_path_ = load_path;
    }
    player_->play();
    return true;
}

PlayerTick BackgroundVideo::tick()
{
    PlayerTick done;
    done.active = player_ && player_->has_media();
    done.moved = take_picture();
    return done;
}

bool BackgroundVideo::take_picture()
{
    if (!player_ || !player_->has_media()) {
        return false;
    }
    const auto before = frame_.cacheKey();
    QImage picture = player_->current_frame();
    if (!picture.isNull()) {
        frame_ = std::move(picture);
    }
    if (windows_ != nullptr) {
        windows_->set_background_video_frame(frame_);
    }
    return frame_.cacheKey() != before;
}

}  // namespace seventhslide::app
