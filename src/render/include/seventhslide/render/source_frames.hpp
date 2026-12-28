#pragma once

// Pictures drawn outside the scene by the source that makes them - a video
// item's player, a web page's renderer, a live source's receiver, a video
// object's or a background video's player - and handed to whatever paints the
// frames that show them, keyed by source (``SceneVideoMedia::source``,
// ``SceneWebMedia::source``, ``SceneLiveMedia::source``,
// ``scene::video_object_key``, ``scene::background_video_key``).

#include "seventhslide/scene/scene_frame.hpp"

#include <QImage>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::render {

/// How far a timed source (a video) has played: what a countdown painted
/// with it counts down.
struct SourceClock {
    double position_sec = 0.0;
    double duration_sec = 0.0;
};

/// A source's latest picture, and a video's clock as of it.
struct SourceFrame {
    QImage image;
    std::optional<SourceClock> clock;
    /// A live source whose signal is lost: ``image`` is its last picture (or
    /// null, when none came). What a frame shows of it then is the frame's
    /// own (``SceneLiveMedia::clear_when_lost``).
    bool lost = false;
};

/// The latest of each source, by its key.
using SourceFrames = std::map<std::string, SourceFrame, std::less<>>;

/// ``key``'s picture in ``frames``; null when there is none (or no frames).
[[nodiscard]] const QImage* source_image(const SourceFrames* frames, std::string_view key);
[[nodiscard]] bool source_lost(const SourceFrames* frames, std::string_view key);
/// What ``key`` shows in ``frames``, as a value that changes when that does:
/// its picture's cache key, another for that picture once its signal is
/// lost (a frame may show it clear then); 0 when it is not there.
[[nodiscard]] qint64 source_shown_key(const SourceFrames& frames, std::string_view key);
/// ``frame``'s own video's clock in ``frames``; null when it shows none, or
/// it has not played yet.
[[nodiscard]] const SourceClock* video_clock_of(const scene::SceneFrame& frame,
                                                const SourceFrames* frames);

/// The source of ``frame``'s own video, web page or live source; empty when its
/// mode shows none. Points into ``frame``.
[[nodiscard]] std::string_view media_source_of(const scene::SceneFrame& frame);
/// The source of ``bg``'s video; empty when it is not a video.
[[nodiscard]] std::string background_source_of(const scene::SceneBackground& bg);
/// The sources ``frame`` itself shows: its stack's layer alone, without its
/// background's.
[[nodiscard]] std::vector<std::string> layer_sources_of(const scene::SceneFrame& frame);
/// The sources ``frame`` and the stacks below it show, without their
/// backgrounds'.
[[nodiscard]] std::vector<std::string> frame_sources_of(const scene::SceneFrame& frame);

} // namespace seventhslide::render
