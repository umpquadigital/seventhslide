#include "seventhslide/sync/state_storage.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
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

/// ``values`` as JSON text, written with no copy made of what they hold.
std::string text_of(const RecordValues& values)
{
    std::string out = R"({"fields":{)";
    for (const auto& [field, write] : values.fields) {
        out.append(out.ends_with('{') ? "" : ",").append(json(field).dump()).append(":[");
        out.append(write.value.dump()).append(",").append(by_to_json(write.by).dump()).append("]");
    }
    json lists = json::object();
    for (const auto& [field, list] : values.words) {
        json words = json::object();
        for (const auto& [word, marks] : list.words) {
            words[word] = {{"added", marks.added}, {"removed", marks.removed}};
        }
        lists[field] = {{"words", std::move(words)}};
        if (list.order) {
            lists[field]["order"] = {{"words", list.order->words}, {"by", by_to_json(list.order->by)}};
        }
    }
    return out.append(R"(},"words":)").append(lists.dump()).append("}");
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

FileCounts counts_held(db::Database& db)
{
    FileCounts out;
    auto computers = exec(db, QStringLiteral("SELECT machine_id, absorbed FROM state_computers"), {},
                          "read how many files of each computer are held");
    while (computers.next()) {
        out[text_of(computers, 0)] = computers.value(1).toLongLong();
    }
    return out;
}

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
    auto deletes = exec(db_, QStringLiteral("SELECT machine_id, sequence, parts, seen FROM state_deletes"), {},
                        "read a state's deletes");
    while (deletes.next()) {
        auto& deleted = out.deletes[{text_of(deletes, 0), deletes.value(1).toLongLong()}];
        deleted.parts = deletes.value(2).toInt();
        deleted.seen = json_of(deletes, 3).get<FileCounts>();
    }
    auto parts = db::prepare_forward_only(
        db_, QStringLiteral("SELECT machine_id, sequence, part, file_sequence, records FROM state_delete_parts"),
        "read the parts of a state's deletes");
    exec(parts, {}, "read the parts of a state's deletes");
    while (parts.next()) {
        const FileId id{text_of(parts, 0), parts.value(1).toLongLong()};
        out.deletes.at(id).parts_here[parts.value(2).toInt()] = {{id.machine, parts.value(3).toLongLong()},
                                                                 part_of(json_of(parts, 4))};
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

bool StateStorage::names_content(const RecordId& id, const std::string& part, std::string_view fingerprint)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT held FROM state_values WHERE record_table = ? AND record_key = ? "
                                 "AND EXISTS (SELECT 1 FROM state_contents WHERE fingerprint = ?)"),
                  {sql_text(id.table), sql_text(id.key), sql_text(fingerprint)}, "read which content a record names");
    if (!q.next()) {
        return false;
    }
    const auto values = values_of(json_of(q, 0));
    const auto named = values.fields.find(part);
    return named != values.fields.end() && named->second.value == fingerprint;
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
    save(state, changes);
    for (const auto& [fingerprint, text] : changes.contents) {
        state.contents.erase(fingerprint);
    }
    transaction.commit();
}

void StateStorage::replace(ReplicatedState& state)
{
    db::Transaction transaction(db_);
    for (const auto* table : {"state_computers", "state_records", "state_values", "state_names", "state_deletes",
                              "state_delete_parts", "state_contexts", "state_contents", "state_stamps"}) {
        db_.exec("DELETE FROM " + std::string(table));
    }
    drop_values_past_rescue(state);
    std::set<RecordId> records;
    for (const auto& [id, record] : state.records) {
        records.insert(id);
    }
    save_records(state, records);
    save_values(state, records);
    save(state, state);
    state.contents.clear();
    transaction.commit();
}

/// Keeps all of ``state`` that ``changes``, joined to it, brought, but for its
/// records.
void StateStorage::save(const ReplicatedState& state, const ReplicatedState& changes)
{
    auto computer = prepare(db_,
                            QStringLiteral("INSERT OR REPLACE INTO state_computers (machine_id, absorbed, built_on) "
                                           "VALUES (?, ?, ?)"),
                            "keep a state's computer");
    for (const auto& [machine, absorbed] : changes.absorbed) {
        exec(computer,
             {sql_text(machine), static_cast<qint64>(state.absorbed.at(machine)), sql_json(state.built_on.at(machine))},
             "keep a state's computer");
    }
    exec(db_, QStringLiteral("INSERT OR REPLACE INTO sync_state (key, value) VALUES ('state_counter', ?)"),
         {sql_text(std::to_string(state.greatest_counter))}, "keep a state's counter");
    // What never changes once written.
    auto group = prepare(db_,
                         QStringLiteral("INSERT OR IGNORE INTO state_deletes (machine_id, sequence, parts, seen) "
                                        "VALUES (?, ?, ?, ?)"),
                         "keep a delete");
    auto part = prepare(db_,
                        QStringLiteral("INSERT OR IGNORE INTO state_delete_parts "
                                       "(machine_id, sequence, part, file_sequence, records) VALUES (?, ?, ?, ?, ?)"),
                        "keep a part of a delete");
    for (const auto& [id, deleted] : changes.deletes) {
        const auto& joined = state.deletes.at(id);
        exec(group,
             {sql_text(id.machine), static_cast<qint64>(id.sequence), joined.parts, sql_json(joined.seen)},
             "keep a delete");
        for (const auto& [number, came] : deleted.parts_here) {
            if (const auto held = joined.parts_here.find(number); held != joined.parts_here.end()) {
                exec(part,
                     {sql_text(id.machine), static_cast<qint64>(id.sequence), number,
                      static_cast<qint64>(held->second.file.sequence), sql_json(part_to_json(held->second))},
                     "keep a part of a delete");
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
    }
}

void StateStorage::leave_out_known(const ReplicatedState& state, ReplicatedState& snapshot)
{
    const db::ReadTransaction read(db_);
    std::erase_if(snapshot.deletes, [&state](const auto& deleted) {
        const auto here = state.deletes.find(deleted.first);
        return here != state.deletes.end() && here->second == deleted.second;
    });
    // A delete comes with what it names, so that stays.
    std::set<RecordId> named;
    for (const auto& [id, deleted] : snapshot.deletes) {
        for (const auto& [number, part] : deleted.parts_here) {
            for (const auto& [record, ties] : part.records) {
                named.insert(record);
            }
        }
    }
    auto held = prepare(db_, QStringLiteral("SELECT held FROM state_values WHERE record_table = ? AND record_key = ?"),
                        "read a record's values");
    std::erase_if(snapshot.records, [&](const auto& came) {
        const auto& [id, record] = came;
        const auto here = state.records.find(id);
        if (here == state.records.end() || here->second != record || named.contains(id)) {
            return false;
        }
        const auto values = snapshot.values.find(id);
        exec(held, {sql_text(id.table), sql_text(id.key)}, "read a record's values");
        if (!held.next() || values_of(json_of(held, 0)) != values->second) {
            return false;
        }
        snapshot.values.erase(values);
        return true;
    });
    auto contexts = exec(db_, QStringLiteral("SELECT machine_id, sequence FROM state_contexts"), {},
                         "read whose contexts are kept");
    while (contexts.next()) {
        snapshot.contexts.erase({text_of(contexts, 0), contexts.value(1).toLongLong()});
    }
    auto contents =
        exec(db_, QStringLiteral("SELECT fingerprint FROM state_contents"), {}, "read which contents are kept");
    while (contents.next()) {
        snapshot.contents.erase(text_of(contents, 0));
    }
}

void StateStorage::keep_stamps(const Stamps& stamps)
{
    auto q = prepare(db_,
                     QStringLiteral("INSERT INTO state_stamps (machine_id, sequence, digest, signature) "
                                    "VALUES (?, ?, ?, ?) ON CONFLICT (machine_id) DO UPDATE SET "
                                    "sequence = excluded.sequence, digest = excluded.digest, "
                                    "signature = excluded.signature "
                                    "WHERE excluded.sequence > sequence OR (excluded.sequence = sequence "
                                    "AND (excluded.digest, excluded.signature) < (digest, signature))"),
                     "keep a file's stamp");
    for (const auto& [file, stamp] : stamps) {
        exec(q,
             {sql_text(file.machine), static_cast<qint64>(file.sequence), sql_text(stamp.digest),
              sql_text(stamp.signature)},
             "keep a file's stamp");
    }
}

Stamps StateStorage::stamps()
{
    auto q = exec(db_, QStringLiteral("SELECT machine_id, sequence, digest, signature FROM state_stamps"), {},
                  "read the files' stamps");
    Stamps out;
    while (q.next()) {
        out.emplace(FileId{text_of(q, 0), q.value(1).toLongLong()}, Stamp{text_of(q, 2), text_of(q, 3)});
    }
    return out;
}

void StateStorage::write(SnapshotWriter& writer, const ReplicatedState& state)
{
    const db::ReadTransaction read(db_);
    auto contexts = db::prepare_forward_only(
        db_, QStringLiteral("SELECT machine_id, sequence, seen FROM state_contexts ORDER BY machine_id, sequence"),
        "read the files' contexts");
    exec(contexts, {}, "read the files' contexts");
    while (contexts.next()) {
        writer.add_context({text_of(contexts, 0), contexts.value(1).toLongLong()},
                           json_of(contexts, 2).get<FileCounts>());
    }
    auto values = db::prepare_forward_only(db_,
                                           QStringLiteral("SELECT record_table, record_key, held FROM state_values "
                                                          "ORDER BY record_table, record_key"),
                                           "read the records' values");
    exec(values, {}, "read the records' values");
    while (values.next()) {
        const auto id = record_of(values, 0);
        writer.add_record(id, state.records.at(id), values_of(json_of(values, 2)));
    }
    for (const auto& [id, deleted] : state.deletes) {
        writer.add_delete(id, deleted);
    }
    auto contents = db::prepare_forward_only(
        db_, QStringLiteral("SELECT fingerprint, content FROM state_contents ORDER BY fingerprint"),
        "read the contents");
    exec(contents, {}, "read the contents");
    while (contents.next()) {
        writer.add_content(text_of(contents, 0), text_of(contents, 1));
    }
    db::SyncBookkeeping(db_).for_each_media([&writer](const db::MediaDigest& media) { writer.add_media(media); });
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
        exec(held, {table, key, sql_text(text_of(values))}, "keep a record's values");
        exec(unname, {table, key}, "clear what a record names");
        for (const auto& named : named_in(id, values)) {
            exec(name, {table, key, sql_text(named.table), sql_text(named.key)}, "keep what a record names");
        }
    }
}

}  // namespace seventhslide::sync
