#pragma once

// What one output is showing, and the pixels for it.
//
// Holds the transition state for an output plus the resources a composite
// needs (image cache, video frames, font faces), and hands out composited
// surfaces. Several destinations on the same output share one of these, so the
// scene is composited once per size rather than once per destination - and the
// background images behind it are decoded once rather than once per cache.
// Destinations showing parts of the output (``OutputView``) are cut from a
// composite of the whole canvas, shared like any other: the parts of a wall
// whose tiles are drawn at one scale composite it once.
//
// The compositing runs on a thread of the presenter's own, which owns the
// destination-sized buffers, the cross-fade scratch and the retained element
// rasters; the window's thread hands it an immutable snapshot with each
// request. Transitions step on a beat the destinations share (``grid``), so
// that those of one size can share each picture.
//
// Needs an application: pictures are handed back through it. GUI thread only.

#include "seventhslide/layout/qt_font_faces.hpp"
#include "seventhslide/render/background_painter.hpp"
#include "seventhslide/render/element_raster_cache.hpp"
#include "seventhslide/render/fade.hpp"
#include "seventhslide/render/frame_rate.hpp"
#include "seventhslide/render/output_view.hpp"
#include "seventhslide/render/scene_compositor.hpp"
#include "seventhslide/scene/scene_frame.hpp"

#include <QColor>
#include <QImage>
#include <QRectF>
#include <QRgb>
#include <QSize>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class QObject;

namespace seventhslide::render {

class ScenePresenter;

/// The part of an output one destination shows (``ScenePresenter::request``
/// or ``surface`` with a view of part of it): its view, where that is cut
/// from the whole canvas's composite and drawn (``fit``, before its view turns
/// it), and the letterbox around it.
struct PresenterCut {
    OutputView view;
    ViewFit fit;
    QRgb letterbox = 0;

    [[nodiscard]] bool operator==(const PresenterCut&) const noexcept = default;
};

/// What a window that draws a video itself shows: ``image``, and under it
/// ``video``, where ``image`` has a hole for it. Without a ``video``,
/// ``image`` is all of it.
struct PresentedLayers {
    QImage image;
    QImage video;
    /// The hole, in ``image``'s pixels, and the part of ``video`` that fills
    /// it.
    QRectF target;
    QRectF source;
};

/// A destination drawing from a ScenePresenter, for as long as the handle
/// ``ScenePresenter::seat`` returns is kept. The shape it last asked for
/// (``ScenePresenter::request``) is kept composited for it; dropping the
/// handle gives that back. Dropping it asks nothing of the presenter, so it
/// may outlive it. Used on the presenter's thread only, and only with the
/// presenter it came from.
class PresenterSeat {
public:
    /// Who draws from the seat, for the presenter's grid.
    enum class Role {
        Destination,  ///< what the audience sees: the grid is the fastest's
        Preview,      ///< the operator's: it takes the destinations' grid
    };

    PresenterSeat(const ScenePresenter* owner, std::chrono::nanoseconds period, Role role) noexcept
        : owner_(owner)
        , period_(period)
        , role_(role)
    {
    }

    /// It asks for a picture every ``period`` from now on.
    void set_period(std::chrono::nanoseconds period) noexcept { period_ = period; }

private:
    friend class ScenePresenter;
    const ScenePresenter* owner_ = nullptr;
    std::chrono::nanoseconds period_;
    Role role_;
    /// The size and letterbox of the composite it last asked for (its own
    /// size, or for a part the whole canvas's composite it is cut from); none
    /// before its first request.
    std::optional<std::pair<QSize, QRgb>> shape_;
    /// The part it last asked for; none when it asked for the whole output.
    std::optional<PresenterCut> cut_;
    /// It draws a video itself (``ScenePresenter::request_layers``).
    bool draws_video_ = false;
};

class ScenePresenter {
public:
    ScenePresenter();
    ~ScenePresenter();

    /// Show ``frame``. Starts a transition when the theme asks for one and
    /// the outgoing frame is compatible. Returns true when the picture
    /// changed.
    bool present(scene::SharedSceneFrame frame);

    /// Step any running transition, and words that scroll, onto the current
    /// grid position.
    void advance();

    /// A seat for a destination, or a preview, that asks through ``request``
    /// every ``period``.
    [[nodiscard]] std::shared_ptr<PresenterSeat> seat(
        std::chrono::nanoseconds period = frame_period(k_default_frame_rate),
        PresenterSeat::Role role = PresenterSeat::Role::Destination);

    /// The beat transitions step on now: the period of the fastest
    /// destination seated. A preview makes it finer only where that keeps the
    /// destination's own beat (30 a second over one of 15, never over one of
    /// 25, whose steps would turn uneven); with no destination, the previews'
    /// own.
    [[nodiscard]] std::chrono::nanoseconds grid() const;

    /// Composited pixels for one destination's size, letterbox colour and
    /// view, waiting for the worker to paint them. A shape no seated
    /// destination asks for is given back at the next composite one asks for.
    ///
    /// Cached per (size, letterbox) and reused until the presentation changes,
    /// so the second destination asking for the same pair this revision pays
    /// nothing. The buffer behind each entry is reused across revisions too:
    /// a caller that keeps the image past its use makes the next paint use
    /// the shape's spare buffer instead.
    ///
    /// A view that is not whole is cut from a composite of the whole canvas
    /// (``fit_view``), which destinations showing other parts of this output
    /// share, given its soft edges, then turned as the view is; one only turned
    /// shares the composite of a destination its size upright. The cut is
    /// cached and its buffers reused the same way. An invalid region is drawn
    /// whole, and an invalid blend not at all. Before the first frame the whole
    /// output is drawn.
    [[nodiscard]] QImage surface(QSize size, const QColor& letterbox,
                                 const OutputView& view = {});

    /// ``surface`` without waiting, for the destination in ``seat``: the
    /// worker paints the presentation as it is now, and ``done`` is called on
    /// this thread with the picture, unless ``context`` is gone by then, even
    /// if the presenter has gone. ``context`` lives on this thread. What the
    /// window's thread spends is taking the snapshot.
    void request(PresenterSeat& seat, QSize size, const QColor& letterbox, const OutputView& view,
                 QObject* context, std::function<void(QImage)> done);

    /// ``request`` for a window that, with ``draws_video``, draws a video, a
    /// web page or a live source itself where it can (``video_layer_of``): a
    /// new picture of it then paints nothing else again. A shape another seat
    /// asks for in one picture, or cuts a part from, is painted in one for
    /// both.
    void request_layers(PresenterSeat& seat, QSize size, const QColor& letterbox,
                        const OutputView& view, bool draws_video, QObject* context,
                        std::function<void(PresentedLayers)> done);

    /// Bumped whenever the pixels would differ. Destinations compare it against
    /// what they last delivered instead of tracking their own dirty state.
    [[nodiscard]] std::uint64_t revision() const noexcept { return revision_; }

    /// Call ``changed`` each time ``revision`` moves, on this thread, for as
    /// long as the handle returned is kept: dropping it stops the calls, and
    /// asks nothing of the presenter, so a destination may drop it after the
    /// presenter has gone. ``changed`` must not wait on the presenter or
    /// change it.
    [[nodiscard]] std::shared_ptr<void> watch(std::function<void()> changed);

    /// Whether any stack on this output is mid-transition.
    [[nodiscard]] bool is_fading() const noexcept;

    /// Whether ``advance`` has more to step: a transition, or words that scroll
    /// and can be seen to.
    [[nodiscard]] bool is_moving() const;

    [[nodiscard]] bool has_content() const noexcept { return whole_ != nullptr; }

    /// The frame being shown (the incoming one during a transition), every
    /// stack in it; null before the first present. Destinations read what
    /// they need from here rather than keeping their own copy.
    [[nodiscard]] const scene::SceneFrame* current_frame() const noexcept
    {
        return whole_.get();
    }

    /// Settle any transition in flight, keeping the current frame.
    void settle();

    /// Draw pictures from ``cache``, which other presenters may share: one
    /// decode then serves every output. A library's pictures need this, as
    /// only the cache knows their folder.
    void share_image_cache(std::shared_ptr<BackgroundImageCache> cache);
    /// A picture its cache had missed has arrived
    /// (``BackgroundImageCache::forget_missing``, asked of the cache once for
    /// every presenter sharing it): draw again.
    void picture_arrived() { bump(); }
    /// Add to ``urls`` the media every stack draws now, as "/static/..." URLs:
    /// its frame's, and while it changes what it changes from.
    void note_media(std::set<std::string>& urls) const;
    void set_font_faces(const layout::QtFontFaces* faces) noexcept { font_faces_ = faces; }
    /// The sources' latest pictures (and videos' clocks): every video item's,
    /// web pages', live sources', video objects', background videos'. A
    /// background video no longer among them keeps its last picture while this
    /// output shows it; one there without a picture shows the last of the
    /// background video before it until its first comes. A source a frozen layer
    /// shows keeps the picture it had, until the layer thaws; a source this
    /// output is not showing, or that a slide of one opaque color hides, does
    /// not count as a change. A video going plays on through the change that
    /// replaces it under its own source, so the stack fading from it shows it
    /// moving. A clock whose time has come is painted again with any of them.
    void set_source_frames(const SourceFrames& frames);

    // ---- For tests ----
    /// Freeze the fade clocks and drive progress directly.
    void set_fade_progress_for_test(double t);
    /// Take words that scroll ``ms`` on, where ``advance`` would move them.
    void scroll_for_test(double ms);
    /// How many composites the worker has painted (not those it reused), so
    /// a test can see destinations share one.
    [[nodiscard]] std::uint64_t composites_painted_for_test() const noexcept;
    /// How many parts the worker holds buffers for, so a test can see one it
    /// no longer cuts let go.
    [[nodiscard]] std::size_t parts_held_for_test() const noexcept;

private:
    /// Wall-clock driver for one fade, stepping on the presenter's grid. Its
    /// time is read only while its fade is on; its length stays.
    struct FadeClock {
        std::chrono::steady_clock::time_point started;
        int duration_ms = 0;
        bool running = false;
        /// The furthest it has got: a grid made coarser as it runs never
        /// takes it back.
        double reached = 0.0;

        /// ``from``: how far along it starts.
        void start(int ms, double from = 0.0);
        void stop() noexcept { running = false; }
        /// Linear 0..1 at the last beat of ``grid``, while it runs.
        [[nodiscard]] double fraction(std::chrono::nanoseconds grid);
    };

    /// A box whose words scroll.
    struct Scrolling {
        std::string id;
        /// The box but for its id and its place in the stack: by this it is
        /// the one the frame before had, and goes on from where it was.
        layout::OverlayBox box;
        /// When its words set off, by its layer's ``scroll_ms``.
        double began = 0.0;
    };

    /// One stack's picture on this output and how it is changing: each
    /// stack changes by its own transition.
    struct Layer {
        /// The stack's id, or its place when a frame names none.
        std::string key;
        FadePresenter content;
        BackgroundFadePresenter background;
        /// ``LayerPresentation::background_outgoing_live``, for the
        /// background's change.
        std::string background_outgoing_live;
        /// ``LayerPresentation::hides_below``, for the background's change.
        bool hides_below = false;
        FadeClock content_clock;
        FadeClock background_clock;
        /// Which content change this is: the worker keeps its cross-fade
        /// scratch and any carried picture for the change they were made for.
        std::uint64_t generation = 0;
        /// The last time new words came during a content change: the scratch
        /// the worker made before then does not have them.
        std::uint64_t reworded = 0;
        /// How far into the content's change its clock is.
        double elapsed_ms = 0.0;
        /// The words that scroll on the content's two sides, and their clock,
        /// which stands still while the layer is frozen or hidden.
        std::vector<Scrolling> scrolls;
        std::vector<Scrolling> outgoing_scrolls;
        double scroll_ms = 0.0;

        [[nodiscard]] bool fading() const noexcept
        {
            return content.is_fading() || background.is_fading();
        }
    };

    /// What the worker paints from: an immutable copy of the presentation.
    struct LayerSnap;
    struct Snapshot;
    class Compositor;

    [[nodiscard]] std::shared_ptr<const Snapshot> snapshot() const;
    [[nodiscard]] LayerSnap snap_layer(const Layer& layer) const;
    /// ``frame``'s stacks back to front, each its own frame, keyed: those
    /// below as they are shared in it, and the top one's ``frame`` itself.
    [[nodiscard]] static std::vector<std::pair<std::string, scene::SharedSceneFrame>> split_layers(
        const scene::SharedSceneFrame& frame);
    /// The part of the output ``view`` shows a ``size`` destination over
    /// ``letterbox``; none when it shows the whole output (a whole view, an
    /// invalid region, or nothing presented yet). An invalid blend is
    /// dropped.
    [[nodiscard]] std::optional<PresenterCut> cut_for(QSize size, QRgb letterbox,
                                                      const OutputView& view) const;
    /// ``frame``'s boxes whose words scroll, those also in ``layer``'s
    /// ``scrolls`` going on from there.
    [[nodiscard]] static std::vector<Scrolling> scrolls_of(const scene::SceneFrame& frame,
                                                           const Layer& layer);
    /// The layers whose words that scroll have further to go, and are neither
    /// frozen nor hidden by a slide over them, by their places.
    [[nodiscard]] std::vector<std::size_t> scrolling_layers() const;
    /// What moved the revision: anything, or only the picture of something
    /// that plays.
    enum class Moved { Anything, Picture };
    /// The pixels would differ: a new revision, and the watchers told. A
    /// clock whose time has come moves with a picture too.
    void bump(Moved moved = Moved::Anything);
    /// Paint the latest sources' pictures from now on, but for those a frozen
    /// layer shows, which keep theirs; true when a source an unfrozen layer
    /// shows, with no slide over it that hides it, has a different picture.
    bool take_source_frames();

    /// What was last presented, every stack in it.
    scene::SharedSceneFrame whole_;
    /// Its stacks, back to front; the last is the top one.
    std::vector<Layer> layers_;

    /// Those ``seat`` hands out, while their holders keep them.
    std::vector<std::weak_ptr<PresenterSeat>> seats_;

    std::uint64_t revision_ = 1;
    /// The last one not only for a picture (``Moved``).
    std::uint64_t still_revision_ = 1;
    /// When the next clock shown changes, worked out at ``still_revision_``;
    /// never without a clock.
    std::chrono::steady_clock::time_point clock_due_ = std::chrono::steady_clock::time_point::max();
    /// The beat words that scroll were last moved to.
    std::chrono::steady_clock::time_point scroll_beat_;
    std::uint64_t next_generation_ = 1;
    /// Those ``watch`` hands out, while their holders keep them.
    std::vector<std::weak_ptr<std::function<void()>>> watchers_;

    /// Thread-safe: the worker reads it, and it is warmed off the window's
    /// thread (``OutputSurfaces::prefetch_static_urls``).
    std::shared_ptr<BackgroundImageCache> cache_ = std::make_shared<BackgroundImageCache>();
    /// The sources' pictures this output paints, and the latest handed in.
    /// They differ in what a frozen layer shows, and in a background video
    /// that has stopped or has no picture yet.
    SourceFrames source_frames_;
    SourceFrames latest_source_frames_;
    /// The last picture of the background video this output shows; null when
    /// its background is none.
    QImage background_picture_;
    const layout::QtFontFaces* font_faces_ = nullptr;
    /// Last: it stops its thread before anything above goes.
    std::unique_ptr<Compositor> compositor_;
};

}  // namespace seventhslide::render
