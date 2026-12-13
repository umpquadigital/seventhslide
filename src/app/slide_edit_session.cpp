// SlideEditSession: the slide editor's one session, split into what the
// window reads. The commands are the two core editors'; the values go out by
// the property tables' names, as they paint.

#include "slide_edit_session.hpp"

#include "slide_edit_internal.hpp"
#include "background_theme_copier.hpp"
#include "canvas_rich_edit.hpp"
#include "entry_error.hpp"
#include "refusals.hpp"
#include "freeform_slide_render.hpp"
#include "media_controller.hpp"
#include "media_importer.hpp"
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

constexpr std::string_view k_elements = theme::k_elements_key;

}  // namespace

SlideEditSession::SlideEditSession(const session::Session& session,
                                   PreviewResources& previews,
                                   IFreeformDocumentStore& documents,
                                   ThemeController& themes,
                                   QObject* parent)
    : QObject(parent)
    , library_themes_(themes)
    , session_(&session)
    , previews_(previews)
    , library_documents_(documents)
    , documents_(&documents)
    , themes_(&themes)
    , objects_(std::make_unique<SlideObjectsSession>(*this))
    , slides_(std::make_unique<SlideSlidesSession>(*this))
    , cues_(std::make_unique<SlideCuesSession>(*this))
    , fields_(std::make_unique<SlideFieldsSession>(*this))
    , animations_(std::make_unique<SlideAnimationsSession>(*this))
    , theme_(std::make_unique<SlideThemeSession>(*this))
{
    connect(objects_.get(), &SlideObjectsSession::documentChanged, this,
            &SlideEditSession::emit_document_changed);
    connect(objects_.get(), &SlideObjectsSession::selectionChanged, this,
            &SlideEditSession::selectionChanged);
    connect(objects_.get(), &SlideObjectsSession::clipboardChanged, this,
            &SlideEditSession::clipboardChanged);
    connect(objects_.get(), &SlideObjectsSession::errorOccurred, this,
            &SlideEditSession::errorOccurred);
    // The children's values follow the document.
    connect(this, &SlideEditSession::documentChanged, slides_.get(), &SlideSlidesSession::changed);
    connect(this, &SlideEditSession::documentChanged, cues_.get(), &SlideCuesSession::changed);
    connect(this, &SlideEditSession::documentChanged, fields_.get(), &SlideFieldsSession::changed);
    connect(this, &SlideEditSession::documentChanged, animations_.get(),
            &SlideAnimationsSession::changed);
    // An edit, or another slide picked, stops a preview.
    connect(this, &SlideEditSession::documentChanged, animations_.get(),
            &SlideAnimationsSession::stop);
    connect(this, &SlideEditSession::documentChanged, theme_.get(), &SlideThemeSession::changed);
}

void SlideEditSession::edit_in(ThemeController& themes)
{
    themes_ = &themes;
    session_ = &themes.session();
    theme_->follow(themes);
}

void SlideEditSession::let_go_of(const ThemeController& themes)
{
    if (themes_ != &themes) {
        return;
    }
    cancel();
    documents_ = &library_documents_;
    edit_in(library_themes_);
}

SlideEditSession::~SlideEditSession() = default;

QString SlideEditSession::apply(const freeform::EditResult& result)
{
    return objects_->apply(result);
}

void SlideEditSession::after_edit(bool geometry_only)
{
    if (freeform_mode()) {
        // Before the rows: a thumbnail whose URL changes can paint as they do.
        slides_->mark_preview_dirty();
        bool thumbs_changed = false;
        if (geometry_only) {
            thumbs_changed = slides_->refresh_current_slide();
        } else {
            thumbs_changed = slides_->reload();
            fields_->list_.reload(freeform_);
        }
        if (thumbs_changed) {
            ++slides_->preview_revision_;
        }
    } else if (theme_mode()) {
        theme_->repaint_draft();
    }
}

void SlideEditSession::document_changed()
{
    if (freeform_mode()) {
        slides_->reload();
        fields_->list_.reload(freeform_);
    }
    // Through the objects: the stage reads them, and these reach this session.
    objects_->emit_all();
}

void SlideEditSession::emit_document_changed()
{
    ++revision_;
    emit documentChanged();
}

void SlideEditSession::view_moved()
{
    slides_->list_.set_current(freeform_.slide_range_first(), freeform_.slide_range_last(),
                               freeform_.cue_index());
    objects_->emit_all();
}

QString SlideEditSession::copy_background_into(std::string output_id,
                                               std::string theme_id,
                                               std::string slide_id)
{
    if (bg_copier_ == nullptr) {
        return tr("Background themes cannot be copied here.");
    }
    const auto opened = opened_;
    // A copy that fails at once (a theme that is gone) is the caller's to
    // report, through the return; one that fails later reports through
    // errorOccurred, once this call has returned.
    struct Outcome {
        QString failed;
        bool returned = false;
    };
    auto outcome = std::make_shared<Outcome>();
    bg_copier_->copy(output_id, theme_id, documents_->freeform_media_owner(item_id_),
                     [this, opened, slide = std::move(slide_id),
                      outcome](std::optional<freeform::BackgroundCopy> copied, QString error) {
                         if (opened != opened_ || !freeform_mode()) {
                             return;  // the editor has moved on
                         }
                         if (copied) {
                             auto result = freeform_.set_background_of(slide, copied->background,
                                                                       copied->transition);
                             if (result) {
                                 (void)apply(result);
                             }
                         }
                         if (error.isEmpty()) {
                             return;
                         }
                         if (outcome->returned) {
                             emit errorOccurred(error);
                         } else {
                             outcome->failed = std::move(error);
                         }
                     });
    outcome->returned = true;
    return outcome->failed;
}

void SlideEditSession::close_document()
{
    ++opened_;
    // Saved or not, the files brought into the item that it does not name go.
    if (mode_ == SlideEditMode::Freeform && item_id_ >= 0) {
        documents_->freeform_document_closed(item_id_);
    }
    // Saved or not, the background files the theme does not name go: a
    // picture picked and not saved, or the one a saved pick replaced.
    if (mode_ == SlideEditMode::BackgroundTheme) {
        themes_->prune_assets(theme_output_, theme_id_);
    }
    if (theme_ && theme_->pending_upload_ >= 0) {
        themes_->drop_draft_upload(std::exchange(theme_->pending_upload_, -1));
    }
    // A drag cut short by the window closing leaves no layers behind.
    themes_->drop_draft_lift();
    if (animations_) {
        animations_->stop();
    }
    freeform_.clear();
    theme_editor_.clear();
    mode_ = SlideEditMode::None;
    item_id_ = -1;
    theme_output_.clear();
    theme_kind_.clear();
    theme_id_.clear();
    theme_context_ = "song";
    slides_->preview_build_ = {};
    slides_->mark_preview_dirty();
    slides_->list_.reload(freeform_);
    fields_->list_.reload(freeform_);
}

bool SlideEditSession::openFreeform(qint64 freeform_id)
{
    // A library item's decks are the library's outputs'.
    return open_freeform(library_documents_, library_themes_, freeform_id);
}

bool SlideEditSession::openEntry(ScheduleController* schedule, qint64 entry_id)
{
    if (schedule == nullptr || schedule->themes() == nullptr) {
        return false;
    }
    // An entry's decks are its program's outputs'.
    return open_freeform(*schedule, *schedule->themes(), entry_id);
}

bool SlideEditSession::open_freeform(IFreeformDocumentStore& documents,
                                     ThemeController& themes,
                                     qint64 freeform_id)
try {
    if (freeform_id < 0) {
        return false;
    }
    auto doc = documents.load_freeform_document(freeform_id);
    if (!doc) {
        return false;
    }
    close_document();
    documents_ = &documents;
    edit_in(themes);
    const auto* primary = session_->primary_output();
    std::string output = primary != nullptr ? primary->id : std::string{};
    if (doc->decks.empty() && !output.empty()) {
        // A new item with no document yet: give it a deck to edit.
        *doc = freeform::make_document(doc->name, {output});
    } else if (!freeform::find_deck(*doc, output) && !doc->decks.empty()) {
        // The first output that is on and has a deck; the picker lists no other.
        output = doc->decks.front().output_id;
        for (const auto& oc : session_->outputs_on()) {
            if (freeform::find_deck(*doc, oc.id)) {
                output = oc.id;
                break;
            }
        }
    }
    // The editor works in each output's own pixels: lay every deck out on the
    // canvas its output paints before the operator sees it.
    freeform::fit_decks_to_canvases(*doc, build::output_deck_canvases(session_->outputs()));
    freeform_.load(std::move(*doc), output);
    mode_ = SlideEditMode::Freeform;
    item_id_ = freeform_id;
    ++opened_;
    objects_->rebind(freeform_commands_);
    slides_->reload();
    fields_->list_.reload(freeform_);
    slides_->invalidate_preview();
    objects_->emit_all();
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return false;
}

bool SlideEditSession::openTheme(ThemeController* themes, const QString& output_name,
                                 const QString& kind, const QString& theme_id)
try {
    auto* in = themes != nullptr ? themes : &library_themes_;
    auto t = in->theme_entry(output_name, kind, theme_id);
    if (!t) {
        return false;
    }
    close_document();
    edit_in(*in);
    mode_ = kind == QLatin1String("bg") ? SlideEditMode::BackgroundTheme
                                        : SlideEditMode::TextTheme;
    theme_output_ = output_name;
    theme_kind_ = kind;
    theme_id_ = theme_id;
    // A text theme opens on its kind's first context (Song, Bible, Picture);
    // a background theme has no elements, and so no context of them.
    std::optional<theme::ElementContext> first;
    theme_context_ = "bg";
    if (text_theme_mode()) {
        first = theme::primary_context(text_theme_kind());
        theme_context_ = std::string(theme::to_string(*first));
    }
    theme_editor_.load_theme(std::move(t->style), t->name,
                             theme::normalize_theme_tags(nlohmann::json(t->tags)), canvas(), first);
    objects_->rebind(theme_commands_);
    objects_->emit_all();
    // A theme just opened has no box being typed into.
    theme_->refreshDraft({});
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return false;
}

QString SlideEditSession::setName(const QString& name)
{
    if (freeform_mode()) {
        return apply(freeform_.set_name(name.trimmed().toStdString()));
    }
    if (!theme_mode()) {
        return refusal::nothing_open();
    }
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return refusal::name_required();
    }
    if (trimmed.toStdString() == theme_editor_.design().name) {
        return {};
    }
    return apply(theme_editor_.set_name(trimmed.toStdString()));
}

void SlideEditSession::setOutput(const QString& name)
{
    if (!freeform_mode()) {
        return;
    }
    freeform_.set_output(output_id_for(name));
    document_changed();
}

void SlideEditSession::setContext(const QString& context)
{
    if (!text_theme_mode()) {
        return;
    }
    // By the context's own name; one this theme's kind does not hold is not
    // there to switch to.
    const auto ctx = theme::element_context_from_string(context.toStdString());
    if (theme::kind_of(ctx) != text_theme_kind()) {
        return;
    }
    theme_context_ = std::string(theme::to_string(ctx));
    theme_editor_.set_context(ctx);
    objects_->emit_all();
    theme_->repaint_draft();
}

QString SlideEditSession::save()
try {
    if (freeform_mode()) {
        if (item_id_ < 0) {
            return tr("There is nothing to save: this is not a Freeform item of the library.");
        }
        freeform_.prune_on_save();
        // The document store owns what saving entails beyond the document
        // itself: the library row and its thumbnails, the listing, and
        // re-sending the item to the outputs when it is the one live.
        const QString error = documents_->commit_freeform_document(item_id_, freeform_.document());
        if (!error.isEmpty()) {
            return error;
        }
        cancel();
        return {};
    }
    if (theme_mode()) {
        // The controller folds the elements in (apply_elements) before it
        // saves, as it does for the draft.
        const QString error = themes_->update_theme(
            theme_output_, theme_kind_, theme_id_, name(), theme_editor_.design().style,
            theme_->tags().join(QStringLiteral(", ")), true);
        if (!error.isEmpty()) {
            return error;
        }
        cancel();
        return {};
    }
    return refusal::nothing_open();
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

void SlideEditSession::cancel()
{
    close_document();
    objects_->emit_all();
}

QString SlideEditSession::undo()
{
    return objects_->undo();
}

qint64 SlideEditSession::importMedia(bool video, const QString& url)
{
    if (media_ == nullptr) {
        return -1;
    }
    const auto kind = video ? db::MediaKind::Video : db::MediaKind::Image;
    // An empty owner (no item open) has the import refused, reported as any
    // other import's end.
    const auto owner =
        freeform_mode() && item_id_ >= 0 ? documents_->freeform_media_owner(item_id_) : std::string();
    return media_->importer().import_freeform_media(kind, {url}, owner);
}

QString SlideEditSession::redo()
{
    return objects_->redo();
}

QString SlideEditSession::mode() const
{
    switch (mode_) {
    case SlideEditMode::Freeform:
        return QStringLiteral("freeform");
    case SlideEditMode::TextTheme:
        return QStringLiteral("text");
    case SlideEditMode::BackgroundTheme:
        return QStringLiteral("bg");
    case SlideEditMode::None:
        break;
    }
    return {};
}

bool SlideEditSession::active() const
{
    return mode_ != SlideEditMode::None;
}

bool SlideEditSession::dirty() const
{
    if (freeform_mode()) {
        return freeform_.dirty();
    }
    return theme_mode() && theme_editor_.dirty();
}

bool SlideEditSession::canUndo() const
{
    return freeform_mode() ? freeform_.can_undo() : theme_mode() && theme_editor_.can_undo();
}

bool SlideEditSession::canRedo() const
{
    return freeform_mode() ? freeform_.can_redo() : theme_mode() && theme_editor_.can_redo();
}

QString SlideEditSession::name() const
{
    if (freeform_mode()) {
        return QString::fromStdString(freeform_.document().name);
    }
    return theme_mode() ? QString::fromStdString(theme_editor_.design().name) : QString();
}

geom::CanvasSize SlideEditSession::canvas() const
{
    if (freeform_mode()) {
        return model::output_canvas(session_->outputs(), freeform_.output_id());
    }
    const auto* oc =
        theme_mode() ? model::find_output_by_name(session_->outputs(), theme_output_.toStdString())
                     : nullptr;
    return oc != nullptr ? model::output_canvas(*oc) : geom::k_reference_canvas;
}

int SlideEditSession::canvasWidth() const
{
    return canvas().width;
}

int SlideEditSession::canvasHeight() const
{
    return canvas().height;
}

QString SlideEditSession::output() const
{
    if (freeform_mode()) {
        return output_name_for(freeform_.output_id());
    }
    return theme_mode() ? theme_output_ : QString();
}

QString SlideEditSession::context() const
{
    return theme_mode() ? QString::fromStdString(theme_context_) : QString();
}

theme::ThemeKind SlideEditSession::text_theme_kind() const noexcept
{
    // openTheme took the kind through ThemeController, which knows only real
    // ones; a text theme's is one of the three text kinds.
    return theme::parse_theme_kind(theme_kind_.toStdString()).value_or(theme::ThemeKind::Song);
}

QStringList SlideEditSession::contexts() const
{
    if (text_theme_mode()) {
        QStringList out;
        for (const auto ctx : theme::contexts_of(text_theme_kind())) {
            out.push_back(QString::fromUtf8(theme::to_string(ctx)));
        }
        return out;
    }
    if (theme_mode()) {
        return {QStringLiteral("bg")};
    }
    return {};
}

void SlideEditSession::apply_elements(const session::Session& show, nlohmann::json& style) const
{
    if (&show != session_ || !text_theme_mode() || !theme_editor_.active()) {
        return;
    }
    if (!style.is_object()) {
        style = nlohmann::json::object();
    }
    style[std::string(k_elements)] = theme_editor_.set().to_json();
}

void SlideEditSession::on_theme_library_changed()
{
    if (!freeform_mode()) {
        return;
    }
    slides_->reload();
    slides_->mark_preview_dirty();
}

std::string SlideEditSession::output_id_for(const QString& name) const
{
    const auto* oc = model::find_output_by_name(session_->outputs(), name.toStdString());
    return oc != nullptr ? oc->id : std::string{};
}

QString SlideEditSession::output_name_for(std::string_view output_id) const
{
    const auto* oc = model::find_output_by_id(session_->outputs(), output_id);
    return oc != nullptr ? QString::fromStdString(oc->name) : QString();
}

}  // namespace seventhslide::app
