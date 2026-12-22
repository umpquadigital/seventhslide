// SlideThemeSession: see slide_edit_session.hpp.

#include "slide_edit_session.hpp"

#include "slide_edit_internal.hpp"
#include "background_theme_copier.hpp"
#include "canvas_rich_edit.hpp"
#include "entry_error.hpp"
#include "refusals.hpp"
#include "freeform_slide_render.hpp"
#include "media_controller.hpp"
#include "object_geometry_qml.hpp"
#include "qvariant_json.hpp"
#include "requested_size.hpp"
#include "rich_line_variant.hpp"
#include "schedule_controller.hpp"
#include "text_offsets.hpp"
#include "theme_controller.hpp"

#include <seventhslide/canvas/layout.hpp>
#include <seventhslide/canvas/object_list.hpp>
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
#include <set>
#include <utility>

namespace seventhslide::app {

namespace {

[[nodiscard]] QVariantMap insert_kind(const char* id, const QString& label, const char* icon,
                                      const char* type, const char* binding,
                                      const char* menu = nullptr)
{
    QVariantMap m{
        {QStringLiteral("id"), QString::fromUtf8(id)},
        {QStringLiteral("label"), label},
        {QStringLiteral("icon"), QString::fromUtf8(icon)},
        {QStringLiteral("type"), QString::fromUtf8(type)},
        {QStringLiteral("binding"), QString::fromUtf8(binding)},
    };
    if (menu != nullptr) {
        m.insert(QStringLiteral("menu"), QString::fromUtf8(menu));
    }
    return m;
}

}  // namespace

SlideThemeSession::SlideThemeSession(SlideEditSession& owner)
    : QObject(&owner)
    , owner_(owner)
{
    follow(*owner_.themes_);
}

void SlideThemeSession::follow(ThemeController& themes)
{
    // An upload under way was for the show it left.
    if (followed_ != nullptr) {
        QObject::disconnect(followed_, nullptr, this, nullptr);
    }
    followed_ = &themes;
    connect(followed_, &ThemeController::assetUploadFinished, this,
            &SlideThemeSession::on_asset_upload_finished);
    connect(followed_, &ThemeController::assetDrafted, this,
            [this](qint64 request_id, const QString& url) {
                if (request_id == pending_upload_) {
                    pending_url_ = url;
                }
            });
}

void SlideThemeSession::setTags(const QStringList& tags)
{
    if (!owner_.theme_mode()) {
        return;
    }
    auto normalized = theme::normalize_theme_tags(to_json(tags));
    if (normalized == owner_.theme_editor_.design().tags) {
        return;
    }
    commit(owner_.theme_editor_.set_tags(std::move(normalized)));
}

void SlideThemeSession::setSetting(const QString& key, const QVariant& value)
{
    if (!owner_.theme_mode() || key.isEmpty()) {
        return;
    }
    auto style = owner_.theme_editor_.design().style;
    style[key.toStdString()] = to_json(value);
    commit(owner_.theme_editor_.set_style(std::move(style)));
}

void SlideThemeSession::setSlideBreaks(const QString& breaks, const QString& output_id)
{
    if (!owner_.text_theme_mode()) {
        return;
    }
    auto style = owner_.theme_editor_.design().style;
    theme::set_slide_breaks(style, theme::slide_breaks_from_string(breaks.toStdString()),
                            output_id.toStdString());
    commit(owner_.theme_editor_.set_style(std::move(style)));
}

void SlideThemeSession::setContextTransition(const QString& type, int duration_ms,
                                             const QString& direction)
{
    if (!owner_.text_theme_mode()) {
        return;
    }
    model::Transition spec;
    spec.type = model::transition_type_from_string(type.toStdString());
    spec.duration_ms = std::max(0, duration_ms);
    spec.direction = model::transition_direction_from_string(direction.toStdString());
    auto style = owner_.theme_editor_.design().style;
    theme::set_context_transition(style, theme::element_context_from_string(owner_.theme_context_),
                                  spec);
    commit(owner_.theme_editor_.set_style(std::move(style)));
}

void SlideThemeSession::commit(const freeform::EditResult& result)
{
    if (const QString error = owner_.apply(result); !error.isEmpty()) {
        emit owner_.errorOccurred(error);
    }
}

void SlideThemeSession::refreshDraft(const QString& suppress_id)
{
    suppress_id_ = suppress_id;
    repaint_draft();
}

void SlideThemeSession::liftDraft(const QStringList& ids)
{
    if (!owner_.text_theme_mode()) {
        return;
    }
    std::set<std::string> lifted;
    for (const auto& id : ids) {
        lifted.insert(id.toStdString());
    }
    owner_.themes_->lift_draft(owner_.theme_editor_.current(), lifted);
}

void SlideThemeSession::previewGeometries(const QVariantList& geometries)
{
    const auto ctx = owner_.theme_editor_.context();
    if (!owner_.text_theme_mode() || !ctx) {
        return;
    }
    // A copy of the elements at the gesture's geometry, in whole pixels as
    // the editor keeps them; the theme itself is edited once, when the
    // gesture ends.
    theme::ElementSet set = owner_.theme_editor_.set();
    if (!canvas::list_set_geometries(set.at(*ctx), geometries_from_qml(geometries),
                                     freeform::GeometryUnits::WholePixels)
             .ok) {
        return;
    }
    auto style = owner_.theme_editor_.design().style;
    style[std::string(theme::k_elements_key)] = set.to_json();
    owner_.themes_->show_draft(owner_.theme_output_, owner_.theme_kind_, owner_.context(),
                               std::move(style), suppress_id_);
}

void SlideThemeSession::dropLift()
{
    owner_.themes_->drop_draft_lift();
}

void SlideThemeSession::repaint_draft()
{
    if (!owner_.theme_mode()) {
        return;
    }
    owner_.themes_->update_draft_preview(owner_.theme_output_, owner_.theme_kind_,
                                        owner_.context(), owner_.theme_editor_.design().style,
                                        suppress_id_);
}

void SlideThemeSession::uploadAsset(const QString& slot, const QString& local_path)
{
    if (!owner_.theme_mode()) {
        return;
    }
    if (pending_upload_ >= 0) {
        owner_.themes_->drop_draft_upload(pending_upload_);
    }
    pending_slot_ = slot;
    pending_url_.clear();
    // Into the draft only: the saved theme changes when it is saved, and a
    // copy not kept goes when the editor closes.
    pending_upload_ =
        owner_.themes_->upload_asset(owner_.theme_output_, owner_.theme_id_, slot, local_path, true);
}

QString SlideThemeSession::clearAsset(const QString& slot)
{
    if (!owner_.theme_mode()) {
        return refusal::nothing_open();
    }
    if (slot != QLatin1String("bg") && slot != QLatin1String("bg_video")) {
        return refusal::unknown_asset_slot();
    }
    put_asset_slot(slot, {});
    return {};
}

void SlideThemeSession::on_asset_upload_finished(qint64 request_id, const QString& error)
{
    if (request_id != pending_upload_) {
        return;
    }
    pending_upload_ = -1;
    const QString slot = std::exchange(pending_slot_, QString());
    const QString url = std::exchange(pending_url_, QString());
    if (!error.isEmpty()) {
        emit owner_.errorOccurred(error);
        return;
    }
    put_asset_slot(slot, url);
}

void SlideThemeSession::put_asset_slot(const QString& slot, const QString& url)
{
    if (slot != QLatin1String("bg") && slot != QLatin1String("bg_video")) {
        return;
    }
    const bool video = slot == QLatin1String("bg_video");
    auto style = owner_.theme_editor_.design().style;
    style[video ? "background_video" : "background_image"] = url.toStdString();
    if (!url.isEmpty()) {
        style["background_type"] = video ? "video" : "image";
    }
    commit(owner_.theme_editor_.set_style(std::move(style)));
}

QString SlideThemeSession::kind() const
{
    return owner_.theme_mode() ? owner_.theme_kind_ : QString();
}

QString SlideThemeSession::themeId() const
{
    return owner_.theme_mode() ? owner_.theme_id_ : QString();
}

QStringList SlideThemeSession::tags() const
{
    QStringList out;
    if (owner_.theme_mode()) {
        for (const auto& tag : owner_.theme_editor_.design().tags) {
            out.push_back(QString::fromStdString(tag));
        }
    }
    return out;
}

QVariantMap SlideThemeSession::settings() const
{
    if (!owner_.theme_mode()) {
        return {};
    }
    return owner_.themes_->style_settings(owner_.theme_editor_.design().style);
}

QVariantMap SlideThemeSession::settingRanges() const
{
    return to_qvariant(theme::theme_behavior_ranges()).toMap();
}

QVariantList SlideThemeSession::insertKinds() const
{
    QVariantList out;
    if (!owner_.text_theme_mode()) {
        return out;
    }
    const auto ctx = theme::element_context_from_string(owner_.theme_context_);
    const auto has = [&](theme::ElementBinding binding) {
        return std::ranges::any_of(owner_.theme_editor_.current(), [&](const theme::Element& el) {
            return el.binding == binding;
        });
    };
    out.push_back(insert_kind("text", tr("Text box"), "textBox", "text", "static"));
    if (ctx == theme::ElementContext::Song && !has(theme::ElementBinding::Lyrics)) {
        out.push_back(insert_kind("lyrics", tr("Lyrics box"), "song", "text", "lyrics"));
    }
    if (theme::binding_fits_context(ctx, theme::ElementBinding::Upcoming)) {
        out.push_back(insert_kind("upcoming", tr("Upcoming lines"), "advance", "text", "upcoming"));
    }
    if (ctx == theme::ElementContext::Bible && !has(theme::ElementBinding::BibleText)) {
        out.push_back(insert_kind("bible_text", tr("Bible box"), "bible", "text", "bible_text"));
    }
    out.push_back(insert_kind("image", tr("Picture"), "image", "image", "static"));
    out.push_back(insert_kind("shape", tr("Shape"), "shape", "shape", "static", "shape"));
    if (theme::binding_fits_context(ctx, theme::ElementBinding::Indicator)) {
        out.push_back(insert_kind("indicator", tr("Indicator"), "indicator", "indicator", "indicator"));
    }
    out.push_back(insert_kind("clock", tr("Clock"), "clock", "clock", "static"));
    if (ctx == theme::ElementContext::Video) {
        out.push_back(insert_kind("countdown", tr("Countdown"), "clock", "clock", "countdown"));
    }
    if ((ctx == theme::ElementContext::Video || ctx == theme::ElementContext::Live)
        && !has(theme::ElementBinding::VideoArea)) {
        out.push_back(insert_kind("video_area", tr("Video area"), "video", "image", "video_area"));
    }
    if (ctx == theme::ElementContext::Image && !has(theme::ElementBinding::ImageArea)) {
        out.push_back(insert_kind("image_area", tr("Image area"), "image", "image", "image_area"));
    }
    if (ctx == theme::ElementContext::Web && !has(theme::ElementBinding::WebArea)) {
        out.push_back(insert_kind("web_area", tr("Web area"), "globe", "image", "web_area"));
    }
    return out;
}

}  // namespace seventhslide::app
