#include "background_video.hpp"

#include <seventhslide/render/static_assets.hpp>

#include <QPainter>

#include <algorithm>
#include <utility>

namespace seventhslide::app {
namespace {

/// The most of a video its loop's fade takes: the player going out is back at
/// the start well before it is wanted again.
constexpr double k_max_fade_share = 0.25;
/// How long before the fade the waiting player is started: mpv takes about
/// 40 ms to move (measured), and the one going out should not end first.
constexpr double k_start_lead_sec = 0.05;

}  // namespace

void BackgroundVideo::stop()
{
    if (player_->has_media()) {
        player_->unload();
    }
    next_.reset();
    fading_ = false;
    loaded_path_.clear();
    frame_ = {};
}

bool BackgroundVideo::load(const std::string& path, double start_sec)
{
    const bool fades = loop_fade_sec_ > 0.0;
    fading_ = false;
    if (!player_->load(path, !fades, start_sec)) {
        next_.reset();
        loaded_path_.clear();
        return false;
    }
    loaded_path_ = path;
    if (!fades) {
        next_.reset();
        return true;
    }
    if (!next_) {
        next_ = std::make_unique<render::MpvMediaPlayer>(on_frame_);
    }
    // Without it the video still comes round, with a cut (``come_round``).
    (void)next_->load(path, false);
    return true;
}

bool BackgroundVideo::sync(const std::vector<scene::SharedSceneFrame>& frames)
{
    if (!player_) {
        player_ = std::make_unique<render::MpvMediaPlayer>(on_frame_);
    }
    const auto shown = std::ranges::find_if(frames, [](const auto& frame) {
        return frame && !frame->background.video.empty();
    });
    if (shown == frames.end()) {
        stop();
        return false;
    }
    const auto& background = (*shown)->background;
    const auto path = render::resolve_static_asset(background.video, resources_.media_root());
    if (!path) {
        stop();
        return false;
    }
    loop_fade_sec_ = background.video_loop_fade_ms / 1000.0;
    const std::string load_path = path->string();
    const bool loaded = player_->has_media() && loaded_path_ == load_path;
    // Whether its loop fades is the players' to be loaded with: the same file
    // then goes on from where it stands.
    if ((!loaded || player_->loop() != (loop_fade_sec_ <= 0.0))
        && !load(load_path, loaded ? player_->position_sec() : 0.0)) {
        return false;
    }
    player_->play();
    return true;
}

double BackgroundVideo::fade_sec() const
{
    return std::min(loop_fade_sec_, player_->duration_sec() * k_max_fade_share);
}

void BackgroundVideo::come_round()
{
    if (!next_) {
        return;
    }
    if (!next_->has_media()) {
        // mpv could not open the file twice.
        fading_ = false;
        if (player_->ended()) {
            player_->restart();
        }
        return;
    }
    const double fade = fade_sec();
    const double duration = player_->duration_sec();
    if (!fading_
        && (player_->ended()
            || (duration > 0.0
                && duration - player_->position_sec() <= fade + k_start_lead_sec))) {
        next_->play();
        fading_ = true;
    }
    if (fading_ && next_->position_sec() >= fade) {
        std::swap(player_, next_);
        next_->pause();
        next_->seek(0.0);
        fading_ = false;
    }
}

QImage BackgroundVideo::latest_picture()
{
    // Asked for while it waits too: its first is then there when it starts.
    const QImage coming = next_ ? next_->current_frame() : QImage();
    const double at = fading_ ? next_->position_sec() : 0.0;
    if (at <= 0.0 || coming.isNull()) {
        return player_->current_frame();
    }
    // Once for each picture coming in, not again for each going out.
    if (coming.cacheKey() == std::exchange(blended_key_, coming.cacheKey())) {
        return {};
    }
    QImage both = player_->current_frame().copy();
    if (both.isNull()) {
        return coming;
    }
    // What goes out stays whole under what comes in: the two at part strength
    // each would dim half way.
    QPainter painter(&both);
    painter.setOpacity(std::min(1.0, at / fade_sec()));
    painter.drawImage(both.rect(), coming);
    return both;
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
    come_round();
    const auto before = frame_.cacheKey();
    QImage picture = latest_picture();
    if (!picture.isNull()) {
        frame_ = std::move(picture);
    }
    return frame_.cacheKey() != before;
}

}  // namespace seventhslide::app
