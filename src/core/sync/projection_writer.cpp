#include "seventhslide/sync/projection_writer.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/sync/projection.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::sync {

using db::sql_text;
using nlohmann::json;

namespace {

/// Those of ``records`` in ``table``.
auto of_table(const std::set<RecordId>& records, std::string_view table)
{
    const auto first = records.lower_bound({std::string(table), {}});
    return std::ranges::subrange(first, records.end())
           | std::views::take_while([table](const RecordId& id) { return id.table == table; });
}

class Writer {
public:
    Writer(db::Database& db, StateStorage& storage, ReplicatedState& state, const ProjectionChange& change)
        : db_(db)
        , rows_(db)
        , storage_(storage)
        , state_(state)
        , change_(change)
    {
    }

    std::set<RecordId> run()
    {
        gather();
        add_new();
        write_changed();
        keep_owners_of_left();
        remove_hidden();
        clear_marks();
        return std::move(written_);
    }

private:
    [[nodiscard]] bool shows(const RecordId& id) const { return change_.after.shows(id); }
    [[nodiscard]] bool left(const RecordId& id) const { return change_.left.contains(id); }
    [[nodiscard]] bool has_row(const RecordId& id) { return rows_.holds(id.table, id.key); }
    [[nodiscard]] json row_of(const RecordId& id);

    void gather();
    void look_at(const std::set<RecordId>& records);
    void add_new();
    void write_changed();
    void keep_owners_of_left();
    void remove_hidden();
    void clear_marks();

    [[nodiscard]] std::vector<RecordId> owners_shown(const RecordId& id) const;
    [[nodiscard]] std::vector<RecordId> owners_first(std::vector<RecordId> records) const;
    [[nodiscard]] std::set<RecordId> owners_here(const RecordId& id);
    [[nodiscard]] json document(const RecordId& id);
    [[nodiscard]] std::optional<json> part_rows(const RecordId& id, const db::SyncPart& part);
    void write_over(const RecordId& id, const json& document);
    void write(const RecordId& id, const json& document);

    db::Database& db_;
    db::RecordRows rows_;
    StateStorage& storage_;
    ReplicatedState& state_;
    const ProjectionChange& change_;
    std::vector<std::string_view> tables_ = db::record_tables_in_order();
    /// Every record that may have to be written.
    std::set<RecordId> records_;
    std::set<RecordId> written_;
    /// Records with no row that get none: each left so, and what is in it.
    std::set<RecordId> gone_;
    /// Records shown in one of those, whose rows stay where they were.
    std::set<RecordId> held_back_;
    /// Records whose rows stay for one left under them.
    std::set<RecordId> kept_;
};

void Writer::gather()
{
    auto records = change_.also;
    for (const auto& [id, record] : change_.folded.records) {
        records.insert(id);
    }
    std::set<RecordId> turned;
    auto before = change_.before.records.begin();
    const auto end = change_.before.records.end();
    for (const auto& [id, now] : change_.after.records) {
        while (before != end && before->first < id) {
            ++before;
        }
        const bool was_here = before != end && before->first == id;
        if (!was_here || before->second != now) {
            records.insert(id);
        }
        if ((was_here && before->second.shown) != now.shown) {
            turned.insert(id);
        }
    }
    look_at(records);
    look_at(storage_.named_by(turned));
}

void Writer::look_at(const std::set<RecordId>& records)
{
    std::set<RecordId> shown;
    std::ranges::copy_if(records, std::inserter(shown, shown.end()), [this](const RecordId& id) { return shows(id); });
    storage_.load_values(state_, shown);
    records_.insert(records.begin(), records.end());
}

/// The row of ``id``, which has one.
json Writer::row_of(const RecordId& id)
{
    auto row = rows_.read(id.table, id.key);
    if (!row) {
        throw std::logic_error("A record has no row: " + id.table + " " + id.key);
    }
    return std::move(*row);
}

/// The records ``id`` is shown in.
std::vector<RecordId> Writer::owners_shown(const RecordId& id) const
{
    std::vector<RecordId> out;
    const auto& owners = change_.after.records.at(id).owners;
    for (const auto& ref : db::owner_references(id.table)) {
        if (const auto& owner = owners.at(std::string(ref.field))) {
            out.push_back({std::string(ref.target), *owner});
        }
    }
    return out;
}

/// ``records``, of one table, each after the one it is in.
std::vector<RecordId> Writer::owners_first(std::vector<RecordId> records) const
{
    if (records.empty() || !db::names_its_own(records.front().table)) {
        return records;
    }
    const auto& table = records.front().table;
    const auto depth = [&](RecordId id) {
        for (std::size_t out = 0;; ++out) {
            const auto owners = owners_shown(id);
            const auto above = std::ranges::find(owners, table, &RecordId::table);
            if (above == owners.end()) {
                return out;
            }
            id = *above;
        }
    };
    std::vector<std::pair<std::size_t, RecordId>> by_depth;
    for (const auto& id : records) {
        by_depth.emplace_back(depth(id), id);
    }
    std::ranges::sort(by_depth);
    std::vector<RecordId> out;
    for (auto& [at, id] : by_depth) {
        out.push_back(std::move(id));
    }
    return out;
}

json Writer::document(const RecordId& id)
{
    return projected(state_, change_.after, id, rows_.defaults(id.table));
}

/// The rows of ``id``'s ``part`` as the state has them; nullopt when nothing
/// wrote them.
std::optional<json> Writer::part_rows(const RecordId& id, const db::SyncPart& part)
{
    const auto fingerprint = read_field(state_, change_.after, id, std::string(part.table));
    return fingerprint ? std::optional(json::parse(storage_.content(fingerprint->get_ref<const std::string&>())))
                       : std::nullopt;
}

void Writer::write(const RecordId& id, const json& document)
{
    const auto result = rows_.write(id.table, id.key, document);
    const auto missing = std::ranges::find_if(result.missing, [this](const auto& named) {
        return !gone_.contains({named.first, named.second});
    });
    if (!result.written || missing != result.missing.end()) {
        throw std::logic_error("A record shown names one with no row: " + id.table + " " + id.key);
    }
    written_.insert(id);
}

void Writer::add_new()
{
    for (const auto& [id, fields] : change_.left) {
        if (!has_row(id)) {
            gone_.insert(id);
        }
    }
    std::set<RecordId> added;
    // Those that name a record added after them.
    std::set<RecordId> incomplete;
    for (const auto table : tables_) {
        std::vector<RecordId> records;
        for (const auto& id : of_table(records_, table)) {
            if (shows(id) && !gone_.contains(id) && !has_row(id)) {
                records.push_back(id);
            }
        }
        for (const auto& id : owners_first(std::move(records))) {
            if (std::ranges::any_of(owners_shown(id), [this](const RecordId& o) { return gone_.contains(o); })) {
                gone_.insert(id);
                continue;
            }
            auto doc = document(id);
            for (const auto& p : db::parts_of(table)) {
                if (auto rows = part_rows(id, p)) {
                    doc[std::string(p.table)] = std::move(*rows);
                }
            }
            const auto result = rows_.write(id.table, id.key, doc);
            if (!result.written) {
                throw std::logic_error("A record shown is in one with no row: " + id.table + " " + id.key);
            }
            if (!result.unresolved.empty()) {
                incomplete.insert(id);
            }
            added.insert(id);
        }
    }
    look_at(storage_.named_by(added));
    written_ = std::move(added);
    // The rest of what they name is here now.
    for (const auto& id : incomplete) {
        write_over(id, document(id));
    }
}

/// Writes the fields of ``id``'s row that are not as ``document`` has them,
/// but for those left, and an owner whose row stays gone.
void Writer::write_over(const RecordId& id, const json& document)
{
    const auto here = row_of(id);
    const auto left_fields = change_.left.find(id);
    const auto stays = [&](const std::string& field, const json& value) {
        const auto* ref = db::column_reference(id.table, field);
        return (left_fields != change_.left.end() && left_fields->second.contains(field))
               || (ref != nullptr && value.is_string()
                   && gone_.contains({std::string(ref->target), value.get<std::string>()}));
    };
    json changes = json::object();
    for (const auto& [field, value] : document.items()) {
        if (same_value(id, field, here.at(field), value)) {
            continue;
        }
        if (stays(field, value)) {
            held_back_.insert(id);
        } else {
            changes[field] = value;
        }
    }
    const auto folded = change_.folded.values.find(id);
    for (const auto& p : db::parts_of(id.table)) {
        const std::string field(p.table);
        if (folded == change_.folded.values.end() || !folded->second.fields.contains(field) || stays(field, {})) {
            continue;
        }
        if (auto rows = part_rows(id, p); rows && *rows != rows_.read_part(p, id.key)) {
            changes[field] = std::move(*rows);
        }
    }
    if (!changes.empty()) {
        write(id, changes);
    }
}

void Writer::write_changed()
{
    for (const auto& id : records_) {
        if (shows(id) && !written_.contains(id) && has_row(id)) {
            write_over(id, document(id));
        }
    }
}

/// The records ``id``'s row is in, as the rows have it.
std::set<RecordId> Writer::owners_here(const RecordId& id)
{
    std::set<RecordId> out;
    const auto here = row_of(id);
    for (const auto& ref : db::owner_references(id.table)) {
        if (const auto key = db::key_column_value(id.table, id.key, ref.field); !key.empty()) {
            out.insert({std::string(ref.target), std::string(key)});
        } else if (const auto& owner = here.at(ref.field); owner.is_string()) {
            out.insert({std::string(ref.target), owner.get<std::string>()});
        }
    }
    return out;
}

void Writer::keep_owners_of_left()
{
    std::vector<RecordId> under(held_back_.begin(), held_back_.end());
    for (const auto& [id, fields] : change_.left) {
        if (has_row(id)) {
            under.push_back(id);
        }
    }
    while (!under.empty()) {
        const auto id = std::move(under.back());
        under.pop_back();
        for (const auto& owner : owners_here(id)) {
            if (shows(owner) || !kept_.insert(owner).second) {
                continue;
            }
            // One the state has nothing of is itself left whole.
            if (state_.records.contains(owner)) {
                storage_.load_values(state_, {owner});
                auto doc = document(owner);
                for (const auto& ref : db::owner_references(owner.table)) {
                    const auto above = doc.find(ref.field);
                    if (above != doc.end() && above->is_string()
                        && !has_row({std::string(ref.target), above->get<std::string>()})) {
                        *above = nullptr;
                    }
                }
                write_over(owner, doc);
                records_.insert(owner);
            }
            under.push_back(owner);
        }
    }
}

void Writer::remove_hidden()
{
    for (const auto table : tables_ | std::views::reverse) {
        std::vector<RecordId> hidden;
        for (const auto& id : of_table(records_, table)) {
            if (!shows(id) && !left(id) && !kept_.contains(id) && has_row(id)) {
                hidden.push_back(id);
            }
        }
        // One may take another, a folder what is in it.
        for (auto& id : hidden) {
            rows_.remove(id.table, id.key);
            written_.insert(std::move(id));
        }
    }
}

void Writer::clear_marks()
{
    auto unmark = db::prepare(db_, QStringLiteral("DELETE FROM sync_outbox WHERE record_table = ? AND record_key = ?"),
                              "clear a record's mark");
    std::set<std::string> whole;
    for (const auto& id : records_) {
        if (db::marked_whole(id.table)) {
            whole.insert(id.table);
        } else if (!left(id) && !held_back_.contains(id)) {
            db::exec(unmark, {sql_text(id.table), sql_text(id.key)}, "clear a record's mark");
        }
    }
    for (const auto& [id, fields] : change_.left) {
        whole.erase(id.table);
    }
    for (const auto& table : whole) {
        db::exec(unmark, {sql_text(table), sql_text("")}, "clear a table's mark");
    }
}

}  // namespace

std::set<RecordId> write_projection(db::Database& db, StateStorage& storage, ReplicatedState& state,
                                    const ProjectionChange& change)
{
    db::Transaction transaction(db);
    auto written = Writer(db, storage, state, change).run();
    transaction.commit();
    return written;
}

}  // namespace seventhslide::sync
