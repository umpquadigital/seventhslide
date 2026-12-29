#include <seventhslide/render/scene_presenter.hpp>

#include <seventhslide/layout/scroll.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/render/css_color.hpp>
#include <seventhslide/render/effects_painter.hpp>
#include <seventhslide/render/media_painter.hpp>
#include <seventhslide/render/text_painter.hpp>

#include <QDateTime>
#include <QThread>
#include <QPointer>
#include <QCoreApplication>
#include <QPainter>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <optional>
#include <memory>
#include <map>
#include <functional>
#include <utility>

namespace seventhslide::render {
namespace {

/// The beat of ``grid`` that ``now`` is in. Two destinations ticking a few
/// milliseconds after one beat agree on where things are, which is what lets
/// them share one composited surface.
[[nodiscard]] std::chrono::steady_clock::time_point beat_of(
    std::chrono::steady_clock::time_point now, std::chrono::nanoseconds grid)
{
    return now
           - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
               now.time_since_epoch() % grid);
}

}  // namespace

void ScenePresenter::FadeClock::start(int ms, double from)
{
    duration_ms = ms;
    running = ms > 0;
    reached = from;
    started = std::chrono::steady_clock::now()
              - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                  std::chrono::duration<double, std::milli>(ms * from));
}

double ScenePresenter::FadeClock::fraction(std::chrono::nanoseconds grid)
{
    const auto now = std::chrono::steady_clock::now();
    const std::chrono::duration<double, std::milli> duration(duration_ms);
    if (now - started >= duration) {
        return 1.0;  // land exactly on time rather than a step late
    }
    reached = std::max(reached, (beat_of(now, grid) - started) / duration);
    return reached;
}

// ---- what the worker paints from -------------------------------------------

struct ScenePresenter::LayerSnap {
    std::string key;
    std::uint64_t generation = 0;
    std::uint64_t reworded = 0;
    /// Kept alive here: the worker paints them after the window's thread has
    /// moved on.
    scene::SharedSceneFrame current;
    scene::SharedSceneFrame outgoing;
    std::optional<scene::SceneBackground> background_outgoing;
    std::string background_outgoing_live;
    double content_progress = 1.0;
    double background_progress = 1.0;
    bool hides_below = false;
    /// How far into the change: what each object's build plays by.
    double elapsed_ms = 0.0;
    ScrollTimes scrolls;
    ScrollTimes outgoing_scrolls;
    model::TransitionType content_type = model::TransitionType::Fade;
    model::TransitionType background_type = model::TransitionType::Fade;
};

struct ScenePresenter::Snapshot {
    std::uint64_t revision = 0;
    std::uint64_t still_revision = 0;
    /// Back to front; the last is the top stack.
    std::vector<LayerSnap> layers;
    SourceFrames source_frames;
    /// Held, so a cache replaced meanwhile (``share_image_cache``) lasts
    /// until the paint that uses it is done.
    std::shared_ptr<BackgroundImageCache> cache;
    const layout::QtFontFaces* faces = nullptr;
    /// Whether anything is seated, and the shapes and parts the seats ask for.
    bool seated = false;
    std::vector<std::pair<QSize, QRgb>> shapes;
    std::vector<PresenterCut> cuts;
};

namespace {

/// What a stack's content change keeps at one shape while it runs.
struct Change {
    std::uint64_t generation = 0;
    /// The words ``scratch`` has (``LayerSnap::reworded``).
    std::uint64_t reworded = 0;
    /// At most ``k_fade_run_pictures`` pictures, around 33 MB apiece at 4K.
    SceneFadeLayers scratch;
    /// The outgoing side of a change that came during another: the content as
    /// it stood then. None for any other change.
    QImage carried;
};

/// One destination shape's composited pixels.
struct Surface {
    QSize size;
    QRgb letterbox = 0;
    /// The revision painted: with a hole for a video, the still one. 0 until
    /// it is painted, which no presentation has.
    std::uint64_t revision = 0;
    /// The size of the video ``image`` has a hole for, and the hole
    /// (``VideoLayer``); empty when it is all in one.
    QSize video_size;
    QRectF target;
    QRectF source;
    QImage image;
    /// Painted into instead of ``image`` while a destination still holds that
    /// one (a window's texture keeps its image until it is replaced). Without
    /// it, the next composite would copy the whole held buffer before painting
    /// over it; with it, the two alternate (``free_to_paint``). Allocated only
    /// once a destination actually holds on.
    QImage spare;
    /// Each stack's change under way, by the stack's key.
    std::map<std::string, Change> changes;
};

/// A part's soft edges as they are applied (``blend_weights``): each column's
/// and row's weight in 256ths, and the columns that dim. All empty without
/// any.
struct BlendWeights {
    std::vector<std::uint32_t> columns;
    std::vector<std::uint32_t> rows;
    std::vector<int> soft_columns;
};

/// One destination's part of the output, cut from a composite of the whole
/// canvas.
struct CutSurface {
    PresenterCut cut;
    /// As ``Surface::revision``.
    std::uint64_t revision = 0;
    /// As ``Surface::image`` and ``Surface::spare``.
    QImage image;
    QImage spare;
    /// A part drawn here first when its view turns it.
    QImage upright;
    /// Its soft edges (``blend_weights``); empty without any.
    BlendWeights blend;
};

/// Make ``image`` free to paint into without copying it first: while a
/// destination still holds it, its ``spare`` takes its place and the two
/// alternate; with both held, a new one (null, made at the size wanted).
void free_to_paint(QImage& image, QImage& spare)
{
    if (image.isNull() || image.isDetached()) {
        return;
    }
    std::swap(image, spare);
    if (!image.isNull() && !image.isDetached()) {
        image = QImage();
    }
}

/// Fill ``into`` with ``letterbox`` outside ``target``.
void fill_outside(QImage& into, const PixelRect& target, QRgb letterbox)
{
    const QRgb fill = qPremultiply(letterbox);
    for (int y = 0; y < into.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(into.scanLine(y));
        if (y < target.y || y >= target.y + target.height) {
            std::fill(line, line + into.width(), fill);
        } else {
            std::fill(line, line + target.x, fill);
            std::fill(line + target.x + target.width, line + into.width(), fill);
        }
    }
}

/// Draw ``fit.source`` of ``composite`` at ``fit.target`` of ``into``, and
/// the letterbox around it.
void draw_cut(QImage& into, const QImage& composite, const ViewFit& fit, QRgb letterbox)
{
    const PixelRect& from = fit.source;
    const PixelRect& to = fit.target;
    if (to.x != 0 || to.y != 0 || to.width != into.width() || to.height != into.height()) {
        fill_outside(into, to, letterbox);
    }
    // ``fit_view`` keeps the source inside the composite it sizes, and both
    // are premultiplied ARGB32.
    Q_ASSERT(from.x >= 0 && from.y >= 0 && from.x + from.width <= composite.width()
             && from.y + from.height <= composite.height());
    Q_ASSERT(composite.format() == into.format());
    if (from.width == to.width && from.height == to.height) {
        // The same pixels: copied, never resampled.
        constexpr auto pixel = static_cast<std::ptrdiff_t>(sizeof(QRgb));
        const auto bytes = static_cast<std::size_t>(to.width) * sizeof(QRgb);
        for (int y = 0; y < to.height; ++y) {
            std::memcpy(into.scanLine(to.y + y) + to.x * pixel,
                        composite.constScanLine(from.y + y) + from.x * pixel, bytes);
        }
        return;
    }
    // Scaled up from a composite the size cap kept smaller.
    QPainter painter(&into);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(QRect(to.x, to.y, to.width, to.height), composite,
                      QRect(from.x, from.y, from.width, from.height));
}

/// ``from`` turned ``degrees`` clockwise (90, 180 or 270) into ``into``, which
/// has its size turned with it: the same pixels, never resampled.
void turn_into(QImage& into, const QImage& from, int degrees)
{
    const auto line = static_cast<std::ptrdiff_t>(from.bytesPerLine() / sizeof(QRgb));
    const std::ptrdiff_t last_x = from.width() - 1;
    const std::ptrdiff_t last_line = line * (from.height() - 1);
    // Where the first pixel comes from, and how far on the next one across
    // and the next one down do.
    std::ptrdiff_t first = last_line + last_x;
    std::ptrdiff_t across = -1;
    std::ptrdiff_t down = -line;
    if (degrees == 90) {
        first = last_line;
        across = -line;
        down = 1;
    } else if (degrees == 270) {
        first = last_x;
        across = line;
        down = -1;
    }
    const auto* source = reinterpret_cast<const QRgb*>(from.constBits());
    // In blocks: a whole row across would read a line of memory for each pixel.
    constexpr int block = 32;
    for (int top = 0; top < into.height(); top += block) {
        const int bottom = std::min(top + block, into.height());
        for (int left = 0; left < into.width(); left += block) {
            const int right = std::min(left + block, into.width());
            for (int y = top; y < bottom; ++y) {
                auto* to = reinterpret_cast<QRgb*>(into.scanLine(y));
                const std::ptrdiff_t row = first + y * down;
                for (int x = left; x < right; ++x) {
                    to[x] = source[row + x * across];
                }
            }
        }
    }
}

/// What a soft edge dims each column and row of a destination by, as
/// ``dim`` takes it: in 256ths, rounded. The output has 256 levels a channel,
/// so finer steps would not show.
[[nodiscard]] std::vector<std::uint32_t> weights_of(const std::vector<float>& factors)
{
    std::vector<std::uint32_t> out;
    out.reserve(factors.size());
    for (const float f : factors) {
        out.push_back(static_cast<std::uint32_t>(std::clamp(f, 0.0F, 1.0F) * 256.0F + 0.5F));
    }
    return out;
}

/// ``factors`` as ``apply_blend`` takes them.
[[nodiscard]] BlendWeights blend_weights(const BlendFactors& factors)
{
    BlendWeights out;
    out.columns = weights_of(factors.columns);
    out.rows = weights_of(factors.rows);
    for (std::size_t x = 0; x < out.columns.size(); ++x) {
        if (out.columns[x] < 256) {
            out.soft_columns.push_back(static_cast<int>(x));
        }
    }
    return out;
}

/// ``p`` with every channel multiplied by ``weight`` 256ths, rounded: two
/// channels a multiply. Every channel alike, so a premultiplied pixel stays
/// one.
[[nodiscard]] QRgb dim(QRgb p, std::uint32_t weight) noexcept
{
    const std::uint32_t red_blue = (((p & 0x00ff00ffU) * weight + 0x00800080U) >> 8) & 0x00ff00ffU;
    const std::uint32_t alpha_green = (((p >> 8) & 0x00ff00ffU) * weight + 0x00800080U) & 0xff00ff00U;
    return red_blue | alpha_green;
}

/// Give ``into`` its soft edges inside ``target``: a dimmed row whole, and
/// elsewhere only the dimmed columns.
void apply_blend(QImage& into, const BlendWeights& blend, const PixelRect& target)
{
    if (blend.columns.empty() || blend.rows.empty()) {
        return;
    }
    for (int y = target.y; y < target.y + target.height; ++y) {
        auto* line = reinterpret_cast<QRgb*>(into.scanLine(y));
        const std::uint32_t row = blend.rows[static_cast<std::size_t>(y)];
        if (row < 256) {
            for (int x = target.x; x < target.x + target.width; ++x) {
                const std::uint32_t column = blend.columns[static_cast<std::size_t>(x)];
                line[x] = dim(line[x], (row * column + 128) >> 8);
            }
        } else {
            for (const int x : blend.soft_columns) {
                line[x] = dim(line[x], blend.columns[static_cast<std::size_t>(x)]);
            }
        }
    }
}

/// Whether ``frame``, once it is in, hides every stack under it, whatever the
/// size it is painted at. Only a color fills the bars beside the canvas too. A
/// blank never counts, nor a live source that is let go of when lost.
[[nodiscard]] bool covers_output(const scene::SceneFrame& frame)
{
    return frame.background.type == layout::BackgroundType::Color
           && css_color_or(frame.background.color, Qt::black).alpha() == 255 && !frame.is_blank
           && live_let_go_when_lost(frame).empty();
}

}  // namespace

/// The worker: a thread of its own, the destination shapes' buffers, their
/// scratch, and the retained rasters. Everything here past construction is
/// touched only on its thread.
class ScenePresenter::Compositor {
public:
    Compositor()
    {
        Q_ASSERT(QCoreApplication::instance() != nullptr);
        thread_.setObjectName(QStringLiteral("SeventhSlide compositor"));
        context_ = new QObject();
        context_->moveToThread(&thread_);
        thread_.start();
    }

    ~Compositor()
    {
        QMetaObject::invokeMethod(context_, [this] { delete context_; },
                                  Qt::BlockingQueuedConnection);
        thread_.quit();
        thread_.wait();
    }

    Compositor(const Compositor&) = delete;
    Compositor& operator=(const Compositor&) = delete;

    /// ``job`` on the worker, in order with every other.
    void post(std::function<void()> job)
    {
        QMetaObject::invokeMethod(context_, std::move(job), Qt::QueuedConnection);
    }

    /// ``job`` on the application's thread, from the worker. Posted to the
    /// application, which outlives every presenter, so it runs even if this
    /// one has gone.
    void hand_back(std::function<void()> job)
    {
        QMetaObject::invokeMethod(QCoreApplication::instance(), std::move(job),
                                  Qt::QueuedConnection);
    }

    QImage wait_for(std::function<QImage()> job)
    {
        QImage out;
        QMetaObject::invokeMethod(context_, [&] { out = job(); }, Qt::BlockingQueuedConnection);
        return out;
    }

    /// The picture ``snap`` shows at ``size`` over ``letterbox``; with
    /// ``apart``, its video apart if it can be. Worker only.
    PresentedLayers layers(const Snapshot& snap, QSize size, QRgb letterbox, bool apart)
    {
        forget_unused_cuts(snap, nullptr);
        Surface& surface = surface_for(snap, size, letterbox);
        const QImage* video = apart ? video_layer_of(presentation(snap, surface), size.width(),
                                                     size.height(), resources(snap))
                                    : nullptr;
        paint(snap, surface, video);
        if (video == nullptr || surface.target.isEmpty()) {
            return {.image = surface.image};
        }
        return {surface.image, *video, surface.target, surface.source};
    }

    /// The picture ``snap`` shows for the part ``part``. Worker only.
    QImage cut(const Snapshot& snap, const PresenterCut& part)
    {
        forget_unused_cuts(snap, &part);
        auto it = std::ranges::find(cuts_, part, &CutSurface::cut);
        if (it == cuts_.end()) {
            cuts_.push_back(CutSurface{});
            it = std::prev(cuts_.end());
            it->cut = part;
            it->blend = blend_weights(blend_factors(part.view, part.fit));
            parts_held_.store(cuts_.size(), std::memory_order_relaxed);
        }
        if (it->revision == snap.revision) {
            return it->image;  // another destination already cut this one
        }
        const Surface& composite = paint(
            snap, surface_for(snap, QSize(part.fit.composite_width, part.fit.composite_height),
                              part.letterbox));
        free_to_paint(it->image, it->spare);
        const auto sized = [](QImage& image, QSize size) {
            if (image.size() != size) {
                image = QImage(size, QImage::Format_ARGB32_Premultiplied);
            }
        };
        const QSize size(part.fit.dest_width, part.fit.dest_height);
        const bool turned = part.view.rotation != 0;
        // The composite is read in place, never copied: a copy kept would
        // make its next paint use the spare.
        const QImage* upright = &composite.image;
        if (!part.view.upright().whole()) {
            QImage& drawn = turned ? it->upright : it->image;
            sized(drawn, size);
            draw_cut(drawn, composite.image, part.fit, part.letterbox);
            apply_blend(drawn, it->blend, part.fit.target);
            upright = &drawn;
        }
        if (turned) {
            sized(it->image, part.view.on_side() ? size.transposed() : size);
            turn_into(it->image, *upright, part.view.rotation);
        }
        it->revision = snap.revision;
        return it->image;
    }

    /// Any thread.
    [[nodiscard]] std::uint64_t composites_painted() const noexcept
    {
        return composites_painted_.load(std::memory_order_relaxed);
    }

    /// Any thread.
    [[nodiscard]] std::size_t parts_held() const noexcept
    {
        return parts_held_.load(std::memory_order_relaxed);
    }

    /// Paint ``was`` (stack ``was.key`` as it stood) into every shape's
    /// carried picture for change ``generation``, the outgoing side of a
    /// change that came during another. Worker only.
    void carry(const LayerSnap& was, std::uint64_t generation, const Snapshot& res_snap)
    {
        const PaintContext res = resources(res_snap);
        for (Surface& surface : surfaces_) {
            if (surface.revision == 0) {
                continue;
            }
            const LayerPresentation now = layer_of(was, surface);
            QImage picture(surface.size, QImage::Format_ARGB32_Premultiplied);
            picture.fill(Qt::transparent);
            QPainter painter(&picture);
            painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing
                                   | QPainter::SmoothPixmapTransform);
            const CanvasFit fit = fit_canvas(was.current->canvas_width, was.current->canvas_height,
                                             surface.size.width(), surface.size.height());
            paint_layer_content(painter, now, fit,
                                QRectF(0, 0, surface.size.width(), surface.size.height()), res);
            painter.end();
            surface.changes[was.key] = {.generation = generation, .carried = std::move(picture)};
        }
    }

private:
    /// The shape's buffers, with the shapes no seated destination asks for
    /// given back. The reference lasts until the next call.
    Surface& surface_for(const Snapshot& snap, QSize size, QRgb letterbox)
    {
        if (snap.seated) {
            forget_unused(snap.shapes, size, letterbox);
        }
        auto it = std::find_if(surfaces_.begin(), surfaces_.end(), [&](const Surface& s) {
            return s.size == size && s.letterbox == letterbox;
        });
        if (it == surfaces_.end()) {
            surfaces_.push_back(Surface{});
            it = std::prev(surfaces_.end());
            it->size = size;
            it->letterbox = letterbox;
        }
        return *it;
    }

    /// ``surface`` as ``snap`` shows, painted unless it already is; with a
    /// hole for ``video``, one of ``snap``'s, when there is one.
    const Surface& paint(const Snapshot& snap, Surface& surface, const QImage* video = nullptr)
    {
        const std::uint64_t revision = video != nullptr ? snap.still_revision : snap.revision;
        const QSize video_size = video != nullptr ? video->size() : QSize();
        if (surface.revision == revision && surface.video_size == video_size) {
            return surface;  // painted for another destination, or another picture of the video
        }
        drop_stale(surface, snap);
        free_to_paint(surface.image, surface.spare);

        VideoLayer hole{.picture = video};
        PaintContext res = resources(snap);
        res.video_layer = &hole;
        render_scene_presentation_into(surface.image, presentation(snap, surface),
                                       surface.size.width(), surface.size.height(),
                                       QColor::fromRgba(surface.letterbox), res);
        composites_painted_.fetch_add(1, std::memory_order_relaxed);
        surface.revision = revision;
        surface.video_size = video_size;
        surface.target = hole.target;
        surface.source = hole.source;
        return surface;
    }

    /// ``snap`` as the compositor paints it at ``surface``.
    [[nodiscard]] static ScenePresentation presentation(const Snapshot& snap, Surface& surface)
    {
        ScenePresentation pres;
        for (std::size_t i = 0; i < snap.layers.size(); ++i) {
            const LayerPresentation one = layer_of(snap.layers[i], surface);
            if (i + 1 == snap.layers.size()) {
                static_cast<LayerPresentation&>(pres) = one;
            } else {
                pres.below.push_back(one);
            }
        }
        return pres;
    }

    [[nodiscard]] PaintContext resources(const Snapshot& snap)
    {
        PaintContext res;
        res.cache = snap.cache.get();
        res.source_frames = snap.source_frames.empty() ? nullptr : &snap.source_frames;
        res.faces = snap.faces;
        res.rasters = &rasters_;
        res.effects = &effects_;
        return res;
    }

    /// ``snap`` as the compositor paints it at ``surface``: with that
    /// shape's scratch and carried picture for its change.
    [[nodiscard]] static LayerPresentation layer_of(const LayerSnap& snap, Surface& surface)
    {
        LayerPresentation one;
        one.current = snap.current.get();
        one.outgoing = snap.outgoing.get();
        one.content_progress = snap.content_progress;
        one.background_outgoing = snap.background_outgoing ? &*snap.background_outgoing : nullptr;
        one.background_outgoing_live = snap.background_outgoing_live;
        one.background_progress = snap.background_progress;
        one.hides_below = snap.hides_below;
        one.content_type = snap.content_type;
        one.background_type = snap.background_type;
        one.elapsed_ms = snap.elapsed_ms;
        one.scrolls = &snap.scrolls;
        one.outgoing_scrolls = &snap.outgoing_scrolls;
        if (one.outgoing != nullptr) {
            Change& change = surface.changes[snap.key];
            if (change.generation != snap.generation) {
                change = {.generation = snap.generation};
            }
            if (change.reworded != snap.reworded) {
                change.reworded = snap.reworded;
                change.scratch = {};
            }
            one.fade_layers = &change.scratch;
            one.outgoing_picture = &change.carried;
        }
        return one;
    }

    /// Give back scratch and carried pictures for changes that are over.
    static void drop_stale(Surface& surface, const Snapshot& snap)
    {
        std::erase_if(surface.changes, [&snap](const auto& entry) {
            return std::ranges::none_of(snap.layers, [&entry](const LayerSnap& l) {
                return l.key == entry.first && l.outgoing && l.generation == entry.second.generation;
            });
        });
    }

    /// Give back the parts no seated destination asks for (but ``keep``),
    /// whether or not a part is being cut now: a destination that goes back
    /// to the whole output leaves its part behind otherwise.
    void forget_unused_cuts(const Snapshot& snap, const PresenterCut* keep)
    {
        if (!snap.seated) {
            return;
        }
        std::erase_if(cuts_, [&](const CutSurface& s) {
            return !(keep != nullptr && s.cut == *keep)
                   && std::find(snap.cuts.begin(), snap.cuts.end(), s.cut) == snap.cuts.end();
        });
        parts_held_.store(cuts_.size(), std::memory_order_relaxed);
    }

    /// Give back the buffers of the shapes no seated destination asks for
    /// (but the one being composited).
    void forget_unused(const std::vector<std::pair<QSize, QRgb>>& in_use, QSize size,
                       QRgb letterbox)
    {
        std::erase_if(surfaces_, [&](const Surface& s) {
            return !(s.size == size && s.letterbox == letterbox)
                   && std::find(in_use.begin(), in_use.end(), std::pair{s.size, s.letterbox})
                          == in_use.end();
        });
    }

    QThread thread_;
    QObject* context_ = nullptr;
    std::vector<Surface> surfaces_;
    std::vector<CutSurface> cuts_;
    std::atomic<std::uint64_t> composites_painted_{0};
    std::atomic<std::size_t> parts_held_{0};
    /// Shared by every destination of this output: a window and a sink of the
    /// same size reuse each other's rasters.
    ElementRasterCache rasters_;
    /// Shared the same way.
    EffectsCache effects_;
};

ScenePresenter::ScenePresenter()
    : compositor_(std::make_unique<Compositor>())
{
}

ScenePresenter::~ScenePresenter() = default;

ScenePresenter::LayerSnap ScenePresenter::snap_layer(const Layer& layer) const
{
    LayerSnap snap;
    snap.key = layer.key;
    snap.generation = layer.generation;
    snap.reworded = layer.reworded;
    snap.current = layer.content.current();
    snap.content_type = snap.current ? snap.current->content_transition.type
                                     : model::TransitionType::Fade;
    snap.background_type = layer.background.last_spec().type;
    for (const auto& scrolling : layer.scrolls) {
        snap.scrolls[scrolling.id] = layer.scroll_ms - scrolling.began;
    }
    if (layer.content.is_fading()) {
        snap.outgoing = layer.content.outgoing();
        snap.content_progress = layer.content.progress();
        snap.elapsed_ms = layer.elapsed_ms;
        for (const auto& scrolling : layer.outgoing_scrolls) {
            snap.outgoing_scrolls[scrolling.id] = layer.scroll_ms - scrolling.began;
        }
        // A slide that moves would carry an object a blank leaves up off and
        // back in: it fades instead.
        const auto keeps = [](const scene::SceneFrame& frame) {
            return frame.is_blank && !frame.objects.empty();
        };
        if (model::transition_moves(snap.content_type)
            && (keeps(*snap.outgoing) || keeps(*snap.current))) {
            snap.content_type = model::TransitionType::Fade;
        }
    }
    if (layer.background.is_fading()) {
        snap.background_outgoing = layer.background.outgoing();
        snap.background_outgoing_live = layer.background_outgoing_live;
        snap.background_progress = layer.background.progress();
        snap.hides_below = layer.hides_below;
    }
    return snap;
}

std::shared_ptr<const ScenePresenter::Snapshot> ScenePresenter::snapshot() const
{
    auto snap = std::make_shared<Snapshot>();
    snap->revision = revision_;
    snap->still_revision = still_revision_;
    snap->layers.reserve(layers_.size());
    for (const Layer& layer : layers_) {
        snap->layers.push_back(snap_layer(layer));
    }
    snap->source_frames = source_frames_;
    snap->cache = cache_;
    snap->faces = font_faces_;
    for (const auto& weak : seats_) {
        if (const auto seat = weak.lock()) {
            snap->seated = true;
            if (seat->shape_) {
                snap->shapes.push_back(*seat->shape_);
            }
            if (seat->cut_) {
                snap->cuts.push_back(*seat->cut_);
            }
        }
    }
    return snap;
}

bool ScenePresenter::is_fading() const noexcept
{
    return std::any_of(layers_.begin(), layers_.end(),
                       [](const Layer& layer) { return layer.fading(); });
}

bool ScenePresenter::is_moving() const
{
    return is_fading() || !scrolling_layers().empty();
}

std::vector<ScenePresenter::Scrolling> ScenePresenter::scrolls_of(const scene::SceneFrame& frame,
                                                                  const Layer& layer)
{
    std::vector<Scrolling> out;
    const auto add = [&](const layout::OverlayBox& box, double wait_ms) {
        if (!box.scroll.on || !box.layout) {
            return;
        }
        Scrolling one{.id = box.id, .box = box, .began = layer.scroll_ms + wait_ms};
        one.box.id.clear();
        one.box.z = 0;
        if (const auto it = std::ranges::find(layer.scrolls, one.box, &Scrolling::box);
            it != layer.scrolls.end()) {
            one.began = it->began;
        }
        out.push_back(std::move(one));
    };
    for (const auto& box : frame.overlay.boxes) {
        add(box, 0.0);
    }
    for (const auto& object : frame.objects) {
        if (object.text) {
            // One still to build in sets off as it does.
            const bool enters = layer.content.is_fading() && !object.builds.empty()
                                && object.builds.front().kind() == canvas::AnimationKind::Entrance;
            add(*object.text,
                enters ? std::max(0.0, object.builds.front().start_ms - layer.elapsed_ms) : 0.0);
        }
    }
    return out;
}

std::vector<std::size_t> ScenePresenter::scrolling_layers() const
{
    std::vector<std::size_t> out;
    for (std::size_t i = layers_.size(); i-- > 0;) {
        const Layer& layer = layers_[i];
        const scene::SceneFrame& frame = *layer.content.current();
        const auto goes_on = [&](const Scrolling& one) {
            return !layout::scroll_over(one.box, *one.box.layout, layer.scroll_ms - one.began);
        };
        if (!frame.is_frozen
            && (std::ranges::any_of(layer.scrolls, goes_on)
                || (layer.content.is_fading()
                    && std::ranges::any_of(layer.outgoing_scrolls, goes_on)))) {
            out.push_back(i);
        }
        if (!layer.fading() && covers_output(frame)) {
            break;
        }
    }
    return out;
}

std::vector<std::pair<std::string, scene::SharedSceneFrame>> ScenePresenter::split_layers(
    const scene::SharedSceneFrame& frame)
{
    // A frame without stack ids (a preview, a test) keys its stacks by place.
    const auto key_of = [](const scene::SceneFrame& f, const std::string& place) {
        return f.stack_id.empty() ? place : f.stack_id;
    };
    std::vector<std::pair<std::string, scene::SharedSceneFrame>> out;
    out.reserve(frame->stacked_below.size() + 1);
    for (std::size_t i = 0; i < frame->stacked_below.size(); ++i) {
        const auto& below = frame->stacked_below[i];
        out.emplace_back(key_of(*below, "below:" + std::to_string(i)), below);
    }
    // Nothing is copied. The top stack's layer is the whole frame, which
    // carries the stacks below too: a layer paints and compares only what is
    // its own, and those are the layers before it here.
    out.emplace_back(key_of(*frame, "top"), frame);
    return out;
}

std::shared_ptr<PresenterSeat> ScenePresenter::seat(std::chrono::nanoseconds period,
                                                    PresenterSeat::Role role)
{
    std::erase_if(seats_, [](const auto& seat) { return seat.expired(); });
    auto handle = std::make_shared<PresenterSeat>(this, period, role);
    seats_.push_back(handle);
    return handle;
}

std::chrono::nanoseconds ScenePresenter::grid() const
{
    std::optional<std::chrono::nanoseconds> destinations;
    std::optional<std::chrono::nanoseconds> previews;
    for (const auto& weak : seats_) {
        if (const auto seat = weak.lock()) {
            auto& fastest =
                seat->role_ == PresenterSeat::Role::Destination ? destinations : previews;
            fastest = fastest ? std::min(*fastest, seat->period_) : seat->period_;
        }
    }
    if (!destinations) {
        return previews.value_or(frame_period(k_default_frame_rate));
    }
    // Halved for a preview, a slow destination's beat is still in it.
    constexpr std::chrono::milliseconds k_choppy{45};
    auto step = *destinations;
    while (previews && step > *previews && step > k_choppy) {
        step /= 2;
    }
    return step;
}

std::shared_ptr<void> ScenePresenter::watch(std::function<void()> changed)
{
    auto handle = std::make_shared<std::function<void()>>(std::move(changed));
    watchers_.push_back(handle);
    return handle;
}

void ScenePresenter::bump(Moved moved)
{
    ++revision_;
    const auto now = std::chrono::steady_clock::now();
    if (moved == Moved::Anything || now >= clock_due_) {
        still_revision_ = revision_;
        const auto in = whole_ ? next_clock_change_ms(*whole_, QDateTime::currentDateTime())
                               : std::nullopt;
        clock_due_ = in ? now + std::chrono::milliseconds(*in)
                        : std::chrono::steady_clock::time_point::max();
    }
    std::erase_if(watchers_, [](const auto& watcher) { return watcher.expired(); });
    // By place, and each held while it is called: one may watch or let go.
    for (std::size_t i = 0; i < watchers_.size(); ++i) {
        if (const auto changed = watchers_[i].lock()) {
            (*changed)();
        }
    }
}

bool ScenePresenter::present(scene::SharedSceneFrame frame)
{
    whole_ = frame;
    const bool was_moving = is_moving();
    // Each stack changes by its own transition; a stack that comes or goes
    // cuts.
    std::vector<Layer> previous = std::move(layers_);
    std::vector<bool> kept(previous.size(), false);
    layers_.clear();
    bool changed = false;
    for (auto& [key, layer_frame] : split_layers(frame)) {
        auto it = std::ranges::find(previous, key, &Layer::key);
        Layer layer;
        if (it != previous.end() && !kept[static_cast<std::size_t>(it - previous.begin())]) {
            kept[static_cast<std::size_t>(it - previous.begin())] = true;
            layer = std::move(*it);
            // Over or under another than it was.
            changed = changed || std::cmp_not_equal(it - previous.begin(), layers_.size());
        } else {
            layer.key = key;
            changed = true;
        }
        // What the stack shows now, for a change that comes while it is still
        // changing.
        const bool was_fading = layer.content.is_fading();
        const LayerSnap was = snap_layer(layer);

        const FadePresentAction content_action = layer.content.present(layer_frame);
        if (content_action == FadePresentAction::StartFade) {
            layer.generation = next_generation_++;
            if (was_fading) {
                // Fade from the picture as it stands, rather than jump to the
                // frame that was coming in: the worker paints it, in order,
                // before anything of the new change.
                auto res = snapshot();
                compositor_->post([compositor = compositor_.get(), was,
                                   generation = layer.generation,
                                   res] { compositor->carry(was, generation, *res); });
            }
            layer.elapsed_ms = 0.0;
            layer.content_clock.start(layer.content.duration_ms());
        }
        if (content_action == FadePresentAction::Reword) {
            layer.reworded = next_generation_++;
            layer.scrolls = scrolls_of(*layer_frame, layer);
        } else if (content_action != FadePresentAction::Noop) {
            layer.outgoing_scrolls =
                std::exchange(layer.scrolls, scrolls_of(*layer_frame, layer));
        }
        // One a blank takes, or gives back, changes as the content does.
        const bool blanking =
            was.current && was.current->is_blank != layer_frame->is_blank
            && (layer_frame->is_blank ? layer_frame : was.current)->background_blanks;
        const FadePresentAction bg_action = layer.background.present(
            layer_frame->background,
            blanking ? layer_frame->content_transition : layer_frame->background_transition);
        if (bg_action == FadePresentAction::StartFade) {
            layer.background_outgoing_live =
                was.current ? live_let_go_when_lost(*was.current) : std::string_view{};
            // Nothing was under it while a blank had it: what is now, it covers.
            layer.hides_below = was.current && was.current->is_blank
                && was.current->background_blanks && it == previous.begin();
            // One that turned back has as long to go as it had come.
            layer.background_clock.start(
                layer.background.last_spec().duration_ms,
                layer.background.progress() > 0.0 ? 1.0 - layer.background_clock.reached : 0.0);
        }
        changed = changed || content_action != FadePresentAction::Noop
                  || bg_action != FadePresentAction::Noop;
        layers_.push_back(std::move(layer));
    }
    // A stack that went: the picture changed (its scratch goes with the
    // worker's next composite).
    changed = changed || std::find(kept.begin(), kept.end(), false) != kept.end();

    if (!was_moving && is_moving()) {
        // Words set off, or go on after a freeze or from under a slide: the
        // destinations asleep are woken for them.
        scroll_beat_ = beat_of(std::chrono::steady_clock::now(), grid());
        changed = true;
    }

    // Thawing shows the sources as they are now.
    const bool sources_moved = take_source_frames();
    // A clock's text is only known at paint time: the session re-presents an
    // otherwise identical frame every second to drive it.
    if (!changed && !sources_moved && !scene_frame_has_clock(*whole_)) {
        return false;
    }
    bump();
    return true;
}

void ScenePresenter::advance()
{
    const auto scrolling = scrolling_layers();
    if (!is_fading() && scrolling.empty()) {
        return;
    }
    bool moved = false;
    const auto step = grid();
    if (const auto beat = beat_of(std::chrono::steady_clock::now(), step); beat > scroll_beat_) {
        const std::chrono::duration<double, std::milli> on = beat - scroll_beat_;
        for (const std::size_t i : scrolling) {
            layers_[i].scroll_ms += on.count();
            moved = true;
        }
        scroll_beat_ = beat;
    }
    for (Layer& layer : layers_) {
        if (layer.content.is_fading() && layer.content_clock.running) {
            // The change's clock: its transition over the first part, the
            // builds to its end.
            const double fraction = layer.content_clock.fraction(step);
            const double elapsed = fraction * layer.content_clock.duration_ms;
            if (fraction >= 1.0) {
                layer.content.finish();
                moved = true;
            } else {
                const auto& transition = layer.content.current()->content_transition;
                const int slide_ms = transition.length_ms();
                const double slide =
                    slide_ms > 0
                        ? model::eased(transition.easing, std::min(1.0, elapsed / slide_ms))
                        : 1.0;
                if (slide != layer.content.progress() || elapsed != layer.elapsed_ms) {
                    layer.content.hold_progress(slide);
                    moved = true;
                }
            }
            layer.elapsed_ms = elapsed;
        }
        if (layer.background.is_fading() && layer.background_clock.running) {
            const double next = model::eased(layer.background.last_spec().easing,
                                             layer.background_clock.fraction(step));
            if (next != layer.background.progress()) {
                layer.background.set_progress(next);
                moved = true;
            }
        }
    }
    if (moved) {
        take_source_frames();
        bump();
    }
}

void ScenePresenter::settle()
{
    const bool was_fading = is_fading();
    for (Layer& layer : layers_) {
        layer.content.finish();
        layer.background.finish();
    }
    if (was_fading) {
        take_source_frames();
        bump();  // once settled, so a watcher finds it so
    }
}

std::uint64_t ScenePresenter::composites_painted_for_test() const noexcept
{
    return compositor_->composites_painted();
}

std::size_t ScenePresenter::parts_held_for_test() const noexcept
{
    return compositor_->parts_held();
}

void ScenePresenter::set_fade_progress_for_test(double t)
{
    for (Layer& layer : layers_) {
        layer.content_clock.stop();
        layer.background_clock.stop();
        // ``t`` of the whole change: the transition's part as it is (not
        // eased), and the builds by the time that is.
        layer.elapsed_ms = t * layer.content_clock.duration_ms;
        if (t >= 1.0) {
            layer.content.set_progress(1.0);
        } else {
            const int slide_ms = layer.content.current()->content_transition.length_ms();
            layer.content.hold_progress(
                slide_ms > 0 ? std::min(1.0, layer.elapsed_ms / slide_ms) : 1.0);
        }
        layer.background.set_progress(t);
        layer.background_clock.reached = t;
    }
    take_source_frames();
    bump();
}

void ScenePresenter::scroll_for_test(double ms)
{
    for (const std::size_t i : scrolling_layers()) {
        layers_[i].scroll_ms += ms;
    }
    bump();
}

std::optional<PresenterCut> ScenePresenter::cut_for(QSize size, QRgb letterbox,
                                                    const OutputView& view) const
{
    PresenterCut cut;
    cut.view = as_drawn(view);
    if (!whole_ || cut.view.whole()) {
        return std::nullopt;
    }
    // The canvas the worker paints this snapshot at: the top stack's frame,
    // which is the whole frame.
    const QSize upright = cut.view.on_side() ? size.transposed() : size;
    if (cut.view.upright().whole()) {
        // Only turned: the composite a destination that size upright shows.
        const PixelRect all{0, 0, upright.width(), upright.height()};
        cut.fit = {.canvas_width = whole_->canvas_width,
                   .canvas_height = whole_->canvas_height,
                   .dest_width = all.width,
                   .dest_height = all.height,
                   .composite_width = all.width,
                   .composite_height = all.height,
                   .source = all,
                   .target = all};
    } else {
        cut.fit = fit_view(whole_->canvas_width, whole_->canvas_height, cut.view.region,
                           upright.width(), upright.height());
    }
    cut.letterbox = letterbox;
    return cut;
}

QImage ScenePresenter::surface(QSize size, const QColor& letterbox, const OutputView& view)
{
    const QRgb key = letterbox.rgba();
    auto cut = cut_for(size, key, view);
    auto snap = snapshot();
    return compositor_->wait_for(
        [compositor = compositor_.get(), snap, size, key, cut = std::move(cut)] {
            return cut ? compositor->cut(*snap, *cut)
                       : compositor->layers(*snap, size, key, false).image;
        });
}

void ScenePresenter::request(PresenterSeat& seat, QSize size, const QColor& letterbox,
                             const OutputView& view, QObject* context,
                             std::function<void(QImage)> done)
{
    request_layers(seat, size, letterbox, view, false, context,
                   [done = std::move(done)](PresentedLayers shown) { done(std::move(shown.image)); });
}

void ScenePresenter::request_layers(PresenterSeat& seat, QSize size, const QColor& letterbox,
                                    const OutputView& view, bool draws_video, QObject* context,
                                    std::function<void(PresentedLayers)> done)
{
    Q_ASSERT(seat.owner_ == this);
    const QRgb key = letterbox.rgba();
    auto cut = cut_for(size, key, view);
    // Kept composited for it: for a part, the whole canvas's composite it is
    // cut from.
    seat.shape_ = std::pair{
        cut ? QSize(cut->fit.composite_width, cut->fit.composite_height) : size, key};
    seat.cut_ = cut;
    seat.draws_video_ = draws_video && !cut;
    // One composite for all who ask for the shape, never one of each kind.
    const bool apart = std::none_of(seats_.begin(), seats_.end(), [&seat](const auto& weak) {
        const auto other = weak.lock();
        return other && other->shape_ == seat.shape_ && !other->draws_video_;
    });
    auto snap = snapshot();
    QPointer<QObject> guard(context);
    compositor_->post([compositor = compositor_.get(), snap, size, key, cut = std::move(cut),
                       apart, guard, done = std::move(done)]() mutable {
        PresentedLayers picture =
            cut ? PresentedLayers{.image = compositor->cut(*snap, *cut)}
                : compositor->layers(*snap, size, key, apart);
        // Back on the application's thread, which ``context`` lives on, and
        // asked there whether it has gone. Posted to ``context`` from here,
        // it could go between the asking and the posting.
        compositor->hand_back(
            [guard, done = std::move(done), picture = std::move(picture)]() mutable {
                if (!guard.isNull()) {
                    done(std::move(picture));
                }
            });
    });
}

void ScenePresenter::share_image_cache(std::shared_ptr<BackgroundImageCache> cache)
{
    if (cache && cache != cache_) {
        cache_ = std::move(cache);
        bump();
    }
}

void ScenePresenter::note_media(std::set<std::string>& urls) const
{
    for (const Layer& layer : layers_) {
        for (const auto& frame : {layer.content.current(), layer.content.outgoing()}) {
            if (frame) {
                scene::note_frame_media(*frame, urls);
            }
        }
        if (const auto& leaving = layer.background.outgoing()) {
            urls.insert(leaving->image);
        }
    }
}

void ScenePresenter::set_source_frames(const SourceFrames& frames)
{
    // Kept while frozen, and shown when the output thaws (``present``): a
    // source that changed during the freeze and then stood still would draw
    // nothing new to show it by.
    latest_source_frames_ = frames;
    // A clock's time that has come is shown, whether or not these are.
    if (take_source_frames() || std::chrono::steady_clock::now() >= clock_due_) {
        bump(Moved::Picture);
    }
}

bool ScenePresenter::take_source_frames()
{
    // A frozen layer (a stack's freeze, or the output's, which freezes every
    // layer) holds the pictures of the sources it shows; every other source is
    // painted as it is now. So a frozen lower third over a playing video holds
    // itself, not the video under it.
    std::vector<std::string> shown;
    std::vector<std::string> held;
    bool covered = false;
    for (auto layer = layers_.rbegin(); layer != layers_.rend(); ++layer) {
        const scene::SceneFrame& frame = *layer->content.current();
        for (auto& source : layer_sources_of(frame)) {
            if (frame.is_frozen) {
                held.push_back(std::move(source));
            } else if (!covered) {
                shown.push_back(std::move(source));
            }
        }
        covered = covered || (!layer->fading() && covers_output(frame));
    }
    SourceFrames next = latest_source_frames_;
    // The top stack's is the one background whose video plays, with the one
    // it changes from.
    if (!layers_.empty()) {
        const Layer& top = layers_.back();
        const scene::SceneFrame& frame = *top.content.current();
        const auto& leaving = top.background.outgoing();
        if (frame.is_frozen) {
            // One a blank took is held too: it is there when the blank ends.
            for (const auto* bg : {&frame.background, leaving ? &*leaving : nullptr}) {
                if (bg != nullptr && !bg->video.empty()) {
                    held.push_back(scene::background_video_key(bg->video));
                }
            }
        } else {
            for (const auto& source : {background_source_of(frame.background),
                                       leaving ? background_source_of(*leaving) : ""}) {
                if (source.empty()) {
                    continue;
                }
                shown.push_back(source);
                const QImage* had = source_image(&source_frames_, source);
                if (had != nullptr && source_image(&next, source) == nullptr) {
                    next[source].image = *had;
                }
            }
        }
    }
    for (const auto& source : held) {
        if (const auto had = source_frames_.find(source); had != source_frames_.end()) {
            next.insert_or_assign(source, had->second);
        } else {
            next.erase(source);
        }
    }
    if (!layers_.empty()) {
        // One coming shows the last of the one before it until its first.
        const auto playing =
            next.find(background_source_of(layers_.back().content.current()->background));
        if (playing != next.end() && playing->second.image.isNull()) {
            playing->second.image = background_picture_;
        }
        background_picture_ = playing != next.end() ? playing->second.image : QImage();
    }
    // Only the sources this output shows moving decide whether its picture
    // moved: every output is handed every source, and one ticking on one
    // output, or under a slide that covers it, must not make the others, or
    // this one, re-composite. A covered one's picture is taken all the same:
    // whatever uncovers it is a change, which paints it.
    bool moved = false;
    for (const auto& source : shown) {
        moved = moved || source_shown_key(source_frames_, source) != source_shown_key(next, source);
    }
    source_frames_ = std::move(next);
    return moved;
}

}  // namespace seventhslide::render
