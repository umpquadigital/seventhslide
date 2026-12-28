#include "seventhslide/sync/record_json.hpp"

#include "checked_json.hpp"
#include "seventhslide/db/sync_columns.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/sync/state_rules.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <ranges>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::sync {
namespace {

using nlohmann::json;
using seventhslide::sync::refuse;

/// Refuses something of record ``id``, whose key is a record's.
[[noreturn]] void refuse(const RecordId& id, std::string_view why)
{
    refuse(id.table + " " + seventhslide::json::brief(json(id.key)) + " " + std::string(why));
}

[[noreturn]] void refuse(const RecordId& id, std::string_view field, std::string_view why)
{
    refuse(id, "in " + seventhslide::json::brief(json(field)) + " " + std::string(why));
}

constexpr std::string_view k_byte_order_mark = "\xEF\xBB\xBF";
/// The mark as it reads in the other byte order (U+FFFE).
constexpr std::string_view k_turned_mark = "\xEF\xBF\xBE";

/// Whether ``text`` holds U+FFFE or U+FFFF, which come back from the database
/// as another character.
bool holds_noncharacters(std::string_view text)
{
    return text.find(k_turned_mark) != std::string_view::npos || text.find("\xEF\xBF\xBF") != std::string_view::npos;
}

/// Whether the database would take ``text`` for one in the other byte order,
/// and turn every character of it: a mark before it is dropped on the way.
bool reads_turned(std::string_view text)
{
    while (text.starts_with(k_byte_order_mark)) {
        text.remove_prefix(k_byte_order_mark.size());
    }
    return text.starts_with(k_turned_mark);
}

/// Whether ``id`` names a record, one that every computer keeps apart from any
/// other.
bool is_key(const RecordId& id)
{
    if (!db::is_sync_key(id.table, id.key)) {
        return false;
    }
    // Each column of the key is kept on its own.
    std::string_view rest = id.key;
    for (auto slash = rest.find('/'); slash != std::string_view::npos; slash = rest.find('/')) {
        if (!is_kept_text(rest.substr(0, slash))) {
            return false;
        }
        rest.remove_prefix(slash + 1);
    }
    return is_kept_text(rest);
}

bool holds_kind(const json& value, const db::SyncColumn& column)
{
    if (value.is_null()) {
        return column.nullable;
    }
    switch (column.kind) {
    case db::ColumnKind::Text:
        return value.is_string();
    case db::ColumnKind::Integer:
        return value.is_number_integer()
               && !(value.is_number_unsigned()
                    && std::cmp_greater(value.get<std::uint64_t>(), std::numeric_limits<std::int64_t>::max()));
    case db::ColumnKind::Real:
        return value.is_number_float() && std::isfinite(value.get<double>());
    }
    return false;
}

/// Whether ``value``, if it is text, is one a row can hold: no longer than
/// leaves a file room for all that may be written with it (a record whose JSON
/// names others is deleted with each of their names), and not turned.
bool fits(const json& value)
{
    const auto* text = value.get_ptr<const std::string*>();
    return text == nullptr || (text->size() <= db::k_largest_record && !reads_turned(*text));
}

/// The same of two values of one column that are alike, and seldom of others.
std::size_t hash_of(const json& value)
{
    if (const auto* text = value.get_ptr<const std::string*>()) {
        return std::hash<std::string>()(*text);
    }
    if (value.is_number_integer()) {
        return std::hash<std::int64_t>()(value.get<std::int64_t>());  // a 0 may be signed, or not
    }
    return value.is_number() ? std::hash<double>()(value.get<double>()) : 0;
}

/// Whether two of ``rows`` hold the same in ``columns``.
bool holds_two_alike(const json& rows, const std::vector<std::size_t>& columns)
{
    // First by what is quickly compared: a Bible has 31,000 verses.
    std::vector<std::size_t> hashes;
    hashes.reserve(rows.size());
    for (const auto& row : rows) {
        std::size_t hash = 0;
        for (const auto column : columns) {
            hash = hash * 1'000'003 + hash_of(row[column]);
        }
        hashes.push_back(hash);
    }
    std::ranges::sort(hashes);
    if (std::ranges::adjacent_find(hashes) == hashes.end()) {
        return false;
    }
    std::vector<const json*> sorted;
    sorted.reserve(rows.size());
    for (const auto& row : rows) {
        sorted.push_back(&row);
    }
    const auto before = [&](const json* a, const json* b) {
        const auto differs =
            std::ranges::find_if(columns, [&](std::size_t column) { return (*a)[column] != (*b)[column]; });
        return differs != columns.end() && (*a)[*differs] < (*b)[*differs];
    };
    std::ranges::sort(sorted, before);
    return std::ranges::adjacent_find(sorted, [&](const json* a, const json* b) { return !before(a, b); })
           != sorted.end();
}

/// Checks ``value`` as the rows of ``part`` that go with ``id``.
void check_part(const RecordId& id, const std::string& part, const json& value)
{
    const auto& known = db::sync_columns().parts.at(part);
    json names = json::array();
    for (const auto& column : known.columns) {
        names.push_back(column.name);
    }
    if (!value.is_object() || value.size() != 2 || !value.contains("columns") || value["columns"] != names
        || !value.contains("rows") || !value["rows"].is_array()) {
        refuse(id, part, "holds no rows of it");
    }
    const auto is_unique = [&](std::size_t at) {
        return std::ranges::any_of(known.unique,
                                   [at](const auto& columns) { return std::ranges::find(columns, at) != columns.end(); });
    };
    std::vector<bool> kept(known.columns.size());
    for (std::size_t i = 0; i < kept.size(); ++i) {
        kept[i] = is_unique(i);
    }
    for (const auto& row : value["rows"]) {
        if (!row.is_array() || row.size() != known.columns.size()) {
            refuse(id, part, "holds a row that does not match its columns");
        }
        for (std::size_t i = 0; i < row.size(); ++i) {
            const auto* text = row[i].get_ptr<const std::string*>();
            if (!holds_kind(row[i], known.columns[i]) || !fits(row[i])
                || (kept[i] && text != nullptr && !is_kept_text(*text))) {
                refuse(id, part, "holds a value that is none of its column's");
            }
        }
    }
    for (const auto& columns : known.unique) {
        if (holds_two_alike(value["rows"], columns)) {
            refuse(id, part, "holds two rows that may not be alike");
        }
    }
}

void check_field(const RecordId& id, const std::string& field, const FieldChange& change, bool created)
{
    if (!change.cut) {
        check_value(id, field, change.value);
        return;
    }
    const auto* parent = db::parent_reference(id.table);
    if (parent == nullptr || parent->field != field || created || !change.value.is_null()) {
        refuse(id, field, "is cut, and is no parent of a folder that was there");
    }
}

void check_words(const RecordId& id, const std::string& field, const WordChanges& change, const FileId& file,
                 const FileCounts& seen)
{
    if (!db::is_word_list(id.table, field)) {
        refuse(id, field, "changes words, and is no list of them");
    }
    if (change.added.empty() && change.removed.empty() && !change.order) {
        refuse(id, field, "says nothing of its words");
    }
    const auto order = change.order.value_or(std::vector<std::string>{});
    const std::set<std::string_view> listed(order.begin(), order.end());
    if (!std::ranges::all_of(listed, is_kept_word)
        || !std::ranges::all_of(change.removed, [](const auto& r) { return is_kept_word(r.first); })) {
        refuse(id, field, "holds a word that is not kept as it is");
    }
    if (!std::ranges::all_of(change.added, [&](const std::string& word) { return listed.contains(word); })) {
        refuse(id, field, "adds a word it does not list");
    }
    for (const auto& [word, adds] : change.removed) {
        if (listed.contains(word)) {
            refuse(id, field, "takes out a word it lists");
        }
        if (adds.empty() || !std::ranges::all_of(adds, [&](const auto& add) {
                const auto& [machine, count] = add;
                return count >= 1
                       && (machine == file.machine ? count < file.sequence : count <= count_of(seen, machine));
            })) {
            refuse(id, field, "takes out adds of a word its writer had not seen");
        }
    }
}

// The JSON's shape. What it says is for the checks above.

RecordId id_of(const json& table, const json& key)
{
    RecordId id{text_of(table), text_of(key)};
    if (!is_key(id)) {
        refuse("No record that syncs: " + seventhslide::json::brief(json{id.table, id.key}));
    }
    return id;
}

json words_to_json(const WordChanges& change)
{
    json out = json::object();
    if (!change.added.empty()) {
        out["add"] = change.added;
    }
    for (const auto& [word, adds] : change.removed) {
        out["remove"][word] = adds;
    }
    if (change.order) {
        out["order"] = *change.order;
    }
    return out;
}

WordChanges words_from_json(const json& j)
{
    hold_to(j, {"add", "remove", "order"});
    WordChanges out;
    if (const auto* added = held(j, "add", json::value_t::array)) {
        for (const auto& word : *added) {
            if (!out.added.insert(text_of(word)).second) {
                refuse("A word added twice: " + seventhslide::json::brief(word));
            }
        }
    }
    if (const auto* removed = held(j, "remove", json::value_t::object)) {
        for (const auto& [word, adds] : removed->items()) {
            out.removed.emplace(word, counts_from_json(adds));
        }
    }
    if (const auto order = j.find("order"); order != j.end()) {
        if (!order->is_array()) {
            refuse("Not an order of words: " + seventhslide::json::brief(*order));
        }
        auto& words = out.order.emplace();
        for (const auto& word : *order) {
            words.push_back(text_of(word));
        }
    }
    return out;
}

}  // namespace

bool is_kept_text(std::string_view text)
{
    return !text.starts_with(k_byte_order_mark) && !holds_noncharacters(text);
}

bool is_kept_word(std::string_view word)
{
    return !holds_noncharacters(word) && word.size() <= db::k_largest_record;
}

void check_value(const RecordId& id, const std::string& field, const json& value)
{
    if (db::is_part_of(field, id.table)) {
        check_part(id, field, value);
        return;
    }
    const auto& columns = db::sync_columns().fields.at(id.table);
    const auto column = columns.find(field);
    if (column == columns.end() || db::is_word_list(id.table, field)) {
        refuse(id, field, "holds a value, and is no field that does");
    }
    if (const auto* owner = db::column_reference(id.table, field); owner != nullptr && !value.is_null()) {
        const auto* key = value.get_ptr<const std::string*>();
        if (key == nullptr || !is_key({std::string(owner->target), *key})) {
            refuse(id, field, "names no record");
        }
        return;
    }
    if (!holds_kind(value, column->second)) {
        refuse(id, field, "holds a value that is none of its column's");
    }
    // Marks go as a row is written and read, so JSON after some may parse there
    // and not here, and what it names would not be looked at.
    const auto* text = value.get_ptr<const std::string*>();
    if (!fits(value)
        || (text != nullptr && db::is_json_column(id.table, field) && text->starts_with(k_byte_order_mark))) {
        refuse(id, field, "holds a text no row can");
    }
    if (!names_are_keys(id, field, value, is_key)) {
        refuse(id, field, "names what is no record");
    }
}

RecordId record_id_from_json(const json& entry)
{
    if (!entry.contains("table") || !entry.contains("key")) {
        refuse("An entry of no record: " + seventhslide::json::brief(entry));
    }
    return id_of(entry["table"], entry["key"]);
}

void check_record(const RecordId& id, const RecordChanges& change, const FileId& file, const FileCounts& seen)
{
    if (!is_key(id)) {
        refuse("No record that syncs: " + seventhslide::json::brief(json{id.table, id.key}));
    }
    const bool changed = change.created || !change.words.empty()
                         || std::ranges::any_of(change.fields, [](const auto& f) { return !f.second.cut; });
    if (!changed && !change.touched && change.fields.empty()) {
        refuse(id, "is said nothing of");
    }
    if (changed && change.touched) {
        refuse(id, "is changed and said to be used too");
    }
    for (const auto& [field, write] : change.fields) {
        check_field(id, field, write, change.created);
    }
    for (const auto& [field, words] : change.words) {
        check_words(id, field, words, file, seen);
    }
}

void check_deleted(const RecordId& id, const Ties& ties)
{
    if (!is_key(id)) {
        refuse("No record that syncs: " + seventhslide::json::brief(json{id.table, id.key}));
    }
    for (const auto& [field, owner] : ties.owners) {
        const auto* ref = db::column_reference(id.table, field);
        if (ref == nullptr || !ref->owner || owner.table != ref->target || !is_key(owner)) {
            refuse(id, field, "names no owner it can have");
        }
        // An entry's key names its owner too.
        if (const auto in_key = db::key_column_value(id.table, id.key, field); !in_key.empty() && in_key != owner.key) {
            refuse(id, field, "names another owner than its key");
        }
    }
    if (!std::ranges::all_of(ties.names, is_key)) {
        refuse(id, "names what is no record");
    }
}

namespace {

/// How long ``value.dump()`` is. Not written for that: a Bible is 5 MB.
std::size_t dumped_size(const json& value)
{
    if (value.is_number_unsigned()) {
        return std::to_string(value.get<std::uint64_t>()).size();
    }
    if (value.is_number_integer()) {
        return std::to_string(value.get<std::int64_t>()).size();
    }
    if (!value.is_string() && !value.is_structured()) {
        return value.dump().size();
    }
    std::size_t out = 2;
    if (value.is_string()) {
        const auto& text = value.get_ref<const std::string&>();
        for (const char c : text) {
            if (c == '"' || c == '\\' || (c >= '\b' && c <= '\r' && c != '\v')) {
                out += 1;
            } else if (static_cast<unsigned char>(c) < ' ') {
                out += 5;  // \u001f
            }
        }
        return out + text.size();
    }
    for (auto it = value.begin(); it != value.end(); ++it) {
        out += dumped_size(*it) + (it != value.begin() ? 1 : 0);
        if (value.is_object()) {
            out += dumped_size(json(it.key())) + 1;
        }
    }
    return out;
}

/// ``record_to_json`` but for the values, which are large.
json without_values(const RecordId& id, const RecordChanges& change)
{
    json out{{"table", id.table}, {"key", id.key}};
    if (change.created) {
        out["created"] = true;
    }
    if (change.touched) {
        out["touched"] = true;
    }
    for (const auto& [field, write] : change.fields) {
        if (write.cut) {
            out["cut"].push_back(field);
        }
    }
    for (const auto& [field, words] : change.words) {
        out["words"][field] = words_to_json(words);
    }
    return out;
}

}  // namespace

json record_to_json(const RecordId& id, const RecordChanges& change)
{
    auto out = without_values(id, change);
    for (const auto& [field, write] : change.fields) {
        if (!write.cut) {
            out["fields"][field] = write.value;
        }
    }
    return out;
}

void append_record(std::string& out, const RecordId& id, const RecordChanges& change, PartTexts& parts)
{
    const auto rest = without_values(id, change);
    if (std::ranges::all_of(change.fields, [](const auto& field) { return field.second.cut; })) {
        out += rest.dump();
        return;
    }
    append_object(out, rest, "fields", [&] {
        char before = '{';
        for (const auto& [field, write] : change.fields) {
            if (write.cut) {
                continue;
            }
            out += before;
            before = ',';
            auto text = write.value.dump();
            out.append(json(field).dump()).append(":").append(text);
            if (db::is_part_of(field, id.table)) {
                parts.insert_or_assign({id, field}, std::move(text));
            }
        }
        out += '}';
    });
}

json deleted_to_json(const RecordId& id, const Ties& ties)
{
    json out{{"table", id.table}, {"key", id.key}};
    for (const auto& [field, owner] : ties.owners) {
        out["owners"][field] = owner.key;
    }
    for (const auto& name : ties.names) {
        out["names"].push_back(json::array({name.table, name.key}));
    }
    return out;
}

std::pair<RecordId, RecordChanges> record_from_json(json entry, const FileId& file, const FileCounts& seen)
{
    hold_to(entry, {"table", "key", "created", "touched", "fields", "words", "cut"});
    std::pair<RecordId, RecordChanges> out{record_id_from_json(entry), {}};
    auto& change = out.second;
    change.created = flag(entry, "created");
    change.touched = flag(entry, "touched");
    if (auto* fields = held(entry, "fields", json::value_t::object)) {
        for (auto field = fields->begin(); field != fields->end(); ++field) {
            change.fields[field.key()].value = std::move(*field);
        }
    }
    if (const auto* cut = held(entry, "cut", json::value_t::array)) {
        for (const auto& field : *cut) {
            if (!change.fields.emplace(text_of(field), FieldChange{nullptr, true}).second) {
                refuse(out.first, "is cut where it is written or cut already");
            }
        }
    }
    if (const auto* words = held(entry, "words", json::value_t::object)) {
        for (const auto& [field, changes] : words->items()) {
            change.words.emplace(field, words_from_json(changes));
        }
    }
    check_record(out.first, change, file, seen);
    return out;
}

std::pair<RecordId, Ties> deleted_from_json(const json& entry)
{
    hold_to(entry, {"table", "key", "owners", "names"});
    std::pair<RecordId, Ties> out{record_id_from_json(entry), {}};
    auto& [id, ties] = out;
    if (const auto* owners = held(entry, "owners", json::value_t::object)) {
        for (const auto& [field, key] : owners->items()) {
            const auto* ref = db::column_reference(id.table, field);
            ties.owners.emplace(field, RecordId{ref != nullptr ? std::string(ref->target) : "", text_of(key)});
        }
    }
    if (const auto* names = held(entry, "names", json::value_t::array)) {
        for (const auto& name : *names) {
            if (!name.is_array() || name.size() != 2 || !ties.names.insert(id_of(name[0], name[1])).second) {
                refuse(id, "names what is no record, or one twice");
            }
        }
    }
    check_deleted(id, ties);
    return out;
}

std::map<RecordId, Ties> deleted_records_from_json(const json& entries)
{
    std::map<RecordId, Ties> out;
    for (const auto& entry : entries) {
        auto [id, ties] = deleted_from_json(entry);
        if (db::is_the_librarys_uid(id.table, id.key)) {
            refuse("It deletes the library's uid");
        }
        if (!out.emplace(id, std::move(ties)).second) {
            refuse("A record deleted twice: " + seventhslide::json::brief(json{id.table, id.key}));
        }
    }
    return out;
}

std::size_t entry_size(const RecordId& id, const RecordChanges& change)
{
    const auto written = [](const auto& field) { return !field.second.cut; };
    auto out = dumped_size(without_values(id, change));
    if (std::ranges::any_of(change.fields, written)) {
        out += std::string_view(R"("fields":{},)").size();
    }
    std::size_t between = 0;
    for (const auto& [field, write] : change.fields | std::views::filter(written)) {
        out += between + dumped_size(json(field)) + 1 + dumped_size(write.value);
        between = 1;  // a comma
    }
    return out;
}

std::size_t entry_size(const RecordId& id, const Ties& ties)
{
    return dumped_size(deleted_to_json(id, ties));
}

FileCounts counts_from_json(const json& j)
{
    if (!j.is_object()) {
        refuse("Not counts of files: " + seventhslide::json::brief(j));
    }
    if (j.size() > k_most_computers) {
        refuse("Counts of the files of more computers than a library has");
    }
    FileCounts out;
    for (const auto& [machine, count] : j.items()) {
        // One past 64 bits reads as one below 1.
        const auto n = count.is_number_integer() ? count.get<std::int64_t>() : 0;
        if (!is_machine_id(machine) || n < 1 || n >= k_max_counter) {
            refuse("Not a computer's count of files: " + seventhslide::json::brief(json{{machine, count}}));
        }
        out.emplace(machine, n);
    }
    return out;
}

}  // namespace seventhslide::sync
