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
// The compositing runs on a thread of the presenter's own: the window's thread keeps what is shown
// and how far each transition has got, and hands the worker an immutable snapshot of it with each
// request; the worker owns the destination-sized buffers, the cross-fade scratch and the retained
// element rasters. A live destination asks with
// ``request`` and is told when its picture is ready; ``surface`` waits for it,
// for a snapshot and for tests. Without an application object (no event loop
// to run a thread on) it composites on the caller's thread.
//
// Fade progress is quantised to a fixed grid (see ``k_fade_step_ms``) so that
// destinations ticking on their own timers, a few milliseconds apart, still
// compute the same progress and can share the same surface. Without that they
// would each land on a slightly different progress and share nothing.
//
// Seam: Qt Gui. Call on the GUI thread.

#include "seventhslide/layout/qt_font_faces.hpp"
#include "seventhslide/render/background_painter.hpp"
#include "seventhslide/render/element_raster_cache.hpp"
#include "seventhslide/render/fade.hpp"
#include "seventhslide/render/output_view.hpp"
#include "seventhslide/render/scene_compositor.hpp"
#include "seventhslide/scene/scene_frame.hpp"

#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QRgb>
#include <QSize>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class QObject;

namespace seventhslide::render {

/**
 * Fade progress advances on this grid (~30 fps).
 *
 * The same as a destination's default tick interval, not finer, so two
 * destinations whose timers are out of phase still visit the same steps and
 * can share one composited surface. A tick landing early can repeat a step,
 * which is invisible over a 500 ms transition.
 */
inline constexpr int k_fade_step_ms = 33;

class ScenePresenter;

/// The part of an output one destination shows (``ScenePresenter::request``
/// or ``surface`` with a view of part of it): its view, where that is cut
/// from the whole canvas's composite and drawn (``fit``), and the letterbox
/// around it.
struct PresenterCut {
    OutputView view;
    ViewFit fit;
    QRgb letterbox = 0;

    [[nodiscard]] bool operator==(const PresenterCut&) const noexcept = default;
};

/// A destination drawing from a ScenePresenter, for as long as the handle
/// ``ScenePresenter::seat`` returns is kept. Its cadence narrows the time one
/// frame of a transition has to fit in, and the size it last asked for
/// (``ScenePresenter::request``) counts toward what a transition costs there;
/// dropping the handle gives both back. Dropping it asks nothing of the
/// presenter, so it may outlive it. Used on the presenter's thread only, and
/// only with the presenter it came from.
class PresenterSeat {
public:
    PresenterSeat(const ScenePresenter* owner, int tick_ms) noexcept
        : owner_(owner)
        , tick_ms_(tick_ms)
    {
    }

private:
    friend class ScenePresenter;
    const ScenePresenter* owner_ = nullptr;
    int tick_ms_ = 0;
    /// The size and letterbox of the composite it last asked for (its own
    /// size, or for a part the whole canvas's composite it is cut from); none
    /// before its first request.
    std::optional<std::pair<QSize, QRgb>> shape_;
    /// The part it last asked for; none when it asked for the whole output.
    std::optional<PresenterCut> cut_;
};

class ScenePresenter {
public:
    ScenePresenter();
    ~ScenePresenter();
    ScenePresenter(const ScenePresenter&) = delete;
    ScenePresenter& operator=(const ScenePresenter&) = delete;

    /// Show ``frame``. Starts a transition when the theme asks for one, the
    /// outgoing frame is compatible, and this output can afford to paint it.
    /// Returns true when the picture changed.
    bool present(scene::SharedSceneFrame frame);

    /// Step any running transition onto the current grid position. True when
    /// progress moved, so callers know to re-deliver even with no new frame.
    bool advance();

    /// A seat for a destination that asks for a picture every ``tick_ms``,
    /// or 0 for one with no cadence of its own (a window, which paints as its
    /// screen does). The tightest cadence seated governs, so every
    /// destination on an output transitions the same way rather than some
    /// fading and some cutting. While nothing is seated (a presenter asked
    /// only through ``surface``), every shape composited counts.
    [[nodiscard]] std::shared_ptr<PresenterSeat> seat(int tick_ms);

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
    /// share, then given its soft edges; the cut is cached and its buffers
    /// reused the same way. An invalid region is drawn whole, and an invalid
    /// blend not at all. Before the first frame the whole output is drawn.
    [[nodiscard]] QImage surface(QSize size, const QColor& letterbox,
                                 const OutputView& view = {});

    /// ``surface`` without waiting, for the destination in ``seat``: the
    /// worker paints the presentation as it is now, and ``done`` is called on
    /// this thread with the picture, unless ``context`` is gone by then, even
    /// if the presenter has gone. ``context`` lives on this thread. What the
    /// window's thread spends is taking the snapshot.
    void request(PresenterSeat& seat, QSize size, const QColor& letterbox, const OutputView& view,
                 QObject* context, std::function<void(QImage)> done);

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

    void set_static_root(std::filesystem::path root);
    /// Draw pictures from ``cache``, shared with other presenters, rather
    /// than from a cache of this one's own: one decode serves every output.
    void share_image_cache(std::shared_ptr<BackgroundImageCache> cache);
    /// A picture its cache had missed has arrived
    /// (``BackgroundImageCache::forget_missing``, asked of the cache once for
    /// every presenter sharing it): draw again.
    void picture_arrived() { bump(); }
    void set_font_faces(const layout::QtFontFaces* faces) noexcept { font_faces_ = faces; }
    /// Frames of the theme's background video. Ignored while the output is
    /// frozen, so a freeze holds the picture on every destination.
    void set_background_video_frame(QImage frame);
    /// The sources' latest pictures (and videos' clocks): every video item's,
    /// web pages', live sources', video objects'. A source a frozen layer
    /// shows keeps the picture it had, until the layer thaws; a source this
    /// output is not showing does not count as a change. A video
    /// going plays on through the change that replaces it under
    /// its own source, so the stack fading from it shows it moving.
    void set_source_frames(const SourceFrames& frames);

    // ---- For tests ----
    /// Freeze the fade clocks and drive progress directly.
    void set_fade_progress_for_test(double t);
    /// What one frame of a transition costs at ``size``, as if
    /// measured there.
    void set_fade_cost_for_test(QSize size, double ms);
    /// How many composites the worker has painted (not those it reused), so
    /// a test can see destinations share one.
    [[nodiscard]] std::uint64_t composites_painted_for_test() const noexcept;

private:
    /// Wall-clock driver for one fade, quantised to ``k_fade_step_ms``.
    struct FadeClock {
        QElapsedTimer timer;
        int duration_ms = 0;
        bool running = false;

        void start(int ms);
        void stop() noexcept { running = false; }
        /// Linear 0..1 at the current grid step; 1.0 when stopped.
        [[nodiscard]] double fraction() const;
    };

    /// One stack's picture on this output and how it is changing: each
    /// stack changes by its own transition.
    struct Layer {
        /// The stack's id, or its place when a frame names none.
        std::string key;
        FadePresenter content;
        BackgroundFadePresenter background;
        /// The live source whose frame the current background came with, when
        /// that frame shows it clear once lost, and the outgoing one's
        /// (``LayerPresentation::background_outgoing_live``); empty for any
        /// other frame.
        std::string background_live;
        std::string background_outgoing_live;
        FadeClock content_clock;
        FadeClock background_clock;
        /// Which content change this is: the worker keeps its cross-fade
        /// scratch and any carried picture for the change they were made for.
        std::uint64_t generation = 0;
        /// The change's length in all, the part its transition takes (the
        /// rest is builds), and how far into it the clock is.
        int total_ms = 0;
        int slide_ms = 0;
        double elapsed_ms = 0.0;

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
    [[nodiscard]] bool can_afford_fade() const;
    /// The part of the output ``view`` shows a ``size`` destination over
    /// ``letterbox``; none when it shows the whole output (a whole view, an
    /// invalid region, or nothing presented yet). An invalid blend is
    /// dropped.
    [[nodiscard]] std::optional<PresenterCut> cut_for(QSize size, QRgb letterbox,
                                                      const OutputView& view) const;
    /// The sizes and letterboxes the seated destinations last asked for;
    /// none while nothing is seated.
    [[nodiscard]] std::optional<std::vector<std::pair<QSize, QRgb>>> shapes_in_use() const;
    /// The pixels would differ: a new revision, and the watchers told.
    void bump();
    [[nodiscard]] bool frozen() const noexcept;
    /// Paint the latest sources' pictures from now on, but for those a frozen
    /// layer shows, which keep theirs; true when a source an unfrozen layer
    /// shows has a different picture.
    bool take_source_frames();

    /// What was last presented, every stack in it.
    scene::SharedSceneFrame whole_;
    /// Its stacks, back to front; the last is the top one.
    std::vector<Layer> layers_;

    /// Those ``seat`` hands out, while their holders keep them.
    std::vector<std::weak_ptr<PresenterSeat>> seats_;

    std::uint64_t revision_ = 1;
    std::uint64_t next_generation_ = 1;
    /// Those ``watch`` hands out, while their holders keep them.
    std::vector<std::weak_ptr<std::function<void()>>> watchers_;

    /// Thread-safe: the worker reads it, and it is warmed off the window's
    /// thread (``OutputSurfaces::prefetch_static_urls``).
    std::shared_ptr<BackgroundImageCache> cache_ = std::make_shared<BackgroundImageCache>();
    QImage bg_video_frame_;
    /// The sources' pictures this output paints, and the latest handed in
    /// (which differ only while it is frozen).
    SourceFrames source_frames_;
    SourceFrames latest_source_frames_;
    const layout::QtFontFaces* font_faces_ = nullptr;
    /// Last: it stops its thread before anything above goes.
    std::unique_ptr<Compositor> compositor_;
};

}  // namespace seventhslide::render
