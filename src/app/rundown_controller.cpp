// A show's rundown, and every edit of it (see the header).

#include "rundown_controller.hpp"

#include "entry_error.hpp"
#include "freeform_library_controller.hpp"
#include "bible_library_controller.hpp"
#include "library_controller.hpp"
#include "live_library_controller.hpp"
#include "media_controller.hpp"
#include "qml_ids.hpp"
#include "qvariant_json.hpp"
#include "refusals.hpp"
#include "song_editor_fields.hpp"
#include "web_library_controller.hpp"

#include <seventhslide/json/read.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/audio_fades.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/section.hpp>
#include <seventhslide/parse/song_sections.hpp>
#include <seventhslide/theme/song_theme_pack.hpp>
#include <seventhslide/theme/theme_picks.hpp>
#include <seventhslide/util/leaf_filename.hpp>

#include <algorithm>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

namespace {

/// ``ids`` in the order their rows sit in the rundown.
std::vector<std::int64_t> in_rundown_order(const session::Session& session,
                                           const std::vector<std::int64_t>& ids)
{
    std::vector<std::int64_t> out;
    for (const auto& item : session.service_items()) {
        if (item.item_id && std::find(ids.begin(), ids.end(), *item.item_id) != ids.end()) {
            out.push_back(*item.item_id);
        }
    }
    return out;
}

/// A divider's label as kept: trimmed, and "Section" for none.
std::string divider_label(const QString& title)
{
    auto label = title.trimmed().toStdString();
    return label.empty() ? std::string("Section") : label;
}

/// The section QML gives (``advanceMs``, ``loop``, ``playNext``), each value
/// it leaves out as ``base`` has it.
model::Section section_from(const QVariantMap& section, model::Section base = {})
{
    if (section.contains(QStringLiteral("advanceMs"))) {
        base.advance_ms = section.value(QStringLiteral("advanceMs")).toInt();
    }
    if (section.contains(QStringLiteral("loop"))) {
        base.loop = section.value(QStringLiteral("loop")).toBool();
    }
    if (section.contains(QStringLiteral("playNext"))) {
        base.play_next = section.value(QStringLiteral("playNext")).toBool();
    }
    return base;
}

/// One row of ``item_type`` for ``data``; none without it.
std::vector<RundownRow> row_of(std::string_view item_type, std::optional<nlohmann::json> data)
{
    if (!data) {
        return {};
    }
    return {{std::string(item_type), std::move(*data)}};
}

/// A row of ``item_type`` for each of ``items``.
std::vector<RundownRow> rows_of(std::string_view item_type, std::vector<nlohmann::json> items)
{
    std::vector<RundownRow> rows;
    rows.reserve(items.size());
    for (auto& data : items) {
        rows.push_back({std::string(item_type), std::move(data)});
    }
    return rows;
}

}  // namespace

RundownController::RundownController(session::Session& session,
                                     const LibraryController& library,
                                     const BibleLibraryController& bibles,
                                     const MediaController& media,
                                     const FreeformLibraryController& freeform,
                                     const WebLibraryController& web,
                                     const LiveLibraryController& live,
                                     QObject* parent)
    : QObject(parent)
    , session_(session)
    , library_(library)
    , bibles_(bibles)
    , media_(media)
    , freeform_(freeform)
    , web_(web)
    , live_(live)
    , items_(session, this)
{
}

void RundownController::set_name(QString name)
{
    if (name_ == name) {
        return;
    }
    name_ = std::move(name);
    emit nameChanged();
}

// --- the service open ---------------------------------------------------

bool RundownController::openService(qint64 service_id)
try {
    auto rows = library_.service_rows(service_id);
    if (!rows) {
        return false;
    }
    open_rundown(service_id, std::move(rows));
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

QString RundownController::closeService()
try {
    if (!service_id()) {
        return refusal::no_service_open();
    }
    open_rundown(std::nullopt, nullptr);
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

void RundownController::service_changed(std::int64_t service_id)
{
    if (this->service_id() == service_id) {
        follow_header();
    }
}

void RundownController::service_synced(std::int64_t service_id)
try {
    const bool returned = this->service_id() != service_id;
    if (returned) {
        auto rows = library_.service_rows(service_id);
        if (!rows) {
            return;
        }
        rows_ = std::move(rows);
        session_.set_service_id(service_id);
    }
    (void)reload();
    follow_header();
    if (returned) {
        emit serviceOpened();
    }
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
}

void RundownController::follow_header()
{
    const auto header = rows_ ? rows_->header() : std::nullopt;
    if (!header) {
        return;
    }
    set_name(QString::fromStdString(header->name));
    if (header->audio_fades != applied_audio_fades_) {
        applied_audio_fades_ = header->audio_fades;
        session_.set_service_audio_fades(header->audio_fades);
    }
    if (header->theme_map != applied_theme_map_) {
        applied_theme_map_ = header->theme_map;
        // Live slides pick up the new picks in place.
        session_.set_service_themes(theme::service_themes_from_json(header->theme_map));
        emit liveChanged(true);
    }
}

void RundownController::service_deleted(std::int64_t service_id)
{
    if (this->service_id() == service_id) {
        open_rundown(std::nullopt, nullptr);
    }
}

void RundownController::clear()
{
    rows_.reset();
    schedule_ = false;
    applied_theme_map_ = nlohmann::json::object();
    applied_audio_fades_ = nlohmann::json::object();
    session_.open_service(std::nullopt, {}, {});
    session_.set_service_audio_fades(applied_audio_fades_);
    set_name({});
    emit serviceOpened();
}

void RundownController::open_rundown(std::optional<std::int64_t> id,
                                     std::unique_ptr<IRundownRows> rows)
{
    auto items = rows ? rows->list() : std::vector<model::ServiceItem>{};
    const auto header = rows ? rows->header() : std::nullopt;
    rows_ = std::move(rows);
    schedule_ = header && header->schedule;
    applied_theme_map_ = header ? header->theme_map : nlohmann::json::object();
    applied_audio_fades_ = header ? header->audio_fades : nlohmann::json::object();
    session_.open_service(id, theme::service_themes_from_json(applied_theme_map_),
                          std::move(items));
    session_.set_service_audio_fades(applied_audio_fades_);
    if (!id) {
        set_name({});
    } else if (header && !header->name.empty()) {
        set_name(QString::fromStdString(header->name));
    } else {
        set_name(tr("Service %1").arg(static_cast<qint64>(*id)));
    }
    emit serviceOpened();
    emit liveChanged(true);
}

bool RundownController::reload(std::optional<std::int64_t> edited_item_id)
{
    if (!rows_) {
        return false;
    }
    if (const auto header = rows_->header(); header && !header->name.empty()) {
        set_name(QString::fromStdString(header->name));
    }
    // Rundown edits only change the rundown. What is live stays live, where it
    // is; the one exception is the edited item itself, re-shown in place.
    session_.replace_service_items(rows_->list());
    if (edited_item_id) {
        session_.refresh_service_item(*edited_item_id);
    }
    emit liveChanged(true);
    return true;
}

// --- adding rows ----------------------------------------------------------

bool RundownController::addPayload(const QVariantMap& payload, int at_index)
try {
    if (!rows_) {
        return false;
    }
    added_.clear();
    std::vector<std::vector<RundownRow>> adds;
    payload_rows(payload, adds);
    return keep_together(adds, at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

void RundownController::payload_rows(const QVariantMap& payload,
                                     std::vector<std::vector<RundownRow>>& adds)
{
    // Each id, file, folder, range or source is an add of its own.
    const auto each = [&](const QVariantList& values, const auto& rows_for) {
        for (const auto& value : values) {
            try {
                if (auto rows = rows_for(value); !rows.empty()) {
                    adds.push_back(std::move(rows));
                }
            } catch (const std::exception& ex) {
                emit errorOccurred(app::report_entry_error("addPayload", ex));
            }
        }
    };
    const auto list = [&payload](const char* key) {
        return payload.value(QString::fromLatin1(key)).toList();
    };
    const auto files = [&](db::MediaKind media_kind, std::string_view item_type) {
        each(list("filenames"), [this, media_kind, item_type](const QVariant& filename) {
            const auto fn = util::leaf_filename(filename.toString().toStdString());
            if (fn.empty()) {
                return std::vector<RundownRow>{};
            }
            return row_of(item_type, media_.item_data(media_kind, fn));
        });
    };
    const auto media_folders = [&](db::MediaKind media_kind, std::string_view item_type) {
        each(list("folderIds"), [this, media_kind, item_type](const QVariant& folder_id) {
            return rows_of(item_type, media_.folder_items_data(media_kind, folder_id.toLongLong()));
        });
    };
    const auto kind = payload.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("batch")) {
        for (const auto& item : list("items")) {
            payload_rows(item.toMap(), adds);
        }
    } else if (kind == QLatin1String("songs")) {
        each(list("songIds"), [this](const QVariant& song_id) {
            const auto song = library_.song(song_id.toLongLong());
            if (!song) {
                return std::vector<RundownRow>{};
            }
            return row_of(model::k_item_type_song, song->to_json());
        });
    } else if (kind == QLatin1String("bible")) {
        const auto ranges = list("ranges");
        const auto bible = payload.value(QStringLiteral("bibleId"), bibles_.selectedBibleId()).toLongLong();
        const auto book = payload.value(QStringLiteral("book"), bibles_.selectedBibleBook()).toString();
        const auto chapter =
            payload.value(QStringLiteral("chapter"), bibles_.selectedBibleChapter()).toInt();
        each(ranges.isEmpty() ? QVariantList{payload} : ranges, [&](const QVariant& range) {
            const auto verses = range.toMap();
            const auto passage =
                bibles_.bible_passage(bible, book, chapter,
                                      verses.value(QStringLiteral("verseStart")).toInt(),
                                      verses.value(QStringLiteral("verseEnd")).toInt());
            if (!passage) {
                return std::vector<RundownRow>{};
            }
            return row_of(model::k_item_type_bible, passage->to_json());
        });
    } else if (kind == QLatin1String("freeform")) {
        each({payload.value(QStringLiteral("freeformId"))}, [this](const QVariant& freeform_id) {
            return row_of(model::k_item_type_freeform,
                          freeform_.item_data(freeform_id.toLongLong()));
        });
    } else if (kind == QLatin1String("freeform_folder")) {
        each(list("folderIds"), [this](const QVariant& folder_id) {
            return rows_of(model::k_item_type_freeform,
                           freeform_.folder_items_data(folder_id.toLongLong()));
        });
    } else if (kind == QLatin1String("image")) {
        files(db::MediaKind::Image, model::k_item_type_image);
    } else if (kind == QLatin1String("image_folder")) {
        media_folders(db::MediaKind::Image, model::k_item_type_image);
    } else if (kind == QLatin1String("video")) {
        files(db::MediaKind::Video, model::k_item_type_video);
    } else if (kind == QLatin1String("video_folder")) {
        media_folders(db::MediaKind::Video, model::k_item_type_video);
    } else if (kind == QLatin1String("audio")) {
        files(db::MediaKind::Audio, model::k_item_type_audio);
    } else if (kind == QLatin1String("audio_folder")) {
        media_folders(db::MediaKind::Audio, model::k_item_type_audio);
    } else if (kind == QLatin1String("web")) {
        each(list("pageIds"), [this](const QVariant& page_id) {
            return row_of(model::k_item_type_web, web_.item_data(page_id.toLongLong()));
        });
    } else if (kind == QLatin1String("web_folder")) {
        each(list("folderIds"), [this](const QVariant& folder_id) {
            return rows_of(model::k_item_type_web, web_.folder_items_data(folder_id.toLongLong()));
        });
    } else if (kind == QLatin1String("live")) {
        each(list("sources"), [this](const QVariant& source) {
            const auto named = source.toMap();
            return row_of(model::k_item_type_live,
                          live_.item_data(named.value(QStringLiteral("kind")).toString(),
                                          named.value(QStringLiteral("name")).toString()));
        });
    }
}

bool RundownController::keep_rows(const std::vector<RundownRow>& rows, int at_index)
{
    auto added = rows_->add(rows, optional_index(at_index));
    if (!added.refusal.empty()) {
        // Core's words (signage::copy_for_program).
        emit errorOccurred(QString::fromStdString(added.refusal));
        return false;
    }
    added_.insert(added_.end(), added.ids.begin(), added.ids.end());
    return true;
}

bool RundownController::keep_together(const std::vector<std::vector<RundownRow>>& adds,
                                      int at_index)
{
    std::vector<RundownRow> all;
    for (const auto& rows : adds) {
        all.insert(all.end(), rows.begin(), rows.end());
    }
    if (all.empty()) {
        return false;
    }
    if (auto together = rows_->add(all, optional_index(at_index)); together.refusal.empty()) {
        added_ = std::move(together.ids);
        return reload();
    }
    // One was refused, so none went in: put each add in by itself, so only
    // the refused are left out and each says why.
    bool kept = false;
    for (const auto& rows : adds) {
        try {
            if (!keep_rows(rows, at_index)) {
                continue;
            }
        } catch (const std::exception& ex) {
            emit errorOccurred(app::report_entry_error(__func__, ex));
            continue;
        }
        kept = true;
        if (at_index >= 0) {
            at_index += static_cast<int>(rows.size());
        }
    }
    return kept && reload();
}

bool RundownController::addDivider(const QString& title, int at_index, const QVariantMap& section)
try {
    if (!rows_) {
        return false;
    }
    added_.clear();
    nlohmann::json data{{"title", divider_label(title)}};
    model::set_section(data, section_from(section));
    const auto rows = row_of(model::k_item_type_divider, std::move(data));
    return keep_rows(rows, at_index) && reload();
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

// --- editing rows ---------------------------------------------------------

QVariantMap RundownController::divider(qint64 item_id) const
{
    const auto section = [](const model::Section& s) {
        return QVariantMap{{QStringLiteral("advanceMs"), s.advance_ms},
                           {QStringLiteral("loop"), s.loop},
                           {QStringLiteral("playNext"), s.play_next}};
    };
    const auto* item = session_.find_service_item(item_id);
    if (item == nullptr || item->item_type != model::k_item_type_divider) {
        return section({});
    }
    auto out = section(model::section_of(*item));
    out.insert(QStringLiteral("title"), QString::fromStdString(item->title()));
    return out;
}

QString RundownController::setDivider(qint64 item_id, const QString& title, const QVariantMap& section)
try {
    if (!rows_) {
        return refusal::no_service_open();
    }
    if (item_id < 0) {
        return refusal::service_item_gone();
    }
    const auto item = rows_->get(item_id);
    if (!item || item->item_type != model::k_item_type_divider) {
        return refusal::not_a_divider();
    }
    auto data = json::as_object(item->data);
    data["title"] = divider_label(title);
    model::set_section(data, section_from(section, model::section_of(*item)));
    rows_->replace_data({{item_id, std::move(data)}});
    (void)reload(item_id);
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString RundownController::removeItems(const QVariantList& item_ids)
try {
    if (!rows_) {
        return refusal::no_service_open();
    }
    const auto ids = parse_id_list(item_ids);
    if (!ids || in_rundown_order(session_, *ids).size() != ids->size()) {
        return refusal::items_gone();
    }
    if (!rows_->remove(*ids)) {
        return refusal::items_gone();
    }
    (void)reload();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

bool RundownController::moveItemTo(int from_index, int to_index)
try {
    if (!rows_) {
        return false;
    }
    const auto& items = session_.service_items();
    const int n = static_cast<int>(items.size());
    if (from_index < 0 || from_index >= n || to_index < 0 || to_index >= n
        || from_index == to_index) {
        return false;
    }
    std::vector<std::int64_t> ids;
    ids.reserve(static_cast<std::size_t>(n));
    for (const auto& it : items) {
        if (!it.item_id) {
            return false;
        }
        ids.push_back(*it.item_id);
    }
    const auto moved = ids[static_cast<std::size_t>(from_index)];
    ids.erase(ids.begin() + from_index);
    ids.insert(ids.begin() + to_index, moved);
    rows_->reorder(ids);
    return reload();
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::reorderItems(const QVariantList& ordered_item_ids)
try {
    if (!rows_) {
        return false;
    }
    const auto ids = parse_id_list(ordered_item_ids);
    // Every item, each once.
    if (!ids
        || !std::ranges::is_permutation(*ids, session_.service_items(), {}, {},
                                        &model::ServiceItem::item_id)) {
        return false;
    }
    rows_->reorder(*ids);
    return reload();
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

QVariantMap RundownController::songItem(qint64 item_id)
try {
    if (!rows_ || item_id < 0) {
        return {};
    }
    const auto item = rows_->get(item_id);
    if (!item || item->item_type != model::k_item_type_song) {
        return {};
    }
    auto song = item->song();
    parse::fill_verse_order(song.lyrics, song.verse_order);
    auto out = song_to_qml(song);
    out.insert(QStringLiteral("itemId"), item_id);
    out.insert(QStringLiteral("uid"), QString::fromStdString(rows_->uid_of(item_id)));
    return out;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
}

qint64 RundownController::itemIdFor(const QString& uid)
try {
    return rows_ ? rows_->id_of(uid.toStdString()).value_or(0) : 0;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return 0;
}

QString RundownController::updateSongItem(qint64 item_id,
                                          const QString& title,
                                          const QString& lyrics,
                                          const QString& verse_order,
                                          const QVariant& theme_map,
                                          const QVariant& play)
try {
    if (item_id < 0) {
        return refusal::service_item_gone();
    }
    if (!rows_) {
        return refusal::no_service_open();
    }
    const auto item = rows_->get(item_id);
    if (!item || item->item_type != model::k_item_type_song) {
        return refusal::not_a_song();
    }
    SongWords words;
    if (const auto err = read_song_words(title, lyrics, verse_order, words)) {
        return *err;
    }
    auto data = json::as_object(item->data);
    const bool order_changed = words.verse_order != json::str_or(data, "verse_order");
    data["title"] = std::move(words.title);
    data["lyrics"] = std::move(words.lyrics);
    data["verse_order"] = std::move(words.verse_order);
    if (theme_map.isValid() && !theme_map.isNull()) {
        data["theme_map"] = song_theme_map_from_qvariant(theme_map);
    } else if (order_changed) {
        data["theme_map"] = theme::song_theme_map_with_order(json::object_or_empty(data, "theme_map"),
                                                             json::str_or(data, "verse_order"));
    }
    if (play.isValid() && !play.isNull()) {
        apply_song_play(data, play.toMap());
    }
    // The library's song stays as it is.
    rows_->replace_data({{item_id, std::move(data)}});
    (void)reload(item_id);
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QVariantMap RundownController::audioItem(qint64 item_id)
try {
    const auto item = rows_ ? rows_->get(item_id) : std::nullopt;
    if (!item || item->item_type != model::k_item_type_audio) {
        return {};
    }
    const auto filename = json::str_or(item->data, "filename");
    const auto title = split_media_title(item->title(), filename);
    const auto* fades = json::member(item->data, model::k_audio_fades_key);
    return {{QStringLiteral("uid"), QString::fromStdString(rows_->uid_of(item_id))},
            {QStringLiteral("filename"), QString::fromStdString(filename)},
            {QStringLiteral("stem"), title.stem},
            {QStringLiteral("extension"), title.extension},
            {QStringLiteral("fades"),
             fades != nullptr ? to_qvariant(model::set_audio_fades(*fades)).toMap() : QVariantMap{}}};
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
}

QString RundownController::setAudioItem(qint64 item_id, const QString& stem, const QVariantMap& fades)
try {
    if (!rows_) {
        return refusal::no_service_open();
    }
    const auto item = rows_->get(item_id);
    if (!item) {
        return refusal::service_item_gone();
    }
    if (item->item_type != model::k_item_type_audio) {
        return refusal::not_audio();
    }
    auto data = json::as_object(item->data);
    auto title = renamed_media_title(item->title(), json::str_or(data, "filename"), stem);
    if (!title) {
        return refusal::name_required();
    }
    data["title"] = std::move(*title);
    data.erase(std::string(model::k_audio_fades_key));
    if (auto own = model::set_audio_fades(to_json(QVariant(fades))); !own.empty()) {
        data[std::string(model::k_audio_fades_key)] = std::move(own);
    }
    rows_->replace_data({{item_id, std::move(data)}});
    (void)reload(item_id);
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString RundownController::persist_item_data(
    std::vector<std::pair<std::int64_t, nlohmann::json>> changed)
{
    // Throws on a failed write; the entry points calling this report it.
    rows_->replace_data(changed);
    for (auto& [id, data] : changed) {
        session_.patch_service_item_data(id, std::move(data));
    }
    emit liveChanged(true);
    return {};
}

QString RundownController::setItemsStack(const QVariantList& item_ids, const QString& stack_id)
try {
    if (!rows_) {
        return refusal::no_service_open();
    }
    const auto ids = parse_id_list(item_ids);
    if (!ids || in_rundown_order(session_, *ids).size() != ids->size()) {
        return refusal::items_gone();
    }
    const auto stack = stack_id.trimmed().toStdString();
    std::vector<std::pair<std::int64_t, nlohmann::json>> changed;
    for (const auto id : *ids) {
        const auto item = rows_->get(id);
        if (!item) {
            return refusal::items_gone();
        }
        auto data = json::as_object(item->data);
        if (stack.empty()) {
            data.erase("stack_id");
        } else {
            data["stack_id"] = stack;
        }
        changed.emplace_back(id, std::move(data));
    }
    return persist_item_data(std::move(changed));
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QVariantMap RundownController::itemActions(qint64 item_id) const
{
    const int own_row = session_.service_row_of(item_id);
    if (own_row < 0) {
        return {};
    }
    const auto& items = session_.service_items();
    const auto& own = items[static_cast<std::size_t>(own_row)];
    QVariantList rows;
    int number = 0;
    for (const auto& item : items) {
        const bool divider = item.item_type == model::k_item_type_divider;
        number += divider ? 0 : 1;
        if (!item.item_id || !session_.takes_action(own, model::PlayAction{*item.item_id})) {
            continue;
        }
        rows.push_back(QVariantMap{{QStringLiteral("id"), QString::number(*item.item_id)},
                                   {QStringLiteral("number"), divider ? 0 : number},
                                   {QStringLiteral("title"), QString::fromStdString(item.title())},
                                   {QStringLiteral("itemType"), QString::fromStdString(item.item_type)}});
    }
    QVariantList stacks;
    for (const auto& stack : session_.stack_defs()) {
        if (session_.takes_action(own, model::ClearAction{stack.id})) {
            stacks.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(stack.id)},
                                         {QStringLiteral("name"), QString::fromStdString(stack.name)},
                                         {QStringLiteral("icon"), QString::fromStdString(stack.icon)}});
        }
    }
    QVariantList actions;
    for (const auto& action : model::actions_of(own)) {
        // What it names may have gone, or moved to the row's own stack.
        if (!session_.takes_action(own, action)) {
            continue;
        }
        const auto* play = std::get_if<model::PlayAction>(&action);
        const auto* clear = std::get_if<model::ClearAction>(&action);
        actions.push_back(QVariantMap{
            {QStringLiteral("kind"), play != nullptr ? QStringLiteral("play") : QStringLiteral("clear")},
            {QStringLiteral("target"), play != nullptr ? QString::number(play->item_id)
                                                       : QString::fromStdString(clear->stack_id)}});
    }
    return {{QStringLiteral("actions"), actions},
            {QStringLiteral("rows"), rows},
            {QStringLiteral("stacks"), stacks}};
}

QString RundownController::setItemActions(qint64 item_id, const QVariantList& actions)
{
    std::vector<model::Action> kept;
    for (const auto& value : actions) {
        const auto action = value.toMap();
        const auto target = action.value(QStringLiteral("target")).toString();
        if (action.value(QStringLiteral("kind")).toString() == QLatin1String("play")) {
            kept.emplace_back(model::PlayAction{target.toLongLong()});
        } else {
            kept.emplace_back(model::ClearAction{target.toStdString()});
        }
    }
    return set_item_actions(item_id, kept);
}

QString RundownController::set_item_actions(std::int64_t item_id,
                                            const std::vector<model::Action>& actions)
try {
    if (!rows_) {
        return refusal::no_service_open();
    }
    if (schedule_) {
        return tr("A schedule's entries have no actions.");
    }
    auto item = rows_->get(item_id);
    if (!item) {
        return refusal::service_item_gone();
    }
    if (actions.size() > model::k_max_actions) {
        return tr("An item can have up to %n action(s).", "", static_cast<int>(model::k_max_actions));
    }
    for (const auto& action : actions) {
        const auto* play = std::get_if<model::PlayAction>(&action);
        if (play != nullptr && session_.service_row_of(play->item_id) < 0) {
            return refusal::items_gone();
        }
        if (!session_.takes_action(*item, action)) {
            return tr("An item cannot play itself or another item on its stack, or clear that stack.");
        }
    }
    item->data = json::as_object(item->data);
    model::set_actions(*item, actions);
    return persist_item_data({{item_id, std::move(item->data)}});
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

}  // namespace seventhslide::app
