// The theme library and its previews: theme CRUD and category defaults per
// output, owned background assets, and the gallery and designer-draft images.
// The designer (the element editor) is the slide editor's session,
// slide_edit_session.hpp; drafts it sends are previewed here.

#include "theme_controller.hpp"

#include "entry_error.hpp"
#include "refusals.hpp"
#include "local_file_path.hpp"
#include "media_thumb_cache.hpp"
#include "qvariant_json.hpp"
#include "requested_size.hpp"
#include "theme_thumb_cache.hpp"

#include <seventhslide/db/search_text.hpp>
#include <seventhslide/layout/background_fill.hpp>
#include <seventhslide/layout/qt_text_measurer.hpp>
#include <seventhslide/model/content_kind.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/scene/theme_draft_preview.hpp>
#include <seventhslide/theme/resolved_theme.hpp>
#include <seventhslide/theme/song_theme_pack.hpp>
#include <seventhslide/theme/theme_category.hpp>
#include <seventhslide/theme/theme_kind.hpp>
#include <seventhslide/theme/theme_resolver.hpp>
#include <seventhslide/theme/theme_library.hpp>
#include <seventhslide/theme/theme_picks.hpp>

#include <QGuiApplication>
#include <QImage>
#include <QMetaObject>
#include <QPainter>
#include <QScopeGuard>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

namespace seventhslide::app {

namespace {

/// A theme kind the view named that is not one ("song", "bible", "bg", ...).
QString unknown_theme_kind()
{
    return ThemeController::tr("That is not a kind of theme SeventhSlide has.");
}

/// Whether a theme's map carries its style. A list leaves it out: no view
/// of one reads it, and it is the whole design.
enum class WithStyle : bool { No, Yes };

/// ``t`` for QML, its tags by the tag rule and its style (when asked for) as
/// stored: a theme is kept on its output's canvas, and the designer edits what
/// is stored.
QVariantMap theme_entry_to_map(const model::ThemeEntry& t, WithStyle with_style = WithStyle::Yes)
{
    QVariantMap m;
    m.insert(QStringLiteral("id"), QString::fromStdString(t.id));
    m.insert(QStringLiteral("name"), QString::fromStdString(t.name));
    if (with_style == WithStyle::Yes) {
        m.insert(QStringLiteral("style"), to_qvariant(t.style));
    }
    QStringList tags;
    for (const auto& tag : theme::normalize_theme_tags(nlohmann::json(t.tags))) {
        tags.push_back(QString::fromStdString(tag));
    }
    m.insert(QStringLiteral("tags"), tags);
    m.insert(QStringLiteral("createdAt"), QString::fromStdString(t.created_at));
    return m;
}

[[nodiscard]] QImage paint_theme_preview_grid(const QSize& size, int cell_px)
{
    const QSize want = size_or(size, QSize(960, 540));
    const int cell = cell_px > 0 ? cell_px : 24;
    QImage out(want, QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&out);
    render::paint_transparency_checkerboard(
        painter, QRectF(QPointF(0, 0), QSizeF(want)), cell);
    painter.end();
    return out;
}

/// The context a theme of ``kind`` is drawn in: a background theme's fill, or
/// the text-theme context the slide editor names. A theme shows only its own
/// kind's contexts, so with none named (a preview by its address), or another
/// kind's, it is the kind's first.
[[nodiscard]] scene::DraftContext draft_context_for(const QString& kind,
                                                    const QString& context = {})
{
    const auto parsed = theme::parse_theme_kind(kind.toStdString());
    if (!parsed || *parsed == theme::ThemeKind::Bg) {
        return scene::DraftContext::Background;
    }
    if (const auto named = scene::draft_context_from_string(context.toStdString())) {
        const auto design = scene::element_context_of(*named);
        if (design && theme::kind_of(*design) == *parsed) {
            return *named;
        }
    }
    return scene::draft_context_from_string(
               theme::to_string(theme::primary_context(*parsed)))
        .value_or(scene::DraftContext::Song);
}

/// A still of ``frame`` at ``size`` over a transparent letterbox, with the
/// preview resources. Any thread.
[[nodiscard]] render::StillPaint still_of(scene::SceneFrame frame,
                                          const QSize& size,
                                          bool checkerboard,
                                          PreviewResources& previews)
{
    render::StillPaint still;
    still.frame = scene::share_frame(std::move(frame));
    still.size = size;
    still.letterbox = QColor(Qt::transparent);
    still.checkerboard = checkerboard;
    still.cache = previews.image_cache();
    // Paint APIs take const faces* - resolve mutates an internal cache under mutex.
    still.faces = &previews.measurer().faces();
    return still;
}

/// What a show's theme pictures may take in memory.
constexpr qsizetype k_cache_bytes = qsizetype{48} * 1024 * 1024;
/// What those made ahead of being shown may: less, so looks, and thumbs of
/// other sizes, do not push them out at once.
constexpr qsizetype k_warm_bytes = k_cache_bytes * 3 / 4;
/// A theme's thumb as ``prepare_preview`` names it.
[[nodiscard]] QString thumb_id(const QString& output_name, const QString& kind,
                               const QString& theme_id)
{
    const auto encoded = [](const QString& text) {
        return QString::fromUtf8(QUrl::toPercentEncoding(text));
    };
    return QStringLiteral("theme/") + encoded(output_name) + QLatin1Char('/') + encoded(kind)
           + QLatin1Char('/') + encoded(theme_id);
}

/// What a picture is cached under in memory: ``shown`` (a theme's id, or a
/// look's words) of ``kind``, on an output of ``canvas``, at ``size``.
[[nodiscard]] QString thumb_key(const QString& output_name, const QString& kind,
                                const QString& shown, const geom::CanvasSize& canvas,
                                const QSize& size)
{
    return sized_key(output_name + QLatin1Char('\n') + kind + QLatin1Char('\n') + shown
                         + QLatin1Char('\n') + QString::number(canvas.width) + QLatin1Char('x')
                         + QString::number(canvas.height),
                     size);
}

/// The size ``oc``'s galleries show their thumbs at, on the sharpest screen
/// there is.
[[nodiscard]] QSize gallery_size_of(const model::OutputConfig& oc)
{
    const auto [width, height] = model::output_canvas(oc);
    return gallery_thumb_size(width, height, qGuiApp->devicePixelRatio());
}

/// Why an upload's file was not used, as the dialog shows it alone: a
/// sentence with the file's name ("“sunset.png”: the file could not be
/// found."). ``why`` is one of file_importer.hpp's reasons.
[[nodiscard]] QString asset_not_imported(const ImportFile& file, const std::string& why)
{
    return ThemeController::tr("“%1”: %2.")
        .arg(QString::fromStdString(file.display), QString::fromStdString(why));
}

}  // namespace

ThemeController::ThemeController(session::Session& session,
                                 IShowSetup& setup,
                                 OpenLibrary& library,
                                 PreviewResources& previews,
                                 QString show_id,
                                 QObject* parent)
    : QObject(parent)
    , session_(session)
    , setup_(setup)
    , library_(library)
    , previews_(previews)
    , show_id_(std::move(show_id))
    , preview_cache_(ImageLruCache::of_bytes(k_cache_bytes))
    , asset_copier_([this] { emit assetCopyChanged(); })
{
    warm_timer_.setSingleShot(true);
    // Past the start, or the last of several changes at once.
    warm_timer_.setInterval(std::chrono::milliseconds(300));
    connect(&warm_timer_, &QTimer::timeout, this, &ThemeController::start_warming);
}

ThemeController::~ThemeController()
{
    // Those being made hold the cache too, and store nothing once it is cleared.
    preview_cache_->clear();
}

const model::OutputConfig* ThemeController::find_output(const QString& name) const
{
    return model::find_output_by_name(session_.outputs(), name.toStdString());
}

model::OutputConfig* ThemeController::find_output_mutable(const QString& name)
{
    return model::find_output_by_name(session_.outputs(), name.toStdString());
}

QString ThemeController::save_or_put_back(model::OutputConfig& oc, model::OutputConfig before)
{
    try {
        setup_.save_outputs(session_.outputs());
        return {};
    } catch (const std::exception& ex) {
        oc = std::move(before);
        return report_entry_error("save_outputs", ex);
    }
}

void ThemeController::library_changed()
{
    previews_.bump_theme_revision();
    preview_cache_->clear();
    warm_thumbs();
    emit libraryChanged();
}

void ThemeController::clear_previews()
{
    warm_timer_.stop();
    warm_queue_.clear();
    preview_cache_->clear();
}

void ThemeController::warm_thumbs()
{
    // What was listed is by the themes as they were.
    warm_queue_.clear();
    if (previews_.warms_galleries()) {
        warm_timer_.start();
    }
}

void ThemeController::start_warming()
{
    warm_queue_.clear();
    if (library_.media_root().empty()) {
        return;
    }
    for (const auto& oc : session_.outputs()) {
        const auto name = QString::fromStdString(oc.name);
        const QSize size = gallery_size_of(oc);
        for (const auto kind : theme::k_theme_kinds) {
            const auto kind_name = QString::fromUtf8(theme::to_string(kind));
            // In the order a gallery shows them.
            const auto themes = list(name, kind_name);
            for (qsizetype i = 0; i < themes.size(); ++i) {
                const auto id = themes.at(i).toMap().value(QStringLiteral("id")).toString();
                warm_queue_.push_back(
                    {.id = thumb_id(name, kind_name, id), .size = size, .place = i});
            }
        }
    }
    // The top of every gallery first, and in memory: any may be opened next.
    std::ranges::stable_sort(warm_queue_, {}, &WarmThumb::place);
    qsizetype bytes = 0;
    for (auto& thumb : warm_queue_) {
        bytes += qsizetype{4} * thumb.size.width() * thumb.size.height();
        thumb.kept = bytes <= k_warm_bytes;
    }
    warm_next();
}

void ThemeController::warm_next()
{
    auto& jobs = previews_.thumb_jobs();
    while (warm_running_ < jobs.most_at_once() && !warm_queue_.empty()) {
        const auto thumb = std::move(warm_queue_.front());
        warm_queue_.pop_front();
        auto job = prepare_preview(thumb.id, thumb.size);
        if (!job.lay_out) {
            continue;  // in memory already
        }
        if (!thumb.kept) {
            if (!job.store) {
                continue;  // nowhere to keep it
            }
            job.then = {};
        }
        ++warm_running_;
        jobs.run(
            this, [job = std::move(job)] { return !finish_preview(job).isNull(); },
            [this](const OffGui<bool>&) {
                --warm_running_;
                warm_next();
            });
    }
}

QVariantList ThemeController::list(const QString& output_name, const QString& kind) const
{
    QVariantList out;
    const auto* oc = find_output(output_name);
    const auto parsed = theme::parse_theme_kind(kind.toStdString());
    if (oc == nullptr || !parsed) {
        return out;
    }
    for (const auto& t : theme::theme_list(*oc, *parsed)) {
        out.push_back(theme_entry_to_map(t, WithStyle::No));
    }
    std::ranges::stable_sort(out, db::name_collator(), [](const QVariant& theme) {
        return theme.toMap().value(QStringLiteral("name")).toString();
    });
    return out;
}

QVariantMap ThemeController::themeRow(const QString& output_name,
                                      const QString& kind,
                                      const QString& theme_id) const
{
    const auto* t = theme_entry(output_name, kind, theme_id);
    return t != nullptr ? theme_entry_to_map(*t, WithStyle::No) : QVariantMap();
}

const model::ThemeEntry* ThemeController::theme_entry(const QString& output_name,
                                                      const QString& kind,
                                                      const QString& theme_id) const
{
    const auto* oc = find_output(output_name);
    const auto parsed = theme::parse_theme_kind(kind.toStdString());
    if (oc == nullptr || !parsed) {
        return nullptr;
    }
    return theme::find_theme(*oc, *parsed, theme_id.toStdString());
}

QVariantMap ThemeController::theme_map(const QString& output_name,
                                       const QString& kind,
                                       const QString& theme_id) const
{
    const auto* t = theme_entry(output_name, kind, theme_id);
    return t != nullptr ? theme_entry_to_map(*t) : QVariantMap();
}

QVariantMap ThemeController::categoryDefaults(const QString& output_name)
{
    const auto* oc = find_output(output_name);
    if (oc == nullptr) {
        return {};
    }
    const auto v = to_qvariant(oc->category_defaults);
    return v.toMap();
}

QVariantMap ThemeController::create(const QString& output_name,
                                       const QString& kind,
                                       const QString& name,
                                       const QVariantMap& style,
                                       const QString& tags,
                                       const QString& duplicate_from_id)
try {
    auto* oc = find_output_mutable(output_name);
    const auto parsed = theme::parse_theme_kind(kind.toStdString());
    if (oc == nullptr || !parsed) {
        return {{QStringLiteral("error"),
                 oc == nullptr ? refusal::output_gone() : unknown_theme_kind()}};
    }
    const auto style_json = to_json(style);
    // Put back if the theme cannot be kept yet, or is not saved.
    auto before = *oc;
    auto result = theme::create_theme(*oc,
                                      *parsed,
                                      name.toStdString(),
                                      style_json.is_object() ? style_json : nlohmann::json::object(),
                                      tags.isEmpty() ? nlohmann::json() : nlohmann::json(tags.toStdString()),
                                      duplicate_from_id.toStdString());
    if (!result.ok) {
        return {{QStringLiteral("error"), QString::fromStdString(result.message)}};
    }
    std::vector<theme::PendingAssetCopy> copies;
    if (*parsed == theme::ThemeKind::Bg) {
        if (auto* t = theme::find_theme(*oc, *parsed, result.theme.id)) {
            if (const auto why = why_still_coming(*t, {}); !why.isEmpty()) {
                *oc = std::move(before);
                return {{QStringLiteral("error"), why}};
            }
            copies = theme::sync_theme_owned_assets(*t, library_.media_root()).copies;
            result.theme = *t;
        }
    }
    // Not saved: no theme, and none of the files made for it.
    if (auto why = save_or_put_back(*oc, std::move(before)); !why.isEmpty()) {
        if (*parsed == theme::ThemeKind::Bg) {
            theme::delete_theme_owned_files(result.theme.id, library_.media_root());
        }
        return {{QStringLiteral("error"), why}};
    }
    // Saved: any file of its own it does not name can go.
    if (const auto* t = *parsed == theme::ThemeKind::Bg
                            ? theme::find_theme(*oc, *parsed, result.theme.id)
                            : nullptr) {
        theme::prune_unused_theme_assets(*t, library_.media_root());
    }
    emit outputsEdited();
    library_changed();
    copy_shared_assets(output_name, result.theme.id, copies);
    return theme_entry_to_map(result.theme);
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), report_entry_error(__func__, ex)}};
}

QString ThemeController::update_theme(const QString& output_name,
                                      const QString& kind,
                                      const QString& theme_id,
                                      const QString& name,
                                      nlohmann::json style,
                                      const QString& tags)
try {
    auto* oc = find_output_mutable(output_name);
    const auto parsed = theme::parse_theme_kind(kind.toStdString());
    if (oc == nullptr) {
        return refusal::output_gone();
    }
    if (!parsed) {
        return unknown_theme_kind();
    }
    const bool bg = *parsed == theme::ThemeKind::Bg;
    const auto id = theme_id.toStdString();
    if (!style.is_object()) {
        style = nlohmann::json::object();
    }
    // Put back if the theme cannot be kept yet, or is not saved. What it
    // shared before stays as it was.
    auto before = *oc;
    std::vector<std::string> held;
    if (bg) {
        if (const auto* t = theme::find_theme(*oc, *parsed, id)) {
            held = theme::shared_assets_not_here(*t, library_.media_root());
        }
    }
    const auto result = theme::update_theme(
        *oc, *parsed, id, name.toStdString(), style, tags.toStdString());
    if (!result.ok) {
        return QString::fromStdString(result.message);
    }
    std::vector<theme::PendingAssetCopy> copies;
    if (bg) {
        if (auto* t = theme::find_theme(*oc, *parsed, id)) {
            if (const auto why = why_still_coming(*t, held); !why.isEmpty()) {
                *oc = std::move(before);
                return why;
            }
            copies = theme::sync_theme_owned_assets(*t, library_.media_root()).copies;
        }
    }
    auto why = save_or_put_back(*oc, std::move(before));
    // The files the theme does not name can go: saved, those it named before;
    // not saved and put back, those just made for it.
    if (const auto* t = bg ? theme::find_theme(*oc, *parsed, id) : nullptr) {
        theme::prune_unused_theme_assets(*t, library_.media_root());
    }
    if (!why.isEmpty()) {
        return why;
    }
    emit outputsEdited();
    library_changed();
    copy_shared_assets(output_name, id, copies);
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString ThemeController::why_still_coming(const model::ThemeEntry& theme,
                                          const std::vector<std::string>& held) const
{
    for (const auto& path : theme::shared_assets_not_here(theme, library_.media_root())) {
        if (std::ranges::find(held, path) == held.end() && on_its_way_(path)) {
            return tr("Its background is still on its way from another computer. Try again once it "
                      "has come, so this theme gets a copy of its own.");
        }
    }
    return {};
}

QString ThemeController::remove(const QString& output_name,
                                   const QString& kind,
                                   const QString& theme_id)
try {
    auto* oc = find_output_mutable(output_name);
    const auto parsed = theme::parse_theme_kind(kind.toStdString());
    if (oc == nullptr) {
        return refusal::output_gone();
    }
    if (!parsed) {
        return unknown_theme_kind();
    }
    auto before = *oc;
    const auto result = theme::delete_theme(*oc, *parsed, theme_id.toStdString());
    if (!result.ok) {
        return QString::fromStdString(result.message);
    }
    // Not saved: the theme stays, and so do its files.
    if (auto why = save_or_put_back(*oc, std::move(before)); !why.isEmpty()) {
        return why;
    }
    // Saved without it: its files can go.
    if (*parsed == theme::ThemeKind::Bg) {
        theme::delete_theme_owned_files(theme_id.toStdString(), library_.media_root());
    }
    emit outputsEdited();
    library_changed();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString ThemeController::setDefault(const QString& output_name,
                                       const QString& category,
                                       const QString& field,
                                       const QString& theme_id)
try {
    auto* oc = find_output_mutable(output_name);
    if (oc == nullptr) {
        return refusal::output_gone();
    }
    auto before = *oc;
    const auto result = theme::set_category_default(
        *oc, category.toStdString(), field.toStdString(), theme_id.toStdString());
    if (!result.ok) {
        return QString::fromStdString(result.message);
    }
    if (auto why = save_or_put_back(*oc, std::move(before)); !why.isEmpty()) {
        return why;
    }
    emit outputsEdited();
    library_changed();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

namespace {

/// The theme library a slot picks from: the category's text themes, or the
/// backgrounds.
[[nodiscard]] QString library_kind(const theme::PickSlot& slot)
{
    const auto kind = slot.field == theme::ThemeField::Bg ? theme::ThemeKind::Bg
                                                          : theme::text_kind_of(slot.category);
    return QString::fromUtf8(theme::to_string(kind));
}

/// What a category is called on its own: a default's chip.
[[nodiscard]] QString category_label(theme::ThemeCategory category)
{
    switch (category) {
    case theme::ThemeCategory::Song:
        return ThemeController::tr("Song");
    case theme::ThemeCategory::Bible:
        return ThemeController::tr("Bible");
    case theme::ThemeCategory::Media:
        return ThemeController::tr("Media");
    }
    return {};
}

/// What a category's group of slots is headed.
[[nodiscard]] QString category_heading(theme::ThemeCategory category)
{
    switch (category) {
    case theme::ThemeCategory::Song:
        return ThemeController::tr("Songs");
    case theme::ThemeCategory::Bible:
        return ThemeController::tr("Bible");
    case theme::ThemeCategory::Media:
        return ThemeController::tr("Pictures, video and web pages");
    }
    return {};
}

/// What a slot is called in its group. A media theme is more than its text.
[[nodiscard]] QString slot_label(const theme::PickSlot& slot)
{
    if (slot.field == theme::ThemeField::Bg) {
        return ThemeController::tr("Background");
    }
    return slot.category == theme::ThemeCategory::Media ? ThemeController::tr("Theme")
                                                        : ThemeController::tr("Text");
}

[[nodiscard]] QVariantMap slot_map(const theme::PickSlot& slot, QString label)
{
    return {
        {QStringLiteral("category"), QString::fromUtf8(theme::to_string(slot.category))},
        {QStringLiteral("field"), QString::fromUtf8(theme::to_string(slot.field))},
        {QStringLiteral("kind"), library_kind(slot)},
        {QStringLiteral("label"), std::move(label)},
    };
}

}  // namespace

QVariantList ThemeController::pickSlots(const QString& scope) const
{
    const auto name = scope.toStdString();
    std::vector<theme::PickSlot> offered;
    if (name == "service") {
        offered = theme::pick_slots(theme::CategorySet::all());
    } else if (const auto kind = model::content_kind_from_string(name);
               model::to_string(kind) == name) {
        offered = theme::pick_slots(kind);
    }
    // A category's slots stand side by side.
    QVariantList groups;
    for (auto slot = offered.cbegin(); slot != offered.cend();) {
        const auto category = slot->category;
        QVariantList its_slots;
        for (; slot != offered.cend() && slot->category == category; ++slot) {
            its_slots.push_back(slot_map(*slot, slot_label(*slot)));
        }
        groups.push_back(QVariantMap{
            {QStringLiteral("category"), QString::fromUtf8(theme::to_string(category))},
            {QStringLiteral("label"), category_heading(category)},
            {QStringLiteral("slots"), its_slots},
        });
    }
    return groups;
}

QVariantList ThemeController::kinds() const
{
    QVariantList out;
    for (const auto kind : theme::k_theme_kinds) {
        QString label;
        switch (kind) {
        case theme::ThemeKind::Song:
            label = tr("Song Themes");
            break;
        case theme::ThemeKind::Bible:
            label = tr("Bible Themes");
            break;
        case theme::ThemeKind::Media:
            label = tr("Media Themes");
            break;
        case theme::ThemeKind::Bg:
            label = tr("Backgrounds");
            break;
        }
        out.push_back(QVariantMap{{QStringLiteral("kind"), QString::fromUtf8(theme::to_string(kind))},
                                  {QStringLiteral("label"), label}});
    }
    return out;
}

QVariantList ThemeController::defaultSlots(const QString& kind) const
{
    const auto parsed = theme::parse_theme_kind(kind.toStdString());
    if (!parsed) {
        return {};
    }
    QVariantList out;
    for (const auto& slot : theme::pick_slots(theme::CategorySet::all())) {
        // A background can be any category's that takes one; a text theme
        // only its own category's.
        const bool fits = *parsed == theme::ThemeKind::Bg
                              ? slot.field == theme::ThemeField::Bg
                              : slot.field == theme::ThemeField::Theme
                                    && theme::text_kind_of(slot.category) == *parsed;
        if (fits) {
            // A text theme's one chip says what it does; a background's say
            // whose default it is.
            out.push_back(slot_map(slot, *parsed == theme::ThemeKind::Bg
                                             ? category_label(slot.category)
                                             : ThemeController::tr("Default")));
        }
    }
    return out;
}

qint64 ThemeController::upload_asset(const QString& output_name,
                                   const QString& theme_id,
                                   const QString& slot,
                                   const QString& local_path,
                                   bool draft)
{
    const qint64 id = ++last_upload_id_;
    // Reported like an upload that ran, once the caller holds the id.
    const auto refuse = [this, id](const QString& error) {
        QMetaObject::invokeMethod(
            this, [this, id, error] { emit assetUploadFinished(id, error); },
            Qt::QueuedConnection);
        return id;
    };
    try {
        auto* oc = find_output_mutable(output_name);
        if (oc == nullptr) {
            return refuse(refusal::output_gone());
        }
        if (theme::find_theme(*oc, theme::ThemeKind::Bg, theme_id.toStdString()) == nullptr) {
            return refuse(refusal::theme_gone());
        }
        if (!theme::is_theme_asset_slot(slot.toStdString())) {
            return refuse(refusal::unknown_asset_slot());
        }
        const auto media_dir = library_.media_root();
        if (media_dir.empty()) {
            return refuse(refusal::no_library());
        }
        const auto source = local_path_from_qml(local_path);
        ImportBatch batch{.id = id,
                          .dir = theme::theme_assets_dir(media_dir),
                          .files = {{.source = source, .display = source.filename().string()}}};
        asset_copier_.start(
            std::move(batch),
            [this, output_name, theme_id = theme_id.toStdString(), slot = slot.toStdString(),
             draft](ImportBatch done) {
                if (dropped_drafts_.erase(done.id) > 0) {
                    std::error_code ec;
                    std::filesystem::remove(done.files.front().staged, ec);
                    emit assetUploadFinished(
                        done.id, asset_not_imported(done.files.front(), import_stopped()));
                    return;
                }
                QString error;
                std::string drafted;
                try {
                    error = commit_asset(output_name, theme_id, slot, {}, done,
                                         draft ? &drafted : nullptr);
                } catch (const std::exception& ex) {
                    error = report_entry_error("uploadAsset", ex);
                }
                if (error.isEmpty() && draft) {
                    emit assetDrafted(done.id, QString::fromStdString(drafted));
                }
                emit assetUploadFinished(done.id, error);
            });
        return id;
    } catch (const std::exception& ex) {
        return refuse(report_entry_error(__func__, ex));
    }
}

void ThemeController::copy_shared_assets(const QString& output_name,
                                         const std::string& theme_id,
                                         const std::vector<theme::PendingAssetCopy>& copies)
{
    const auto media_dir = library_.media_root();
    if (copies.empty() || media_dir.empty()) {
        return;
    }
    for (const auto& copy : copies) {
        ImportBatch batch{
            .dir = theme::theme_assets_dir(media_dir),
            .files = {{.source = copy.source, .display = copy.source.filename().string()}}};
        asset_copier_.start(std::move(batch), [this, output_name, theme_id, copy](ImportBatch done) {
            // A copy that fails leaves the theme on the shared file, as it was.
            try {
                (void)commit_asset(output_name, theme_id, copy.slot, copy.url, done);
            } catch (const std::exception& ex) {
                emit errorOccurred(report_entry_error("copy_shared_assets", ex));
            }
        });
    }
}

QString ThemeController::commit_asset(const QString& output_name,
                                      const std::string& theme_id,
                                      const std::string& slot,
                                      const std::string& expected_url,
                                      const ImportBatch& batch,
                                      std::string* drafted)
{
    // Theme uploads and shared-file copies are one file per batch.
    const auto& file = batch.files.front();
    // Whatever happens below, the staged file does not outlive this call.
    auto discard = qScopeGuard([&file] {
        std::error_code ec;
        std::filesystem::remove(file.staged, ec);
    });
    if (!file.error.empty()) {
        return asset_not_imported(file, file.error);
    }
    // The library the copy was for is no longer the open one.
    const auto media_dir = library_.media_root();
    if (media_dir.empty() || theme::theme_assets_dir(media_dir) != batch.dir) {
        return asset_not_imported(file, import_stopped());
    }
    auto* oc = find_output_mutable(output_name);
    auto* theme =
        oc != nullptr ? theme::find_theme(*oc, theme::ThemeKind::Bg, theme_id) : nullptr;
    if (theme == nullptr) {
        return refusal::theme_gone();
    }
    if (!expected_url.empty() && theme::theme_asset_url(*theme, slot) != expected_url) {
        // The slot moved on while the file copied; this copy is not needed.
        return {};
    }

    const auto filename =
        theme::new_owned_asset_name(theme_id, slot, file.source.extension().string());
    const auto owned = batch.dir / filename;
    std::error_code ec;
    std::filesystem::rename(file.staged, owned, ec);
    if (ec) {
        return asset_not_imported(file, import_not_copied());
    }
    discard.dismiss();
    if (drafted != nullptr) {
        *drafted = std::string(theme::k_theme_bg_url_prefix) + filename;
        return {};
    }
    auto before = *oc;
    const auto result = theme::set_owned_theme_asset(*theme, slot, filename);
    if (!result.ok) {
        std::filesystem::remove(owned, ec);
        return QString::fromStdString(result.message);
    }
    // Not saved: the theme keeps the background it had, and the new file goes.
    if (auto why = save_or_put_back(*oc, std::move(before)); !why.isEmpty()) {
        std::filesystem::remove(owned, ec);
        return why;
    }
    // Saved with the new one: the slot's others can go.
    theme::prune_unused_theme_assets(*theme, media_dir, slot);
    emit outputsEdited();
    library_changed();
    return {};
}

void ThemeController::prune_assets(const QString& output_name, const QString& theme_id)
try {
    const auto* oc = find_output(output_name);
    const auto* theme =
        oc != nullptr ? theme::find_theme(*oc, theme::ThemeKind::Bg, theme_id.toStdString()) : nullptr;
    if (theme != nullptr) {
        theme::prune_unused_theme_assets(*theme, library_.media_root());
    }
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

void ThemeController::drop_draft_upload(qint64 request_id)
{
    dropped_drafts_.insert(request_id);
}

QStringList ThemeController::songChangeLooks(const QString& outputName,
                                             const QVariantMap& chips,
                                             const QStringList& order) const
{
    const auto* oc = find_output(outputName);
    if (oc == nullptr) {
        return {};
    }
    const QString text_kind = QString::fromUtf8(theme::to_string(theme::ThemeKind::Song));
    const QString revision = QString::number(libraryRevision());

    // As the build plays the song (build::song_theme_segments): each run of
    // the order with its chip's picks, Previous settled, for the content tier.
    theme::ThemeSelection selection;
    selection.kind = model::ContentKind::Song;
    selection.service_themes = session_.service_themes();
    selection.theme_priority = session_.theme_priority();
    const auto runs = theme::theme_runs(theme::chip_maps_from_json(to_json(QVariant(chips))),
                                        order.join(QLatin1Char(' ')).toStdString());
    QStringList out;
    for (const auto& run : runs) {
        // The run before the first change is not one.
        if (run.chip_id.empty()) {
            continue;
        }
        selection.content_themes = run.picks;
        const auto ids = theme::resolve_theme_ids(*oc, selection);
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("theme"), QString::fromStdString(ids.theme_id));
        query.addQueryItem(QStringLiteral("bg"), QString::fromStdString(ids.bg_id));
        query.addQueryItem(QStringLiteral("r"), revision);
        query.addQueryItem(QStringLiteral("show"), show_id_);
        out.push_back(QStringLiteral("image://themethumb/look/")
                      + QString::fromUtf8(QUrl::toPercentEncoding(outputName)) + QLatin1Char('/')
                      + text_kind + QLatin1Char('?') + query.toString(QUrl::FullyEncoded));
    }
    return out;
}

QString ThemeController::themeThumbUrl(const QString& outputName,
                                       const QString& kind,
                                       const QString& themeId,
                                       int /*revision*/) const
{
    if (show_id_.isEmpty() || outputName.isEmpty() || kind.isEmpty() || themeId.isEmpty()) {
        return {};
    }
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("r"), QString::number(libraryRevision()));
    query.addQueryItem(QStringLiteral("show"), show_id_);
    return QStringLiteral("image://themethumb/") + thumb_id(outputName, kind, themeId)
           + QLatin1Char('?') + query.toString(QUrl::FullyEncoded);
}

QString ThemeController::galleryThumbUrl(const QString& outputName,
                                         const QString& kind,
                                         const QString& themeId,
                                         int /*revision*/) const
{
    const auto* oc = find_output(outputName);
    if (oc == nullptr || show_id_.isEmpty() || kind.isEmpty() || themeId.isEmpty()) {
        return themeThumbUrl(outputName, kind, themeId);
    }
    const QSize size = gallery_size_of(*oc);
    const bool ready = !preview_cache_
                            ->get(thumb_key(outputName, kind, themeId, model::output_canvas(*oc), size))
                            .isNull();
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("size"), QStringLiteral("%1x%2").arg(size.width()).arg(size.height()));
    query.addQueryItem(QStringLiteral("r"), QString::number(libraryRevision()));
    query.addQueryItem(QStringLiteral("show"), show_id_);
    return (ready ? QStringLiteral("image://themeready/") : QStringLiteral("image://themethumb/"))
           + thumb_id(outputName, kind, themeId) + QLatin1Char('?') + query.toString(QUrl::FullyEncoded);
}

QString ThemeController::draftUrl(int /*revision*/, const QString& layer) const
{
    QUrlQuery query;
    if (!layer.isEmpty()) {
        query.addQueryItem(QStringLiteral("layer"), layer);
    }
    query.addQueryItem(QStringLiteral("r"),
                       QString::number(layer.isEmpty() ? draft_revision_ : lift_revision_));
    query.addQueryItem(QStringLiteral("show"), show_id_);
    return QStringLiteral("image://themepreview/draft?") + query.toString(QUrl::FullyEncoded);
}

QString ThemeController::gridUrl(int cellPx) const
{
    return QStringLiteral("image://themepreview/grid?cell=%1").arg(std::max(4, cellPx));
}

QVariantMap ThemeController::style_settings(const nlohmann::json& style) const
{
    const auto b = theme::read_theme_behavior(style);
    const auto bg = theme::read_theme_background(style);
    // Each content context's transition, by the context's name.
    QVariantMap transitions;
    for (const auto ctx : theme::k_content_contexts) {
        const auto& spec = b.transition(ctx);
        transitions.insert(QString::fromUtf8(theme::to_string(ctx)),
                           QVariantMap{{QStringLiteral("type"),
                                        QString::fromUtf8(model::to_string(spec.type))},
                                       {QStringLiteral("ms"), spec.duration_ms},
                                       {QStringLiteral("direction"),
                                        QString::fromUtf8(model::to_string(spec.direction))}});
    }
    return {
        {QStringLiteral("transitions"), transitions},
        {QStringLiteral("active_lines_only"), b.active_lines_only},
        {QStringLiteral("balance_wrapped_lines"), b.balance_wrapped_lines},
        {QStringLiteral("balance_wrapped_strength"), b.balance_wrapped_strength},
        {QStringLiteral("bible_fluid_verses"), b.bible_fluid_verses},
        {QStringLiteral("fluid_slides"), b.fluid_slides},
        {QStringLiteral("follow_lines"), b.follow_lines},
        {QStringLiteral("live_signal_loss"), QString::fromUtf8(theme::to_string(b.live_signal_loss))},
        {QStringLiteral("prevent_mixed_active"), b.prevent_mixed_active},
        {QStringLiteral("show_title_slides"), b.show_title_slides},
        {QStringLiteral("slide_breaks"), QString::fromUtf8(theme::to_string(b.slide_breaks()))},
        {QStringLiteral("slide_breaks_from"), QString::fromStdString(b.slide_breaks_from)},
        {QStringLiteral("title_slide_show_lines"), b.title_slide_show_lines},
        {QStringLiteral("verse_gap"), b.verse_gap},
        {QStringLiteral("background_type"), QString::fromUtf8(layout::to_string(bg.type))},
        {QStringLiteral("background_color"), QString::fromUtf8(bg.color)},
        {QStringLiteral("background_image"), QString::fromUtf8(bg.image)},
        {QStringLiteral("background_video"), QString::fromUtf8(bg.video)},
        {QStringLiteral("background_blanks"), bg.blanks},
        {QStringLiteral("bg_enable_fade"), bg.enable_fade},
        {QStringLiteral("bg_fade_duration"), bg.fade_duration},
    };
}

void ThemeController::update_draft_preview(const QString& output_name,
                                           const QString& kind,
                                           const QString& context,
                                           nlohmann::json style,
                                           const QString& suppress_id)
try {
    const auto* oc = find_output(output_name);
    const geom::CanvasSize canvas = oc != nullptr ? model::output_canvas(*oc) : geom::k_reference_canvas;
    if (!style.is_object()) {
        style = nlohmann::json::object();
    }

    const scene::DraftContext ctx = draft_context_for(kind, context);

    // A text draft previews on transparency, without a background surface. A
    // bg draft previews its own fill only: the body and every chrome element
    // (clock included) belong to the partner text theme.
    if (kind != QLatin1String("bg")) {
        style = scene::isolate_text_preview_style(std::move(style));
    }

    // The designer sends its draft in the output's pixels.
    theme::set_elements_canvas(style, canvas);

    const std::string output = oc != nullptr ? oc->name : std::string("preview");
    nlohmann::json inputs = {{"draft", style},       {"context", static_cast<int>(ctx)},
                             {"w", canvas.width},    {"h", canvas.height},
                             {"output", output},     {"suppress", suppress_id.toStdString()},
                             {"revision", previews_.theme_revision()}};
    if (inputs == draft_inputs_) {
        return;
    }
    draft_inputs_ = std::move(inputs);
    draft_canvas_ = canvas;
    draft_frame_ = scene::build_theme_draft_frame(style, ctx, previews_.measurer(), canvas.width,
                                                  canvas.height, output, true,
                                                  suppress_id.toStdString());
    ++draft_revision_;
    emit draftChanged();
    // The layers of a drag are the draft before it: the stage shows the new
    // draft instead, already painted while it was hidden.
    drop_draft_lift();
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

void ThemeController::lift_draft(const std::vector<theme::Element>& elements,
                                 const std::set<std::string>& ids)
{
    auto layers = scene::split_draft_layers(draft_frame_, elements, ids);
    if (!layers) {
        return;
    }
    draft_layers_ = std::move(*layers);
    draft_lifted_ = true;
    ++lift_revision_;
    emit liftChanged();
}

void ThemeController::drop_draft_lift()
{
    if (!draft_lifted_) {
        return;
    }
    draft_lifted_ = false;
    draft_layers_ = {};
    emit liftChanged();
}

PreviewJob ThemeController::prepare_draft_preview(const QSize& size, const QString& layer) const
{
    // The whole design, the sample body and stand-ins included, each at its
    // own place in the stack: the stage draws only chrome over it.
    const QSize want = size_or(
        size, QSize(640, std::max(1, 640 * draft_canvas_.height / std::max(1, draft_canvas_.width))));
    const scene::SceneFrame* frame = &draft_frame_;
    if (layer == QLatin1String("under")) {
        frame = &draft_layers_.under;
    } else if (layer == QLatin1String("lifted")) {
        frame = &draft_layers_.lifted;
    } else if (layer == QLatin1String("over")) {
        frame = &draft_layers_.over;
    }
    return {.still = still_of(*frame, want, false, previews_)};
}

PreviewJob ThemeController::prepare_preview(const QString& id, const QSize& size) const
{
    QString path = id;
    QString query;
    const int qi = path.indexOf(QLatin1Char('?'));
    if (qi >= 0) {
        query = path.mid(qi + 1);
        path = path.left(qi);
    }

    if (path.isEmpty() || path == QLatin1String("draft")) {
        return prepare_draft_preview(size, QUrlQuery(query).queryItemValue(QStringLiteral("layer")));
    }
    if (path == QLatin1String("grid")) {
        QUrlQuery gq(query);
        const int cell = gq.queryItemValue(QStringLiteral("cell")).toInt();
        return {.image = paint_theme_preview_grid(size, cell)};
    }

    // ``theme/<output>/<kind>/<id>`` or ``look/<output>/<kind>``.
    const QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    const bool look = parts.size() == 3 && parts.at(0) == QLatin1String("look");
    if (!look && (parts.size() < 4 || parts.at(0) != QLatin1String("theme"))) {
        return {};
    }

    const QString output_name = QUrl::fromPercentEncoding(parts.at(1).toUtf8());
    const QString kind = parts.at(2);
    const scene::DraftContext context = draft_context_for(kind);

    const auto* oc = find_output(output_name);
    const auto parsed = theme::parse_theme_kind(kind.toStdString());
    if (oc == nullptr || !parsed || (look && *parsed == theme::ThemeKind::Bg)) {
        return {};
    }
    const nlohmann::json no_style = nlohmann::json::object();
    const auto style_of = [&no_style](const model::ThemeEntry* theme) -> const nlohmann::json& {
        return theme != nullptr && theme->style.is_object() ? theme->style : no_style;
    };

    // What is painted, and the words it is cached under in memory.
    nlohmann::json draft;
    QString shown;
    if (look) {
        // As an output resolves the pair (theme::resolve_theme): an id that
        // names nothing is no style, the stock design and the default fill.
        const QUrlQuery q(query);
        const QString text_id = q.queryItemValue(QStringLiteral("theme"));
        const QString bg_id = q.queryItemValue(QStringLiteral("bg"));
        const auto* text = theme::find_theme(*oc, *parsed, text_id.toStdString());
        const auto* bg = theme::find_theme(*oc, theme::ThemeKind::Bg, bg_id.toStdString());
        draft = scene::text_over_background_style(style_of(text), style_of(bg));
        shown = QStringLiteral("look\n") + text_id + QLatin1Char('\n') + bg_id;
    } else {
        const QString theme_id = QUrl::fromPercentEncoding(parts.at(3).toUtf8());
        const auto* theme = theme::find_theme(*oc, *parsed, theme_id.toStdString());
        if (theme == nullptr) {
            return {};
        }
        draft = style_of(theme);
        // Bg thumbs stay surface-only - this same image is the Freeform
        // editor's canvas backdrop, and any chrome baked in here ghosts under
        // the document's own objects.
        if (*parsed != theme::ThemeKind::Bg) {
            draft = scene::isolate_text_preview_style(std::move(draft));
        }
        shown = theme_id;
    }
    // A look is what an output shows, so it has no checkerboard under it.
    const bool checkerboard = !look;

    const auto [cw, ch] = model::output_canvas(*oc);
    const QSize want = size_or(size, QSize(320, std::max(1, 320 * ch / std::max(1, cw))));

    const QString cache_key = thumb_key(output_name, kind, shown, model::output_canvas(*oc), want);
    if (QImage hit = preview_cache_->get(cache_key); !hit.isNull()) {
        return {.image = std::move(hit)};
    }

    // With a media folder a small thumb is painted at its tier and kept on disk
    // under what it shows, with pictures of its own (see theme_thumb_pictures).
    const auto& root = library_.media_root();
    const std::optional<QSize> stored_size =
        root.empty() ? std::nullopt : theme_thumb_stored_size(want);
    const QSize paint_size = stored_size.value_or(want);
    const auto pictures =
        stored_size ? theme_thumb_pictures(root, paint_size) : nullptr;
    const auto draft_shared = std::make_shared<const nlohmann::json>(std::move(draft));
    const int generation = preview_cache_->generation();

    // Laid out and painted by whoever finishes the job, from copies.
    PreviewJob job{
        .lay_out = [draft = draft_shared, context, width = cw, height = ch, name = oc->name,
                    paint_size, pictures, checkerboard,
                    previews = &previews_]() -> std::optional<render::StillPaint> {
            render::StillPaint still = still_of(
                scene::build_theme_draft_frame(*draft, context, previews->measurer(), width,
                                               height, name),
                paint_size, checkerboard, *previews);
            if (!checkerboard) {
                // A look is over the default fill, as an output shows where
                // nothing is drawn: one with no background reads the same
                // here, on screen and from the disk cache's JPEG.
                still.letterbox = QColor(QLatin1StringView(layout::k_default_fill_color));
            }
            still.now = theme_thumb_clock_time();
            if (pictures) {
                still.cache = pictures.get();
            }
            return still;
        },
        .then = [cache = preview_cache_, cache_key, want, generation](QImage img) {
            img = fit_theme_thumb(img, want);
            cache->put_if_current(cache_key, img, generation);
            return img;
        },
    };
    // What its fonts are drawn with, here, before anything is laid out, and
    // again once it is painted: one drawn while a face's file is not here, or
    // as a font came, went or would not load, is neither read back nor stored.
    auto families = thumb_font_families({draft_shared.get()});
    const auto fonts = previews_.fonts().drawn_with(families);
    if (stored_size && fonts.files_here) {
        // On the finishing thread, since it reads files. A clear means another
        // library or a changed theme: what was painted is not stored. A thumb is
        // shown as read back from the disk whenever it is there, so it looks
        // the same painted now as read back later, or by another view asking
        // at the same moment; painted, only when it could not be kept.
        job.store = [draft = draft_shared, context, width = cw, height = ch, name = oc->name, root,
                     want, paint_size, checkerboard, families = std::move(families),
                     fonts_key = fonts.key, previews = &previews_, cache = preview_cache_,
                     generation](const std::function<QImage()>& paint) {
            const auto thumb_path = theme_thumb_path(
                root,
                theme_thumb_identity(*draft,
                                     ThemeThumbView{.context = static_cast<int>(context),
                                                    .canvas_width = width,
                                                    .canvas_height = height,
                                                    .output_name = name,
                                                    .size = paint_size,
                                                    .checkerboard = checkerboard,
                                                    .fonts = fonts_key},
                                     root),
                paint_size);
            if (QImage kept = load_theme_thumb(thumb_path, want); !kept.isNull()) {
                return kept;
            }
            QImage painted = paint();
            if (painted.isNull()) {
                return painted;
            }
            if (cache->generation() == generation
                && previews->fonts().drawn_with(families).key == fonts_key) {
                (void)write_thumb_jpeg(painted, std::max(painted.width(), painted.height()), thumb_path);
            }
            // The name is the design's, so a file there, this one's or another
            // request's, shows it.
            QImage kept = load_theme_thumb(thumb_path, want);
            return kept.isNull() ? painted : kept;
        };
    }
    return job;
}

} // namespace seventhslide::app
