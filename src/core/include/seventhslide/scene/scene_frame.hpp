#pragma once

// Audience display contract: the SceneFrame every output paints from.
// Plain C++20 (no Qt).

#include "seventhslide/canvas/box.hpp"
#include "seventhslide/canvas/object.hpp"
#include "seventhslide/geom/canvas.hpp"
#include "seventhslide/geom/shape_path.hpp"
#include "seventhslide/layout/background_fill.hpp"
#include "seventhslide/layout/chords.hpp"
#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/model/content_kind.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/model/transition.hpp"
#include "seventhslide/scene/clock_timers.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::scene {

/// Content mode for one frame.
enum class SceneMode {
    Empty,
    Song,
    Bible,
    Freeform,
    Image,
    Video,
    /// Sound only: the layer paints nothing, so the stacks behind show through.
    Audio,
    /// A web page, drawn off screen by the app and fitted like an image.
    Web,
    /// A live source (a camera), received by the app and placed like a video.
    Live,
};

[[nodiscard]] std::string_view to_string(SceneMode mode) noexcept;

/// Paint mode. A divider paints nothing.
[[nodiscard]] constexpr SceneMode scene_mode_for(model::ContentKind kind) noexcept
{
    switch (kind) {
    case model::ContentKind::Song:
        return SceneMode::Song;
    case model::ContentKind::Bible:
        return SceneMode::Bible;
    case model::ContentKind::Freeform:
        return SceneMode::Freeform;
    case model::ContentKind::Image:
        return SceneMode::Image;
    case model::ContentKind::Video:
        return SceneMode::Video;
    case model::ContentKind::Audio:
        return SceneMode::Audio;
    case model::ContentKind::Web:
        return SceneMode::Web;
    case model::ContentKind::Live:
        return SceneMode::Live;
    case model::ContentKind::Divider:
    case model::ContentKind::Empty:
        return SceneMode::Empty;
    }
    return SceneMode::Empty;
}

/// Image, video, a web page and a live source own the canvas.
[[nodiscard]] constexpr bool owns_canvas(SceneMode mode) noexcept
{
    return mode == SceneMode::Image || mode == SceneMode::Video || mode == SceneMode::Web
           || mode == SceneMode::Live;
}

/// Background after cascade + per-slide title/bg override (paint layer).
using SceneBackground = layout::BackgroundFill;

/// Geometry + typography for the primary lyrics / bible text box.
using SceneTextBoxStyle = canvas::TextBox;

/// Follow-lines role for one visual line.
enum class SceneLineRole {
    Normal,
    Active,
    Follow,
};

/// Where a text line's pieces sit, measured once when the frame is built
/// (``measure_text_content``) so paint only draws.
struct SceneLineMetrics {
    /// Painted width of the line.
    double width = 0.0;
    /// Height of the line box.
    double height = 0.0;
    /// Baseline from the top of the line box: the lyric row of a chord line.
    double baseline = 0.0;
    /// Chord lines: the chord row's baseline from the top of the line box.
    double chord_baseline = 0.0;
    /// Left edge of each run (or, for a chord line, each chord item), from
    /// the line's left edge.
    std::vector<double> x;
    /// Chord lines: left edge of a hyphen in each word a chord split open.
    std::vector<double> hyphens;

    [[nodiscard]] bool operator==(const SceneLineMetrics&) const noexcept = default;
};

/**
 * One visual line inside the primary text box.
 *
 * Prefer ``runs`` for plain / rich lyrics and bible. When ``has_chords``, painters
 * use ``chords`` (structured cells) instead of re-parsing markup.
 */
struct SceneTextLine {
    model::RichLine runs;
    SceneLineRole role = SceneLineRole::Normal;
    /// The type this line is set in where it differs from the box's
    /// (follow-lines' active line and other lines); painted as
    /// ``canvas::painted_type(box, type)``.
    canvas::LineType type;
    /// Verse-gap / packing spacer above this line (px).
    int margin_top_px = 0;
    /// True when this visual row continues the previous logical line (soft wrap).
    bool wrap_continue = false;
    /// True when it does so inside a word cut at the box's edge: no space
    /// between the two when they are read back as text.
    bool wrap_in_word = false;
    /// True when it does so at a break layout chose for balance, which text
    /// read back has to keep: the box's width alone would not make it.
    bool wrap_kept = false;
    layout::ChordLine chords;
    bool has_chords = false;
    /// Filled when the frame is built; paint measures a line that has none.
    std::optional<SceneLineMetrics> metrics;

    [[nodiscard]] bool operator==(const SceneTextLine&) const noexcept = default;
};

struct SceneTextContent {
    SceneTextBoxStyle box;
    /// Its place in the frame's stack, among the objects (``paint_order``):
    /// the z of the theme element it is laid out in.
    int z = 0;
    /// How the box's chord lines draw their chords.
    layout::ChordStyle chords;
    std::vector<SceneTextLine> lines;

    [[nodiscard]] bool empty() const noexcept { return lines.empty(); }
    [[nodiscard]] bool operator==(const SceneTextContent&) const noexcept = default;
};

/// Where the theme places media on the canvas. ``enabled`` false: the theme
/// has no area for it. A width or height that is not positive means the
/// whole canvas on that axis (see on_canvas).
struct SceneMediaArea {
    bool enabled = true;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    /// Its place in the frame's stack, among the objects (``paint_order``):
    /// the z of the theme's area element.
    int z = 0;

    /// This area on a ``canvas_width`` x ``canvas_height`` frame: an unset
    /// (not positive) width or height becomes the canvas's.
    [[nodiscard]] SceneMediaArea on_canvas(int canvas_width, int canvas_height) const noexcept
    {
        SceneMediaArea out = *this;
        if (out.width <= 0) {
            out.width = canvas_width;
        }
        if (out.height <= 0) {
            out.height = canvas_height;
        }
        return out;
    }

    [[nodiscard]] bool operator==(const SceneMediaArea&) const noexcept = default;
};

struct SceneImageMedia {
    std::string url;
    int index = 0;
    int count = 0;
    SceneMediaArea area;
    /// CSS ``object-fit`` keyword: ``contain``, ``cover``, ``fill``, ...
    std::string fit = "contain";

    [[nodiscard]] bool operator==(const SceneImageMedia&) const noexcept = default;
};

/// Which video plays and where. Its clock (position, playing) is not here: the
/// picture arrives on its own as the player makes it, so a change of anything
/// here is new content.
struct SceneVideoMedia {
    /// The source its pictures and clock come by: the player of this one
    /// item (``content_video_key``), whatever else shows the same file.
    std::string source;
    std::string url;
    bool loop = false;
    SceneMediaArea area;

    [[nodiscard]] bool operator==(const SceneVideoMedia&) const noexcept = default;
};

/// A web page on the canvas. The page itself is drawn off screen by the app
/// (one renderer per ``source``), which hands its frames to whatever paints
/// this frame; nothing here loads it.
struct SceneWebMedia {
    /// The renderer this page is drawn by: its runtime's tab
    /// (``web_tab_key``), which every output showing that runtime shares and
    /// no other runtime does.
    std::string source;
    std::string url;
    /// The size the page is laid out at, in pixels, before it is fitted.
    int width = 0;
    int height = 0;
    double zoom = 1.0;
    SceneMediaArea area;
    /// CSS ``object-fit`` keyword, as for an image.
    std::string fit = "contain";

    [[nodiscard]] bool operator==(const SceneWebMedia&) const noexcept = default;
};

/// A live source on the canvas, placed by the theme's Video area and
/// contained. Its pictures come from the app's receiver for ``source``.
struct SceneLiveMedia {
    /// ``model::live_source_key``: ``ndi:HOST (Camera 1)``.
    std::string source;
    SceneMediaArea area;
    /// When set, its picture and the black behind it are not painted once its
    /// signal is lost (the theme's ``LiveSignalLoss::Clear``); otherwise its
    /// last picture stays. The frame's other objects paint either way.
    bool clear_when_lost = false;

    [[nodiscard]] bool operator==(const SceneLiveMedia&) const noexcept = default;
};

/// What a design preview shows in a media area for what plays there at
/// showtime (``build_theme_draft_frame``).
struct SceneMediaStandIn {
    /// Colour bars across the whole area, fitted to its size and shape (a
    /// picture's or a video's area); without them, the output's black plate.
    bool bars = false;
    /// Which media the area is for, in its middle.
    layout::OverlayBox label;

    [[nodiscard]] bool operator==(const SceneMediaStandIn&) const noexcept = default;
};

/// Which page ``url`` is, drawn at ``width`` x ``height`` and ``zoom``: two
/// with the same key are the same page (a page sent again keeps its tab by
/// it; a web thumbnail is filed by it).
[[nodiscard]] std::string web_source_key(std::string_view url, int width, int height, double zoom);
/// ``SceneWebMedia::source`` for the page drawn in tab ``tab``: one runtime's
/// page, from 1 up.
[[nodiscard]] std::string web_tab_key(std::uint64_t tab);

/// The source a video object's pictures come by: one player for
/// the clip at ``url``, whichever objects, decks and outputs show it, so a
/// deck copied to another output is not heard twice.
[[nodiscard]] std::string video_object_key(std::string_view url);
/// The source a video item's pictures come by: its player's, one per item
/// (``StackRuntime::media_instance``), so two stacks showing videos each show
/// their own, and an item going plays out beside the one coming.
[[nodiscard]] std::string content_video_key(std::uint64_t media_instance);

using canvas::ClockMode;

/// An object's build in the change into its frame: what it does,
/// and when, from the change's start. An exit's object is on the frame for
/// it, and gone once it has played.
struct SceneBuild {
    canvas::AnimationEffect effect = canvas::AnimationEffect::Fade;
    model::TransitionDirection direction = model::TransitionDirection::Left;
    int start_ms = 0;
    int duration_ms = 0;

    [[nodiscard]] canvas::AnimationKind kind() const noexcept
    {
        return canvas::animation_kind(effect);
    }
    [[nodiscard]] bool operator==(const SceneBuild&) const noexcept = default;
};

/// A canvas object on the frame: a laid-out text box, or a picture, video,
/// shape or clock as it paints. Not a title slide's text box, but for one
/// that has a frame or ignores a blank.
struct SceneObject {
    int z = 0;
    std::string id;
    model::Transition transition;
    /// Its builds in the change into this frame, in the order they start;
    /// none when it simply shows.
    std::vector<SceneBuild> builds;
    /// It stays on a blank frame (its theme element's setting).
    bool ignores_blank = false;
    /// A video object whose video runs: one that starts on show, or on a
    /// click that has come.
    bool plays = false;
    std::optional<layout::OverlayBox> text;
    std::optional<canvas::Object> object;

    /// Its last build takes it off: once the change is over, it is gone.
    [[nodiscard]] bool exits() const noexcept
    {
        return !builds.empty() && builds.back().kind() == canvas::AnimationKind::Exit;
    }
    [[nodiscard]] bool operator==(const SceneObject&) const noexcept = default;
};

/// A frame's title text and objects before the stage message went in.
struct SceneUnfilled {
    layout::OverlayScene overlay;
    std::vector<SceneObject> objects;

    [[nodiscard]] bool operator==(const SceneUnfilled&) const = default;
};

struct SceneFrame;

/// A composed frame, read-only, shared by everything that shows it: the
/// present pass, each output's presenter (each of its stacks a layer there),
/// the host's copy for destinations that open later, and the operator
/// previews. A frame is never changed once composed, so they share one rather
/// than copying it.
using SharedSceneFrame = std::shared_ptr<const SceneFrame>;

/// The stacks under a frame's, back to front, each its stack's frame as
/// composed. No entry is ever null: each is a frame from ``share_frame``.
/// Two are equal when their frames are, shared or not.
struct StackedFrames : std::vector<SharedSceneFrame> {
    using std::vector<SharedSceneFrame>::vector;

    [[nodiscard]] bool operator==(const StackedFrames& other) const;
};

/**
 * One output's current paint state.
 *
 * Not a slide deck: the scene builder selects the active index from
 * ``OutputRuntime`` and emits one frame. Freeze holds a prior ``SceneFrame``.
 *
 * A field added here is one render's ``same_but_objects`` (fade.cpp) has to be
 * told of: whether a change to it is new content. It does not compile until
 * then.
 */
struct SceneFrame {
    /// ``OutputConfig::id``: survives a rename, so state held per output
    /// (a freeze) follows the output rather than its name.
    std::string output_id;
    /// ``OutputConfig::name``: what windows and the operator UI address.
    std::string output_name;
    int canvas_width = geom::k_reference_canvas.width;
    int canvas_height = geom::k_reference_canvas.height;
    SceneMode mode = SceneMode::Empty;
    int slide_index = 0;
    /// The stack this frame is the picture of. Each stack on an output
    /// changes by its own transition, so the presenter follows a
    /// stack from one frame to the next by this.
    std::string stack_id;

    /// Its content is gone but for the ``objects`` that ignore a blank.
    bool is_blank = false;
    bool is_frozen = false;

    SceneBackground background;
    /// Its background theme goes with a blank (the theme's own setting). On a
    /// blank frame: the blank took its background, whose video plays on unseen.
    bool background_blanks = false;
    /// Primary lyrics / bible box; nullopt when overlay-only, media, empty, or blank.
    std::optional<SceneTextContent> text;
    /// A title slide's text boxes, but for those that have a frame or ignore a
    /// blank, which are ``objects``.
    layout::OverlayScene overlay;
    /// Canvas objects for the active slide: the theme's elements (copyright,
    /// reference, indicator, clocks, shapes, images) and a Freeform deck's own.
    std::vector<SceneObject> objects;
    /// ``overlay`` and ``objects`` with the message's token unfilled; none when
    /// neither has it. Tells a new message from a new slide.
    std::optional<SceneUnfilled> unfilled;

    std::optional<SceneImageMedia> image;
    std::optional<SceneVideoMedia> video;
    std::optional<SceneWebMedia> web;
    std::optional<SceneLiveMedia> live;
    /// What stands in the media area for what plays there at showtime,
    /// painted at the area's place in the stack: over the output's plate,
    /// colour bars or none, then its label. Only a theme design preview has
    /// one (``build_theme_draft_frame``), never a frame that plays.
    std::optional<SceneMediaStandIn> media_stand_in;

    /// Lower stacks, back-to-front. Empty for a single occupied stack.
    StackedFrames stacked_below;

    /// What this frame's clocks that follow a timer read, each stack's frame
    /// its own; null where there are none (a design, a thumbnail), and they
    /// show a sample.
    std::shared_ptr<const ClockTimers> clock_timers;

    /// How the body (lyrics, passage, overlay) changes to this frame.
    model::Transition content_transition;
    /// When the last of its objects' builds is done, from the change's start
    /// (0: none). The change runs this long, or its transition's length.
    int builds_end_ms = 0;
    /// How the background changes to this frame.
    model::Transition background_transition;

    [[nodiscard]] bool operator==(const SceneFrame&) const = default;
};

[[nodiscard]] inline SharedSceneFrame share_frame(SceneFrame frame)
{
    return std::make_shared<const SceneFrame>(std::move(frame));
}

inline bool StackedFrames::operator==(const StackedFrames& other) const
{
    return std::equal(begin(), end(), other.begin(), other.end(),
                      [](const SharedSceneFrame& a, const SharedSceneFrame& b) {
                          return a == b || *a == *b;
                      });
}

/// Add to ``urls`` the library files ``frame`` paints from, as ``/static/...``
/// URLs: its background, its picture or video, its objects' and their posters',
/// the pictures its text's box and its objects are filled with, and the frames
/// below it.
void note_frame_media(const SceneFrame& frame, std::set<std::string>& urls);

}  // namespace seventhslide::scene
