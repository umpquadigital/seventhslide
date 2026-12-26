#include "seventhslide/sync/state_storage.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/sync/state_rules.hpp"

#include <QSqlQuery>
#include <QString>

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>

namespace seventhslide::sync {

using db::exec;
using db::prepare;
using db::sql_text;
using nlohmann::json;

namespace {

std::string text_of(const QSqlQuery& q, int column)
{
    return q.value(column).toString().toStdString();
}

/// The JSON of a column this class wrote; throws for any other.
json json_of(const QSqlQuery& q, int column)
{
    return json::parse(q.value(column).toString().toStdString());
}

QVariant sql_json(const json& j)
{
    return sql_text(j.dump());
}

RecordId record_of(const QSqlQuery& q, int first)
{
    return {text_of(q, first), text_of(q, first + 1)};
}

FileId file_of(const json& j)
{
    return {j.at(0).get<std::string>(), j.at(1).get<std::int64_t>()};
}

json by_to_json(const WrittenBy& by)
{
    return {by.counter, by.file.machine, by.file.sequence};
}

WrittenBy by_of(const json& j)
{
    return {j.at(0).get<std::int64_t>(), {j.at(1).get<std::string>(), j.at(2).get<std::int64_t>()}};
}

json write_to_json(const FieldWrite& write)
{
    return {write.value, by_to_json(write.by)};
}

FieldWrite write_of(const json& j)
{
    return {j.at(0), by_of(j.at(1))};
}

json record_to_json(const RecordState& record)
{
    json owners = json::object();
    for (const auto& [field, writes] : record.owners) {
        for (const auto& [machine, write] : writes) {
            owners[field].push_back(write_to_json(write));
        }
    }
    json deleted_by = json::array();
    for (const auto& [id, part] : record.deleted_by) {
        deleted_by.push_back(json::array({id.machine, id.sequence, part}));
    }
    return {{"first_creates", record.first_creates},
            {"last_creates", record.last_creates},
            {"touches", record.touches},
            {"owners", owners},
            {"deleted_by", deleted_by}};
}

RecordState record_state_of(const json& j)
{
    RecordState out;
    out.first_creates = j.at("first_creates").get<FileCounts>();
    out.last_creates = j.at("last_creates").get<FileCounts>();
    out.touches = j.at("touches").get<FileCounts>();
    for (const auto& [field, writes] : j.at("owners").items()) {
        for (const auto& kept : writes) {
            auto write = write_of(kept);
            auto machine = write.by.file.machine;
            out.owners[field].emplace(std::move(machine), std::move(write));
        }
    }
    for (const auto& deleted : j.at("deleted_by")) {
        out.deleted_by.emplace(file_of(deleted), deleted.at(2).get<int>());
    }
    return out;
}

json values_to_json(const RecordValues& values)
{
    json fields = json::object();
    for (const auto& [field, write] : values.fields) {
        fields[field] = write_to_json(write);
    }
    json lists = json::object();
    for (const auto& [field, list] : values.words) {
        json words = json::object();
        for (const auto& [word, marks] : list.words) {
            words[word] = {{"added", marks.added}, {"removed", marks.removed}};
        }
        lists[field] = {{"words", words}};
        if (list.order) {
            lists[field]["order"] = {{"words", list.order->words}, {"by", by_to_json(list.order->by)}};
        }
    }
    return {{"fields", fields}, {"words", lists}};
}

RecordValues values_of(const json& j)
{
    RecordValues out;
    for (const auto& [field, write] : j.at("fields").items()) {
        out.fields.emplace(field, write_of(write));
    }
    for (const auto& [field, kept] : j.at("words").items()) {
        auto& list = out.words[field];
        for (const auto& [word, marks] : kept.at("words").items()) {
            list.words[word] = {marks.at("added").get<FileCounts>(), marks.at("removed").get<FileCounts>()};
        }
        if (const auto order = kept.find("order"); order != kept.end()) {
            list.order = WordOrder{order->at("words").get<std::vector<std::string>>(), by_of(order->at("by"))};
        }
    }
    return out;
}

json part_to_json(const DeletePart& part)
{
    json out = json::array();
    for (const auto& [id, ties] : part.records) {
        json owners = json::object();
        for (const auto& [field, owner] : ties.owners) {
            owners[field] = json::array({owner.table, owner.key});
        }
        json names = json::array();
        for (const auto& named : ties.names) {
            names.push_back(json::array({named.table, named.key}));
        }
        out.push_back({{"table", id.table}, {"key", id.key}, {"owners", owners}, {"names", names}});
    }
    return out;
}

std::map<RecordId, Ties> part_of(const json& j)
{
    const auto id_of = [](const json& id) { return RecordId{id.at(0).get<std::string>(), id.at(1).get<std::string>()}; };
    std::map<RecordId, Ties> out;
    for (const auto& record : j) {
        auto& ties = out[{record.at("table").get<std::string>(), record.at("key").get<std::string>()}];
        for (const auto& [field, owner] : record.at("owners").items()) {
            ties.owners.emplace(field, id_of(owner));
        }
        for (const auto& named : record.at("names")) {
            ties.names.insert(id_of(named));
        }
    }
    return out;
}

/// The records ``id``'s ``values`` name.
std::set<RecordId> named_in(const RecordId& id, const RecordValues& values)
{
    std::set<RecordId> out;
    for (const auto& [field, write] : values.fields) {
        for (const auto& [place, named] : names_in_json(id, field, write.value)) {
            out.insert(named);
        }
    }
    return out;
}

/// The files whose contexts the rules ask for of ``record`` (``view_of``): its
/// creates once something deletes it, and the writes of an owner that was
/// written on several computers.
void add_files_asked_of(const RecordState& record, std::set<FileId>& files)
{
    if (!record.deleted_by.empty()) {
        for (const auto& [machine, sequence] : record.last_creates) {
            files.insert({machine, sequence});
        }
    }
    for (const auto& [field, writes] : record.owners) {
        if (writes.size() > 1) {
            for (const auto& [machine, write] : writes) {
                files.insert(write.by.file);
            }
        }
    }
}

}  // namespace

ReplicatedState StateStorage::load()
{
    const db::ReadTransaction read(db_);
    ReplicatedState out;
    auto computers = exec(db_, QStringLiteral("SELECT machine_id, absorbed, built_on FROM state_computers"), {},
                          "read a state's computers");
    while (computers.next()) {
        const auto machine = text_of(computers, 0);
        out.absorbed[machine] = computers.value(1).toLongLong();
        out.built_on[machine] = json_of(computers, 2).get<FileCounts>();
    }
    out.greatest_counter = db_.query_int64("SELECT value FROM sync_state WHERE key = 'state_counter'");

    std::set<RecordId> records;
    auto kept = db::prepare_forward_only(
        db_, QStringLiteral("SELECT record_table, record_key, record_state FROM state_records"), "read a state's records");
    exec(kept, {}, "read a state's records");
    while (kept.next()) {
        const auto id = record_of(kept, 0);
        out.records.emplace(id, record_state_of(json_of(kept, 2)));
        records.insert(id);
    }
    auto parts = db::prepare_forward_only(
        db_,
        QStringLiteral("SELECT machine_id, sequence, part, parts, seen, file_sequence, records FROM state_delete_parts"),
        "read a state's deletes");
    exec(parts, {}, "read a state's deletes");
    while (parts.next()) {
        const FileId id{text_of(parts, 0), parts.value(1).toLongLong()};
        auto& deleted = out.deletes[id];
        deleted.parts = parts.value(3).toInt();
        deleted.seen = json_of(parts, 4).get<FileCounts>();
        deleted.parts_here[parts.value(2).toInt()] = {{id.machine, parts.value(5).toLongLong()},
                                                      part_of(json_of(parts, 6))};
    }
    load_contexts(out, records);
    return out;
}

void StateStorage::load_contexts(ReplicatedState& state, const std::set<RecordId>& records)
{
    std::set<FileId> files;
    for (const auto& id : records) {
        add_files_asked_of(state.records.at(id), files);
    }
    read_contexts(state, files);
}

void StateStorage::read_contexts(ReplicatedState& state, const std::set<FileId>& files)
{
    auto q = prepare(db_, QStringLiteral("SELECT seen FROM state_contexts WHERE machine_id = ? AND sequence = ?"),
                     "read a file's context");
    for (const auto& file : files) {
        if (state.contexts.contains(file)) {
            continue;
        }
        exec(q, {sql_text(file.machine), static_cast<qint64>(file.sequence)}, "read a file's context");
        if (q.next()) {
            state.contexts.emplace(file, json_of(q, 0).get<FileCounts>());
        }
    }
}

void StateStorage::load_values(ReplicatedState& state, const std::set<RecordId>& records)
{
    auto q = prepare(db_, QStringLiteral("SELECT held FROM state_values WHERE record_table = ? AND record_key = ?"),
                     "read a record's values");
    for (const auto& id : records) {
        if (!state.records.contains(id) || state.values.contains(id)) {
            continue;
        }
        exec(q, {sql_text(id.table), sql_text(id.key)}, "read a record's values");
        if (!q.next()) {
            throw std::logic_error("A record's values are not kept: " + id.table + " " + id.key);
        }
        state.values.emplace(id, values_of(json_of(q, 0)));
    }
}

std::string StateStorage::content(std::string_view fingerprint)
{
    auto q = exec(db_, QStringLiteral("SELECT content FROM state_contents WHERE fingerprint = ?"),
                  {sql_text(fingerprint)}, "read a content");
    if (!q.next()) {
        throw std::out_of_range("No content is kept as " + std::string(fingerprint));
    }
    return text_of(q, 0);
}

std::set<RecordId> StateStorage::named_by(const std::set<RecordId>& records)
{
    std::set<RecordId> out;
    auto q = prepare(db_,
                     QStringLiteral("SELECT record_table, record_key FROM state_names "
                                    "WHERE named_table = ? AND named_key = ?"),
                     "read what names a record");
    for (const auto& id : records) {
        exec(q, {sql_text(id.table), sql_text(id.key)}, "read what names a record");
        while (q.next()) {
            out.insert(record_of(q, 0));
        }
    }
    return out;
}

void StateStorage::fold(ReplicatedState& state, const ReplicatedState& changes)
{
    db::Transaction transaction(db_);
    std::set<RecordId> records;
    std::set<RecordId> with_values;
    for (const auto& [id, record] : changes.records) {
        records.insert(id);
        if (!state.records.contains(id) || !changes.values.at(id).empty()) {
            with_values.insert(id);
        }
    }
    // A delete may drop the values of what stays deleted, and the last part of
    // one to come decides for those of the others too.
    const auto add_droppable = [&with_values](const Delete& deleted) {
        for (const auto& [number, part] : deleted.parts_here) {
            for (const auto& [id, ties] : part.records) {
                if (db::stays_deleted(id.table)) {
                    with_values.insert(id);
                }
            }
        }
    };
    for (const auto& [id, deleted] : changes.deletes) {
        add_droppable(deleted);
        if (const auto here = state.deletes.find(id); here != state.deletes.end()) {
            add_droppable(here->second);
        }
    }
    load_values(state, with_values);
    // One kept stands, whatever else is said of its file.
    std::set<FileId> files;
    for (const auto& [file, seen] : changes.contexts) {
        files.insert(file);
    }
    read_contexts(state, files);
    join(state, changes);
    const auto came_to_nothing = [&state](const RecordId& id) { return !state.records.contains(id); };
    std::erase_if(records, came_to_nothing);
    std::erase_if(with_values, came_to_nothing);
    load_contexts(state, records);
    drop_values_past_rescue(state);

    save_records(state, records);
    save_values(state, with_values);
    auto computer = prepare(db_,
                            QStringLiteral("INSERT OR REPLACE INTO state_computers (machine_id, absorbed, built_on) "
                                           "VALUES (?, ?, ?)"),
                            "keep a state's computer");
    for (const auto& [machine, absorbed] : changes.absorbed) {
        exec(computer,
             {sql_text(machine), static_cast<qint64>(state.absorbed.at(machine)), sql_json(state.built_on[machine])},
             "keep a state's computer");
    }
    exec(db_, QStringLiteral("INSERT OR REPLACE INTO sync_state (key, value) VALUES ('state_counter', ?)"),
         {sql_text(std::to_string(state.greatest_counter))}, "keep a state's counter");
    // What never changes once written.
    auto part = prepare(db_,
                        QStringLiteral("INSERT OR IGNORE INTO state_delete_parts "
                                       "(machine_id, sequence, part, parts, seen, file_sequence, records) "
                                       "VALUES (?, ?, ?, ?, ?, ?, ?)"),
                        "keep a delete");
    for (const auto& [id, deleted] : changes.deletes) {
        const auto& joined = state.deletes.at(id);
        for (const auto& [number, came] : deleted.parts_here) {
            if (const auto held = joined.parts_here.find(number); held != joined.parts_here.end()) {
                exec(part,
                     {sql_text(id.machine), static_cast<qint64>(id.sequence), number, joined.parts,
                      sql_json(joined.seen), static_cast<qint64>(held->second.file.sequence),
                      sql_json(part_to_json(held->second))},
                     "keep a delete");
            }
        }
    }
    auto context = prepare(
        db_, QStringLiteral("INSERT OR IGNORE INTO state_contexts (machine_id, sequence, seen) VALUES (?, ?, ?)"),
        "keep a file's context");
    for (const auto& [file, seen] : changes.contexts) {
        exec(context, {sql_text(file.machine), static_cast<qint64>(file.sequence), sql_json(seen)},
             "keep a file's context");
    }
    auto content = prepare(db_,
                           QStringLiteral("INSERT OR IGNORE INTO state_contents (fingerprint, content) VALUES (?, ?)"),
                           "keep a content");
    for (const auto& [fingerprint, text] : changes.contents) {
        exec(content, {sql_text(fingerprint), sql_text(text)}, "keep a content");
        state.contents.erase(fingerprint);
    }
    transaction.commit();
}

/// Keeps ``state``'s ``RecordState`` of each of ``records``.
void StateStorage::save_records(const ReplicatedState& state, const std::set<RecordId>& records)
{
    auto q = prepare(db_,
                     QStringLiteral("INSERT OR REPLACE INTO state_records (record_table, record_key, record_state) "
                                    "VALUES (?, ?, ?)"),
                     "keep a record");
    for (const auto& id : records) {
        exec(q, {sql_text(id.table), sql_text(id.key), sql_json(record_to_json(state.records.at(id)))},
             "keep a record");
    }
}

/// Keeps ``state``'s values of ``records``, and what they name.
void StateStorage::save_values(const ReplicatedState& state, const std::set<RecordId>& records)
{
    auto held = prepare(db_,
                        QStringLiteral("INSERT OR REPLACE INTO state_values (record_table, record_key, held) "
                                       "VALUES (?, ?, ?)"),
                        "keep a record's values");
    auto unname = prepare(db_, QStringLiteral("DELETE FROM state_names WHERE record_table = ? AND record_key = ?"),
                          "clear what a record names");
    auto name = prepare(db_,
                        QStringLiteral("INSERT INTO state_names (record_table, record_key, named_table, named_key) "
                                       "VALUES (?, ?, ?, ?)"),
                        "keep what a record names");
    for (const auto& id : records) {
        const auto table = sql_text(id.table);
        const auto key = sql_text(id.key);
        const auto& values = state.values.at(id);
        exec(held, {table, key, sql_json(values_to_json(values))}, "keep a record's values");
        exec(unname, {table, key}, "clear what a record names");
        for (const auto& named : named_in(id, values)) {
            exec(name, {table, key, sql_text(named.table), sql_text(named.key)}, "keep what a record names");
        }
    }
}

}  // namespace seventhslide::sync
