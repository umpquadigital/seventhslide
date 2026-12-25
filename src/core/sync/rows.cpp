#include "seventhslide/sync/rows.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/sync_outbox.hpp"
#include "seventhslide/db/sync_tables.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::sync {

namespace {

/// Every record of ``table`` shown or with a row.
void add_table(db::Database& db, const StateView& view, std::string_view table, std::set<RecordId>& out)
{
    for (auto& key : db::record_keys(db, table)) {
        out.insert({std::string(table), std::move(key)});
    }
    for (auto it = view.records.lower_bound({std::string(table), {}});
         it != view.records.end() && it->first.table == table; ++it) {
        if (it->second.shown) {
            out.insert(it->first);
        }
    }
}

/// ``records``, with all ``view`` has, shown or not, in one that has no row.
std::set<RecordId> with_owned(db::RecordRows& rows, std::set<RecordId> records, const StateView& view)
{
    const auto gone = [&rows](const RecordId& id) { return !rows.holds(id.table, id.key); };
    std::vector<RecordId> from;
    std::ranges::copy_if(records, std::back_inserter(from), gone);
    if (from.empty()) {
        return records;
    }
    std::map<RecordId, std::vector<const RecordId*>> held;
    for (const auto& [id, record] : view.records) {
        for (const auto& ref : db::owner_references(id.table)) {
            if (const auto& owner = record.owners.at(std::string(ref.field))) {
                held[{std::string(ref.target), *owner}].push_back(&id);
            }
        }
    }
    while (!from.empty()) {
        const auto in = held.find(from.back());
        from.pop_back();
        if (in == held.end()) {
            continue;
        }
        for (const auto* id : in->second) {
            if (records.insert(*id).second && gone(*id)) {
                from.push_back(*id);
            }
        }
    }
    return records;
}

}  // namespace

std::set<RecordId> records_to_compare(db::Database& db, const StateView& view)
{
    std::set<RecordId> out;
    for (auto& mark : db::marked_records(db)) {
        if (db::marked_whole(mark.table)) {
            add_table(db, view, mark.table, out);
        } else {
            out.insert(std::move(mark));
        }
    }
    db::RecordRows rows(db);
    return with_owned(rows, std::move(out), view);
}

std::set<RecordId> every_record(db::Database& db, const StateView& view)
{
    std::set<RecordId> out;
    for (const auto table : db::record_tables_in_order()) {
        add_table(db, view, table, out);
    }
    db::RecordRows rows(db);
    return with_owned(rows, std::move(out), view);
}

PlacedRows read_placed(db::Database& db)
{
    PlacedRows out;
    auto q = db::exec(db, QStringLiteral("SELECT record_table, record_key, owners FROM sync_placed"), {},
                      "read the rows placed");
    while (q.next()) {
        auto& owners = out[{q.value(0).toString().toStdString(), q.value(1).toString().toStdString()}];
        const auto held = nlohmann::json::parse(q.value(2).toString().toStdString());
        for (const auto& [field, owner] : held.items()) {
            owners[field] = owner.is_null() ? std::nullopt : std::optional(owner.get<std::string>());
        }
    }
    return out;
}

void save_placed(db::Database& db, const PlacedRows& placed)
{
    db::Transaction transaction(db);
    db::exec(db, QStringLiteral("DELETE FROM sync_placed"), {}, "clear the rows placed");
    auto q = db::prepare(db,
                         QStringLiteral("INSERT INTO sync_placed (record_table, record_key, owners) "
                                        "VALUES (?, ?, ?)"),
                         "keep a row placed");
    for (const auto& [id, owners] : placed) {
        auto held = nlohmann::json::object();
        for (const auto& [field, owner] : owners) {
            held[field] = owner ? nlohmann::json(*owner) : nlohmann::json(nullptr);
        }
        db::exec(q, {db::sql_text(id.table), db::sql_text(id.key), db::sql_text(held.dump())}, "keep a row placed");
    }
    transaction.commit();
}

RowsRead read_rows(db::Database& db, const StateView& view, const std::set<RecordId>& records)
{
    RowsRead out;
    out.placed = read_placed(db);
    db::RecordRows rows(db);
    for (const auto& id : records) {
        auto row = rows.read(id.table, id.key);
        if (row && !view.shows(id)) {
            for (const auto& part : db::parts_of(id.table)) {
                (*row)[std::string(part.table)] = rows.read_part(part, id.key);
            }
        }
        out.records.emplace(id, std::move(row));
        if (!out.defaults.contains(id.table)) {
            out.defaults.emplace(id.table, rows.defaults(id.table));
        }
    }
    return out;
}

}  // namespace seventhslide::sync
