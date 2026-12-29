#include <seventhslide/render/scene_compositor.hpp>

#include <seventhslide/model/transition.hpp>
#include <seventhslide/render/background_painter.hpp>
#include <seventhslide/render/effects_painter.hpp>
#include <seventhslide/render/element_raster_cache.hpp>
#include <seventhslide/render/image_painter.hpp>
#include <seventhslide/render/media_painter.hpp>
#include <seventhslide/render/object_fit.hpp>
#include <seventhslide/render/source_frames.hpp>
#include <seventhslide/render/text_painter.hpp>
#include <seventhslide/scene/paint_order.hpp>

#include <QColor>
#include <QSizeF>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

namespace seventhslide::render {
namespace {

/// Run ``paint`` with ``painter`` in canvas coordinates: ``fit`` applied.
template <class Paint>
void in_canvas(QPainter& painter, const CanvasFit& fit, Paint&& paint)
{
    painter.save();
    painter.translate(fit.offset_x, fit.offset_y);
    painter.scale(fit.scale, fit.scale);
    paint();
    painter.restore();
}

/// A colour fills the whole viewport, its letterbox bars too, so a canvas of
/// another shape reads as one picture. Anything else (a picture, a video, its
/// poster) is painted over the design canvas alone: cover-fitted to the
/// viewport it would put a second, differently cropped copy of itself in the
/// bars, which keep the letterbox colour instead. Once either way, so a fade
/// blends one layer of it, the same in the bars as over the canvas.
void paint_background_pass(QPainter& painter,
                           const scene::SceneBackground& bg,
                           const CanvasFit& fit,
                           const QRectF& viewport,
                           const QRectF& canvas,
                           const PaintContext& res,
                           const QImage* bg_video)
{
    if (bg.type == layout::BackgroundType::Color) {
        paint_background(painter, bg, viewport, res, bg_video);
        return;
    }
    in_canvas(painter, fit, [&] { paint_background(painter, bg, canvas, res, bg_video); });
}

/// The latest picture of ``bg``'s video; null when it has none, or is none.
[[nodiscard]] const QImage* background_picture(const scene::SceneBackground& bg,
                                               const PaintContext& res)
{
    return source_image(res.source_frames, background_source_of(bg));
}

/// No background at all: what a live source shown clear paints behind it.
[[nodiscard]] const scene::SceneBackground& no_background()
{
    static const scene::SceneBackground none{};
    return none;
}

/// ``layer``'s incoming background as painted: none for a live source shown
/// clear, so the stacks beneath show.
[[nodiscard]] const scene::SceneBackground& shown_incoming_background(
    const LayerPresentation& layer, const PaintContext& res)
{
    return live_shown_clear(*layer.current, res.source_frames) ? no_background()
                                                               : layer.current->background;
}

/// ``layer``'s outgoing background as painted: none when it is the
/// background of a live source shown clear. Requires ``background_fading``.
[[nodiscard]] const scene::SceneBackground& shown_outgoing_background(
    const LayerPresentation& layer, const PaintContext& res)
{
    return source_lost(res.source_frames, layer.background_outgoing_live)
               ? no_background()
               : *layer.background_outgoing;
}

/// Whether ``layer``'s background comes or goes with its content in this
/// change, though the background itself is not changing: a live source shown
/// clear on one side of the change and not on the other (the black behind
/// live sources and other media is one background, so going from one to
/// another changes no background). It changes as the content does.
[[nodiscard]] bool background_follows_content(const LayerPresentation& layer,
                                              const PaintContext& res)
{
    return layer.content_fading() && !layer.background_fading()
           && live_shown_clear(*layer.current, res.source_frames)
                  != live_shown_clear(*layer.outgoing, res.source_frames);
}

/// Whether ``a`` and ``b`` show the same picture, video, page or source, so
/// it plays on through a change of their words rather than changing too. A
/// video is the same item, not only the same file: one sent again starts
/// over on a player of its own, and the one going plays out beside it.
[[nodiscard]] bool same_media(const scene::SceneFrame& a, const scene::SceneFrame& b)
{
    const auto same_video = [](const auto& x, const auto& y) {
        return x.has_value() == y.has_value()
               && (!x || (x->source == y->source && x->url == y->url));
    };
    const auto same_web = [](const auto& x, const auto& y) {
        return x.has_value() == y.has_value() && (!x || x->source == y->source);
    };
    return a.image == b.image && same_video(a.video, b.video) && same_web(a.web, b.web)
           && same_web(a.live, b.live);
}

/// Whether ``layer``'s media plays on through its content change: the same on
/// both sides, and shown alike. A lost live source one side holds and the
/// other shows clear changes with the rest.
[[nodiscard]] bool media_plays_on(const LayerPresentation& layer, const PaintContext& res)
{
    return same_media(*layer.outgoing, *layer.current)
           && live_shown_clear(*layer.outgoing, res.source_frames)
                  == live_shown_clear(*layer.current, res.source_frames);
}

/// ``frame``'s picture, video, page and live source, in canvas coordinates:
/// each from its own source, whatever layer it is on. A design preview's
/// stand-in covers the area as the media will: the output's black plate, its
/// colour bars over that when it has them, and its label.
void paint_media(QPainter& painter, const scene::SceneFrame& frame, const PaintContext& ctx)
{
    if (frame.media_stand_in) {
        const QRectF area = media_area_rect(frame);
        painter.save();
        painter.setClipRect(area, Qt::IntersectClip);
        painter.fillRect(area, QColor(Qt::black));
        if (frame.media_stand_in->bars) {
            paint_colour_bars(painter, area);
        }
        paint_overlay_box(painter, frame.media_stand_in->label, ctx);
        painter.restore();
        return;
    }
    paint_image_media(painter, frame, ctx);
    paint_source_media(painter, frame, ctx);
}

/// One frame of a layer as its steps paint it: the frame, and a context whose
/// clocks read that frame's own video and timers, and whose words that scroll
/// are where that frame's are.
struct FrameSide {
    const scene::SceneFrame* frame = nullptr;
    PaintContext ctx;
};

[[nodiscard]] FrameSide side_of(const scene::SceneFrame& frame, const ScrollTimes* scrolls,
                                const PaintContext& res)
{
    FrameSide side{.frame = &frame, .ctx = res};
    side.ctx.video_clock = video_clock_of(frame, res.source_frames);
    side.ctx.clock_timers = frame.clock_timers.get();
    side.ctx.scrolls = scrolls;
    return side;
}

[[nodiscard]] QSizeF canvas_size(const scene::SceneFrame& frame)
{
    return {static_cast<double>(frame.canvas_width), static_cast<double>(frame.canvas_height)};
}

/// What turns ``part`` of ``frame``, the body box or the media, about its own
/// middle. Boxes and objects turn themselves.
[[nodiscard]] QTransform turn_of(const scene::SceneFrame& frame, scene::PaintPart part)
{
    if (part == scene::PaintPart::Body && frame.text) {
        const canvas::BoxRect box = frame.text->box.frame();
        return turned_in_place(QRectF(box.x, box.y, box.w, box.h), frame.text->box.rotation);
    }
    const auto* area = part == scene::PaintPart::Media ? scene::media_area(frame) : nullptr;
    return area != nullptr ? turned_in_place(media_area_rect(frame), area->rotation) : QTransform();
}

/// One step of ``side``'s frame as the frame has it, at the painter's
/// opacity, in canvas coordinates, clipped to the canvas.
void paint_step(QPainter& painter,
                const FrameSide& side,
                const scene::PaintStep& step,
                std::optional<double> builds_at_ms)
{
    const scene::SceneFrame& frame = *side.frame;
    painter.save();
    painter.setClipRect(QRectF(QPointF(0, 0), canvas_size(frame)), Qt::IntersectClip);
    painter.setTransform(turn_of(frame, step.part), true);
    switch (step.part) {
    case scene::PaintPart::Body:
        if (frame.text) {
            paint_text_content(painter, *frame.text, side.ctx);
        }
        break;
    case scene::PaintPart::TitleBox:
        paint_overlay_box(painter, frame.overlay.boxes[step.index], side.ctx);
        break;
    case scene::PaintPart::Object:
        paint_scene_object(painter, frame.objects[step.index], canvas_size(frame), side.ctx,
                           builds_at_ms);
        break;
    case scene::PaintPart::Media:
        paint_media(painter, frame, side.ctx);
        break;
    }
    painter.restore();
}

/// ``side``'s frame whole, back to front, at the painter's opacity, in canvas
/// coordinates: a settled layer, or one side of a change painted live.
void paint_frame(QPainter& painter, const FrameSide& side, std::optional<double> builds_at_ms)
{
    for (const auto& step : scene::paint_order(*side.frame)) {
        paint_step(painter, side, step, builds_at_ms);
    }
}

/// Whether ``step`` of ``frame`` is a box whose words scroll.
[[nodiscard]] bool scrolls(const scene::SceneFrame& frame, const scene::PaintStep& step)
{
    if (step.part == scene::PaintPart::TitleBox) {
        return frame.overlay.boxes[step.index].scroll.on;
    }
    if (step.part != scene::PaintPart::Object) {
        return false;
    }
    const auto& text = frame.objects[step.index].text;
    return text && text->scroll.on;
}

/// What a change paints, in order: a run, one side's flat steps drawn
/// together, or a step painted live on every frame of the change.
struct ChangeOp {
    /// A run's steps, all of one side, back to front; a live step alone.
    std::vector<scene::PaintStep> steps;
    bool live = false;
    /// The run's picture; none when it is drawn anew on every frame.
    const QImage* picture = nullptr;
};

/**
 * ``order`` as a change paints it. A step ``is_live`` says must change on
 * every frame paints on its own. Between two such steps, each side's other
 * steps make one run: they hold still for the whole change, so a run is drawn
 * once into a picture and the two sides' pictures dissolve, the outgoing under
 * the incoming, as a slide does. With no live step between them they stay one
 * picture per side, whatever their z.
 */
template <class IsLive>
[[nodiscard]] std::vector<ChangeOp> plan_change(const std::vector<scene::PaintStep>& order,
                                                IsLive&& is_live)
{
    std::vector<ChangeOp> ops;
    std::vector<scene::PaintStep> outgoing;
    std::vector<scene::PaintStep> incoming;
    const auto flush = [&] {
        for (auto* run : {&outgoing, &incoming}) {
            if (!run->empty()) {
                ops.push_back({.steps = std::exchange(*run, {})});
            }
        }
    };
    for (const auto& step : order) {
        if (is_live(step)) {
            flush();
            ops.push_back({.steps = {step}, .live = true});
        } else {
            (step.side == scene::PaintSide::Outgoing ? outgoing : incoming).push_back(step);
        }
    }
    flush();
    return ops;
}

/// A run to draw, and the frame its steps are of.
struct RunSource {
    ChangeOp* op = nullptr;
    const FrameSide* side = nullptr;
};

/// What ``paint`` paints on the canvas, into a viewport-sized transparent
/// picture with the canvas fit applied: drawn at the viewport's corner, at
/// any strength, it blends as one.
template <typename Paint>
void render_picture(QImage& target, const CanvasFit& fit, const QRectF& viewport, Paint&& paint)
{
    const int w = std::max(1, static_cast<int>(std::ceil(viewport.width())));
    const int h = std::max(1, static_cast<int>(std::ceil(viewport.height())));
    if (target.width() != w || target.height() != h
        || target.format() != QImage::Format_ARGB32_Premultiplied) {
        target = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
    }
    target.fill(Qt::transparent);

    QPainter painter(&target);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing
                           | QPainter::SmoothPixmapTransform);
    in_canvas(painter, fit, [&] { paint(painter); });
    painter.end();
}

/// ``steps`` of ``side``'s frame as a picture (``render_picture``), drawn
/// once so blending it later is a blit rather than a re-render.
void render_run(QImage& target,
                const FrameSide& side,
                const std::vector<scene::PaintStep>& steps,
                const CanvasFit& fit,
                const QRectF& viewport)
{
    render_picture(target, fit, viewport, [&](QPainter& painter) {
        for (const auto& step : steps) {
            paint_step(painter, side, step, std::nullopt);
        }
    });
}

/// Give the first ``k_fade_run_pictures`` of ``runs`` their pictures, held in
/// ``layers`` in that order, drawing them unless it already holds those runs at
/// this size. The rest are drawn anew each frame (``draw_run``), as they would
/// be with no scratch at all, so the memory a change holds is bounded.
void prepare_runs(SceneFadeLayers& layers,
                  std::vector<RunSource> runs,
                  const CanvasFit& fit,
                  const QRectF& viewport)
{
    runs.resize(std::min(runs.size(), k_fade_run_pictures));
    const QSize want(static_cast<int>(std::ceil(viewport.width())),
                     static_cast<int>(std::ceil(viewport.height())));
    const bool held =
        layers.size == want
        && std::equal(layers.held.begin(), layers.held.end(), runs.begin(), runs.end(),
                      [](const auto& steps, const RunSource& run) { return steps == run.op->steps; });
    if (!held) {
        layers.runs.resize(runs.size());
        layers.held.resize(runs.size());
        for (std::size_t i = 0; i < runs.size(); ++i) {
            render_run(layers.runs[i], *runs[i].side, runs[i].op->steps, fit, viewport);
            layers.held[i] = runs[i].op->steps;
        }
        layers.size = want;
    }
    for (std::size_t i = 0; i < runs.size(); ++i) {
        runs[i].op->picture = &layers.runs[i];
    }
}

/// ``op``'s steps: their picture when there is one, else painted live.
/// Several steps below full strength are pictured first even so: the run
/// blends as one, and a step over another still hides it rather than letting
/// it show through.
/// ``spare`` is where such a run is pictured (``SceneFadeLayers::spare``).
void draw_run(QPainter& painter,
              const ChangeOp& op,
              const FrameSide& side,
              QImage& spare,
              const CanvasFit& fit,
              const QRectF& viewport)
{
    if (op.picture != nullptr) {
        painter.drawImage(viewport.topLeft(), *op.picture);
        return;
    }
    if (op.steps.size() > 1 && painter.opacity() < 1.0) {
        render_run(spare, side, op.steps, fit, viewport);
        painter.drawImage(viewport.topLeft(), spare);
        return;
    }
    in_canvas(painter, fit, [&] {
        for (const auto& step : op.steps) {
            paint_step(painter, side, step, std::nullopt);
        }
    });
}

/// Where each side of a moving transition is, in viewport coordinates.
struct SidePlace {
    QTransform transform;
    std::optional<QRectF> clip;
    double opacity = 1.0;
};
struct Motion {
    SidePlace outgoing;
    SidePlace incoming;
    /// Reveal: the incoming is still and under; the outgoing slides off it.
    bool incoming_under = false;
};

/// The two sides of a ``type`` transition ``progress`` of the way from
/// ``from``'s side, over ``viewport``.
[[nodiscard]] Motion motion_at(model::TransitionType type,
                               model::TransitionDirection from,
                               double progress,
                               const QRectF& viewport)
{
    using model::TransitionDirection;
    using model::TransitionType;
    const double p = std::clamp(progress, 0.0, 1.0);
    const double w = viewport.width();
    const double h = viewport.height();
    // The way the incoming picture travels in, as a unit step from its side.
    const double dx = from == TransitionDirection::Right ? 1.0 : from == TransitionDirection::Left ? -1.0 : 0.0;
    const double dy = from == TransitionDirection::Down ? 1.0 : from == TransitionDirection::Up ? -1.0 : 0.0;
    const auto shifted = [&](double fraction) {
        return QTransform::fromTranslate(dx * w * fraction, dy * h * fraction);
    };
    Motion m;
    switch (type) {
    case TransitionType::Push:
        m.outgoing.transform = shifted(-p);
        m.incoming.transform = shifted(1.0 - p);
        break;
    case TransitionType::Cover:
        m.incoming.transform = shifted(1.0 - p);
        break;
    case TransitionType::Reveal:
        m.outgoing.transform = shifted(-p);
        m.incoming_under = true;
        break;
    case TransitionType::Wipe:
        m.incoming.clip = wiped_part(viewport, from, p);
        break;
    case TransitionType::Split: {
        QRectF clip = viewport;
        const QPointF c = viewport.center();
        if (from == TransitionDirection::Left || from == TransitionDirection::Right) {
            clip.setLeft(c.x() - w * p / 2.0);
            clip.setRight(c.x() + w * p / 2.0);
        } else {
            clip.setTop(c.y() - h * p / 2.0);
            clip.setBottom(c.y() + h * p / 2.0);
        }
        m.incoming.clip = clip;
        break;
    }
    case TransitionType::Zoom: {
        const double scale = 0.5 + 0.5 * p;
        const QPointF c = viewport.center();
        m.incoming.transform = QTransform::fromTranslate(-c.x(), -c.y())
                               * QTransform::fromScale(scale, scale)
                               * QTransform::fromTranslate(c.x(), c.y());
        m.incoming.opacity = p;
        m.outgoing.opacity = 1.0 - p;
        break;
    }
    case TransitionType::Cut:
    case TransitionType::Fade:
    case TransitionType::FadeThroughBlack:
        break;
    }
    return m;
}

/// A moving transition: each side whole - its words, objects and media, in
/// their order - put where the motion has it. The objects move with their
/// slide, not by their own fades.
void paint_moving(QPainter& painter,
                  const LayerPresentation& layer,
                  const CanvasFit& fit,
                  const QRectF& viewport,
                  const PaintContext& res)
{
    const scene::SceneFrame& current = *layer.current;
    const scene::SceneFrame& outgoing = *layer.outgoing;
    const FrameSide out = side_of(outgoing, layer.outgoing_scrolls, res);
    const FrameSide in = side_of(current, layer.scrolls, res);
    const QImage* carried = layer.outgoing_picture;
    const bool carried_out = carried != nullptr && !carried->isNull();
    // A slide with builds draws its objects live, each as its builds have
    // it, in their places in the stack. The media is live on both sides, and
    // words that scroll on the side coming in: the side that goes carries
    // them off as they stood.
    const bool builds = std::any_of(current.objects.begin(), current.objects.end(),
                                    [](const scene::SceneObject& o) { return !o.builds.empty(); });
    auto out_ops =
        carried_out ? std::vector<ChangeOp>{}
                    : plan_change(scene::paint_order(outgoing), [](const scene::PaintStep& step) {
                          return step.part == scene::PaintPart::Media;
                      });
    auto in_ops = plan_change(scene::paint_order(current), [&](const scene::PaintStep& step) {
        return step.part == scene::PaintPart::Media
               || (builds && step.part == scene::PaintPart::Object) || scrolls(current, step);
    });

    std::vector<RunSource> runs;
    for (const auto& [ops, side] : {std::pair{&out_ops, &out}, std::pair{&in_ops, &in}}) {
        for (auto& op : *ops) {
            if (!op.live) {
                runs.push_back({.op = &op, .side = side});
            }
        }
    }
    SceneFadeLayers local;
    SceneFadeLayers& pictures = layer.fade_layers != nullptr ? *layer.fade_layers : local;
    prepare_runs(pictures, std::move(runs), fit, viewport);

    const Motion motion = motion_at(layer.content_type, current.content_transition.direction,
                                    layer.content_progress, viewport);
    const auto side = [&](bool incoming) {
        const SidePlace& place = incoming ? motion.incoming : motion.outgoing;
        painter.save();
        if (place.clip) {
            painter.setClipRect(*place.clip, Qt::IntersectClip);
        }
        painter.setTransform(place.transform, true);
        painter.setOpacity(painter.opacity() * place.opacity);
        if (!incoming && carried_out) {
            painter.drawImage(viewport.topLeft(), *carried);
        }
        FrameSide live = incoming ? in : out;
        if (!place.transform.isIdentity()) {
            // Somewhere new each frame: what is kept would be used once.
            live.ctx.rasters = nullptr;
            live.ctx.effects = nullptr;
        }
        for (const auto& op : incoming ? in_ops : out_ops) {
            if (!op.live) {
                draw_run(painter, op, live, pictures.spare, fit, viewport);
                continue;
            }
            in_canvas(painter, fit, [&] {
                paint_step(painter, live, op.steps.front(),
                           incoming && builds ? std::optional(layer.elapsed_ms) : std::nullopt);
            });
        }
        painter.restore();
    };
    if (motion.incoming_under) {
        side(true);
        side(false);
    } else {
        side(false);
        side(true);
    }
}

/// A change that does not move: each side's runs dissolve, objects that
/// change one by one do so by their own transitions, and the media goes as
/// the words do unless both sides show the same, which plays on at full
/// strength. All of it in the change's order.
void paint_dissolving(QPainter& painter,
                      const LayerPresentation& layer,
                      const CanvasFit& fit,
                      const QRectF& viewport,
                      const PaintContext& res)
{
    const scene::SceneFrame& current = *layer.current;
    const scene::SceneFrame& outgoing = *layer.outgoing;
    const auto blend = model::blend_at(layer.content_type, layer.content_progress);
    // Once the slide is in, builds may play on: what went is not drawn.
    const bool going = blend.outgoing > 0.0;
    // Canvas objects carry stable ids and their own transitions, so they
    // change object by object; the body, the title boxes and objects without
    // ids change with their side.
    const bool per_object = scene_objects_have_ids(current) || scene_objects_have_ids(outgoing);
    const auto order =
        scene::paint_order(outgoing, current,
                           {.match_objects = per_object, .same_media = media_plays_on(layer, res)});
    auto ops = plan_change(order, [&](const scene::PaintStep& step) {
        return step.part == scene::PaintPart::Media
               || (per_object && step.part == scene::PaintPart::Object)
               || (step.part == scene::PaintPart::TitleBox
                   && scrolls(step.side == scene::PaintSide::Outgoing ? outgoing : current, step));
    });
    const FrameSide out = side_of(outgoing, layer.outgoing_scrolls, res);
    const FrameSide in = side_of(current, layer.scrolls, res);
    // Without scratch, each run is drawn anew every frame: the same, and
    // dearer.
    QImage local_spare;
    QImage& spare = layer.fade_layers != nullptr ? layer.fade_layers->spare : local_spare;
    if (layer.fade_layers != nullptr) {
        std::vector<RunSource> runs;
        for (auto& op : ops) {
            if (!op.live) {
                const bool goes = op.steps.front().side == scene::PaintSide::Outgoing;
                runs.push_back({.op = &op, .side = goes ? &out : &in});
            }
        }
        prepare_runs(*layer.fade_layers, std::move(runs), fit, viewport);
    }

    const double base = painter.opacity();
    for (const auto& op : ops) {
        const scene::PaintStep& step = op.steps.front();
        if (op.live && step.part == scene::PaintPart::Object) {
            // It changes by its own transition, drawn live over what is
            // under it and under what is over it.
            in_canvas(painter, fit, [&] {
                paint_object_step(painter, step, outgoing, out.ctx, current, in.ctx,
                                  layer.content_progress, layer.elapsed_ms);
            });
            continue;
        }
        const bool goes = step.side == scene::PaintSide::Outgoing;
        if (goes && !going) {
            continue;
        }
        // Media both sides show plays on through the change, at full
        // strength. All else goes, or comes in, with its side.
        if (step.side != scene::PaintSide::Both) {
            painter.setOpacity(base * (goes ? blend.outgoing : blend.incoming));
        }
        draw_run(painter, op, goes ? out : in, spare, fit, viewport);
        painter.setOpacity(base);
    }
}

/// One stack's picture: its background, then its content, each changing by
/// its own transition. Every stack shows its own video; only the top stack
/// plays the theme's background video (a stack below shows its poster).
void paint_layer(QPainter& painter,
                 const LayerPresentation& layer,
                 const CanvasFit& fit,
                 const QRectF& viewport,
                 const QRectF& canvas,
                 const PaintContext& res,
                 bool top)
{
    const scene::SceneBackground& bg_in = shown_incoming_background(layer, res);
    const auto paint_one = [&](const scene::SceneBackground& bg) {
        paint_background_pass(painter, bg, fit, viewport, canvas, res,
                              top ? background_picture(bg, res) : nullptr);
    };
    const auto paint_at = [&](const scene::SceneBackground& bg, double strength) {
        painter.save();
        painter.setOpacity(painter.opacity() * strength);
        paint_one(bg);
        painter.restore();
    };
    if (background_follows_content(layer, res)) {
        // In or out with the side of the change that is not shown clear, at
        // that side's strength: a moving type fades it, as a background does.
        const auto blend = model::still_blend_at(layer.content_type, layer.content_progress);
        const bool coming = !live_shown_clear(*layer.current, res.source_frames);
        paint_at(layer.current->background, coming ? blend.incoming : blend.outgoing);
    } else if (layer.background_fading()) {
        // A background changes where it is: a moving type fades it.
        const auto blend = model::still_blend_at(layer.background_type, layer.background_progress);
        paint_at(shown_outgoing_background(layer, res), blend.outgoing);
        paint_at(bg_in, blend.incoming);
    } else {
        paint_one(bg_in);
    }
    paint_layer_content(painter, layer, fit, viewport, res);
}

/// Whether ``frame``'s own objects have a clock that counts its video down:
/// the one kind whose time comes with the video's pictures. Another is painted
/// again when its time comes (``ScenePresenter::bump``).
[[nodiscard]] bool counts_video_down(const scene::SceneFrame& frame)
{
    return std::any_of(frame.objects.begin(), frame.objects.end(), [](const scene::SceneObject& o) {
        return o.object && o.object->type == canvas::ObjectType::Clock
               && o.object->clock_mode == scene::ClockMode::Countdown;
    });
}

[[nodiscard]] bool has_scrolling_words(const scene::SceneFrame& frame)
{
    return std::ranges::any_of(scene::paint_order(frame),
                               [&](const scene::PaintStep& step) { return scrolls(frame, step); });
}

}  // namespace

const QImage* video_layer_of(const ScenePresentation& pres, int width, int height,
                             const PaintContext& res)
{
    if (pres.current == nullptr) {
        return nullptr;
    }
    // What moves by itself, and a picture among it that is itself not changing.
    std::size_t moving = 0;
    const QImage* video = nullptr;
    const auto add = [&](const LayerPresentation& layer) {
        for (const auto* frame : {layer.current, layer.outgoing}) {
            if (frame != nullptr) {
                moving += layer_sources_of(*frame).size() + (counts_video_down(*frame) ? 1 : 0)
                          + (has_scrolling_words(*frame) ? 1 : 0);
            }
        }
        if (const QImage* own = source_image(res.source_frames, media_source_of(*layer.current));
            own != nullptr && !layer.content_fading()
            && scene::media_area(*layer.current)->rotation == 0.0
            && !live_shown_clear(*layer.current, res.source_frames)) {
            video = own;
        }
    };
    const auto is_video = [](const scene::SceneBackground& bg) {
        return bg.type == layout::BackgroundType::Video;
    };
    if (pres.background_fading()) {
        moving += is_video(*pres.background_outgoing) || is_video(pres.current->background) ? 1 : 0;
    } else if (is_video(pres.current->background)) {
        ++moving;
        video = background_picture(pres.current->background, res);
    }
    add(pres);
    for (const LayerPresentation& layer : pres.below) {
        add(layer);
    }
    const auto pixels = [](qint64 w, qint64 h) { return w * h; };
    return moving == 1 && video != nullptr
                   && pixels(video->width(), video->height()) <= pixels(width, height)
               ? video
               : nullptr;
}

void paint_layer_content(QPainter& painter,
                         const LayerPresentation& layer,
                         const CanvasFit& fit,
                         const QRectF& viewport,
                         const PaintContext& res)
{
    const scene::SceneFrame& current = *layer.current;
    if (!layer.content_fading()) {
        in_canvas(painter, fit, [&] {
            paint_frame(painter, side_of(current, layer.scrolls, res), std::nullopt);
        });
        return;
    }

    if (model::transition_moves(layer.content_type)) {
        paint_moving(painter, layer, fit, viewport, res);
        return;
    }
    // A change during a change: the outgoing side is the picture as it stood
    // when this one began, words, objects and media alike.
    const QImage* carried = layer.outgoing_picture;
    if (carried != nullptr && !carried->isNull()) {
        const auto blend = model::blend_at(layer.content_type, layer.content_progress);
        if (blend.outgoing > 0.0) {
            painter.save();
            painter.setOpacity(painter.opacity() * blend.outgoing);
            painter.drawImage(viewport.topLeft(), *carried);
            painter.restore();
        }
        if (blend.incoming <= 0.0) {
            return;
        }
        const FrameSide in = side_of(current, layer.scrolls, res);
        painter.save();
        painter.setOpacity(painter.opacity() * blend.incoming);
        if (painter.opacity() < 1.0 && scene::paint_order(current).size() > 1) {
            // Coming in, the slide blends as one, as a dissolve's sides do:
            // what is over something else still hides it.
            QImage local;
            QImage& picture = layer.fade_layers != nullptr ? layer.fade_layers->spare : local;
            render_picture(picture, fit, viewport, [&](QPainter& p) {
                paint_frame(p, in, layer.elapsed_ms);
            });
            painter.drawImage(viewport.topLeft(), picture);
        } else {
            in_canvas(painter, fit, [&] { paint_frame(painter, in, layer.elapsed_ms); });
        }
        painter.restore();
        return;
    }
    paint_dissolving(painter, layer, fit, viewport, res);
}

ScenePresentation ScenePresentation::still(const scene::SceneFrame& frame)
{
    ScenePresentation pres;
    pres.current = &frame;
    for (const auto& under : frame.stacked_below) {
        pres.below.emplace_back().current = under.get();
    }
    return pres;
}

void paint_scene_presentation(QPainter& painter,
                              const ScenePresentation& pres,
                              const CanvasFit& fit,
                              const QRectF& viewport,
                              const PaintContext& res)
{
    if (pres.current == nullptr) {
        return;
    }
    const scene::SceneFrame& current = *pres.current;
    if (res.rasters != nullptr) {
        res.rasters->begin_pass();
    }
    if (res.effects != nullptr) {
        res.effects->begin_pass();
    }

    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing
                           | QPainter::SmoothPixmapTransform);

    const QRectF canvas(0, 0, current.canvas_width, current.canvas_height);

    // Hide the stacks below only when the top background paints opaque
    // pixels across the viewport. A no-op fill (transparent, or a video with
    // no frame and no poster) still has to let them show, and mid-fade the
    // background is partly transparent for the whole transition, as it is
    // while it comes or goes with a live source shown clear.
    const scene::SceneBackground& bg_in = shown_incoming_background(pres, res);
    const bool stacks_hidden = pres.hides_below
        || (!pres.background_fading() && !background_follows_content(pres, res)
            && background_hides_stacks(bg_in, fit, background_picture(bg_in, res)));
    if (!stacks_hidden) {
        const auto cover = std::find_if(pres.below.rbegin(), pres.below.rend(),
                                        [](const auto& layer) { return layer.hides_below; });
        auto it = cover != pres.below.rend() ? std::prev(cover.base()) : pres.below.begin();
        for (; it != pres.below.end(); ++it) {
            paint_layer(painter, *it, fit, viewport, canvas, res, false);
        }
    }
    paint_layer(painter, pres, fit, viewport, canvas, res, true);
    if (res.effects != nullptr) {
        res.effects->end_pass();
    }
}

void render_scene_presentation_into(QImage& target,
                                    const ScenePresentation& pres,
                                    int viewport_w,
                                    int viewport_h,
                                    const QColor& letterbox_color,
                                    const PaintContext& res)
{
    const int w = std::max(1, viewport_w);
    const int h = std::max(1, viewport_h);
    // Premultiplied so that a transparent letterbox blends correctly while a
    // fade is in flight - keyed NDI / Blackmagic output depends on it.
    if (target.width() != w || target.height() != h
        || target.format() != QImage::Format_ARGB32_Premultiplied) {
        target = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
    }
    target.fill(letterbox_color);
    if (pres.current == nullptr) {
        return;
    }

    QPainter painter(&target);
    const CanvasFit fit =
        fit_canvas(pres.current->canvas_width, pres.current->canvas_height, w, h);
    paint_scene_presentation(painter, pres, fit, QRectF(0, 0, w, h), res);
    painter.end();
}

QImage render_scene_presentation_image(const ScenePresentation& pres,
                                       int viewport_w,
                                       int viewport_h,
                                       const QColor& letterbox_color,
                                       const PaintContext& res)
{
    QImage img;
    render_scene_presentation_into(img, pres, viewport_w, viewport_h, letterbox_color, res);
    return img;
}

QImage render_scene_frame_image(const scene::SceneFrame& frame,
                                int viewport_w,
                                int viewport_h,
                                const QColor& letterbox_color,
                                const PaintContext& resources)
{
    return render_scene_presentation_image(ScenePresentation::still(frame), viewport_w,
                                           viewport_h, letterbox_color, resources);
}

QImage paint_still(const StillPaint& still)
{
    if (!still.frame) {
        return {};
    }
    PaintContext res;
    res.cache = still.cache;
    res.now = still.now;
    res.faces = still.faces;
    SourceFrames sources = still.source_frames;
    const auto& background = still.frame->background;
    if (const auto video = background_source_of(background);
        !video.empty() && still.cache != nullptr && source_image(&sources, video) == nullptr) {
        sources[video].image = still.cache->get(background.video);
    }
    res.source_frames = &sources;
    QImage img = render_scene_frame_image(*still.frame, still.size.width(), still.size.height(),
                                          still.letterbox, res);
    return still.checkerboard ? composite_on_transparency_checkerboard(img) : img;
}

}  // namespace seventhslide::render
