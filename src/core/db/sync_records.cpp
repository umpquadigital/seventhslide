#include "seventhslide/db/sync_records.hpp"

#include "seventhslide/db/folder_tree.hpp"
#include "seventhslide/db/query.hpp"
#include "seventhslide/db/record_uids.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/util/strings.hpp"

#include <QSqlQuery>
#include <QStringList>
#include <QVariant>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <set>
#include <utility>

namespace seventhslide::db {
namespace {

using nlohmann::json;

/// The JSON a column holds as ``text``, nested at most ``depth`` deep:
/// another computer may have written it. Discarded when it is not such JSON.
json json_in(std::string_view text, int depth = seventhslide::json::k_max_depth)
{
    auto j = seventhslide::json::parse_limited(text, depth);
    return j ? std::move(*j) : json(json::value_t::discarded);
}

/// A table that syncs record by record.
const SyncTable& record_table(std::string_view table)
{
    if (!syncs_as_records(table)) {
        throw std::invalid_argument("No records of their own in " + std::string(table));
    }
    return *sync_table(table);
}

template <typename Range, typename Value, typename Proj = std::identity>
bool has(Range&& range, const Value& value, Proj proj = {})
{
    return std::ranges::find(range, value, proj) != std::ranges::end(range);
}

/// ``t.key`` split at its commas: a key table's key columns.
std::vector<std::string> key_columns(const SyncTable& t)
{
    std::vector<std::string> out;
    for (auto rest = t.key; !rest.empty();) {
        out.emplace_back(take_key_column(rest));
    }
    return out;
}

/// The member of a JSON column that names a JSON id ("data.id" -> "data", "id"),
/// or that a reference inside JSON is kept in.
std::pair<std::string, std::string> json_member(std::string_view field)
{
    const auto dot = field.find('.');
    return {std::string(field.substr(0, dot)), std::string(field.substr(dot + 1))};
}

/// A column the document leaves out: the local id, the uid, a key column.
bool left_out(const SyncTable& t, const TableColumn& c)
{
    if (c.name == "id" && c.primary) {
        return true;
    }
    if (t.as == SyncAs::Record && c.name == "uid") {
        return true;
    }
    return t.as == SyncAs::Key && has(key_columns(t), c.name);
}

json to_json(const QVariant& v)
{
    if (v.isNull()) {
        return nullptr;
    }
    switch (v.typeId()) {
    case QMetaType::LongLong:
    case QMetaType::Int:
    case QMetaType::ULongLong:
    case QMetaType::UInt:
        return v.toLongLong();
    case QMetaType::Double:
        return v.toDouble();
    case QMetaType::QString:
        return v.toString().toStdString();
    default:
        throw std::runtime_error(std::string("A value sync cannot carry: ") + v.typeName());
    }
}

QVariant to_variant(const json& j, std::string_view field)
{
    if (j.is_null()) {
        return {};
    }
    if (j.is_number_integer()) {
        return QVariant(static_cast<qint64>(j.get<std::int64_t>()));
    }
    if (j.is_number_float()) {
        return QVariant(j.get<double>());
    }
    if (j.is_string()) {
        return sql_text(j.get_ref<const std::string&>());
    }
    throw std::invalid_argument("Not a value a column holds, for " + std::string(field));
}

/// Which way a reference is being turned, and where what could not be goes.
struct Direction {
    bool to_uids = true;
    RecordWrite* out = nullptr;

    /// ``r`` names ``uid`` (empty when what it holds is no uid), not here.
    void missed(const SyncReference& r, std::string_view uid) const
    {
        if (out != nullptr) {
            out->unresolved.emplace_back(r.field);
            out->missing.emplace(r.target, uid);
        }
    }
};

/// A local id as the target's uid, or a uid as the local id: null when the
/// record is not here.
json turn_value(RecordUids& uids, const SyncReference& r, const json& value, const Direction& dir)
{
    if (value.is_null()) {
        return nullptr;
    }
    if (dir.to_uids) {
        if (value.is_number_integer()) {
            if (auto uid = uids.uid_of(r.target, value.get<std::int64_t>())) {
                return *uid;
            }
        }
        return nullptr;
    }
    const auto* uid = value.get_ptr<const std::string*>();
    if (uid != nullptr) {
        if (auto id = uids.id_of(r.target, *uid)) {
            return *id;
        }
    }
    dir.missed(r, uid != nullptr ? std::string_view(*uid) : std::string_view{});
    return nullptr;
}

/// An object keyed by local ids as one keyed by uids, or back. An entry whose
/// record is not here is left out.
json turn_keys(RecordUids& uids, const SyncReference& r, const json& object, const Direction& dir)
{
    if (!object.is_object()) {
        return object;
    }
    json out = json::object();
    for (const auto& [key, value] : object.items()) {
        std::optional<std::string> turned;
        if (dir.to_uids) {
            std::int64_t id = 0;
            const auto end = key.data() + key.size();
            if (const auto [at, ec] = std::from_chars(key.data(), end, id);
                ec == std::errc{} && at == end) {
                turned = uids.uid_of(r.target, id);
            }
        } else if (const auto id = uids.id_of(r.target, key)) {
            turned = std::to_string(*id);
        } else {
            dir.missed(r, key);
        }
        if (turned) {
            out[*turned] = value;
        }
    }
    return out;
}

/// A list of objects with their ``member`` a uid for a local id, or back. One
/// whose record is not here is left out; one without the member stays.
json turn_members(RecordUids& uids, const SyncReference& r, const std::string& member, const json& list,
                  const Direction& dir)
{
    if (!list.is_array()) {
        return list;
    }
    json out = json::array();
    for (auto entry : list) {
        if (entry.is_object() && entry.contains(member)) {
            auto turned = turn_value(uids, r, entry[member], dir);
            if (turned.is_null()) {
                continue;
            }
            entry[member] = std::move(turned);
        }
        out.push_back(std::move(entry));
    }
    return out;
}

/// The text of ``table``'s JSON column ``column`` with the references inside
/// it turned; the text as it was when it holds none. ``setting`` is the key of
/// the ``app_settings`` row being turned.
std::string turn_json(RecordUids& uids, std::string_view table, std::string_view column,
                      std::string_view setting, const std::string& text, const Direction& dir)
{
    std::optional<json> parsed;
    bool turned = false;
    for (const auto& r : k_sync_references) {
        if (r.table != table || r.in == RefIn::Column) {
            continue;
        }
        if (r.in == RefIn::Setting) {
            if (column != "value" || setting != r.field) {
                continue;
            }
            parsed = json_in(text);
            if (parsed->is_discarded()) {
                return text;
            }
            *parsed = turn_value(uids, r, *parsed, dir);
            turned = true;
            continue;
        }
        const auto [in_column, path] = json_member(r.field);
        if (in_column != column) {
            continue;
        }
        if (!parsed) {
            parsed = json_in(text);
        }
        if (!parsed->is_object()) {
            return text;
        }
        const auto [member, inner] = json_member(path);
        const auto it = parsed->find(member);
        if (it == parsed->end()) {
            continue;
        }
        switch (r.in) {
        case RefIn::JsonKeys:
            *it = turn_keys(uids, r, *it, dir);
            break;
        case RefIn::JsonMembers:
            *it = turn_members(uids, r, inner, *it, dir);
            break;
        case RefIn::Column:
        case RefIn::Setting:
            break;
        }
        turned = true;
    }
    return turned ? parsed->dump() : text;
}

std::vector<std::string> part_columns(Database& db, const SyncPart& part)
{
    std::vector<std::string> out;
    for (const auto& c : db.table_columns(part.table)) {
        if (!(c.name == "id" && c.primary) && c.name != part.owner_column) {
            out.push_back(c.name);
        }
    }
    return out;
}

/// The values of a key table's key columns for ``key``, references turned to
/// local ids; nullopt when a record the key names is not here, which ``dir``
/// is told of.
std::optional<std::vector<std::pair<std::string, QVariant>>>
key_values(RecordUids& uids, const SyncTable& t, std::string_view key, const Direction& dir = {false})
{
    const auto columns = key_columns(t);
    std::vector<std::pair<std::string, QVariant>> out;
    std::string_view rest = key;
    for (std::size_t i = 0; i < columns.size(); ++i) {
        std::string_view part = rest;
        if (i + 1 < columns.size()) {
            const auto slash = rest.find('/');
            if (slash == std::string_view::npos) {
                return std::nullopt;
            }
            part = rest.substr(0, slash);
            rest = rest.substr(slash + 1);
        }
        if (const auto* ref = column_reference(t.table, columns[i])) {
            const auto id = uids.id_of(ref->target, part);
            if (!id) {
                dir.missed(*ref, part);
                return std::nullopt;
            }
            out.emplace_back(columns[i], QVariant(static_cast<qint64>(*id)));
        } else {
            out.emplace_back(columns[i], sql_text(part));
        }
    }
    return out;
}

/// What a key table's key is read from, a column for each part: a column
/// holding a reference reads as the uid it names, "" when that is not here.
QStringList key_parts(const SyncTable& t)
{
    QStringList out;
    for (const auto& c : key_columns(t)) {
        if (const auto* ref = column_reference(t.table, c)) {
            out << QStringLiteral("(SELECT uid FROM %1 WHERE id = %2.%3)")
                       .arg(sql_name(ref->target), sql_name(t.table), sql_name(c));
        } else {
            out << sql_name(c);
        }
    }
    return out;
}

/// The key of a key table's row, read by ``key_parts`` from ``first`` on.
std::string key_of_row(const SyncTable& t, const QSqlQuery& q, int first)
{
    std::string key;
    const auto parts = static_cast<int>(key_columns(t).size());
    for (int i = 0; i < parts; ++i) {
        key += (i == 0 ? "" : "/") + q.value(first + i).toString().toStdString();
    }
    return key;
}

/// The JSON id of an output-like row: its JSON column's member.
std::string json_id(const SyncTable& t, const QString& text)
{
    const auto [column, member] = json_member(t.key);
    const auto data = json_in(text.toStdString());
    if (!data.is_object()) {
        return {};
    }
    const auto it = data.find(member);
    return it != data.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

}  // namespace

json with_own_id(std::string_view table, std::string_view key, std::string_view field, json value)
{
    const auto& t = record_table(table);
    if (t.as != SyncAs::JsonId) {
        return value;
    }
    const auto [column, member] = json_member(t.key);
    if (field != column || json_id(t, sql_text(value.is_string() ? value.get<std::string>() : "")) == key) {
        return value;
    }
    auto held = json_in(value.is_string() ? value.get_ref<const std::string&>() : "");
    if (!held.is_object()) {
        held = json::object();
    }
    held[member] = key;
    return held.dump();
}

QSqlQuery& RecordRows::statement(const QString& sql, std::string_view context)
{
    if (const auto it = statements_.find(sql); it != statements_.end()) {
        return it->second;
    }
    return statements_.emplace(sql, prepare_forward_only(uids_.db(), sql, context)).first->second;
}

RecordRows::JsonIds& RecordRows::json_ids(const SyncTable& t)
{
    if (const auto it = json_ids_.find(t.table); it != json_ids_.end()) {
        return it->second;
    }
    JsonIds out;
    auto q = exec(uids_.db(),
                  QStringLiteral("SELECT rowid, %1 FROM %2").arg(sql_name(json_member(t.key).first), sql_name(t.table)),
                  {}, "find the records of a table");
    while (q.next()) {
        out[json_id(t, q.value(1).toString())].insert(q.value(0).toLongLong());
    }
    return json_ids_.emplace(std::string(t.table), std::move(out)).first->second;
}

std::optional<std::int64_t> RecordRows::find(std::string_view table, std::string_view key)
{
    const auto& t = record_table(table);
    if (t.as == SyncAs::Record) {
        return uids_.id_of(table, key);
    }
    if (t.as == SyncAs::JsonId) {
        const auto& ids = json_ids(t);
        const auto it = ids.find(key);
        return it != ids.end() ? std::optional(*it->second.begin()) : std::nullopt;
    }
    const auto values = key_values(uids_, t, key);
    if (!values) {
        return std::nullopt;
    }
    QStringList where;
    for (const auto& [column, value] : *values) {
        where << sql_name(column) + QStringLiteral(" = ?");
    }
    auto& q = statement(QStringLiteral("SELECT rowid FROM %1 WHERE %2")
                            .arg(sql_name(table), where.join(QStringLiteral(" AND "))),
                        "find a record");
    for (int i = 0; i < static_cast<int>(values->size()); ++i) {
        q.bindValue(i, (*values)[static_cast<std::size_t>(i)].second);
    }
    exec(q, {}, "find a record");
    const auto out = q.next() ? std::optional(q.value(0).toLongLong()) : std::nullopt;
    q.finish();
    return out;
}

bool RecordRows::holds(std::string_view table, std::string_view key)
{
    return find(table, key).has_value();
}

std::optional<json> RecordRows::read(std::string_view table, std::string_view key)
{
    const auto& t = record_table(table);
    const auto rowid = find(table, key);
    if (!rowid) {
        return std::nullopt;
    }
    std::vector<const TableColumn*> columns;
    QStringList names;
    for (const auto& c : uids_.db().table_columns(table)) {
        if (!left_out(t, c)) {
            names << sql_name(c.name);
            columns.push_back(&c);
        }
    }
    json doc = json::object();
    if (columns.empty()) {
        return doc;
    }
    auto& q = statement(QStringLiteral("SELECT %1 FROM %2 WHERE rowid = ?")
                            .arg(names.join(QStringLiteral(", ")), sql_name(table)),
                        "read a record");
    exec(q, {static_cast<qint64>(*rowid)}, "read a record");
    if (!q.next()) {
        return std::nullopt;
    }
    const Direction to_uids{true};
    for (int i = 0; i < static_cast<int>(columns.size()); ++i) {
        const auto& name = columns[static_cast<std::size_t>(i)]->name;
        json value = to_json(q.value(i));
        if (const auto* ref = column_reference(table, name)) {
            value = turn_value(uids_, *ref, value, to_uids);
        } else if (value.is_string()) {
            value = turn_json(uids_, table, name, key, value.get<std::string>(), to_uids);
        }
        doc[name] = std::move(value);
    }
    q.finish();
    return doc;
}

json RecordRows::read_part(const SyncPart& part, std::string_view owner)
{
    const auto columns = part_columns(uids_.db(), part);
    QStringList names;
    for (const auto& c : columns) {
        names << sql_name(c);
    }
    json rows = json::array();
    if (const auto rowid = find(part.owner, owner)) {
        auto& q = statement(QStringLiteral("SELECT %1 FROM %2 WHERE %3 = ? ORDER BY rowid")
                                .arg(names.join(QStringLiteral(", ")), sql_name(part.table),
                                     sql_name(part.owner_column)),
                            "read a record's parts");
        exec(q, {static_cast<qint64>(*rowid)}, "read a record's parts");
        while (q.next()) {
            json row = json::array();
            for (int i = 0; i < static_cast<int>(columns.size()); ++i) {
                row.push_back(to_json(q.value(i)));
            }
            rows.push_back(std::move(row));
        }
        q.finish();
    }
    return json{{"columns", columns}, {"rows", std::move(rows)}};
}

const json& RecordRows::defaults(std::string_view table)
{
    if (const auto it = defaults_.find(table); it != defaults_.end()) {
        return it->second;
    }
    const auto& t = record_table(table);
    json out = json::object();
    for (const auto& c : uids_.db().table_columns(table)) {
        if (left_out(t, c)) {
            continue;
        }
        auto& value = out[c.name] = nullptr;
        const bool literal = c.default_sql.find_first_of("'+-0123456789") == 0;
        if (literal) {
            auto q = exec(uids_.db(), QStringLiteral("SELECT ") + sql_text(c.default_sql), {}, "read a default");
            value = q.next() ? to_json(q.value(0)) : json(nullptr);
        } else if (c.not_null && column_reference(table, c.name) == nullptr) {
            value = c.type == "TEXT" ? json("") : json(0);
        }
    }
    return defaults_.emplace(std::string(table), std::move(out)).first->second;
}

void RecordRows::write_part(const SyncPart& part, std::int64_t owner, const json& value)
{
    const auto known = part_columns(uids_.db(), part);
    if (!value.is_object() || !value.contains("columns") || !value.contains("rows")
        || !value["columns"].is_array() || !value["rows"].is_array()) {
        throw std::invalid_argument("Not a record's " + std::string(part.table));
    }
    std::vector<std::string> columns;
    QStringList names;
    QStringList marks;
    for (const auto& c : value["columns"]) {
        if (!c.is_string() || !has(known, c.get<std::string>())) {
            throw std::invalid_argument("No such column of " + std::string(part.table));
        }
        columns.push_back(c.get<std::string>());
        names << sql_name(columns.back());
        marks << QStringLiteral("?");
    }
    exec(statement(QStringLiteral("DELETE FROM %1 WHERE %2 = ?")
                       .arg(sql_name(part.table), sql_name(part.owner_column)),
                   "replace a record's parts"),
         {static_cast<qint64>(owner)}, "replace a record's parts");
    auto& insert = statement(QStringLiteral("INSERT INTO %1 (%2, %3) VALUES (?, %4)")
                                 .arg(sql_name(part.table), sql_name(part.owner_column),
                                      names.join(QStringLiteral(", ")), marks.join(QStringLiteral(", "))),
                             "write a record's parts");
    for (const auto& row : value["rows"]) {
        if (!row.is_array() || row.size() != columns.size()) {
            throw std::invalid_argument("A row of " + std::string(part.table)
                                        + " that does not match its columns");
        }
        insert.bindValue(0, static_cast<qint64>(owner));
        for (std::size_t i = 0; i < columns.size(); ++i) {
            insert.bindValue(static_cast<int>(i) + 1, to_variant(row[i], columns[i]));
        }
        exec(insert, {}, "write a record's parts");
    }
}

RecordWrite RecordRows::write(std::string_view table, std::string_view key, const json& document,
                              std::optional<std::int64_t> id_here)
{
    const auto& t = record_table(table);
    if (!document.is_object()) {
        throw std::invalid_argument("A record's document is a JSON object");
    }
    auto& db = uids_.db();
    const auto& all_columns = db.table_columns(table);
    auto parts = parts_of(table);

    Transaction tx(db);
    RecordWrite out;
    const Direction to_ids{false, &out};
    std::vector<std::pair<std::string, QVariant>> keys;
    if (t.as == SyncAs::Key) {
        auto values = key_values(uids_, t, key, to_ids);
        if (!values) {
            return out;
        }
        keys = std::move(*values);
    } else if (t.as == SyncAs::Record) {
        keys.emplace_back("uid", sql_text(key));
    }
    const auto rowid = find(table, key);

    std::vector<std::pair<std::string, QVariant>> values;
    for (const auto& [name, value] : document.items()) {
        if (has(parts, name, &SyncPart::table)) {
            continue;
        }
        const auto column = std::ranges::find(all_columns, name, &TableColumn::name);
        if (column == all_columns.end() || left_out(t, *column)) {
            throw std::invalid_argument(std::string(table) + " has no field " + name);
        }
        json turned = value;
        if (const auto* ref = column_reference(table, name)) {
            turned = turn_value(uids_, *ref, value, to_ids);
            if (turned.is_null() && !value.is_null() && column->not_null) {
                RecordWrite without;
                Direction{false, &without}.missed(*ref, value.is_string() ? value.get<std::string>() : std::string());
                return without;
            }
        } else if (value.is_string()) {
            turned = turn_json(uids_, table, name, key, value.get<std::string>(), to_ids);
        }
        if (t.as == SyncAs::JsonId && name == json_member(t.key).first
            && json_id(t, sql_text(turned.is_string() ? turned.get<std::string>() : "")) != key) {
            throw std::invalid_argument("An output's id is not its key");
        }
        values.emplace_back(name, to_variant(turned, name));
    }

    std::int64_t owner = 0;
    if (rowid) {
        owner = *rowid;
        if (!values.empty()) {
            QStringList sets;
            for (const auto& [name, value] : values) {
                sets << sql_name(name) + QStringLiteral(" = ?");
            }
            auto& q = statement(QStringLiteral("UPDATE %1 SET %2 WHERE rowid = ?")
                                    .arg(sql_name(table), sets.join(QStringLiteral(", "))),
                                "write a record");
            int i = 0;
            for (const auto& [name, value] : values) {
                q.bindValue(i++, value);
            }
            q.bindValue(i, static_cast<qint64>(*rowid));
            exec(q, {}, "write a record");
        }
    } else {
        QStringList names;
        QStringList marks;
        for (const auto& [name, value] : keys) {
            names << sql_name(name);
            marks << QStringLiteral("?");
        }
        for (const auto& [name, value] : values) {
            names << sql_name(name);
            marks << QStringLiteral("?");
        }
        if (names.isEmpty()) {
            throw std::invalid_argument("A new " + std::string(table) + " record with nothing in it");
        }
        QVariant old_id;  // null: a new id
        if (id_here && t.as == SyncAs::Record && !uids_.uid_of(table, *id_here)) {
            old_id = static_cast<qint64>(*id_here);
            names << QStringLiteral("id");
            marks << QStringLiteral("?");
        }
        auto& q = statement(QStringLiteral("INSERT INTO %1 (%2) VALUES (%3)")
                                .arg(sql_name(table), names.join(QStringLiteral(", ")),
                                     marks.join(QStringLiteral(", "))),
                            "add a record");
        int i = 0;
        for (const auto& [name, value] : keys) {
            q.bindValue(i++, value);
        }
        for (const auto& [name, value] : values) {
            q.bindValue(i++, value);
        }
        if (!old_id.isNull()) {
            q.bindValue(i, old_id);
        }
        exec(q, {}, "add a record");
        owner = q.lastInsertId().toLongLong();
        if (t.as == SyncAs::JsonId && document.contains(json_member(t.key).first)) {
            json_ids(t)[std::string(key)].insert(owner);
        }
    }
    for (const auto& part : parts) {
        if (const auto it = document.find(part.table); it != document.end()) {
            write_part(part, owner, *it);
        }
    }
    tx.commit();
    out.written = true;
    return out;
}

bool RecordRows::remove(std::string_view table, std::string_view key)
{
    const auto rowid = find(table, key);
    if (!rowid) {
        return false;
    }
    if (parent_reference(table) != nullptr) {
        return FolderTree(uids_.db(), table).remove(*rowid);
    }
    exec(statement(QStringLiteral("DELETE FROM %1 WHERE rowid = ?").arg(sql_name(table)), "delete a record"),
         {static_cast<qint64>(*rowid)}, "delete a record");
    if (const auto& t = record_table(table); t.as == SyncAs::JsonId) {
        auto& ids = json_ids(t);
        const auto it = ids.find(key);
        it->second.erase(*rowid);
        if (it->second.empty()) {
            ids.erase(it);
        }
    }
    return true;
}

std::vector<std::string_view> record_tables_in_order()
{
    std::vector<std::string_view> out;
    std::vector<std::string_view> left;
    for (const auto& t : k_sync_tables) {
        if (syncs_as_records(t.table)) {
            left.push_back(t.table);
        }
    }
    while (!left.empty()) {
        // The first table, in k_sync_tables order, all of whose targets are out.
        const auto ready = std::ranges::find_if(left, [&](std::string_view table) {
            return std::ranges::all_of(k_sync_references, [&](const SyncReference& r) {
                return owner_of(r.table) != table || r.target == table || !has(left, r.target);
            });
        });
        if (ready == left.end()) {
            throw std::logic_error("The references between synced tables go round in a circle");
        }
        out.push_back(*ready);
        left.erase(ready);
    }
    return out;
}

std::vector<std::string> record_keys(Database& db, std::string_view table)
{
    const auto& t = record_table(table);
    std::vector<std::string> out;
    if (t.as == SyncAs::Record) {
        auto q = exec(db, QStringLiteral("SELECT uid FROM %1 ORDER BY rowid").arg(sql_name(table)), {},
                      "list records");
        while (q.next()) {
            out.push_back(q.value(0).toString().toStdString());
        }
    } else if (t.as == SyncAs::JsonId) {
        auto q = exec(db,
                      QStringLiteral("SELECT %1 FROM %2 ORDER BY rowid")
                          .arg(sql_name(json_member(t.key).first), sql_name(table)),
                      {}, "list records");
        while (q.next()) {
            if (auto id = json_id(t, q.value(0).toString()); !id.empty()) {
                out.push_back(std::move(id));
            }
        }
    } else {
        auto q = exec(db,
                      QStringLiteral("SELECT %1 FROM %2 ORDER BY rowid")
                          .arg(key_parts(t).join(QStringLiteral(", ")), sql_name(table)),
                      {}, "list records");
        while (q.next()) {
            out.push_back(key_of_row(t, q, 0));
        }
    }
    return out;
}

bool has_records(Database& db, std::string_view table)
{
    if (record_table(table).as == SyncAs::JsonId) {
        return !record_keys(db, table).empty();  // a row without an id is none
    }
    auto q = exec(db, QStringLiteral("SELECT EXISTS (SELECT 1 FROM %1)").arg(sql_name(table)), {},
                  "find whether there are records");
    return q.next() && q.value(0).toBool();
}

bool has_records(Database& db)
{
    return std::ranges::any_of(record_tables_in_order(), [&db](std::string_view table) {
        return table != "library_meta" && has_records(db, table);
    });
}

std::optional<json> read_record(Database& db, std::string_view table, std::string_view key)
{
    RecordRows rows(db);
    auto doc = rows.read(table, key);
    if (doc) {
        for (const auto& part : parts_of(table)) {
            (*doc)[std::string(part.table)] = rows.read_part(part, key);
        }
    }
    return doc;
}

std::string too_large_to_sync(std::size_t bytes)
{
    // In decimal megabytes, the size rounded up and the most rounded down:
    // never the same.
    constexpr std::size_t megabyte = 1000 * 1000;
    return "too large to sync (" + std::to_string((bytes + megabyte - 1) / megabyte) + " MB; the most is "
           + std::to_string(k_largest_record / megabyte) + " MB)";
}

namespace {

/// What people call ``record``, a song, a Freeform item or a row of a service
/// or a program: the start of a name as long as a wrong file's.
std::string name_for_people(const json& record)
{
    auto name = seventhslide::json::str_or(record, "title", seventhslide::json::str_or(record, "name"));
    if (const auto type = seventhslide::json::str_or(record, "item_type"); !type.empty()) {
        name = model::ServiceItem{.item_id = {},
                                  .item_type = type,
                                  .data = json_in(seventhslide::json::str_or(record, "data"))}
                   .title();
    }
    constexpr std::size_t most = 80;
    return name.size() <= most ? name : std::string(util::utf8_prefix(name, most)) + "…";
}

}  // namespace

void write_sendable(Database& db, std::string_view table, std::optional<std::int64_t> id,
                    const std::function<QSqlQuery()>& write)
{
    const auto read = [&](std::int64_t row) {
        return read_record(db, table, RecordUids(db).uid_of(table, row).value_or("")).value_or(json());
    };
    json record;
    std::size_t bytes = 0;
    {
        Transaction tx(db);
        const auto written = write();
        qsizetype characters = 0;
        for (const auto& value : written.boundValues()) {
            characters += value.toString().size();
        }
        // A character is at most six bytes of the record ("\u001f"), so
        // nearly every write is known to fit without reading it back.
        if (static_cast<std::size_t>(characters) > k_largest_record / 7) {
            record = read(id.value_or(db.last_insert_id()));
            bytes = record.dump().size();
        }
        if (bytes <= k_largest_record) {
            tx.commit();
            return;
        }
    }
    // One already too large may be edited, as long as it does not grow.
    if (id && bytes <= read(*id).dump().size()) {
        (void)write();
        return;
    }
    throw std::runtime_error("“" + name_for_people(record) + "” was not saved: it is " + too_large_to_sync(bytes)
                             + ". Make it smaller or split it into several.");
}

RecordWrite write_record(Database& db, std::string_view table, std::string_view key, const json& document,
                         std::optional<std::int64_t> id_here)
{
    return RecordRows(db).write(table, key, document, id_here);
}

std::set<std::string> record_fields(Database& db, std::string_view table)
{
    const auto& t = record_table(table);
    std::set<std::string> out;
    for (const auto& c : db.table_columns(table)) {
        if (!left_out(t, c)) {
            out.insert(c.name);
        }
    }
    for (const auto& part : parts_of(table)) {
        out.emplace(part.table);
    }
    return out;
}

std::optional<std::int64_t> record_id(Database& db, std::string_view table, std::string_view key)
{
    return record_table(table).as == SyncAs::Record ? RecordUids(db).id_of(table, key) : std::nullopt;
}

bool record_exists(Database& db, std::string_view table, std::string_view key)
{
    return RecordRows(db).holds(table, key);
}

namespace {

/// Whether the run at ``at`` in ``text`` is the owner in a Freeform's own
/// file's URL (``/static/freeform_media/<owner>/<name>``): it says where the
/// file is kept (``k_sync_files``), not that the owner is used, and a service's
/// copy of a library item keeps the item's.
bool own_media_owner(std::string_view text, std::size_t at)
{
    const auto folder = model::k_freeform_media_subdir;
    return at > folder.size() && text[at - 1] == '/'
           && text.substr(at - 1 - folder.size(), folder.size()) == folder;
}

/// Every run of exactly 32 lower-case hex digits in ``text``: a uid, but for
/// a Freeform's own file's owner.
void add_uids(std::string_view text, std::set<std::string>& out)
{
    for (std::size_t at = 0; at < text.size();) {
        if (!util::is_lower_hex_digit(text[at])) {
            ++at;
            continue;
        }
        auto end = at;
        while (end < text.size() && util::is_lower_hex_digit(text[end])) {
            ++end;
        }
        if (end - at == 32 && !own_media_owner(text, at)) {
            out.emplace(text.substr(at, 32));
        }
        at = end;
    }
}

/// ``text`` as a file's name: itself, and what follows its last "/" (a
/// path or a URL, any query left off).
void add_file_names(std::string_view text, std::set<std::string>& out)
{
    out.emplace(text);
    auto name = text.substr(text.find_last_of('/') + 1);
    name = name.substr(0, name.find_first_of("?#"));
    if (!name.empty()) {
        out.emplace(name);
    }
}

/// The names ``value`` holds, walked at most ``depth`` lists and objects
/// deep, those of JSON held as text in it counted too: text held in text
/// takes the walk no deeper.
void add_names(const json& value, bool files, std::set<std::string>& out, int depth)
{
    if (value.is_string()) {
        const auto& text = value.get_ref<const std::string&>();
        add_uids(text, out);
        const auto first = text.find_first_not_of(" \t\r\n");
        if (first != std::string::npos && (text[first] == '{' || text[first] == '[')) {
            // JSON held as text: what it holds, each in its place.
            if (const auto inner = json_in(text, depth); !inner.is_discarded()) {
                add_names(inner, files, out, depth);
                return;
            }
        }
        if (files) {
            add_file_names(text, out);
        }
    } else if (depth <= 0) {
        return;
    } else if (value.is_object()) {
        for (const auto& [member, v] : value.items()) {
            add_uids(member, out);  // an object keyed by uid
            add_names(v, files, out, depth - 1);
        }
    } else if (value.is_array()) {
        for (const auto& v : value) {
            add_names(v, files, out, depth - 1);
        }
    }
}

}  // namespace

std::set<std::string> names_in(std::string_view table, std::string_view key, const json& document)
{
    std::set<std::string> out;
    if (!names_records(table)) {
        return out;
    }
    if (document.is_object()) {
        for (const auto& [column, value] : document.items()) {
            add_names(value, names_files(table, column), out, seventhslide::json::k_max_depth);
        }
    }
    if (const auto* t = sync_table(table);
        t != nullptr && t->as == SyncAs::Key && t->key.find(',') != std::string_view::npos) {
        for (std::size_t at = 0; at <= key.size();) {
            const auto slash = std::min(key.find('/', at), key.size());
            out.emplace(key.substr(at, slash - at));
            at = slash + 1;
        }
    }
    return out;
}

bool delete_record(Database& db, std::string_view table, std::string_view key)
{
    return RecordRows(db).remove(table, key);
}

std::vector<std::string> files_owned(std::string_view table, std::string_view key,
                                     const nlohmann::json& document)
{
    std::vector<std::string> out;
    for (const auto& f : k_sync_files) {
        if (f.table != table) {
            continue;
        }
        const std::string folder(f.folder);
        if (f.in == FileIn::Key) {
            if (is_media_file_name(key)) {
                out.push_back(folder + "/" + std::string(key));
            }
            continue;
        }
        // Each URL "/static/<folder>/<name>" in it (".../<owner>/<name>" for
        // a folder of owners), each part running to the first character no
        // file name here has (a quote, a backslash).
        const auto text = document.dump();
        const auto prefix = "/static/" + folder + "/";
        const auto part_end = [&text](std::size_t from) {
            while (from < text.size()
                   && (util::is_alnum(text[from]) || text[from] == '.' || text[from] == '_'
                       || text[from] == '-')) {
                ++from;
            }
            return from;
        };
        for (auto at = text.find(prefix); at != std::string::npos; at = text.find(prefix, at)) {
            at += prefix.size();
            auto end = part_end(at);
            if (f.per_owner) {
                if (end >= text.size() || text[end] != '/'
                    || !is_media_file_name(text.substr(at, end - at))) {
                    continue;
                }
                end = part_end(end + 1);
            }
            if (const auto name = text.substr(at, end - at); is_sync_media_path(folder + "/" + name)) {
                out.push_back(folder + "/" + name);
            }
        }
    }
    std::ranges::sort(out);
    const auto [first, last] = std::ranges::unique(out);
    out.erase(first, last);
    return out;
}

}  // namespace seventhslide::db
