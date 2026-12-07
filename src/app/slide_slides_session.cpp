// SlideSlidesSession: see slide_edit_session.hpp.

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

[[nodiscard]] const freeform::SlideBackground* current_slide_background(
    const freeform::Editor& editor)
{
    const auto* slide = editor.current_slide();
    return slide ? &slide->background : nullptr;
}

}  // namespace

SlideSlidesSession::SlideSlidesSession(SlideEditSession& owner)
    : QObject(&owner)
    , owner_(owner)
    , list_(this)
{
}

bool SlideSlidesSession::reload()
{
    const auto [width, height] = owner_.canvas();
    return list_.reload(owner_.freeform_, width, height, owner_.previews_.theme_revision());
}

bool SlideSlidesSession::refresh_current_slide()
{
    const auto [width, height] = owner_.canvas();
    return list_.refresh_slide(owner_.freeform_, owner_.freeform_.slide_index(), width, height,
                               owner_.previews_.theme_revision());
}

void SlideSlidesSession::invalidate_preview()
{
    ++preview_revision_;
    mark_preview_dirty();
}

void SlideSlidesSession::mark_preview_dirty()
{
    preview_build_dirty_ = true;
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
    if (!owner_.freeform_mode() || owner_.freeform_.slide_count() <= 0) {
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
    const auto r = owner_.freeform_.copy_slides();
    if (!r) {
        return QString::fromStdString(r.error);
    }
    emit owner_.clipboardChanged();
    emit owner_.objects_->clipboardChanged();
    return {};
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
    switch (bg.kind) {
    case freeform::SlideBackgroundKind::Video:
        bg.video = v;
        break;
    case freeform::SlideBackgroundKind::Color:
        // No colour given: keep the slide's, or start on what an empty one paints.
        if (!v.empty()) {
            bg.color = v;
        } else if (const auto* now = current_slide_background(owner_.freeform_);
                   now != nullptr && now->kind == freeform::SlideBackgroundKind::Color
                   && !now->color.empty()) {
            bg.color = now->color;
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

QString SlideSlidesSession::setBackgroundTransition(const QString& type, int duration_ms)
{
    return owner_.apply(
        owner_.freeform_.set_slide_background_transition(spec_from_qml(type, duration_ms)));
}

QString SlideSlidesSession::copyBackgroundTheme(const QString& theme_id)
{
    const auto* slide = owner_.freeform_mode() ? owner_.freeform_.current_slide() : nullptr;
    if (slide == nullptr || theme_id.isEmpty()) {
        return tr("There is no slide to copy the background onto.");
    }
    return owner_.copy_background_into(owner_.freeform_.output_id(), theme_id.toStdString(),
                                       slide->id);
}

QString SlideSlidesSession::setSlideTransition(const QString& type, int duration_ms, bool all,
                                              const QString& direction)
{
    if (!owner_.freeform_mode()) {
        return refusal::nothing_open();
    }
    return owner_.apply(
        owner_.freeform_.set_slide_transition(spec_from_qml(type, duration_ms, direction), all));
}

QStringList SlideSlidesSession::deckOutputs() const
{
    QStringList out;
    if (!owner_.freeform_mode()) {
        return out;
    }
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
    const auto* slide = owner_.freeform_mode() ? owner_.freeform_.current_slide() : nullptr;
    return slide ? QString::fromStdString(slide->id) : QString();
}

int SlideSlidesSession::index() const
{
    return owner_.freeform_mode() ? owner_.freeform_.slide_index() : 0;
}

int SlideSlidesSession::count() const
{
    return owner_.freeform_mode() ? owner_.freeform_.slide_count() : 0;
}

QString SlideSlidesSession::notes() const
{
    const auto* slide = owner_.freeform_mode() ? owner_.freeform_.current_slide() : nullptr;
    return slide ? QString::fromStdString(slide->notes) : QString();
}

QString SlideSlidesSession::setNotes(const QString& notes)
{
    return owner_.apply(owner_.freeform_.set_slide_notes(notes.toStdString()));
}

QVariantMap SlideSlidesSession::background() const
{
    QVariantMap m;
    const auto* bg = owner_.freeform_mode() ? current_slide_background(owner_.freeform_) : nullptr;
    m.insert(QStringLiteral("kind"),
             bg ? QString::fromUtf8(freeform::to_string(bg->kind)) : QStringLiteral("inherit"));
    m.insert(QStringLiteral("color"), bg ? QString::fromStdString(bg->color) : QString());
    m.insert(QStringLiteral("image"), bg ? QString::fromStdString(bg->image) : QString());
    m.insert(QStringLiteral("video"), bg ? QString::fromStdString(bg->video) : QString());
    const auto* slide = owner_.freeform_mode() ? owner_.freeform_.current_slide() : nullptr;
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

void SlideSlidesSession::ensure_preview_build() const
{
    if (!owner_.freeform_mode()) {
        preview_build_ = {};
        preview_build_dirty_ = true;
        return;
    }
    if (!preview_build_dirty_ && !preview_build_.outputs.empty()) {
        return;
    }
    preview_build_ = build_freeform_slides(owner_.freeform_.document(), owner_.session_->outputs(),
                                           owner_.session_->theme_priority(), owner_.previews_);
    preview_build_dirty_ = false;
}

QImage SlideSlidesSession::render_preview(const QString& output, int slide_index,
                                          const QSize& size, const QString& slide_id) const
{
    return finish_preview(prepare_preview(output, slide_index, size, slide_id));
}

PreviewJob SlideSlidesSession::prepare_preview(const QString& output, int slide_index,
                                               const QSize& size, const QString& slide_id) const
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
    int resolved = slide_index;
    if (!slide_id.isEmpty() && deck != nullptr) {
        const auto want = slide_id.toStdString();
        resolved = -1;
        for (int i = 0; i < deck->slide_count(); ++i) {
            if (deck->slides[static_cast<std::size_t>(i)].id == want) {
                resolved = i;
                break;
            }
        }
    }
    if (resolved < 0) {
        return {};
    }
    const auto& outputs = owner_.session_->outputs();
    const auto oc = std::find_if(outputs.begin(), outputs.end(),
                                 [&](const model::OutputConfig& o) { return o.id == output_id; });
    if (oc == outputs.end()) {
        return {};
    }
    // The output is laid out on the thread that finishes the thumbnail, from
    // copies made here, once for all its slides until the document changes.
    auto& shared = preview_builds_[output_id];
    if (!shared) {
        if (!preview_document_) {
            preview_document_ = std::make_shared<const freeform::Document>(editor.document());
        }
        shared = std::make_shared<SharedPreviewBuild>();
        shared->document = preview_document_;
        shared->output = *oc;
        shared->theme_priority = owner_.session_->theme_priority();
    }
    const auto canvas = model::output_canvas(outputs, output_id);
    QSize want = size_or(
        size, QSize(320, std::max(1, 320 * canvas.height / std::max(1, canvas.width))));
    const int max_edge = std::max(want.width(), want.height());
    if (max_edge > 512) {
        want = want.scaled(512, 512, Qt::KeepAspectRatio);
    }
    return {.lay_out = [shared, output_id, canvas, resolved, want,
                        &previews = owner_.previews_]() -> std::optional<render::StillPaint> {
        std::call_once(shared->once, [&] {
            shared->result = build_freeform_slides(*shared->document, {shared->output},
                                                   shared->theme_priority, previews);
        });
        for (const auto& rt : shared->result.outputs) {
            if (rt.output_id == output_id) {
                return freeform_slide_still(rt, canvas, resolved, want, previews);
            }
        }
        return std::nullopt;
    }};
}

}  // namespace seventhslide::app
