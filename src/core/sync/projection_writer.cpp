#include "seventhslide/sync/projection_writer.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/sync/projection.hpp"
#include "seventhslide/sync/rows.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <map>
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

    RowsWritten run()
    {
        gather();
        add_new();
        settle_owners();
        write_changed();
        remove_hidden();
        save_owners_placed();
        clear_marks();
        return {std::move(written_), std::move(media_let_go_)};
    }

private:
    [[nodiscard]] bool shows(const RecordId& id) const { return change_.after.shows(id); }
    [[nodiscard]] bool left(const RecordId& id) const { return change_.left.contains(id); }
    [[nodiscard]] bool has_row(const RecordId& id) { return rows_.holds(id.table, id.key); }
    [[nodiscard]] json row_of(const RecordId& id);
    void let_go_of_media(const RecordId& id, const json& before, const json& after);

    void gather();
    void look_at(std::set<RecordId> records);
    void add_new();
    void settle_owners();
    void cut_circle_above(const RecordId& id);
    void write_changed();
    void remove_hidden();
    void save_owners_placed();
    void clear_marks();

    [[nodiscard]] bool in_state(const RecordId& id) const { return state_.records.contains(id); }
    [[nodiscard]] bool leaves(const RecordId& id, const std::string& field, bool kept) const;
    [[nodiscard]] bool stays_in(const RecordId& id, const db::SyncReference& ref, bool kept) const;
    [[nodiscard]] std::vector<RecordId> owners_shown(const RecordId& id) const;
    [[nodiscard]] std::vector<RecordId> owners_first(std::vector<RecordId> records) const;
    [[nodiscard]] std::optional<RecordId> owner_to_be(const RecordId& id, const db::SyncReference& ref, bool kept);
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
    /// Whether rows were added. One may have the number of a row that is gone, and
    /// then what named that one reads otherwise than before.
    bool adds_ = false;
    std::set<std::string> media_let_go_;
    /// Records with no row that get none: each left so, and what is in it.
    std::set<RecordId> gone_;
    /// Records shown in one of those, whose rows stay where they were.
    std::set<RecordId> held_back_;
    /// Records not shown whose rows stay for one left, or held back, in them.
    std::set<RecordId> kept_;
    /// Folders written at the top, as where they belong would close a circle.
    std::set<RecordId> cut_;
    PlacedRows placed_before_;
};

void Writer::gather()
{
    auto records = change_.also;
    // Why one was placed may be gone, though nothing of it changed.
    placed_before_ = read_placed(db_);
    for (const auto& [id, owners] : placed_before_) {
        records.insert(id);
    }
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
    look_at(std::move(records));
    look_at(storage_.named_by(turned));
}

void Writer::look_at(std::set<RecordId> records)
{
    std::erase_if(records, [](const RecordId& id) { return db::is_the_librarys_uid(id.table, id.key); });
    std::set<RecordId> shown;
    std::ranges::copy_if(records, std::inserter(shown, shown.end()), [this](const RecordId& id) { return shows(id); });
    storage_.load_values(state_, shown);
    records_.merge(records);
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

/// Notes the media files that ``id``'s row owned as ``before`` and not as
/// ``after``.
void Writer::let_go_of_media(const RecordId& id, const json& before, const json& after)
{
    const auto now = db::files_owned(id.table, id.key, after);
    for (auto& path : db::files_owned(id.table, id.key, before)) {
        if (std::ranges::find(now, path) == now.end()) {
            media_let_go_.insert(std::move(path));
        }
    }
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
    const auto above = [&](const RecordId& id) {
        const auto owners = owners_shown(id);
        const auto at = std::ranges::find(owners, table, &RecordId::table);
        return at != owners.end() ? std::optional(*at) : std::nullopt;
    };
    std::map<RecordId, std::size_t> depths;
    const auto depth = [&](const RecordId& id) {
        // Up to the top or to one whose depth is known, then back down.
        std::vector<RecordId> way;
        std::optional<RecordId> at = id;
        for (; at && !depths.contains(*at); at = above(*at)) {
            way.push_back(*at);
        }
        auto deep = at ? depths.at(*at) + 1 : 0;
        for (const auto& on_the_way : way | std::views::reverse) {
            depths.emplace(on_the_way, deep++);
        }
        return depths.at(id);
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

/// What ``id``'s row is written as, where it is not left.
json Writer::document(const RecordId& id)
{
    auto out = projected(state_, change_.after, id, rows_.defaults(id.table));
    for (const auto& ref : db::owner_references(id.table)) {
        if (const auto it = out.find(ref.field); it != out.end()) {
            const auto owner = owner_to_be(id, ref, kept_.contains(id));
            *it = owner ? json(owner->key) : json(nullptr);
        }
    }
    return out;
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
            auto doc = projected(state_, change_.after, id, rows_.defaults(table));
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
    adds_ = !added.empty();
    look_at(storage_.named_by(added));
    written_ = std::move(added);
    // The rest of what they name is here now.
    for (const auto& id : incomplete) {
        write_over(id, projected(state_, change_.after, id, rows_.defaults(id.table)));
    }
}

/// Whether ``field`` of ``id``'s row stays as it is; ``kept`` when that row stays
/// for one in it.
bool Writer::leaves(const RecordId& id, const std::string& field, bool kept) const
{
    if (!in_state(id)) {
        return true;
    }
    const auto it = change_.left.find(id);
    return it != change_.left.end() && ((!shows(id) && !kept) || it->second.contains(field));
}

/// Whether ``id``'s row stays in what it is in by ``ref``: that is left, or what
/// the state has it in is gone here.
bool Writer::stays_in(const RecordId& id, const db::SyncReference& ref, bool kept) const
{
    const std::string field(ref.field);
    if (leaves(id, field, kept)) {
        return true;
    }
    const auto& owner = change_.after.records.at(id).owners.at(field);
    return shows(id) && owner && gone_.contains({std::string(ref.target), *owner});
}

/// The record ``id``'s row is to be in by ``ref``; nullopt for none.
std::optional<RecordId> Writer::owner_to_be(const RecordId& id, const db::SyncReference& ref, bool kept)
{
    const auto named = [&ref](std::string_view key) { return RecordId{std::string(ref.target), std::string(key)}; };
    if (const auto key = db::key_column_value(id.table, id.key, ref.field); !key.empty()) {
        return named(key);
    }
    const std::string field(ref.field);
    if (stays_in(id, ref, kept)) {
        const auto here = row_of(id).at(field);
        return here.is_string() ? std::optional(named(here.get_ref<const std::string&>())) : std::nullopt;
    }
    const auto& owner = change_.after.records.at(id).owners.at(field);
    if (!owner || (cut_.contains(id) && ref.table == ref.target) || (!shows(id) && !has_row(named(*owner)))) {
        return std::nullopt;
    }
    return named(*owner);
}

/// Finds the records whose rows stay for one left in them, or held back, up to
/// the top, and the folders cut for that.
void Writer::settle_owners()
{
    if (!gone_.empty()) {
        for (const auto& id : records_) {
            if (shows(id) && std::ranges::any_of(owners_shown(id), [this](const auto& o) { return gone_.contains(o); })
                && has_row(id)) {
                held_back_.insert(id);
            }
        }
    }
    // The last is looked at first. A row that is left whole is where its user has
    // it, until it is found to stay for another and is written: those shown come
    // before it. What a row not shown keeps before it is found so itself stays one
    // write longer.
    std::vector<RecordId> under;
    for (const bool shown : {false, true}) {
        for (const auto& [id, fields] : change_.left) {
            if (shows(id) == shown && has_row(id)) {
                under.push_back(id);
            }
        }
    }
    under.insert(under.end(), held_back_.begin(), held_back_.end());
    while (!under.empty()) {
        const auto id = std::move(under.back());
        under.pop_back();
        cut_circle_above(id);
        for (const auto& ref : db::owner_references(id.table)) {
            auto owner = owner_to_be(id, ref, kept_.contains(id));
            if (owner && !shows(*owner) && kept_.insert(*owner).second) {
                under.push_back(std::move(*owner));
            }
        }
    }
    auto settled = kept_;
    settled.insert(cut_.begin(), cut_.end());
    // One the state has nothing of is its user's own.
    std::erase_if(settled, [this](const RecordId& id) { return !in_state(id); });
    storage_.load_values(state_, settled);
    records_.merge(settled);
}

/// Cuts the circle that the folders above ``id``, one itself, would be in: at
/// the one with the smallest uid whose parent is written. There always is one,
/// as the parents that stay are those of rows with no circle.
void Writer::cut_circle_above(const RecordId& id)
{
    const auto* parent = db::parent_reference(id.table);
    if (parent == nullptr) {
        return;
    }
    const auto kept = [&](const RecordId& folder) { return folder != id || kept_.contains(id); };
    std::vector<RecordId> way;
    for (std::optional<RecordId> at = id; at; at = owner_to_be(*at, *parent, kept(*at))) {
        if (const auto first = std::ranges::find(way, *at); first != way.end()) {
            way.erase(way.begin(), first);
            std::erase_if(way, [&](const RecordId& folder) { return stays_in(folder, *parent, kept(folder)); });
            if (way.empty()) {
                throw std::logic_error("The rows hold a circle of folders: " + id.table + " " + id.key);
            }
            cut_.insert(std::ranges::min(way));
            return;
        }
        way.push_back(*at);
    }
}

/// Writes the fields of ``id``'s row that are not as ``document`` has them, but
/// for those left.
void Writer::write_over(const RecordId& id, const json& document)
{
    const json* read = nullptr;
    if (change_.rows != nullptr && !adds_ && !written_.contains(id)) {
        const auto it = change_.rows->find(id);
        read = it != change_.rows->end() && it->second ? &*it->second : nullptr;
    }
    std::optional<json> now;
    const json& here = read != nullptr ? *read : now.emplace(row_of(id));
    const bool kept = kept_.contains(id);
    json changes = json::object();
    for (const auto& [field, value] : document.items()) {
        if (!leaves(id, field, kept) && !same_value(id, field, here.at(field), value)) {
            changes[field] = value;
        }
    }
    const auto folded = change_.folded.values.find(id);
    for (const auto& p : db::parts_of(id.table)) {
        const std::string field(p.table);
        if (!change_.others || folded == change_.folded.values.end() || !folded->second.fields.contains(field)
            || leaves(id, field, kept)) {
            continue;
        }
        if (auto rows = part_rows(id, p); rows && *rows != rows_.read_part(p, id.key)) {
            changes[field] = std::move(*rows);
        }
    }
    if (!changes.empty()) {
        if (db::owns_files(id.table)) {
            auto after = here;
            after.update(changes);
            let_go_of_media(id, here, after);
        }
        write(id, changes);
    }
}

void Writer::write_changed()
{
    for (const auto& id : records_) {
        const bool stays = shows(id) ? has_row(id) : kept_.contains(id) && in_state(id);
        if (stays && (!written_.contains(id) || cut_.contains(id))) {
            write_over(id, document(id));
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
            if (db::owns_files(id.table) && has_row(id)) {
                for (auto& path : db::files_owned(id.table, id.key, row_of(id))) {
                    media_let_go_.insert(std::move(path));
                }
            }
            rows_.remove(id.table, id.key);
            written_.insert(std::move(id));
        }
    }
}

/// Keeps which rows were written otherwise than the state shows them.
void Writer::save_owners_placed()
{
    PlacedRows placed;
    auto records = kept_;
    records.insert(cut_.begin(), cut_.end());
    for (const auto& id : records) {
        if (!in_state(id)) {
            continue;  // its user's own
        }
        auto& owners = placed[id];
        const bool kept = kept_.contains(id);
        for (const auto& ref : db::owner_references(id.table)) {
            const std::string field(ref.field);
            if (db::key_column_value(id.table, id.key, ref.field).empty() && !leaves(id, field, kept)) {
                const auto owner = owner_to_be(id, ref, kept);
                owners[field] = owner ? std::optional(owner->key) : std::nullopt;
            }
        }
    }
    // Nothing is left in it, but its user's work in the row itself is.
    for (const auto& [id, owners] : placed_before_) {
        if (left(id) && !shows(id) && !kept_.contains(id) && has_row(id)) {
            placed[id] = owners;
            std::erase_if(placed[id], [&](const auto& owner) { return change_.left.at(id).contains(owner.first); });
        }
    }
    if (placed != placed_before_) {
        save_placed(db_, placed);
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

RowsWritten write_projection(db::Database& db, StateStorage& storage, ReplicatedState& state,
                             const ProjectionChange& change)
{
    db::Transaction transaction(db);
    auto written = Writer(db, storage, state, change).run();
    transaction.commit();
    return written;
}

}  // namespace seventhslide::sync
