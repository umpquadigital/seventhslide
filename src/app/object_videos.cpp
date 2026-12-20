#include "object_videos.hpp"

#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/render/output_window_host.hpp>

#include <QImage>

#include <algorithm>
#include <chrono>
#include <utility>

namespace seventhslide::app {

namespace {

/// The longest a video object waits on a new picture before the tick gives
/// up on it (mpv took under a second in every test; a held frame may never
/// change).
constexpr qint64 k_object_picture_wait_ms = 3000;

}  // namespace

ObjectVideos::ObjectVideos(const session::Session& session, const IShowResources& resources,
                           audio::Mixer& mixer, std::function<void()> on_frame)
    : session_(session)
    , resources_(resources)
    , mixer_(mixer)
    , on_frame_(std::move(on_frame))
{
}

ObjectVideos::~ObjectVideos()
{
    for (auto& [key, player] : players_) {
        release(player);
    }
}

bool ObjectVideos::playing(std::string_view key) const
{
    const auto it = players_.find(key);
    return it != players_.end() && it->second.playing;
}

void ObjectVideos::release(Player& player)
{
    player.place(mixer_, {});
    player.av->unload();
}

bool ObjectVideos::sync(qint64 now_ms)
{
    const auto wanted = session_.object_videos();
    // Those no slide shows: stopped, their last picture kept for the change.
    for (auto it = players_.begin(); it != players_.end();) {
        const bool shown = std::any_of(wanted.begin(), wanted.end(), [&](const auto& w) {
            return w.video.key == it->first;
        });
        if (shown) {
            ++it;
            continue;
        }
        // As long as the change its stack makes now.
        const int change_ms = session_.transition_ms_on(it->second.stack_id);
        release(it->second);
        held_.hold(it->first, now_ms + std::max(0, change_ms));
        it = players_.erase(it);
    }
    for (const auto& [stack_id, video] : wanted) {
        auto it = players_.find(video.key);
        // Another showing starts it over; so does Loop, which a loaded player
        // cannot take.
        if (it != players_.end()
            && (it->second.run != video.run || it->second.loop != video.loop)) {
            release(it->second);
            players_.erase(it);
            it = players_.end();
        }
        if (it == players_.end()) {
            const auto path = resources_.resolve_media_path(model::k_videos_subdir, video.filename);
            if (path.empty()) {
                qWarning("SeventhSlide: video file not found in the media folder: %s",
                         video.filename.c_str());
                continue;
            }
            Player player;
            static_cast<AvPlayer&>(player) = AvPlayer::make_video(on_frame_);
            player.path = path.string();
            player.loop = video.loop;
            player.run = video.run;
            if (!player.av->load(player.path, video.loop)) {
                qWarning("SeventhSlide: mpv failed to load video: %s", player.path.c_str());
                continue;
            }
            player.picture_due_ms = now_ms + k_object_picture_wait_ms;
            held_.forget(video.key);
            it = players_.emplace(video.key, std::move(player)).first;
        }
        auto& player = it->second;
        player.stack_id = stack_id;
        // Its sound on its stack's strip, as a Media item's.
        player.place(mixer_, stack_id);
        if (video.mute != player.muted) {
            player.muted = video.mute;
            player.sound->fade_level(video.mute ? 0.0f : 1.0f, std::chrono::milliseconds(0));
        }
        if (video.plays != player.playing) {
            player.playing = video.plays;
            if (video.plays) {
                player.av->play();
            } else {
                // Stepped back past its click: at its start again, for the
                // click to come.
                player.av->pause();
                player.av->seek(0.0);
                player.picture_due_ms = now_ms + k_object_picture_wait_ms;
            }
        }
    }
    return active(now_ms);
}

PlayerTick ObjectVideos::tick(qint64 now_ms)
{
    PlayerTick done;
    done.active = active(now_ms);
    for (auto& [key, player] : players_) {
        if (player.playing) {
            player.av->keep_in_step();
        }
    }
    done.moved = take_pictures();
    if (held_.expire(now_ms, frames_)) {
        give_windows();
        done.moved = true;
    }
    return done;
}

bool ObjectVideos::active(qint64 now_ms) const
{
    if (!held_.empty()) {
        return true;
    }
    return std::any_of(players_.begin(), players_.end(), [now_ms](const auto& entry) {
        const auto& player = entry.second;
        if (!player.picture->has_media()) {
            return false;
        }
        return (player.playing && !player.av->ended()) || now_ms < player.picture_due_ms;
    });
}

bool ObjectVideos::take_pictures()
{
    bool moved = false;
    for (auto& [key, player] : players_) {
        QImage frame = player.picture->current_frame();
        if (frame.isNull()) {
            continue;
        }
        auto& shown = frames_[key].image;
        if (shown.cacheKey() != frame.cacheKey()) {
            shown = std::move(frame);
            player.picture_due_ms = 0;
            moved = true;
        }
    }
    if (moved) {
        give_windows();
    }
    return moved;
}

void ObjectVideos::give_windows() const
{
    if (windows_ != nullptr) {
        windows_->set_source_frames("video", frames_);
    }
}

}  // namespace seventhslide::app
