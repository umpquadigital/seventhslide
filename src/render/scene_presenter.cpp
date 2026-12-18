#include <seventhslide/render/scene_presenter.hpp>

#include <seventhslide/model/transition.hpp>
#include <seventhslide/render/live_painter.hpp>
#include <seventhslide/render/text_painter.hpp>

#include <QElapsedTimer>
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
#include <mutex>
#include <utility>

namespace seventhslide::render {

void ScenePresenter::FadeClock::start(int ms)
{
    duration_ms = ms;
    running = ms > 0;
    timer.start();
}

double ScenePresenter::FadeClock::fraction() const
{
    if (!running || duration_ms <= 0) {
        return 1.0;
    }
    // Quantise to the fade grid. Two destinations ticking a few milliseconds
    // apart land on the same step and so agree on progress, which is what lets
    // them share one composited surface.
    const qint64 elapsed = timer.elapsed();
    if (elapsed >= duration_ms) {
        return 1.0;  // land exactly on time rather than a step late
    }
    const qint64 stepped = (elapsed / k_fade_step_ms) * k_fade_step_ms;
    return static_cast<double>(stepped) / static_cast<double>(duration_ms);
}

// ---- what the worker paints from -------------------------------------------

struct ScenePresenter::LayerSnap {
    std::string key;
    std::uint64_t generation = 0;
    /// Kept alive here: the worker paints them after the window's thread has
    /// moved on.
    scene::SharedSceneFrame current;
    scene::SharedSceneFrame outgoing;
    std::optional<scene::SceneBackground> background;
    std::optional<scene::SceneBackground> background_outgoing;
    std::string background_outgoing_live;
    double content_progress = 1.0;
    double background_progress = 1.0;
    /// How far into the change: what each object's build plays by.
    double elapsed_ms = 0.0;
    model::TransitionType content_type = model::TransitionType::Fade;
    model::TransitionType background_type = model::TransitionType::Fade;
};

struct ScenePresenter::Snapshot {
    std::uint64_t revision = 0;
    bool fading = false;
    /// Back to front; the last is the top stack.
    std::vector<LayerSnap> layers;
    QImage background_video_frame;
    SourceFrames source_frames;
    /// Held, so a cache replaced meanwhile (``share_image_cache``) lasts
    /// until the paint that uses it is done.
    std::shared_ptr<BackgroundImageCache> cache;
    const layout::QtFontFaces* faces = nullptr;
    /// The shapes the seated destinations ask for, and the parts; none while
    /// nothing is seated.
    std::optional<std::vector<std::pair<QSize, QRgb>>> in_use;
    std::optional<std::vector<PresenterCut>> cuts_in_use;
};

namespace {

/// What one frame of a transition costs at one destination size.
///
/// Tracked per size because destinations on one output need not be the same
/// size, and the transition decision answers for the dearest of them; the
/// letterbox makes no difference worth telling apart. Kept apart from the
/// shapes' buffers, which go when no destination asks for them: a
/// destination whose letterbox changes (NDI's alpha switched) keeps what its
/// size was learned to cost.
///
/// ``fade_ms`` is the cheapest *transition* frame seen at this size. A fade
/// frame reuses the cached runs of each side's content (SceneFadeLayers), so
/// it costs far less than a settled one. The first frame of each transition
/// builds those caches and is discarded. Cheapest rather than latest, so a
/// passing load spike cannot turn transitions off.
struct FadeCost {
    QSize size;
    double fade_ms = 0.0;
};

/// One destination shape's composited pixels.
struct Surface {
    QSize size;
    QRgb letterbox = 0;
    std::uint64_t revision = 0;
    bool valid = false;
    QImage image;
    /// Painted into instead of ``image`` while a destination still holds that
    /// one (a window's texture keeps its image until it is replaced). Without
    /// it, the next composite would copy the whole held buffer before painting
    /// over it; with it, the two alternate (``free_to_paint``). Allocated only
    /// once a destination actually holds on.
    QImage spare;
    /// Transition frames painted here since the scratch was last rebuilt.
    int fade_samples = 0;
    /// Cutting the parts destinations show from this composite: what it has
    /// cost so far this frame, and over the last. A frame of a transition
    /// costs the composite and its cuts (``note_fade_render``), and the cuts
    /// come after the composite, so it is noted with the last frame's.
    double cuts_ms = 0.0;
    double last_cuts_ms = 0.0;
    /// Cross-fade scratch, one per stack mid-transition, by the stack's key,
    /// with the change it was made for. Held only while a transition runs: at
    /// most ``k_fade_run_pictures`` pictures each, around 33 MB apiece at 4K.
    std::map<std::string, std::pair<std::uint64_t, SceneFadeLayers>> layers;
    /// A change that came during another: each such stack's content as it
    /// stood then, at this shape, with the change it is the outgoing side of.
    std::map<std::string, std::pair<std::uint64_t, QImage>> carried;
};

/// A part's soft edges as they are applied (``blend_weights``): each column's
/// and row's weight in 256ths, and the columns inside the target that dim.
/// All empty without any.
struct BlendWeights {
    std::vector<std::uint32_t> columns;
    std::vector<std::uint32_t> rows;
    std::vector<int> soft_columns;
};

/// One destination's part of the output, cut from a composite of the whole
/// canvas.
struct CutSurface {
    PresenterCut cut;
    std::uint64_t revision = 0;
    bool valid = false;
    /// As ``Surface::image`` and ``Surface::spare``.
    QImage image;
    QImage spare;
    /// Its soft edges (``blend_weights``); empty without any.
    BlendWeights blend;
};

/// While nothing is seated, at most this many destination shapes (and as
/// many parts) are kept; the least recently composited is evicted. Real
/// outputs have one to three, and the operator's preview one more. A shape a
/// seated destination asks for is never evicted.
constexpr std::size_t k_max_surfaces = 4;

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
    const int width = into.width();
    const int left = std::clamp(target.x, 0, width);
    const int right = std::clamp(target.x + target.width, left, width);
    for (int y = 0; y < into.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(into.scanLine(y));
        if (y < target.y || y >= target.y + target.height) {
            std::fill(line, line + width, fill);
        } else {
            std::fill(line, line + left, fill);
            std::fill(line + right, line + width, fill);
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

/// ``factors`` as ``apply_blend`` takes them, for a part drawn at ``target``.
[[nodiscard]] BlendWeights blend_weights(const BlendFactors& factors, const PixelRect& target)
{
    BlendWeights out;
    if (factors.columns.empty() || factors.rows.empty()) {
        return out;
    }
    out.columns = weights_of(factors.columns);
    out.rows = weights_of(factors.rows);
    const int end = std::min(target.x + target.width, static_cast<int>(out.columns.size()));
    for (int x = std::max(0, target.x); x < end; ++x) {
        if (out.columns[static_cast<std::size_t>(x)] < 256) {
            out.soft_columns.push_back(x);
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
    const int top = std::max(0, target.y);
    const int bottom =
        std::min({target.y + target.height, into.height(), static_cast<int>(blend.rows.size())});
    const int left = std::max(0, target.x);
    const int right =
        std::min({target.x + target.width, into.width(), static_cast<int>(blend.columns.size())});
    for (int y = top; y < bottom; ++y) {
        auto* line = reinterpret_cast<QRgb*>(into.scanLine(y));
        const std::uint32_t row = blend.rows[static_cast<std::size_t>(y)];
        if (row < 256) {
            for (int x = left; x < right; ++x) {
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

[[nodiscard]] bool size_in(const std::vector<std::pair<QSize, QRgb>>& shapes, QSize size)
{
    return std::any_of(shapes.begin(), shapes.end(),
                       [size](const auto& shape) { return shape.first == size; });
}

}  // namespace

/// The worker: a thread of its own, the destination shapes' buffers, their
/// scratch, and the retained rasters. Everything here past construction is
/// touched only on its thread (or the caller's, with no application to run a
/// thread on).
class ScenePresenter::Compositor {
public:
    Compositor()
    {
        if (QCoreApplication::instance() == nullptr) {
            return;  // no event loop to run a thread on: paint inline
        }
        thread_.setObjectName(QStringLiteral("SeventhSlide compositor"));
        context_ = new QObject();
        context_->moveToThread(&thread_);
        thread_.start();
    }

    ~Compositor()
    {
        if (context_ != nullptr) {
            QMetaObject::invokeMethod(context_, [this] { delete context_; },
                                      Qt::BlockingQueuedConnection);
            thread_.quit();
            thread_.wait();
        }
    }

    Compositor(const Compositor&) = delete;
    Compositor& operator=(const Compositor&) = delete;

    /// The dearest transition frame seen at any of the sizes ``in_use``
    /// (any size at all, with none given), in ms; 0 for none yet. Any thread.
    [[nodiscard]] double worst_fade_ms(
        const std::optional<std::vector<std::pair<QSize, QRgb>>>& in_use) const
    {
        const std::lock_guard lock(costs_mutex_);
        double worst = 0.0;
        for (const FadeCost& cost : costs_) {
            if (!in_use || size_in(*in_use, cost.size)) {
                worst = std::max(worst, cost.fade_ms);
            }
        }
        return worst;
    }

    /// Any thread.
    void set_fade_cost(QSize size, double ms)
    {
        const std::lock_guard lock(costs_mutex_);
        cost_at(size).fade_ms = ms;
    }

    /// ``job`` on the worker, in order with every other.
    void post(std::function<void()> job)
    {
        if (context_ == nullptr) {
            job();
            return;
        }
        QMetaObject::invokeMethod(context_, std::move(job), Qt::QueuedConnection);
    }

    /// ``job`` on the application's thread, from the worker. Posted to the
    /// application, which outlives every presenter, so it runs even if this
    /// one has gone.
    void hand_back(std::function<void()> job)
    {
        if (context_ == nullptr) {
            job();
            return;
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(), std::move(job),
                                  Qt::QueuedConnection);
    }

    /// ``job``'s result, waited for.
    QImage wait_for(std::function<QImage()> job)
    {
        if (context_ == nullptr) {
            return job();
        }
        QImage out;
        QMetaObject::invokeMethod(context_, [&] { out = job(); }, Qt::BlockingQueuedConnection);
        return out;
    }

    /// The picture ``snap`` shows at ``size`` over ``letterbox``. Worker only.
    QImage composite(const Snapshot& snap, QSize size, QRgb letterbox)
    {
        forget_unused_cuts(snap, nullptr);
        return paint(snap, size, letterbox).image;
    }

    /// The picture ``snap`` shows for the part ``part``. Worker only.
    QImage cut(const Snapshot& snap, const PresenterCut& part)
    {
        forget_unused_cuts(snap, &part);
        auto it = std::find_if(cuts_.begin(), cuts_.end(),
                               [&](const CutSurface& s) { return s.cut == part; });
        if (it == cuts_.end()) {
            if (!snap.cuts_in_use && cuts_.size() >= k_max_surfaces) {
                cuts_.erase(std::min_element(cuts_.begin(), cuts_.end(),
                                             [](const CutSurface& a, const CutSurface& b) {
                                                 return a.revision < b.revision;
                                             }));
            }
            cuts_.push_back(CutSurface{});
            it = std::prev(cuts_.end());
            it->cut = part;
            it->blend = blend_weights(blend_factors(part.view, part.fit), part.fit.target);
        }
        if (it->valid && it->revision == snap.revision) {
            return it->image;  // another destination already cut this one
        }
        Surface& composite = paint(
            snap, QSize(part.fit.composite_width, part.fit.composite_height), part.letterbox);
        QElapsedTimer timer;
        timer.start();
        free_to_paint(it->image, it->spare);
        const QSize size(part.fit.dest_width, part.fit.dest_height);
        if (it->image.size() != size) {
            it->image = QImage(size, QImage::Format_ARGB32_Premultiplied);
        }
        // The composite is read in place, never copied: a copy kept would
        // make its next paint use the spare.
        draw_cut(it->image, composite.image, part.fit, part.letterbox);
        apply_blend(it->image, it->blend, part.fit.target);
        composite.cuts_ms += static_cast<double>(timer.nsecsElapsed()) / 1'000'000.0;
        it->revision = snap.revision;
        it->valid = true;
        return it->image;
    }

    /// Any thread.
    [[nodiscard]] std::uint64_t composites_painted() const noexcept
    {
        return composites_painted_.load(std::memory_order_relaxed);
    }

    /// Paint ``was`` (stack ``was.key`` as it stood) into every shape's
    /// carried picture for change ``generation``, the outgoing side of a
    /// change that came during another. Worker only.
    void carry(const LayerSnap& was, std::uint64_t generation, bool top, const Snapshot& res_snap)
    {
        const SceneResources res = resources(res_snap);
        for (Surface& surface : surfaces_) {
            if (!surface.valid || !was.current) {
                continue;
            }
            const LayerPresentation now = layer_of(was, surface);
            QImage picture(surface.size, QImage::Format_ARGB32_Premultiplied);
            picture.fill(Qt::transparent);
            QPainter painter(&picture);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setRenderHint(QPainter::TextAntialiasing, true);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            const CanvasFit fit = fit_canvas(was.current->canvas_width, was.current->canvas_height,
                                             surface.size.width(), surface.size.height());
            paint_layer_content(painter, now, fit,
                                QRectF(0, 0, surface.size.width(), surface.size.height()), res,
                                top);
            painter.end();
            surface.carried[was.key] = {generation, std::move(picture)};
            surface.fade_samples = 0;  // the next transition's first frame rebuilds the scratch
        }
    }

private:
    /// The shape's composite of ``snap``, painted unless it already is, with
    /// the shapes no seated destination asks for given back, and what a frame
    /// of a transition cost noted. The reference lasts until the next paint.
    Surface& paint(const Snapshot& snap, QSize size, QRgb letterbox)
    {
        if (snap.in_use) {
            forget_unused(*snap.in_use, size, letterbox);
        }
        auto it = std::find_if(surfaces_.begin(), surfaces_.end(), [&](const Surface& s) {
            return s.size == size && s.letterbox == letterbox;
        });
        if (it == surfaces_.end()) {
            // Seated, ``forget_unused`` has already given back every shape but
            // those in use: one asked for every tick is never evicted.
            if (!snap.in_use && surfaces_.size() >= k_max_surfaces) {
                // Evict the shape composited longest ago - a destination that
                // was resized leaves its old shape behind otherwise.
                const auto oldest = std::min_element(
                    surfaces_.begin(), surfaces_.end(),
                    [](const Surface& a, const Surface& b) { return a.revision < b.revision; });
                const QSize gone = oldest->size;
                surfaces_.erase(oldest);
                if (gone != size
                    && std::none_of(surfaces_.begin(), surfaces_.end(),
                                    [gone](const Surface& s) { return s.size == gone; })) {
                    // Nothing seated: what a size costs goes with its last shape.
                    const std::lock_guard lock(costs_mutex_);
                    std::erase_if(costs_, [gone](const FadeCost& c) { return c.size == gone; });
                }
            }
            surfaces_.push_back(Surface{});
            it = std::prev(surfaces_.end());
            it->size = size;
            it->letterbox = letterbox;
        }
        if (it->valid && it->revision == snap.revision) {
            return *it;  // another destination already composited this one
        }
        drop_stale(*it, snap);
        free_to_paint(it->image, it->spare);

        const SceneResources res = resources(snap);
        ScenePresentation pres;
        for (std::size_t i = 0; i < snap.layers.size(); ++i) {
            const LayerPresentation one = layer_of(snap.layers[i], *it);
            if (i + 1 == snap.layers.size()) {
                static_cast<LayerPresentation&>(pres) = one;
            } else {
                pres.below.push_back(one);
            }
        }
        QElapsedTimer timer;
        timer.start();
        render_scene_presentation_into(it->image, pres, size.width(), size.height(),
                                       QColor::fromRgba(letterbox), res);
        const double ms = static_cast<double>(timer.nsecsElapsed()) / 1'000'000.0;
        composites_painted_.fetch_add(1, std::memory_order_relaxed);
        it->last_cuts_ms = std::exchange(it->cuts_ms, 0.0);
        if (snap.fading) {
            note_fade_render(*it, ms + it->last_cuts_ms);
        }
        it->revision = snap.revision;
        it->valid = true;
        return *it;
    }

    [[nodiscard]] SceneResources resources(const Snapshot& snap)
    {
        SceneResources res;
        res.cache = snap.cache.get();
        res.background_video_frame =
            snap.background_video_frame.isNull() ? nullptr : &snap.background_video_frame;
        res.source_frames = snap.source_frames.empty() ? nullptr : &snap.source_frames;
        res.faces = snap.faces;
        res.rasters = &rasters_;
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
        one.background = snap.background ? &*snap.background : nullptr;
        one.background_outgoing = snap.background_outgoing ? &*snap.background_outgoing : nullptr;
        one.background_outgoing_live = snap.background_outgoing_live;
        one.background_progress = snap.background_progress;
        one.content_type = snap.content_type;
        one.background_type = snap.background_type;
        one.elapsed_ms = snap.elapsed_ms;
        if (one.outgoing != nullptr) {
            auto& scratch = surface.layers[snap.key];
            if (scratch.first != snap.generation) {
                scratch = {snap.generation, SceneFadeLayers{}};
            }
            one.fade_layers = &scratch.second;
            if (const auto carried = surface.carried.find(snap.key);
                carried != surface.carried.end() && carried->second.first == snap.generation) {
                one.outgoing_picture = &carried->second.second;
            }
        }
        return one;
    }

    /// Give back scratch and carried pictures for changes that are over.
    static void drop_stale(Surface& surface, const Snapshot& snap)
    {
        const auto live = [&snap](const std::string& key, std::uint64_t generation) {
            return std::any_of(snap.layers.begin(), snap.layers.end(), [&](const LayerSnap& l) {
                return l.key == key && l.outgoing && l.generation == generation;
            });
        };
        std::erase_if(surface.layers,
                      [&](const auto& entry) { return !live(entry.first, entry.second.first); });
        std::erase_if(surface.carried,
                      [&](const auto& entry) { return !live(entry.first, entry.second.first); });
    }

    void note_fade_render(Surface& surface, double ms)
    {
        ++surface.fade_samples;
        if (surface.fade_samples <= 1) {
            return;  // builds the cached layers: a one-off, not the cadence
        }
        const std::lock_guard lock(costs_mutex_);
        FadeCost& cost = cost_at(surface.size);
        if (cost.fade_ms <= 0.0 || ms < cost.fade_ms) {
            cost.fade_ms = ms;
        }
    }

    /// The entry for one size, made when there is none. Under
    /// ``costs_mutex_``.
    FadeCost& cost_at(QSize size)
    {
        const auto it = std::find_if(costs_.begin(), costs_.end(),
                                     [size](const FadeCost& c) { return c.size == size; });
        if (it != costs_.end()) {
            return *it;
        }
        costs_.push_back(FadeCost{size, 0.0});
        return costs_.back();
    }

    /// Give back the parts no seated destination asks for (but ``keep``),
    /// whether or not a part is being cut now: a destination that goes back
    /// to the whole output leaves its part behind otherwise.
    void forget_unused_cuts(const Snapshot& snap, const PresenterCut* keep)
    {
        if (!snap.cuts_in_use) {
            return;
        }
        const auto& in_use = *snap.cuts_in_use;
        std::erase_if(cuts_, [&](const CutSurface& s) {
            return !(keep != nullptr && s.cut == *keep)
                   && std::find(in_use.begin(), in_use.end(), s.cut) == in_use.end();
        });
    }

    /// Give back the buffers of the shapes no seated destination asks for
    /// (but the one being composited), and what the sizes none asks for cost.
    void forget_unused(const std::vector<std::pair<QSize, QRgb>>& in_use, QSize size,
                       QRgb letterbox)
    {
        std::erase_if(surfaces_, [&](const Surface& s) {
            return !(s.size == size && s.letterbox == letterbox)
                   && std::find(in_use.begin(), in_use.end(), std::pair{s.size, s.letterbox})
                          == in_use.end();
        });
        const std::lock_guard lock(costs_mutex_);
        std::erase_if(costs_, [&](const FadeCost& c) {
            return c.size != size && !size_in(in_use, c.size);
        });
    }

    QThread thread_;
    QObject* context_ = nullptr;
    std::vector<Surface> surfaces_;
    std::vector<CutSurface> cuts_;
    std::atomic<std::uint64_t> composites_painted_{0};
    /// Shared by every destination of this output: a window and a sink of the
    /// same size reuse each other's rasters.
    ElementRasterCache rasters_;
    /// Written on the worker, read on the window's thread when it decides
    /// whether to start a transition.
    mutable std::mutex costs_mutex_;
    std::vector<FadeCost> costs_;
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
    snap.current = layer.content.current();
    snap.content_type = snap.current ? snap.current->content_transition.type
                                     : model::TransitionType::Fade;
    snap.background_type = layer.background.last_spec().type;
    if (layer.content.is_fading() && layer.content.outgoing()) {
        snap.outgoing = layer.content.outgoing();
        snap.content_progress = layer.content.progress();
        snap.elapsed_ms = layer.elapsed_ms;
    }
    snap.background = layer.background.current();
    if (layer.background.is_fading() && layer.background.outgoing()) {
        snap.background_outgoing = layer.background.outgoing();
        snap.background_outgoing_live = layer.background_outgoing_live;
        snap.background_progress = layer.background.progress();
    }
    return snap;
}

std::shared_ptr<const ScenePresenter::Snapshot> ScenePresenter::snapshot() const
{
    auto snap = std::make_shared<Snapshot>();
    snap->revision = revision_;
    snap->fading = is_fading();
    snap->layers.reserve(layers_.size());
    for (const Layer& layer : layers_) {
        snap->layers.push_back(snap_layer(layer));
    }
    snap->background_video_frame = bg_video_frame_;
    snap->source_frames = source_frames_;
    snap->cache = cache_;
    snap->faces = font_faces_;
    snap->in_use = shapes_in_use();
    if (snap->in_use) {
        auto& cuts = snap->cuts_in_use.emplace();
        for (const auto& weak : seats_) {
            if (const auto seat = weak.lock(); seat && seat->cut_) {
                cuts.push_back(*seat->cut_);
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

std::shared_ptr<PresenterSeat> ScenePresenter::seat(int tick_ms)
{
    std::erase_if(seats_, [](const auto& seat) { return seat.expired(); });
    auto handle = std::make_shared<PresenterSeat>(this, tick_ms);
    seats_.push_back(handle);
    return handle;
}

std::optional<std::vector<std::pair<QSize, QRgb>>> ScenePresenter::shapes_in_use() const
{
    std::optional<std::vector<std::pair<QSize, QRgb>>> shapes;
    for (const auto& weak : seats_) {
        if (const auto seat = weak.lock()) {
            if (!shapes) {
                shapes.emplace();
            }
            if (seat->shape_) {
                shapes->push_back(*seat->shape_);
            }
        }
    }
    return shapes;
}

bool ScenePresenter::can_afford_fade() const
{
    // The dearest destination shape governs: a transition this output cannot
    // paint everywhere is one it should not start anywhere, or its destinations
    // would disagree about what the same output is doing. Only the
    // destinations here now count, each at the size it asks for now.
    const double worst = compositor_->worst_fade_ms(shapes_in_use());
    if (worst <= 0.0) {
        return true;  // no transition measured here yet - let it try
    }
    // One transition frame has to fit in one tick of the tightest cadence
    // seated, or the fade cannot keep cadence and a clean cut is the better
    // picture.
    int budget_ms = k_fade_step_ms;
    for (const auto& weak : seats_) {
        if (const auto seat = weak.lock(); seat && seat->tick_ms_ > 0) {
            budget_ms = std::min(budget_ms, seat->tick_ms_);
        }
    }
    return worst <= static_cast<double>(budget_ms);
}

std::shared_ptr<void> ScenePresenter::watch(std::function<void()> changed)
{
    auto handle = std::make_shared<std::function<void()>>(std::move(changed));
    watchers_.push_back(handle);
    return handle;
}

void ScenePresenter::bump()
{
    ++revision_;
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
    // Each stack changes by its own transition; a stack that comes or goes
    // cuts.
    std::vector<Layer> previous = std::move(layers_);
    std::vector<bool> kept(previous.size(), false);
    layers_.clear();
    bool changed = false;
    const bool afford = can_afford_fade();
    for (auto& [key, layer_frame] : split_layers(frame)) {
        auto it = std::find_if(previous.begin(), previous.end(),
                               [&key](const Layer& l) { return l.key == key; });
        Layer layer;
        if (it != previous.end() && !kept[static_cast<std::size_t>(it - previous.begin())]) {
            kept[static_cast<std::size_t>(it - previous.begin())] = true;
            layer = std::move(*it);
        } else {
            layer.key = key;
            changed = true;
        }
        // What the stack shows now, for a change that comes while it is still
        // changing.
        const bool was_fading = layer.content.is_fading();
        const LayerSnap was = snap_layer(layer);
        const bool was_top = !previous.empty() && it != previous.end()
                             && it == std::prev(previous.end());

        const FadePresentAction bg_action =
            layer.background.present(layer_frame->background, layer_frame->background_transition);
        if (bg_action == FadePresentAction::StartFade) {
            layer.background_outgoing_live = std::move(layer.background_live);
        }
        layer.background_live = live_let_go_when_lost(*layer_frame);
        const FadePresentAction content_action = layer.content.present(layer_frame);
        if (content_action == FadePresentAction::StartFade) {
            layer.generation = next_generation_++;
        }
        if (content_action == FadePresentAction::StartFade && was_fading && afford) {
            // Fade from the picture as it stands, rather than jump to the
            // frame that was coming in: the worker paints it, in order, before
            // anything of the new change.
            auto res = snapshot();
            compositor_->post([compositor = compositor_.get(), was, generation = layer.generation,
                               was_top, res] { compositor->carry(was, generation, was_top, *res); });
        }
        changed = changed || content_action != FadePresentAction::Noop
                  || bg_action != FadePresentAction::Noop;

        if (content_action == FadePresentAction::StartFade) {
            layer.total_ms = layer.content.last_config().duration_ms;
            layer.slide_ms = layer_frame->content_transition.plays()
                                 ? layer_frame->content_transition.duration_ms
                                 : 0;
            layer.elapsed_ms = 0.0;
        }
        if (content_action == FadePresentAction::StartFade && afford) {
            layer.content_clock.start(layer.content.last_config().duration_ms);
        } else if (content_action != FadePresentAction::Noop) {
            layer.content_clock.stop();
            // Settling an unaffordable fade turns it into a cut: the
            // outgoing frame is dropped and the incoming one simply shown.
            layer.content.finish();
        }
        if (bg_action == FadePresentAction::StartFade && afford) {
            layer.background_clock.start(layer.background.last_duration_ms());
        } else if (bg_action != FadePresentAction::Noop) {
            layer.background_clock.stop();
            layer.background.finish();
        }
        layers_.push_back(std::move(layer));
    }
    // A stack that went: the picture changed (its scratch goes with the
    // worker's next composite).
    for (std::size_t i = 0; i < previous.size(); ++i) {
        if (!kept[i]) {
            changed = true;
        }
    }

    // Thawing shows the sources as they are now.
    const bool sources_moved = take_source_frames();
    if (!changed) {
        if (sources_moved) {
            bump();
            return true;
        }
        // Nothing to redraw, with one exception: a clock's text is only known
        // at paint time, and the session re-presents an otherwise identical
        // frame every second to drive it.
        if (whole_ && scene_frame_has_clock(*whole_)) {
            bump();
            return true;
        }
        return false;
    }
    bump();
    return true;
}

bool ScenePresenter::advance()
{
    bool moved = false;
    for (Layer& layer : layers_) {
        if (layer.content_clock.running && layer.content.is_fading()) {
            // The change's clock: its transition over the first part, the
            // builds to its end.
            const double fraction = layer.content_clock.fraction();
            const double elapsed = fraction * layer.total_ms;
            if (fraction >= 1.0) {
                layer.content.finish();
                moved = true;
            } else {
                const double slide = layer.slide_ms > 0
                                         ? model::eased(layer.content.current()->content_transition.easing,
                                                        std::min(1.0, elapsed / layer.slide_ms))
                                         : 1.0;
                if (slide != layer.content.progress() || elapsed != layer.elapsed_ms) {
                    layer.content.hold_progress(slide);
                    moved = true;
                }
            }
            layer.elapsed_ms = elapsed;
            if (!layer.content.is_fading()) {
                layer.content_clock.stop();
            }
        }
        if (layer.background_clock.running && layer.background.is_fading()) {
            const double next = model::eased(layer.background.last_spec().easing,
                                             layer.background_clock.fraction());
            if (next != layer.background.progress()) {
                layer.background.set_progress(next);
                moved = true;
            }
            if (!layer.background.is_fading()) {
                layer.background_clock.stop();
            }
        }
    }
    if (moved) {
        bump();
    }
    return moved;
}

void ScenePresenter::settle()
{
    const bool was_fading = is_fading();
    for (Layer& layer : layers_) {
        layer.content_clock.stop();
        layer.background_clock.stop();
        layer.content.finish();
        layer.background.finish();
    }
    if (was_fading) {
        bump();  // once settled, so a watcher finds it so
    }
}

void ScenePresenter::set_fade_cost_for_test(QSize size, double ms)
{
    compositor_->set_fade_cost(size, ms);
}

std::uint64_t ScenePresenter::composites_painted_for_test() const noexcept
{
    return compositor_->composites_painted();
}

void ScenePresenter::set_fade_progress_for_test(double t)
{
    for (Layer& layer : layers_) {
        layer.content_clock.stop();
        layer.background_clock.stop();
        // ``t`` of the whole change: the transition's part as it is (not
        // eased), and the builds by the time that is.
        layer.elapsed_ms = t * layer.total_ms;
        if (t >= 1.0) {
            layer.content.set_progress(1.0);
        } else {
            layer.content.hold_progress(
                layer.slide_ms > 0 ? std::min(1.0, layer.elapsed_ms / layer.slide_ms) : 1.0);
        }
        layer.background.set_progress(t);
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
    cut.fit = fit_view(whole_->canvas_width, whole_->canvas_height, cut.view.region, size.width(),
                       size.height());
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
            return cut ? compositor->cut(*snap, *cut) : compositor->composite(*snap, size, key);
        });
}

void ScenePresenter::request(PresenterSeat& seat, QSize size, const QColor& letterbox,
                             const OutputView& view, QObject* context,
                             std::function<void(QImage)> done)
{
    Q_ASSERT(seat.owner_ == this);
    const QRgb key = letterbox.rgba();
    auto cut = cut_for(size, key, view);
    // What it costs to paint is the composite's, which for a part is the
    // whole canvas's it is cut from.
    seat.shape_ = std::pair{
        cut ? QSize(cut->fit.composite_width, cut->fit.composite_height) : size, key};
    seat.cut_ = cut;
    auto snap = snapshot();
    QPointer<QObject> guard(context);
    compositor_->post([compositor = compositor_.get(), snap, size, key, cut = std::move(cut), guard,
                       done = std::move(done)]() mutable {
        QImage picture = cut ? compositor->cut(*snap, *cut) : compositor->composite(*snap, size, key);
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

bool ScenePresenter::frozen() const noexcept
{
    return whole_ && whole_->is_frozen;
}

void ScenePresenter::set_static_root(std::filesystem::path root)
{
    cache_->set_static_root(std::move(root));
}

void ScenePresenter::share_image_cache(std::shared_ptr<BackgroundImageCache> cache)
{
    if (cache && cache != cache_) {
        cache_ = std::move(cache);
        bump();
    }
}

void ScenePresenter::set_background_video_frame(QImage frame)
{
    if (frame.cacheKey() == bg_video_frame_.cacheKey() || frozen()) {
        return;
    }
    bg_video_frame_ = std::move(frame);
    // As for the clip: every output is handed the one background.
    const auto* current = current_frame();
    if (current == nullptr || current->background.type == layout::BackgroundType::Video) {
        bump();
    }
}

void ScenePresenter::set_source_frames(const SourceFrames& frames)
{
    // Kept while frozen, and shown when the output thaws (``present``): a
    // source that changed during the freeze and then stood still would draw
    // nothing new to show it by.
    latest_source_frames_ = frames;
    if (take_source_frames()) {
        bump();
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
    if (const auto* frame = current_frame()) {
        const auto note = [&](const scene::SceneFrame& layer) {
            auto& into = layer.is_frozen ? held : shown;
            for (auto& source : layer_sources_of(layer)) {
                into.push_back(std::move(source));
            }
        };
        note(*frame);
        for (const auto& below : frame->stacked_below) {
            note(*below);
        }
    }
    SourceFrames next = latest_source_frames_;
    for (const auto& source : held) {
        if (const auto had = source_frames_.find(source); had != source_frames_.end()) {
            next.insert_or_assign(source, had->second);
        } else {
            next.erase(source);
        }
    }
    // Only the sources this output shows moving decide whether its picture
    // moved: every output is handed every source, and one ticking on one
    // output must not make the others re-composite.
    bool moved = false;
    for (const auto& source : shown) {
        moved = moved || source_shown_key(source_frames_, source) != source_shown_key(next, source);
    }
    source_frames_ = std::move(next);
    return moved;
}

}  // namespace seventhslide::render
