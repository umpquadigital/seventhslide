// SlideAnimationsSession: see slide_edit_session.hpp.

#include "slide_edit_session.hpp"

#include "slide_edit_internal.hpp"
#include "background_theme_copier.hpp"
#include "canvas_rich_edit.hpp"
#include "entry_error.hpp"
#include "refusals.hpp"
#include "freeform_slide_render.hpp"
#include "media_controller.hpp"
#include "qvariant_json.hpp"
#include "requested_size.hpp"
#include "rich_line_variant.hpp"
#include "schedule_controller.hpp"
#include "text_offsets.hpp"
#include "theme_controller.hpp"

#include <seventhslide/canvas/layout.hpp>
#include <seventhslide/canvas/parts.hpp>
#include <seventhslide/canvas/property_value.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/freeform/compile.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/object_properties.hpp>
#include <seventhslide/freeform/paint.hpp>
#include <seventhslide/freeform/tokens.hpp>
#include <seventhslide/geom/shape_path.hpp>
#include <seventhslide/layout/background_fill.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/parse/lyrics_blocks.hpp>
#include <seventhslide/scene/chrome_text.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/scene/scene_builder.hpp>
#include <seventhslide/theme/element_properties.hpp>
#include <seventhslide/theme/resolved_theme.hpp>
#include <seventhslide/theme/theme_elements.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <QTime>
#include <QTimer>

#include <tuple>
#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

namespace seventhslide::app {

namespace {

/// What the Build pane calls an effect.
[[nodiscard]] QString effect_label(canvas::AnimationEffect effect)
{
    using E = canvas::AnimationEffect;
    switch (effect) {
    case E::Appear: return SlideAnimationsSession::tr("Appear");
    case E::Fade: return SlideAnimationsSession::tr("Fade in");
    case E::FlyIn: return SlideAnimationsSession::tr("Fly in");
    case E::Wipe: return SlideAnimationsSession::tr("Wipe in");
    case E::Zoom: return SlideAnimationsSession::tr("Zoom in");
    case E::Float: return SlideAnimationsSession::tr("Float in");
    case E::Pulse: return SlideAnimationsSession::tr("Pulse");
    case E::Grow: return SlideAnimationsSession::tr("Grow");
    case E::Disappear: return SlideAnimationsSession::tr("Disappear");
    case E::FadeOut: return SlideAnimationsSession::tr("Fade out");
    case E::FlyOut: return SlideAnimationsSession::tr("Fly out");
    case E::WipeOut: return SlideAnimationsSession::tr("Wipe out");
    case E::ZoomOut: return SlideAnimationsSession::tr("Zoom out");
    case E::FloatOut: return SlideAnimationsSession::tr("Float out");
    }
    return {};
}

[[nodiscard]] QString kind_name(canvas::AnimationKind kind)
{
    switch (kind) {
    case canvas::AnimationKind::Exit:
        return QStringLiteral("exit");
    case canvas::AnimationKind::Emphasis:
        return QStringLiteral("emphasis");
    case canvas::AnimationKind::Entrance:
        break;
    }
    return QStringLiteral("entrance");
}

[[nodiscard]] QString trigger_label(canvas::AnimationTrigger trigger)
{
    switch (trigger) {
    case canvas::AnimationTrigger::WithPrevious:
        return SlideAnimationsSession::tr("with previous");
    case canvas::AnimationTrigger::AfterPrevious:
        return SlideAnimationsSession::tr("after previous");
    case canvas::AnimationTrigger::OnClick:
        break;
    }
    return SlideAnimationsSession::tr("on click");
}

/// What the Build pane calls ``obj``: its words, else its kind.
[[nodiscard]] QString object_label(const freeform::Object& obj)
{
    const auto words = plain_of(obj).simplified();
    if (!words.isEmpty()) {
        return words.length() > 28 ? words.left(27) + QChar(0x2026) : words;
    }
    return QString::fromUtf8(canvas::to_string(obj.type));
}

}  // namespace

SlideAnimationsSession::SlideAnimationsSession(SlideEditSession& owner)
    : QObject(&owner)
    , owner_(owner)
{
}

SlideAnimationsSession::~SlideAnimationsSession() = default;

QVariantList SlideAnimationsSession::list() const
{
    QVariantList out;
    if (!owner_.freeform_mode()) {
        return out;
    }
    const auto* slide = owner_.freeform_.current_slide();
    int step = 0;
    int index = 0;
    for (const auto& [object_id, a] : owner_.freeform_.slide_animations()) {
        QString name;
        if (slide != nullptr) {
            for (const auto& obj : slide->objects) {
                if (obj.id == object_id) {
                    name = object_label(obj);
                }
            }
        }
        const bool click = a.trigger == canvas::AnimationTrigger::OnClick;
        if (click) {
            ++step;
        }
        out.push_back(QVariantMap{
            {QStringLiteral("objectId"), QString::fromStdString(object_id)},
            {QStringLiteral("order"), a.order},
            {QStringLiteral("index"), index++},
            {QStringLiteral("effect"), QString::fromUtf8(canvas::to_string(a.effect))},
            {QStringLiteral("kind"), kind_name(canvas::animation_kind(a.effect))},
            {QStringLiteral("sided"), canvas::animation_has_direction(a.effect)},
            {QStringLiteral("trigger"), QString::fromUtf8(canvas::to_string(a.trigger))},
            {QStringLiteral("direction"), QString::fromUtf8(model::to_string(a.direction))},
            {QStringLiteral("durationMs"), a.duration_ms},
            {QStringLiteral("delayMs"), a.delay_ms},
            {QStringLiteral("name"), name},
            {QStringLiteral("step"), click ? step : 0},
            {QStringLiteral("summary"),
             QStringLiteral("%1 \u00b7 %2 \u00b7 %3 s")
                 .arg(effect_label(a.effect), trigger_label(a.trigger),
                      QString::number(a.duration_ms / 1000.0, 'f', 1))},
        });
    }
    return out;
}

QVariantList SlideAnimationsSession::effects()
{
    // AnimationEffect is numbered in that order, from Appear to FloatOut.
    QVariantList out;
    for (int i = 0; i <= static_cast<int>(canvas::AnimationEffect::FloatOut); ++i) {
        const auto effect = static_cast<canvas::AnimationEffect>(i);
        out.push_back(QVariantMap{
            {QStringLiteral("value"), QString::fromUtf8(canvas::to_string(effect))},
            {QStringLiteral("label"), effect_label(effect)},
            {QStringLiteral("kind"), kind_name(canvas::animation_kind(effect))},
            {QStringLiteral("sided"), canvas::animation_has_direction(effect)},
        });
    }
    return out;
}

QVariantMap SlideAnimationsSession::ranges()
{
    const canvas::Range ms{0, canvas::k_max_animation_ms};
    return to_qvariant(nlohmann::json{{"duration_ms", ms}, {"delay_ms", ms}}).toMap();
}

QString SlideAnimationsSession::add(const QString& effect)
{
    if (!owner_.freeform_mode()) {
        return refusal::nothing_open();
    }
    return owner_.apply(
        owner_.freeform_.add_animation(canvas::animation_effect_from_string(effect.toStdString())));
}

QString SlideAnimationsSession::set(const QString& object_id, int order, const QString& field,
                                    const QVariant& value)
{
    if (!owner_.freeform_mode()) {
        return refusal::nothing_open();
    }
    std::optional<canvas::Animation> now;
    for (const auto& [id, a] : owner_.freeform_.slide_animations()) {
        if (id == object_id.toStdString() && a.order == order) {
            now = a;
        }
    }
    if (!now) {
        return tr("That animation is no longer on the slide.");
    }
    const auto text = value.toString().toStdString();
    if (field == QLatin1String("effect")) {
        now->effect = canvas::animation_effect_from_string(text);
    } else if (field == QLatin1String("trigger")) {
        now->trigger = canvas::animation_trigger_from_string(text);
    } else if (field == QLatin1String("direction")) {
        now->direction = model::transition_direction_from_string(text);
    } else if (field == QLatin1String("duration_ms")) {
        now->duration_ms = value.toInt();
    } else if (field == QLatin1String("delay_ms")) {
        now->delay_ms = value.toInt();
    } else {
        return tr("That is not a setting an animation has.");
    }
    return owner_.apply(owner_.freeform_.set_animation(object_id.toStdString(), order, *now));
}

QString SlideAnimationsSession::remove(const QString& object_id, int order)
{
    if (!owner_.freeform_mode()) {
        return refusal::nothing_open();
    }
    return owner_.apply(owner_.freeform_.remove_animation(object_id.toStdString(), order));
}

QString SlideAnimationsSession::move(int from, int to)
{
    if (!owner_.freeform_mode()) {
        return refusal::nothing_open();
    }
    return owner_.apply(owner_.freeform_.move_animation(from, to));
}

render::ScenePresenter* SlideAnimationsSession::presenter()
{
    if (!presenter_) {
        presenter_ = std::make_unique<render::ScenePresenter>();
        presenter_->set_font_faces(&owner_.previews_.measurer().faces());
        // The previews' cache, which follows the library open now and the
        // pictures that arrive in it.
        presenter_->share_image_cache(owner_.previews_.shared_image_cache());
    }
    return presenter_.get();
}

void SlideAnimationsSession::play()
{
    if (!owner_.freeform_mode()) {
        return;
    }
    const auto run = ++run_;
    auto* p = presenter();
    // Nothing first, so the slide comes in by its transition.
    const auto [w, h] = owner_.canvas();
    scene::SceneFrame empty;
    empty.canvas_width = w;
    empty.canvas_height = h;
    p->present(scene::share_frame(empty));
    p->settle();
    if (!playing_) {
        playing_ = true;
        emit playingChanged();
    }
    play_step(0, run);
}

void SlideAnimationsSession::stop()
{
    ++run_;
    if (playing_) {
        playing_ = false;
        emit playingChanged();
    }
}

void SlideAnimationsSession::play_step(int step, std::uint64_t run)
{
    if (run != run_ || !owner_.freeform_mode()) {
        return;
    }
    owner_.slides_->ensure_preview_build();
    const auto& built = owner_.slides_->preview_build_;
    const auto& output = owner_.freeform_.output_id();
    const auto rt = std::find_if(built.outputs.begin(), built.outputs.end(),
                                 [&](const build::OutputRuntime& r) { return r.output_id == output; });
    const int slide = owner_.freeform_.slide_index();
    if (rt == built.outputs.end() || slide < 0
        || slide >= static_cast<int>(rt->compiled_slides.size())) {
        stop();
        return;
    }
    const int steps = static_cast<int>(rt->compiled_slides[static_cast<std::size_t>(slide)].steps.size());
    if (step >= steps) {
        QTimer::singleShot(900, this, [this, run] {
            if (run == run_) {
                stop();
            }
        });
        return;
    }
    const auto [w, h] = owner_.canvas();
    scene::SceneFrameRequest req{
        .runtime = *rt,
        .mode = scene::SceneMode::Freeform,
        .canvas_width = w,
        .canvas_height = h,
        .slide_index = slide,
        .extras = {},
        .measurer = &owner_.previews_.measurer(),
        .line_index = -1,
        .step = step,
        .animate_step = true,
        .within_slide = step > 0,
    };
    auto frame = scene::build_scene_frame(req);
    const int ms = std::max(frame.content_transition.plays() ? frame.content_transition.duration_ms : 0,
                            frame.builds_end_ms);
    presenter()->present(scene::share_frame(std::move(frame)));
    // The next step once this one has played, as a click would.
    QTimer::singleShot(ms + 700, this, [this, step, run] { play_step(step + 1, run); });
}

}  // namespace seventhslide::app
