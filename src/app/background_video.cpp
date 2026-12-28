#include "background_video.hpp"

#include <seventhslide/render/static_assets.hpp>

#include <QPainter>

#include <algorithm>
#include <iterator>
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

bool BackgroundVideo::load(double start_sec)
{
    const bool fades = loop_fade_sec_ > 0.0;
    fading_ = false;
    if (!player_->load(path_, !fades, start_sec)) {
        next_.reset();
        return false;
    }
    if (!fades) {
        next_.reset();
        return true;
    }
    if (!next_) {
        next_ = std::make_unique<render::MpvMediaPlayer>(on_frame_);
    }
    // Without it the video still comes round, with a cut (``come_round``).
    (void)next_->load(path_, false);
    return true;
}

bool BackgroundVideo::play(double loop_fade_sec)
{
    loop_fade_sec_ = loop_fade_sec;
    const bool loaded = player_->has_media();
    // Whether its loop fades is the players' to be loaded with: it then goes
    // on from where it stands.
    if ((!loaded || player_->loop() != (loop_fade_sec_ <= 0.0))
        && !load(loaded ? player_->position_sec() : 0.0)) {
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

bool BackgroundVideo::take_picture()
{
    if (!player_->has_media()) {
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

bool BackgroundVideos::sync(const std::vector<scene::SharedSceneFrame>& frames)
{
    std::map<std::string, const scene::SceneBackground*, std::less<>> wanted;
    for (const auto& frame : frames) {
        if (const auto& background = frame->background; !background.video.empty()) {
            wanted.try_emplace(scene::background_video_key(background.video), &background);
        }
    }
    // The new ones before the others go: one thread makes and drops mpv's
    // cores, in order.
    for (auto it = wanted.begin(); it != wanted.end();) {
        const auto& [key, background] = *it;
        const auto path = render::resolve_static_asset(background->video, resources_.media_root());
        const bool plays = path
                           && videos_.try_emplace(key, path->string(), on_frame_)
                                  .first->second.play(background->video_loop_fade_ms / 1000.0);
        it = plays ? std::next(it) : wanted.erase(it);
    }
    const auto unwanted = [&wanted](const auto& entry) { return !wanted.contains(entry.first); };
    std::erase_if(videos_, unwanted);
    std::erase_if(frames_, unwanted);
    for (const auto& [key, video] : videos_) {
        frames_.try_emplace(key);
    }
    return !videos_.empty();
}

PlayerTick BackgroundVideos::tick()
{
    PlayerTick done;
    done.active = std::ranges::any_of(
        videos_, [](const auto& entry) { return entry.second.player().has_media(); });
    done.moved = take_pictures();
    return done;
}

bool BackgroundVideos::take_pictures()
{
    bool moved = false;
    for (auto& [key, video] : videos_) {
        if (video.take_picture()) {
            frames_[key].image = video.frame();
            moved = true;
        }
    }
    return moved;
}

const render::MpvMediaPlayer* BackgroundVideos::player(std::string_view key) const
{
    const auto it = videos_.find(key);
    return it != videos_.end() ? &it->second.player() : nullptr;
}

}  // namespace seventhslide::app
