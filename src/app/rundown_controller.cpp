#include "rundown_controller.hpp"

#include "entry_error.hpp"
#include "freeform_library_controller.hpp"
#include "bible_library_controller.hpp"
#include "library_controller.hpp"
#include "list_model_replace.hpp"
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
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/section.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/parse/song_sections.hpp>
#include <seventhslide/scene/chrome_text.hpp>
#include <seventhslide/theme/song_theme_pack.hpp>
#include <seventhslide/theme/theme_picks.hpp>
#include <seventhslide/util/enum_names.hpp>
#include <seventhslide/util/leaf_filename.hpp>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace seventhslide::app {

namespace {

/// ``raw`` as ids, each a row of the rundown; none when one is not.
std::optional<std::vector<std::int64_t>> rundown_ids(const session::Session& session, const QVariantList& raw)
{
    auto ids = parse_id_list(raw);
    const auto gone = [&session](std::int64_t id) { return session.service_row_of(id) < 0; };
    return ids && std::ranges::none_of(*ids, gone) ? ids : std::nullopt;
}

/// The kinds of blank and freeze, as ``itemActions`` calls them.
struct DisplayKind {
    std::string_view name;
    model::Display what;
    bool on;
};
constexpr DisplayKind k_display_kinds[] = {
    {"blank", model::Display::Blank, true},
    {"unblank", model::Display::Blank, false},
    {"freeze", model::Display::Freeze, true},
    {"unfreeze", model::Display::Freeze, false},
};

/// The types of action that send the message, and that blank and freeze.
constexpr std::string_view k_message_type = "message";
constexpr util::Named<model::DisplayAction::Of> k_display_types[] = {
    {model::DisplayAction::Of::All, "all"},
    {model::DisplayAction::Of::Output, "output"},
    {model::DisplayAction::Of::Stack, "stack"},
};

/// The type of action that works a stack's media. Its kinds are
/// ``k_media_works``, but a skip is one of these, its seconds above 0.
constexpr std::string_view k_media_type = "media";
constexpr std::string_view k_skip_forward = "skip_forward";
constexpr std::string_view k_skip_back = "skip_back";

/// The action these name; none when it works no media.
std::optional<model::MediaAction> media_action(std::string_view type, std::string_view kind,
                                               const QString& target, int seconds)
{
    if (type != k_media_type) {
        return std::nullopt;
    }
    const bool back = kind == k_skip_back;
    const auto work = back || kind == k_skip_forward ? std::optional(model::MediaWork::Skip)
                                                     : util::find_value(model::k_media_works, kind);
    if (!work) {
        return std::nullopt;
    }
    return model::MediaAction{*work, target.toStdString(),
                              !model::takes_seconds(*work) ? 0 : back ? -seconds : seconds};
}

/// The type of action that works the Audio Mixer, its kinds, and what a strip's
/// id starts with.
constexpr std::string_view k_mixer_type = "mixer";
constexpr util::Named<model::MixerAction::Work> k_mixer_kinds[] = {
    {model::MixerAction::Work::Level, "level"},
    {model::MixerAction::Work::Mute, "mute"},
    {model::MixerAction::Work::Unmute, "unmute"},
};
constexpr QLatin1StringView k_stack_strip("stack:");
constexpr QLatin1StringView k_output_strip("output:");

QString strip_id(model::MixerAction::Of of, const std::string& id)
{
    return (of == model::MixerAction::Of::Output ? k_output_strip : k_stack_strip) + QString::fromStdString(id);
}

/// The action these name; none when it works no strip. A ``gain`` that is no
/// number is no level.
std::optional<model::MixerAction> mixer_action(std::string_view type, std::string_view kind, const QString& target,
                                               const QVariant& gain)
{
    using Of = model::MixerAction::Of;
    using Work = model::MixerAction::Work;
    const auto work = type == k_mixer_type ? util::find_value(k_mixer_kinds, kind) : std::nullopt;
    if (!work) {
        return std::nullopt;
    }
    const auto id = target.sliced(target.indexOf(u':') + 1).toStdString();
    const bool number = gain.typeId() == QMetaType::Double || gain.typeId() == QMetaType::Int;
    return model::MixerAction{*work, target.startsWith(k_output_strip) ? Of::Output : Of::Stack, id,
                              *work != Work::Level ? 0.0
                              : number             ? gain.toDouble()
                                                   : std::numeric_limits<double>::quiet_NaN()};
}

std::string_view display_kind(const model::DisplayAction& action)
{
    const auto* kind = std::ranges::find_if(
        k_display_kinds, [&action](const DisplayKind& k) { return k.what == action.what && k.on == action.on; });
    return kind->name;
}

/// The action these name; none when it neither blanks nor freezes.
std::optional<model::DisplayAction> display_action(std::string_view type, std::string_view kind,
                                                   const QString& target)
{
    const auto of = util::find_value(k_display_types, type);
    const auto* found = std::ranges::find(k_display_kinds, kind, &DisplayKind::name);
    if (!of || found == std::end(k_display_kinds)) {
        return std::nullopt;
    }
    return model::DisplayAction{
        .what = found->what,
        .on = found->on,
        .of = *of,
        .id = *of == model::DisplayAction::Of::All ? std::string() : target.toStdString()};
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

RundownController::RundownController(session::Session& session, LibraryTabs tabs, QObject* parent)
    : QObject(parent)
    , session_(session)
    , tabs_(tabs)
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
    auto rows = tabs_.library.service_rows(service_id);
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
    clear();
    emit liveChanged(true);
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
        auto rows = tabs_.library.service_rows(service_id);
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
    session_.set_service_audio_fades(header->audio_fades);
    if (auto themes = theme::service_themes_from_json(header->theme_map); themes != session_.service_themes()) {
        // Live slides pick up the new picks in place.
        session_.set_service_themes(std::move(themes));
        emit liveChanged(true);
    }
}

void RundownController::service_deleted(std::int64_t service_id)
{
    if (this->service_id() == service_id) {
        clear();
        emit liveChanged(true);
    }
}

void RundownController::clear()
{
    rows_.reset();
    schedule_ = false;
    session_.open_service(std::nullopt, {}, {});
    session_.set_service_audio_fades(nlohmann::json::object());
    set_name({});
    emit serviceOpened();
}

void RundownController::open_rundown(std::int64_t id, std::unique_ptr<IRundownRows> rows)
{
    auto items = rows->list();
    const auto header = rows->header().value_or(RundownHeader{});
    rows_ = std::move(rows);
    schedule_ = header.schedule;
    session_.open_service(id, theme::service_themes_from_json(header.theme_map), std::move(items));
    session_.set_service_audio_fades(header.audio_fades);
    set_name(QString::fromStdString(header.name));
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
            return row_of(item_type, tabs_.media.item_data(media_kind, fn));
        });
    };
    const auto media_folders = [&](db::MediaKind media_kind, std::string_view item_type) {
        each(list("folderIds"), [this, media_kind, item_type](const QVariant& folder_id) {
            return rows_of(item_type, tabs_.media.folder_items_data(media_kind, folder_id.toLongLong()));
        });
    };
    const auto kind = payload.value(QStringLiteral("kind")).toString();
    if (kind == QLatin1String("batch")) {
        for (const auto& item : list("items")) {
            payload_rows(item.toMap(), adds);
        }
    } else if (kind == QLatin1String("songs")) {
        each(list("songIds"), [this](const QVariant& song_id) {
            const auto song = tabs_.library.song(song_id.toLongLong());
            if (!song) {
                return std::vector<RundownRow>{};
            }
            return row_of(model::k_item_type_song, song->to_json());
        });
    } else if (kind == QLatin1String("bible")) {
        const auto ranges = list("ranges");
        const auto bible =
            payload.value(QStringLiteral("bibleId"), tabs_.bibles.selectedBibleId()).toLongLong();
        const auto book =
            payload.value(QStringLiteral("book"), tabs_.bibles.selectedBibleBook()).toString();
        const auto chapter =
            payload.value(QStringLiteral("chapter"), tabs_.bibles.selectedBibleChapter()).toInt();
        each(ranges.isEmpty() ? QVariantList{payload} : ranges, [&](const QVariant& range) {
            const auto verses = range.toMap();
            const auto passage =
                tabs_.bibles.bible_passage(bible, book, chapter,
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
                          tabs_.freeform.item_data(freeform_id.toLongLong()));
        });
    } else if (kind == QLatin1String("freeform_folder")) {
        each(list("folderIds"), [this](const QVariant& folder_id) {
            return rows_of(model::k_item_type_freeform,
                           tabs_.freeform.folder_items_data(folder_id.toLongLong()));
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
            return row_of(model::k_item_type_web, tabs_.web.item_data(page_id.toLongLong()));
        });
    } else if (kind == QLatin1String("web_folder")) {
        each(list("folderIds"), [this](const QVariant& folder_id) {
            return rows_of(model::k_item_type_web, tabs_.web.folder_items_data(folder_id.toLongLong()));
        });
    } else if (kind == QLatin1String("live")) {
        each(list("sources"), [this](const QVariant& source) {
            const auto named = source.toMap();
            return row_of(model::k_item_type_live,
                          tabs_.live.item_data(named.value(QStringLiteral("kind")).toString(),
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
    auto change = rows_->begin_change();
    const auto item = rows_->get(item_id);
    if (!item || item->item_type != model::k_item_type_divider) {
        return refusal::not_a_divider();
    }
    auto data = json::as_object(item->data);
    data["title"] = divider_label(title);
    model::set_section(data, section_from(section, model::section_of(*item)));
    keep_data(change, {{item_id, std::move(data)}});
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
    const auto ids = rundown_ids(session_, item_ids);
    if (!ids || !rows_->remove(*ids)) {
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
    move_element(ids, static_cast<std::size_t>(from_index), static_cast<std::size_t>(to_index));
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
    if (!rows_) {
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
{
    return update_song_item(item_id, {title, lyrics, verse_order}, theme_map, play);
}

QString RundownController::update_song_item(std::int64_t item_id,
                                            const SentWords& sent,
                                            const QVariant& theme_map,
                                            const QVariant& play)
try {
    if (item_id < 0) {
        return refusal::service_item_gone();
    }
    if (!rows_) {
        return refusal::no_service_open();
    }
    auto change = rows_->begin_change();
    const auto item = rows_->get(item_id);
    if (!item || item->item_type != model::k_item_type_song) {
        return refusal::not_a_song();
    }
    auto words = item->song();
    if (const auto err = read_song_words(sent, words)) {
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
    keep_data(change, {{item_id, std::move(data)}});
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
    auto change = rows_->begin_change();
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
    keep_data(change, {{item_id, std::move(data)}});
    (void)reload(item_id);
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

void RundownController::keep_data(std::optional<db::Transaction>& change,
                                  const std::vector<std::pair<std::int64_t, nlohmann::json>>& rows)
{
    rows_->replace_data(rows);
    if (change) {
        change->commit();
    }
}

QString RundownController::persist_item_data(
    std::optional<db::Transaction>& change,
    std::vector<std::pair<std::int64_t, nlohmann::json>> changed)
{
    // Throws on a failed write; the entry points calling this report it.
    keep_data(change, changed);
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
    const auto ids = rundown_ids(session_, item_ids);
    if (!ids) {
        return refusal::items_gone();
    }
    const auto stack = stack_id.trimmed().toStdString();
    auto change = rows_->begin_change();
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
    return persist_item_data(change, std::move(changed));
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
    QVariantList strips;
    const auto add_strip = [&strips](model::MixerAction::Of of, const auto& one) {
        strips.push_back(QVariantMap{{QStringLiteral("id"), strip_id(of, one.id)},
                                     {QStringLiteral("name"), QString::fromStdString(one.name)},
                                     {QStringLiteral("icon"), QString::fromStdString(one.icon)},
                                     {QStringLiteral("ofOutput"), of == model::MixerAction::Of::Output}});
    };
    QVariantList stacks;
    for (const auto& stack : session_.stack_defs()) {
        add_strip(model::MixerAction::Of::Stack, stack);
        stacks.push_back(QVariantMap{
            {QStringLiteral("id"), QString::fromStdString(stack.id)},
            {QStringLiteral("name"), QString::fromStdString(stack.name)},
            {QStringLiteral("icon"), QString::fromStdString(stack.icon)},
            {QStringLiteral("own"), !session_.takes_action(own, model::ClearAction{stack.id})}});
    }
    QVariantList outputs;
    for (const auto& oc : session_.outputs()) {
        add_strip(model::MixerAction::Of::Output, oc);
        outputs.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(oc.id)},
                                      {QStringLiteral("name"), QString::fromStdString(oc.name)},
                                      {QStringLiteral("icon"), QString::fromStdString(oc.icon)}});
    }
    QVariantList timers;
    if (const auto* board = session_.timers()) {
        for (const auto& timer : board->timers()) {
            if (board->takes_actions(timer.uid)) {
                timers.push_back(QVariantMap{{QStringLiteral("id"), QString::fromStdString(timer.uid)},
                                             {QStringLiteral("name"), QString::fromStdString(timer.name)},
                                             {QStringLiteral("ofService"), timer.service_id.has_value()}});
            }
        }
    }
    QVariantList actions;
    const bool section = own.item_type == model::k_item_type_divider;
    for (const auto& action : model::actions_of(own)) {
        // What it names may have gone, or moved to the row's own stack.
        if (!session_.takes_action(own, action)) {
            continue;
        }
        const auto list = [&](std::string_view type, std::string_view kind, const QString& target) {
            actions.push_back(QVariantMap{{QStringLiteral("type"), QString::fromUtf8(type)},
                                          {QStringLiteral("kind"), QString::fromUtf8(kind)},
                                          {QStringLiteral("target"), target},
                                          {QStringLiteral("headerOnly"), section && action.header_only}});
        };
        if (const auto* play = std::get_if<model::PlayAction>(&action)) {
            list("item", "play", QString::number(play->item_id));
        } else if (const auto* clear = std::get_if<model::ClearAction>(&action)) {
            list("stack", "clear", QString::fromStdString(clear->stack_id));
        } else if (const auto* timer = std::get_if<model::TimerAction>(&action)) {
            list("timer", util::name_of(model::k_timer_works, timer->work),
                 QString::fromStdString(timer->timer_uid));
        } else if (const auto* display = std::get_if<model::DisplayAction>(&action)) {
            list(util::name_of(k_display_types, display->of), display_kind(*display),
                 QString::fromStdString(display->id));
        } else if (const auto* message = std::get_if<model::MessageAction>(&action)) {
            list(k_message_type, message->text.empty() ? "clear" : "send", QString::fromStdString(message->text));
        } else if (const auto* shows = std::get_if<model::OutputAction>(&action)) {
            list("output", util::name_of(model::k_output_works, shows->work),
                 QString::fromStdString(shows->output_id));
            auto listed = actions.back().toMap();
            listed[QStringLiteral("shown")] = QString::fromStdString(shows->id);
            actions.back() = listed;
        } else if (const auto* media = std::get_if<model::MediaAction>(&action)) {
            list(k_media_type,
                 media->work != model::MediaWork::Skip ? util::name_of(model::k_media_works, media->work)
                 : media->seconds < 0                  ? k_skip_back
                                                       : k_skip_forward,
                 QString::fromStdString(media->stack_id));
            if (model::takes_seconds(media->work)) {
                auto listed = actions.back().toMap();
                listed[QStringLiteral("seconds")] = std::abs(media->seconds);
                actions.back() = listed;
            }
        } else if (const auto* mixer = std::get_if<model::MixerAction>(&action)) {
            list(k_mixer_type, util::name_of(k_mixer_kinds, mixer->work), strip_id(mixer->of, mixer->id));
            if (mixer->work == model::MixerAction::Work::Level) {
                auto listed = actions.back().toMap();
                listed[QStringLiteral("gainDb")] = mixer->gain_db;
                actions.back() = listed;
            }
        }
    }
    return {{QStringLiteral("actions"), actions},
            {QStringLiteral("section"), section},
            {QStringLiteral("rows"), rows},
            {QStringLiteral("stacks"), stacks},
            {QStringLiteral("outputs"), outputs},
            {QStringLiteral("strips"), strips},
            {QStringLiteral("timers"), timers}};
}

QString RundownController::setItemActions(qint64 item_id, const QVariantList& actions)
{
    std::vector<model::Action> kept;
    for (const auto& value : actions) {
        const auto action = value.toMap();
        const auto type = action.value(QStringLiteral("type")).toString().toStdString();
        const auto kind = action.value(QStringLiteral("kind")).toString().toStdString();
        const auto target = action.value(QStringLiteral("target")).toString();
        if (kind == "play") {
            kept.emplace_back(model::PlayAction{target.toLongLong()});
        } else if (const auto work = util::find_value(model::k_timer_works, kind)) {
            kept.emplace_back(model::TimerAction{*work, target.toStdString()});
        } else if (const auto display = display_action(type, kind, target)) {
            kept.emplace_back(*display);
        } else if (const auto media =
                       media_action(type, kind, target, action.value(QStringLiteral("seconds")).toInt())) {
            kept.emplace_back(*media);
        } else if (const auto mixer = mixer_action(type, kind, target, action.value(QStringLiteral("gainDb")))) {
            kept.emplace_back(*mixer);
        } else if (const auto turns = util::find_value(model::k_output_works, kind); turns && type == "output") {
            kept.emplace_back(model::OutputAction{
                *turns, action.value(QStringLiteral("shown")).toString().toStdString(), target.toStdString()});
        } else if (type == k_message_type && kind == "send") {
            const auto text = target.simplified();
            if (text.isEmpty()) {
                return refusal::message_empty();
            }
            kept.emplace_back(model::MessageAction{text.toStdString()});
        } else if (type == k_message_type && kind == "clear") {
            kept.emplace_back(model::MessageAction{});
        } else if (type == "stack" && kind == "clear") {
            kept.emplace_back(model::ClearAction{target.toStdString()});
        } else {
            return refusal::unknown_command();
        }
        kept.back().header_only = action.value(QStringLiteral("headerOnly")).toBool();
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
    auto change = rows_->begin_change();
    auto item = rows_->get(item_id);
    if (!item) {
        return refusal::service_item_gone();
    }
    if (actions.size() > model::k_max_actions) {
        return tr("An item can have up to %n action(s).", "", static_cast<int>(model::k_max_actions));
    }
    for (const auto& action : actions) {
        if (action.header_only && item->item_type != model::k_item_type_divider) {
            return tr("Only a section's actions can be for its header alone.");
        }
        const auto* play = std::get_if<model::PlayAction>(&action);
        if (play != nullptr && session_.service_row_of(play->item_id) < 0) {
            return refusal::items_gone();
        }
        const auto* message = std::get_if<model::MessageAction>(&action);
        if (message != nullptr && !model::message_fits(message->text)) {
            return refusal::message_too_long();
        }
        const auto* media = std::get_if<model::MediaAction>(&action);
        if (media != nullptr && !model::seconds_fit(media->work, media->seconds)) {
            return media->work == model::MediaWork::Skip ? tr("Skip by 0:01 to 99:59:59.")
                                                         : tr("Go to a time up to 99:59:59.");
        }
        const auto* mixer = std::get_if<model::MixerAction>(&action);
        if (mixer != nullptr && !model::level_fits(mixer->gain_db)) {
            return tr("Set a level of 0 dB or lower, such as −12 dB.");
        }
        const auto* shows = std::get_if<model::OutputAction>(&action);
        if (shows != nullptr && !model::works_stack(shows->work) && !model::is_stack_type(shows->id)) {
            return refusal::unknown_command();
        }
        if (session_.takes_action(*item, action)) {
            continue;
        }
        if (shows != nullptr) {
            return model::find_output_by_id(session_.outputs(), shows->output_id) == nullptr
                       ? refusal::output_gone()
                       : refusal::stack_gone();
        }
        if (std::holds_alternative<model::TimerAction>(action)) {
            return tr("An action can work a timer of this service or the library, but not one that counts to a "
                      "time of day.");
        }
        if (const auto* display = std::get_if<model::DisplayAction>(&action)) {
            if (display->of == model::DisplayAction::Of::Output) {
                return refusal::output_gone();
            }
            return session_.find_stack(display->id) == nullptr
                       ? refusal::stack_gone()
                       : tr("An item cannot freeze its own stack: it would not show.");
        }
        if (media != nullptr) {
            return session_.find_stack(media->stack_id) == nullptr
                       ? refusal::stack_gone()
                       : tr("An item's actions cannot work the media on its own stack.");
        }
        if (mixer != nullptr) {
            return mixer->of == model::MixerAction::Of::Output ? refusal::output_gone() : refusal::stack_gone();
        }
        return tr("An item cannot play itself or another item on its stack, or clear that stack.");
    }
    model::set_actions(*item, actions);
    return persist_item_data(change, {{item_id, std::move(item->data)}});
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

int RundownController::parseMediaTime(const QString& text) const
{
    bool number = false;
    const int seconds = text.trimmed().toInt(&number);
    if (number) {
        return seconds >= 0 && seconds <= model::k_longest_seek_s ? seconds : -1;
    }
    return scene::parse_timer(text.toStdString()).value_or(-1);
}

QString RundownController::mediaTimeText(int seconds) const
{
    return QString::fromStdString(scene::format_timer(seconds));
}

}  // namespace seventhslide::app
