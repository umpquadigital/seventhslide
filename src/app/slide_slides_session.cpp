#include "slide_edit_session.hpp"

#include "slide_edit_internal.hpp"
#include "refusals.hpp"
#include "freeform_slide_render.hpp"
#include "requested_size.hpp"

#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/layout/background_fill.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/transition.hpp>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

namespace seventhslide::app {

SlideSlidesSession::SlideSlidesSession(SlideEditSession& owner)
    : QObject(&owner)
    , owner_(owner)
    , list_(this)
{
}

void SlideSlidesSession::reload()
{
    const auto [width, height] = owner_.canvas();
    list_.reload(owner_.freeform_, width, height, owner_.previews_.theme_revision());
}

void SlideSlidesSession::refresh_current_slide()
{
    const auto [width, height] = owner_.canvas();
    list_.refresh_slide(owner_.freeform_, owner_.freeform_.slide_index(), width, height,
                        owner_.previews_.theme_revision());
}

void SlideSlidesSession::mark_preview_dirty()
{
    preview_document_.reset();
    preview_builds_.clear();
}

void SlideSlidesSession::select(int index)
{
    if (!owner_.freeform_mode()) {
        return;
    }
    owner_.freeform_.select_slide(index);
    owner_.view_moved();
}

void SlideSlidesSession::extendTo(int index)
{
    if (!owner_.freeform_mode()) {
        return;
    }
    owner_.freeform_.extend_slide_selection(index);
    owner_.view_moved();
}

void SlideSlidesSession::selectAll()
{
    if (!owner_.freeform_mode()) {
        return;
    }
    owner_.freeform_.select_all_slides();
    owner_.view_moved();
}

int SlideSlidesSession::selectedCount() const
{
    if (owner_.freeform_.slide_count() <= 0) {
        return 0;
    }
    return owner_.freeform_.slide_range_last() - owner_.freeform_.slide_range_first() + 1;
}

QString SlideSlidesSession::insert()
{
    return owner_.apply(owner_.freeform_.insert_slide());
}

QString SlideSlidesSession::duplicate()
{
    return owner_.apply(owner_.freeform_.duplicate_slide());
}

QString SlideSlidesSession::remove()
{
    return owner_.apply(owner_.freeform_.delete_slide());
}

QString SlideSlidesSession::reorder(int from, int to)
{
    return owner_.apply(owner_.freeform_.reorder_slides(from, to));
}

QString SlideSlidesSession::copy()
{
    return owner_.objects_->apply_copy(owner_.freeform_.copy_slides());
}

QString SlideSlidesSession::placeThumb(int slide_index, int last_cue)
{
    return owner_.apply(owner_.freeform_.place_slide_thumb(slide_index, last_cue));
}

QString SlideSlidesSession::setBackground(const QString& kind, const QString& value)
{
    freeform::SlideBackground bg;
    bg.kind = freeform::slide_background_kind_from_string(kind.toStdString());
    const auto v = value.toStdString();
    const auto* now = owner_.freeform_.current_slide();
    switch (bg.kind) {
    case freeform::SlideBackgroundKind::Video:
        bg.video = v;
        // Another video loops as the one before it did.
        if (now != nullptr) {
            bg.video_loop_fade_ms = now->background.video_loop_fade_ms;
        }
        break;
    case freeform::SlideBackgroundKind::Color:
        // No colour given: keep the slide's, or start on what an empty one paints.
        if (!v.empty()) {
            bg.color = v;
        } else if (now != nullptr && now->background.kind == freeform::SlideBackgroundKind::Color
                   && !now->background.color.empty()) {
            bg.color = now->background.color;
        } else {
            bg.color = layout::k_default_fill_color;
        }
        break;
    case freeform::SlideBackgroundKind::Image:
        bg.image = v;
        break;
    case freeform::SlideBackgroundKind::None:
        break;
    }
    return owner_.apply(owner_.freeform_.set_slide_background(std::move(bg)));
}

QString SlideSlidesSession::setBackgroundLoopFade(int duration_ms)
{
    const auto* slide = owner_.freeform_.current_slide();
    if (slide == nullptr || slide->background.kind != freeform::SlideBackgroundKind::Video) {
        return tr("The slide has no background video.");
    }
    auto bg = slide->background;
    bg.video_loop_fade_ms = std::max(0, duration_ms);
    return owner_.apply(owner_.freeform_.set_slide_background(std::move(bg)));
}

QString SlideSlidesSession::setBackgroundTransition(const QString& type, int duration_ms)
{
    return owner_.apply(
        owner_.freeform_.set_slide_background_transition(spec_from_qml(type, duration_ms)));
}

QString SlideSlidesSession::copyBackgroundTheme(const QString& theme_id)
{
    const auto* slide = owner_.freeform_.current_slide();
    if (slide == nullptr || theme_id.isEmpty()) {
        return tr("There is no slide to copy the background onto.");
    }
    return owner_.copy_background_into(owner_.freeform_.output_id(), theme_id.toStdString(),
                                       slide->id);
}

QString SlideSlidesSession::setSlideTransition(const QString& type, int duration_ms,
                                              const QString& direction)
{
    if (!owner_.freeform_mode()) {
        return refusal::nothing_open();
    }
    return owner_.apply(
        owner_.freeform_.set_slide_transition(spec_from_qml(type, duration_ms, direction)));
}

QStringList SlideSlidesSession::deckOutputs() const
{
    QStringList out;
    const auto& current = owner_.freeform_.output_id();
    const auto& on = owner_.session_->outputs_on();
    for (const auto& oc : owner_.session_->outputs()) {
        const bool is_on = std::ranges::any_of(on, [&](const auto& o) { return o.id == oc.id; });
        if (oc.id == current
            || (is_on && freeform::find_deck(owner_.freeform_.document(), oc.id))) {
            out.push_back(QString::fromStdString(oc.name));
        }
    }
    return out;
}

QString SlideSlidesSession::currentId() const
{
    const auto* slide = owner_.freeform_.current_slide();
    return slide ? QString::fromStdString(slide->id) : QString();
}

int SlideSlidesSession::index() const
{
    return owner_.freeform_.slide_index();
}

int SlideSlidesSession::count() const
{
    return owner_.freeform_.slide_count();
}

QString SlideSlidesSession::notes() const
{
    const auto* slide = owner_.freeform_.current_slide();
    return slide ? QString::fromStdString(slide->notes) : QString();
}

QString SlideSlidesSession::setNotes(const QString& notes)
{
    return owner_.apply(owner_.freeform_.set_slide_notes(notes.toStdString()));
}

QVariantMap SlideSlidesSession::background() const
{
    QVariantMap m;
    const auto* slide = owner_.freeform_.current_slide();
    const auto bg = slide ? slide->background : freeform::SlideBackground{};
    m.insert(QStringLiteral("kind"), QString::fromUtf8(freeform::to_string(bg.kind)));
    m.insert(QStringLiteral("color"), QString::fromStdString(bg.color));
    m.insert(QStringLiteral("image"), QString::fromStdString(bg.image));
    m.insert(QStringLiteral("video"), QString::fromStdString(bg.video));
    m.insert(QStringLiteral("video_loop_fade_ms"), bg.video_loop_fade_ms);
    // Unset is a cut: nothing of a theme's reaches a Freeform.
    const auto tr = slide && slide->background_transition ? *slide->background_transition
                                                          : model::Transition{};
    m.insert(QStringLiteral("transition_type"), transition_type_label(tr));
    m.insert(QStringLiteral("transition_ms"), tr.duration_ms);
    const auto own = slide && slide->transition ? *slide->transition : model::Transition{};
    m.insert(QStringLiteral("slide_transition_type"), transition_type_label(own));
    m.insert(QStringLiteral("slide_transition_ms"), own.duration_ms);
    m.insert(QStringLiteral("slide_transition_direction"),
             QString::fromUtf8(model::to_string(own.direction)));
    return m;
}

const build::OutputRuntime& SlideSlidesSession::SharedPreviewBuild::runtime(
    PreviewResources& previews)
{
    std::call_once(once, [&] {
        result = build_freeform_slides(*document, {output}, theme_priority, organization_name, previews);
    });
    return result.outputs.front();
}

std::shared_ptr<SlideSlidesSession::SharedPreviewBuild> SlideSlidesSession::shared_build(
    const std::string& output_id) const
{
    const auto* oc = model::find_output_by_id(owner_.session_->outputs(), output_id);
    if (oc == nullptr) {
        return nullptr;
    }
    auto& shared = preview_builds_[output_id];
    if (!shared) {
        if (!preview_document_) {
            preview_document_ =
                std::make_shared<const freeform::Document>(owner_.freeform_.document());
        }
        shared = std::make_shared<SharedPreviewBuild>();
        shared->document = preview_document_;
        shared->output = *oc;
        shared->theme_priority = owner_.session_->theme_priority();
        shared->organization_name = owner_.session_->organization_name();
    }
    return shared;
}

PreviewJob SlideSlidesSession::prepare_preview(const QString& output, const QSize& size,
                                               const QString& slide_id) const
{
    if (!owner_.freeform_mode()) {
        return {};
    }
    const auto& editor = owner_.freeform_;
    const std::string output_id = output.isEmpty() ? editor.output_id() : output.toStdString();
    const auto* deck = freeform::find_deck(editor.document(), output_id);
    if (deck == nullptr) {
        deck = editor.current_deck();
    }
    if (deck == nullptr) {
        return {};
    }
    const auto slide =
        std::ranges::find(deck->slides, slide_id.toStdString(), &freeform::Slide::id);
    if (slide == deck->slides.end()) {
        return {};
    }
    const auto slide_index = static_cast<int>(slide - deck->slides.begin());
    // The output is laid out on the thread that finishes the thumbnail, from
    // copies made here, once for all its slides until the document changes.
    const auto shared = shared_build(output_id);
    if (!shared) {
        return {};
    }
    const auto canvas = model::output_canvas(shared->output);
    QSize want = size_or(size, QSize(320, std::max(1, 320 * canvas.height / canvas.width)));
    const int max_edge = std::max(want.width(), want.height());
    if (max_edge > 512) {
        want = want.scaled(512, 512, Qt::KeepAspectRatio);
    }
    return {.lay_out = [shared, canvas, slide_index, want,
                        &previews = owner_.previews_]() -> std::optional<render::StillPaint> {
        return freeform_slide_still(shared->runtime(previews), canvas, slide_index, want, previews);
    }};
}

}  // namespace seventhslide::app
