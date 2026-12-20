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

#include <seventhslide/model/content.hpp>
#include <seventhslide/model/section.hpp>
#include <seventhslide/theme/theme_picks.hpp>
#include <seventhslide/util/leaf_filename.hpp>

#include <QJSEngine>

#include <algorithm>
#include <exception>
#include <string>
#include <utility>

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

/// The section QML gives (``advanceMs``, ``loop``), each value
/// it leaves out as ``base`` has it.
model::Section section_from(const QVariantMap& section, model::Section base = {})
{
    if (section.contains(QStringLiteral("advanceMs"))) {
        base.advance_ms = section.value(QStringLiteral("advanceMs")).toInt();
    }
    if (section.contains(QStringLiteral("loop"))) {
        base.loop = section.value(QStringLiteral("loop")).toBool();
    }
    return base;
}

/// ``data`` as an object, for a field to be set in it.
nlohmann::json object_of(const nlohmann::json& data)
{
    return data.is_object() ? data : nlohmann::json::object();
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
    set_name({});
    emit serviceOpened();
}

void RundownController::open_rundown(std::optional<std::int64_t> id,
                                     std::unique_ptr<IRundownRows> rows)
{
    if (!id) {
        rows.reset();
    }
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
    if (!rows_ || !session_.service_id()) {
        return false;
    }
    if (const auto header = rows_->header(); header && !header->name.empty()) {
        set_name(QString::fromStdString(header->name));
    }
    // Rundown edits only change the rundown. What is live stays live, where it
    // is; the one exception is the edited item itself, re-shown in place.
    session_.replace_service_items(rows_->list());
    if (edited_item_id) {
        (void)session_.refresh_service_item(*edited_item_id);
    }
    emit liveChanged(true);
    return true;
}

// --- adding rows ----------------------------------------------------------

bool RundownController::append_item(std::string_view item_type,
                                    nlohmann::json data,
                                    int at_index)
{
    return append_rows({{std::string(item_type), std::move(data)}}, at_index);
}

bool RundownController::append_items(std::string_view item_type,
                                     std::vector<nlohmann::json> items,
                                     int at_index)
{
    std::vector<RundownRow> rows;
    rows.reserve(items.size());
    for (auto& data : items) {
        rows.push_back({std::string(item_type), std::move(data)});
    }
    return append_rows(std::move(rows), at_index);
}

bool RundownController::append_rows(std::vector<RundownRow> rows, int at_index)
{
    if (!rows_ || rows.empty()) {
        return false;
    }
    if (held_) {
        held_->push_back(std::move(rows));
        return true;
    }
    return keep_rows(rows, at_index) && reload();
}

bool RundownController::keep_rows(const std::vector<RundownRow>& rows, int at_index)
{
    const auto why = rows_->add(rows, optional_index(at_index));
    if (!why.empty()) {
        // Core's words (signage::copy_for_program).
        emit errorOccurred(QString::fromStdString(why));
    }
    return why.empty();
}

bool RundownController::keep_held(const std::vector<std::vector<RundownRow>>& held, int at_index)
{
    std::vector<RundownRow> all;
    for (const auto& rows : held) {
        all.insert(all.end(), rows.begin(), rows.end());
    }
    if (!rows_ || all.empty()) {
        return false;
    }
    if (rows_->add(all, optional_index(at_index)).empty()) {
        return reload();
    }
    // One was refused, so none went in: put each add in by itself, so only
    // the refused are left out and each says why.
    bool kept = false;
    for (const auto& rows : held) {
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

bool RundownController::addTogether(const QJSValue& add, int at_index)
try {
    if (!rows_ || held_ || !add.isCallable()) {
        return false;
    }
    held_.emplace();
    const QJSValue result = add.call();
    const auto held = std::exchange(held_, std::nullopt);
    const bool added = held && keep_held(*held, at_index);
    // Thrown last, so nothing above runs script with an exception pending.
    if (auto* engine = qjsEngine(this); engine != nullptr && result.isError()) {
        engine->throwError(result);
    }
    return added;
} catch (const std::exception& ex) {
    held_.reset();
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addSong(qint64 song_id, int at_index)
try {
    if (!rows_) {
        return false;
    }
    const auto song = library_.song(song_id);
    if (!song) {
        return false;
    }
    return append_item(model::k_item_type_song, song->to_json(), at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addBible(int verse_start, int verse_end, int at_index)
{
    // The operator's browse selection, into the explicit-coordinate one the
    // remote also uses, so there is one copy of the work and its errors.
    if (bibles_.selectedBibleId() < 0) {
        return false;
    }
    return add_bible_ref(bibles_.selectedBibleId(), bibles_.selectedBibleBook(),
                         bibles_.selectedBibleChapter(), verse_start, verse_end, at_index);
}

bool RundownController::add_bible_ref(qint64 bible_id,
                                      const QString& book_name,
                                      int chapter,
                                      int verse_start,
                                      int verse_end,
                                      int at_index)
try {
    const auto passage =
        bibles_.bible_passage(bible_id, book_name, chapter, verse_start, verse_end);
    if (!passage) {
        return false;
    }
    return append_item(model::k_item_type_bible, passage->to_json(), at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addDivider(const QString& title, int at_index, const QVariantMap& section)
try {
    nlohmann::json data{{"title", divider_label(title)}};
    model::set_section(data, section_from(section));
    return append_item(model::k_item_type_divider, data, at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addImage(const QString& filename, int at_index)
try {
    const auto fn = util::leaf_filename(filename.toStdString());
    if (fn.empty()) {
        return false;
    }
    return append_item(model::k_item_type_image, media_.item_data(db::MediaKind::Image, fn), at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addImageFolder(qint64 folder_id, int at_index)
try {
    auto data = media_.image_folder_data(folder_id);
    if (!data) {
        return false;
    }
    return append_item(model::k_item_type_image_folder, std::move(*data), at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addVideo(const QString& filename, int at_index)
try {
    const auto fn = util::leaf_filename(filename.toStdString());
    if (fn.empty()) {
        return false;
    }
    return append_items(model::k_item_type_video, {media_.item_data(db::MediaKind::Video, fn)},
                        at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addVideoFolder(qint64 folder_id, int at_index)
try {
    return append_items(model::k_item_type_video,
                        media_.folder_items_data(db::MediaKind::Video, folder_id), at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addAudio(const QString& filename, int at_index)
try {
    const auto fn = util::leaf_filename(filename.toStdString());
    if (fn.empty()) {
        return false;
    }
    return append_items(model::k_item_type_audio, {media_.item_data(db::MediaKind::Audio, fn)},
                        at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addAudioFolder(qint64 folder_id, int at_index)
try {
    return append_items(model::k_item_type_audio,
                        media_.folder_items_data(db::MediaKind::Audio, folder_id), at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addFreeform(qint64 freeform_id, int at_index)
try {
    auto data = freeform_.item_data(freeform_id);
    if (!data) {
        return false;
    }
    return append_item(model::k_item_type_freeform, std::move(*data), at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addFreeformFolder(qint64 folder_id, int at_index)
try {
    return append_items(model::k_item_type_freeform, freeform_.folder_items_data(folder_id),
                        at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addWebPage(qint64 page_id, int at_index)
try {
    auto data = web_.item_data(page_id);
    if (!data) {
        return false;
    }
    return append_item(model::k_item_type_web, std::move(*data), at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addWebFolder(qint64 folder_id, int at_index)
try {
    return append_items(model::k_item_type_web, web_.folder_items_data(folder_id), at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

bool RundownController::addLiveSource(const QString& kind, const QString& name, int at_index)
try {
    auto data = live_.item_data(kind, name);
    if (!data) {
        return false;
    }
    return append_item(model::k_item_type_live, std::move(*data), at_index);
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
}

// --- editing rows ---------------------------------------------------------

QVariantMap RundownController::divider(qint64 item_id) const
{
    const auto section = [](const model::Section& s) {
        return QVariantMap{{QStringLiteral("advanceMs"), s.advance_ms},
                           {QStringLiteral("loop"), s.loop}};
    };
    for (const auto& item : session_.service_items()) {
        if (item.item_id == item_id && item.item_type == model::k_item_type_divider) {
            auto out = section(model::section_of(item));
            out.insert(QStringLiteral("title"), QString::fromStdString(item.title()));
            return out;
        }
    }
    return section({});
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
        return tr("That item is not a divider.");
    }
    auto data = object_of(item->data);
    data["title"] = divider_label(title);
    model::set_section(data, section_from(section, model::section_of(*item)));
    rows_->replace_data({{item_id, std::move(data)}});
    (void)reload(item_id);
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

bool RundownController::remove_item(qint64 item_id)
try {
    if (!rows_ || item_id < 0) {
        return false;
    }
    if (!rows_->remove({item_id})) {
        return false;
    }
    return reload();
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return false;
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
    if (!ids || ids->size() != session_.service_items().size()) {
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
    auto out = song_to_qml(item->song());
    out.insert(QStringLiteral("itemId"), item_id);
    return out;
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
    return {};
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
        return tr("That item is not a song.");
    }
    SongWords words;
    if (const auto err = read_song_words(title, lyrics, verse_order, words)) {
        return *err;
    }
    auto data = object_of(item->data);
    data["title"] = std::move(words.title);
    data["lyrics"] = std::move(words.lyrics);
    data["verse_order"] = std::move(words.verse_order);
    if (theme_map.isValid() && !theme_map.isNull()) {
        data["theme_map"] = song_theme_map_from_qvariant(theme_map);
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

QString RundownController::set_item_stack(qint64 item_id, const QString& stack_id)
try {
    if (!rows_) {
        return refusal::no_service_open();
    }
    const auto item = item_id < 0 ? std::nullopt : rows_->get(item_id);
    if (!item) {
        return refusal::service_item_gone();
    }
    auto data = object_of(item->data);
    const auto id = stack_id.trimmed().toStdString();
    if (id.empty()) {
        data.erase("stack_id");
    } else {
        data["stack_id"] = id;
    }
    return persist_item_data({{item_id, std::move(data)}});
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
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
        auto data = object_of(item->data);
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

QString RundownController::why_no_also_play() const
{
    if (!rows_) {
        return refusal::no_service_open();
    }
    if (schedule_) {
        return tr("A schedule's entries each play in their own time, not together.");
    }
    return {};
}

QString RundownController::set_item_also_play(qint64 item_id, const QVariantList& companion_ids)
try {
    if (const auto why = why_no_also_play(); !why.isEmpty()) {
        return why;
    }
    const auto item = item_id < 0 ? std::nullopt : rows_->get(item_id);
    if (!item) {
        return refusal::service_item_gone();
    }
    auto ids = parse_id_list(companion_ids);
    if (!ids) {
        return refusal::items_gone();
    }
    // Validate the whole list first: the live rundown must not be left holding
    // companions that were rejected, or that the write below failed to store.
    const auto err = session_.also_play_list_error(item_id, *ids);
    if (!err.empty()) {
        return QString::fromStdString(err);
    }
    model::ServiceItem probe = *item;
    probe.data = object_of(item->data);
    model::set_service_item_also_play(probe, std::move(*ids));
    return persist_item_data({{item_id, std::move(probe.data)}});
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString RundownController::linkItems(const QVariantList& item_ids)
try {
    if (const auto why = why_no_also_play(); !why.isEmpty()) {
        return why;
    }
    const auto ids = parse_id_list(item_ids);
    if (!ids) {
        return refusal::items_gone();
    }
    std::vector<std::int64_t> members;
    for (const auto id : *ids) {
        auto set = session_.also_play_set(id);
        if (set.empty()) {
            set.push_back(id);
        }
        for (const auto m : set) {
            if (std::find(members.begin(), members.end(), m) == members.end()) {
                members.push_back(m);
            }
        }
    }
    const auto ordered = in_rundown_order(session_, members);
    if (ordered.size() != members.size()) {
        return refusal::items_gone();
    }
    if (ordered.size() < 2) {
        return tr("Select at least two items to play together.");
    }
    // The topmost row holds the list for the whole set. Validating it checks
    // that every member plays on a stack of its own.
    const auto holder = ordered.front();
    const std::vector<std::int64_t> rest(ordered.begin() + 1, ordered.end());
    const auto err = session_.also_play_list_error(holder, rest);
    if (!err.empty()) {
        return QString::fromStdString(err);
    }
    std::vector<std::pair<std::int64_t, std::vector<std::int64_t>>> lists;
    for (const auto m : ordered) {
        lists.emplace_back(m, m == holder ? rest : std::vector<std::int64_t>{});
    }
    return write_also_play_lists(lists);
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString RundownController::unlinkItem(qint64 item_id)
try {
    if (!rows_) {
        return refusal::no_service_open();
    }
    if (item_id < 0) {
        return refusal::service_item_gone();
    }
    const std::int64_t id = item_id;
    const auto set = session_.also_play_set(id);
    if (set.empty()) {
        return {};
    }
    std::vector<std::int64_t> rest;
    for (const auto m : set) {
        if (m != id) {
            rest.push_back(m);
        }
    }
    // The rows that stay are rewritten with the topmost holding the list, so
    // it no longer matters which row held it before. One row cannot play
    // together with itself, so a pair comes apart entirely.
    std::vector<std::pair<std::int64_t, std::vector<std::int64_t>>> lists;
    for (const auto m : set) {
        if (rest.size() >= 2 && m == rest.front()) {
            lists.emplace_back(m, std::vector<std::int64_t>(rest.begin() + 1, rest.end()));
        } else {
            lists.emplace_back(m, std::vector<std::int64_t>{});
        }
    }
    return write_also_play_lists(lists);
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

QString RundownController::write_also_play_lists(
    const std::vector<std::pair<std::int64_t, std::vector<std::int64_t>>>& lists)
{
    std::vector<std::pair<std::int64_t, nlohmann::json>> changed;
    for (const auto& [id, list] : lists) {
        auto item = rows_->get(id);
        if (!item) {
            return refusal::items_gone();
        }
        if (model::service_item_also_play(*item) == list) {
            continue;
        }
        item->data = object_of(item->data);
        model::set_service_item_also_play(*item, list);
        changed.emplace_back(id, std::move(item->data));
    }
    if (changed.empty()) {
        return {};
    }
    return persist_item_data(std::move(changed));
}

}  // namespace seventhslide::app
