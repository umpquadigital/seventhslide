#include "seventhslide/sync/change_notes.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/json/parse.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <string_view>
#include <utility>

namespace seventhslide::sync {
namespace {

using nlohmann::json;

/// What each table's records are to people; the tables left out are not noted.
constexpr std::array<std::pair<std::string_view, std::string_view>, 20> k_kinds{{
    {"songs", "song"},
    {"services", "service"},
    {"service_items", "service"},
    {"timers", "timer"},
    {"freeform_items", "freeform"},
    {"freeform_folders", "folder"},
    {"image_folders", "folder"},
    {"video_folders", "folder"},
    {"audio_folders", "folder"},
    {"web_folders", "folder"},
    {"web_pages", "web_page"},
    {"image_files", "image"},
    {"video_files", "video"},
    {"audio_files", "audio"},
    {"font_files", "font"},
    {"bibles", "bible"},
    {"outputs", "output"},
    {"signage_programs", "program"},
    {"signage_outputs", "program"},
    {"signage_entries", "program"},
}};

/// A table whose records are parts of another's, as people know them: the
/// column naming that record, and the field it says changed there. A record
/// that names none (one of the library's own timers) is noted by itself.
struct PartOf {
    std::string_view table;
    const char* owner_column;
    std::string_view kind;
    std::string_view field;
};

constexpr std::array<PartOf, 4> k_parts_of{{
    {"service_items", "service_id", "service", "items"},
    {"timers", "service_id", "service", "timers"},
    {"signage_outputs", "program_id", "program", "outputs"},
    {"signage_entries", "program_id", "program", "schedule"},
}};

const PartOf* part_of(std::string_view table)
{
    for (const auto& part : k_parts_of) {
        if (part.table == table) {
            return &part;
        }
    }
    return nullptr;
}

std::optional<std::string_view> kind_of(std::string_view table)
{
    for (const auto& [t, kind] : k_kinds) {
        if (t == table) {
            return kind;
        }
    }
    if (table == "style_profiles") {
        return "style_profile";
    }
    return std::nullopt;
}

std::string text_at(const json& doc, const char* name)
{
    if (!doc.is_object()) {
        return {};
    }
    const auto it = doc.find(name);
    return it != doc.end() && it->is_string() ? it->get<std::string>() : std::string();
}

/// A JSON column's value, read: the object it holds, or null. A column that
/// holds a reference travels as the JSON itself, any other as its text.
json json_column(const json& doc, const char* name)
{
    if (!doc.is_object()) {
        return json();
    }
    const auto it = doc.find(name);
    if (it == doc.end()) {
        return json();
    }
    if (it->is_object()) {
        return *it;
    }
    if (!it->is_string()) {
        return json();
    }
    auto j = seventhslide::json::parse_limited(it->get<std::string>(), seventhslide::json::k_max_depth);
    return j && j->is_object() ? std::move(*j) : json();
}

std::string title_of(std::string_view table, const json& doc)
{
    if (table == "songs") {
        return text_at(doc, "title");
    }
    if (table == "image_files" || table == "video_files" || table == "audio_files") {
        return text_at(doc, "display_name");
    }
    if (table == "font_files") {
        return text_at(doc, "family");
    }
    if (table == "outputs") {
        return text_at(json_column(doc, "data"), "name");
    }
    return text_at(doc, "name");
}

/// The members of ``before``'s and ``after``'s objects at ``name`` that differ.
void differing(const json& before, const json& after, const char* name, std::set<std::string>& out)
{
    const auto at = [name](const json& j) {
        if (!j.is_object()) {
            return json::object();
        }
        const auto it = j.find(name);
        return it != j.end() && it->is_object() ? *it : json::object();
    };
    const auto b = at(before);
    const auto a = at(after);
    for (const auto& [key, value] : a.items()) {
        if (!b.contains(key) || b.at(key) != value) {
            out.insert(key);
        }
    }
    for (const auto& [key, value] : b.items()) {
        if (!a.contains(key)) {
            out.insert(key);
        }
    }
}

/// Only moved among its neighbours: what it is did not change.
bool only_moved(const NotedRecord& r)
{
    return !r.added && !r.removed && r.owner.empty() && !r.fields.empty()
           && std::ranges::all_of(r.fields, [](const std::string& f) { return f == "sort_order" || f == "order_num"; });
}

std::string lookup(db::Database& db, const char* sql, const std::string& uid)
{
    if (uid.empty()) {
        return {};
    }
    auto q = db::exec(db, QString::fromLatin1(sql), {db::sql_text(uid)}, "read a title for the shared log");
    return q.next() ? q.value(0).toString().toStdString() : std::string();
}

}  // namespace

bool goes_by_before(std::string_view table)
{
    return table == "style_profiles";
}

NotedRecord noted_record(std::string_view table, std::string_view key, const json& before, const json& after,
                         std::vector<std::string> fields)
{
    NotedRecord out;
    out.table = table;
    out.key = key;
    out.removed = after.is_null();
    out.added = !out.removed && before.is_null();
    const auto& doc = out.removed ? before : after;
    out.title = title_of(table, doc);
    if (!out.added && !out.removed) {
        out.fields = std::move(fields);
    }
    if (const auto* part = part_of(table)) {
        out.owner = text_at(doc, part->owner_column);
    }
    if (goes_by_before(table) && !out.added && !out.removed
        && std::ranges::find(out.fields, "data") != out.fields.end()) {
        const auto was = json_column(before, "data");
        const auto now = json_column(after, "data");
        differing(was, now, "song_verse_orders", out.verse_orders);
        differing(was, now, "songs", out.themes);
        // What else the profile holds: when that is as it was, the profile
        // itself did not change, only its songs.
        auto rest_was = was.is_object() ? was : json::object();
        auto rest_now = now.is_object() ? now : json::object();
        for (auto* j : {&rest_was, &rest_now}) {
            j->erase("song_verse_orders");
            j->erase("songs");
        }
        if (rest_was == rest_now) {
            std::erase(out.fields, "data");
        }
    }
    return out;
}

ChangeNotes change_notes(db::Database& db, const std::vector<NotedRecord>& sent)
{
    ChangeNotes out;
    std::map<std::pair<std::string, std::string>, std::size_t> at;
    const auto note = [&](std::string kind, const std::string& key, std::string title, const char* action,
                          const std::vector<std::string>& fields) {
        const auto [it, added] = at.try_emplace({kind, key}, out.items.size());
        if (added) {
            out.items.push_back({std::move(kind), key, std::move(title), action, {}});
        }
        auto& item = out.items[it->second];
        if (item.title.empty()) {
            item.title = std::move(title);
        }
        // Added or removed says it all; a change adds its fields.
        const std::string_view now = action;
        if (now == "removed" || (now == "added" && item.action != "removed")) {
            item.action = std::string(now);
        }
        for (const auto& f : fields) {
            if (std::ranges::find(item.fields, f) == item.fields.end()) {
                item.fields.push_back(f);
            }
        }
    };
    for (const auto& r : sent) {
        const auto kind = kind_of(r.table);
        if (!kind || only_moved(r)) {
            continue;
        }
        if (const auto* part = part_of(r.table)) {
            if (!r.owner.empty()) {
                note(std::string(part->kind), r.owner, {}, "changed", {std::string(part->field)});
                continue;
            }
            if (*kind == part->kind) {
                continue;
            }
        }
        if (r.table == "style_profiles") {
            for (const auto& song : r.verse_orders) {
                note("song", song, {}, "changed", {"verse_order"});
            }
            for (const auto& song : r.themes) {
                note("song", song, {}, "changed", {"theme_map"});
            }
            if (!r.added && !r.removed && r.fields.empty()) {
                continue;
            }
        }
        note(std::string(*kind), r.key, r.title, r.added ? "added" : r.removed ? "removed" : "changed", r.fields);
    }
    for (auto& item : out.items) {
        if (item.title.empty() && item.kind == "song") {
            item.title = lookup(db, "SELECT title FROM songs WHERE uid = ?", item.key);
        } else if (item.title.empty() && item.kind == "service") {
            item.title = lookup(db, "SELECT name FROM services WHERE uid = ?", item.key);
        } else if (item.title.empty() && item.kind == "program") {
            item.title = lookup(db, "SELECT name FROM signage_programs WHERE uid = ?", item.key);
        }
        ++out.counts[item.kind][item.action];
    }
    return out;
}

}  // namespace seventhslide::sync
