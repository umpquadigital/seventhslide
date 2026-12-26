#include "seventhslide/sync/state_rules.hpp"

#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/json/parse.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <iterator>
#include <map>
#include <ranges>
#include <stdexcept>
#include <utility>

namespace seventhslide::sync {

using nlohmann::json;

namespace {

/// Whether some of ``files``, one a computer, is among those ``seen`` counts.
bool saw_some(const FileCounts& seen, const FileCounts& files)
{
    return std::ranges::any_of(files, [&](const auto& f) { return f.second <= count_of(seen, f.first); });
}

/// A delete that counts against a record.
struct Counting {
    const FileId* id = nullptr;
    const Delete* deleted = nullptr;
    const DeletePart* part = nullptr;
};

/// The deletes that count against ``record``, by their ids.
std::vector<Counting> counting_deletes(const ReplicatedState& state, const RecordId& id, const RecordState& record)
{
    std::vector<Counting> out;
    for (const auto& [deleted_by, number] : record.deleted_by) {
        const auto& [delete_id, deleted] = *state.deletes.find(deleted_by);
        if (!deleted.complete()) {
            continue;
        }
        const auto* part = &deleted.parts_here.at(number);
        const bool added_again =
            !db::stays_deleted(id.table) && std::ranges::any_of(record.last_creates, [&](const auto& create) {
                return saw(state.contexts.at({create.first, create.second}), part->file);
            });
        if (!added_again) {
            out.push_back({&delete_id, &deleted, part});
        }
    }
    return out;
}

/// The key of the record an owner's write names; null for none.
const std::string* owner_in(const FieldWrite& write)
{
    return write.value.get_ptr<const std::string*>();
}

/// Works out a state's view. Each record rescued is followed forward to what it
/// brings back, so it takes as long as the records and their ties are many.
class Judge {
public:
    explicit Judge(const ReplicatedState& state);

    [[nodiscard]] StateView view();

private:
    /// A record, and one of the deletes that count against it, by their places.
    struct Taken {
        std::size_t record = 0;
        std::size_t by = 0;
    };
    struct Against {
        Counting counting;
        bool rescued = false;
        /// What the same delete took that this record owned, and the entries
        /// it took that this record is named in the key of.
        std::vector<Taken> owned;
        std::vector<Taken> entries;
        /// For an entry: how many records its key names that the delete took
        /// too are not back yet.
        std::size_t waits_for = 0;

        [[nodiscard]] const FileCounts& seen() const { return counting.deleted->seen; }
        [[nodiscard]] const Ties& ties(const RecordId& id) const { return counting.part->records.at(id); }
    };
    /// An owner that a record worked on in it brings back.
    struct OwnerBack {
        std::size_t owner = 0;
        /// The writes that put the record there.
        std::vector<const FieldWrite*> moves;
        /// Whether it is back from every delete that knew of none of them.
        bool from_all = false;
    };
    struct Row {
        const RecordId* id = nullptr;
        const RecordState* state = nullptr;
        /// By the ids of the deletes.
        std::vector<Against> against;
        /// How many of those it is not rescued from.
        std::size_t kept_down_by = 0;
        /// Once they are asked for.
        std::optional<std::vector<OwnerBack>> owners_back;
        RecordView view;

        [[nodiscard]] bool alive() const { return state->exists() && kept_down_by == 0; }
    };

    [[nodiscard]] std::optional<std::size_t> find(const RecordId& id) const;
    [[nodiscard]] std::optional<std::size_t> find_alive(const RecordId& id) const;
    [[nodiscard]] Against* against(std::size_t record, const FileId& deleted);

    void link(const Taken& taken);
    void rescue(std::size_t record, Against& from);
    void rescue_worked_on(std::size_t record);
    [[nodiscard]] std::vector<OwnerBack> owners_back(const Row& row) const;
    void bring_back_owners(const Taken& back);
    void bring_back_with_its_delete(const Taken& back);
    void bring_back_named(std::size_t record);
    void read_owners(Row& row) const;
    void cut_circles(const db::SyncReference& parent);
    void show();

    const ReplicatedState& state_;
    /// Every record, by table, then key.
    std::vector<Row> rows_;
    /// Every rescue so far, in the order found.
    std::vector<Taken> rescues_;
};

Judge::Judge(const ReplicatedState& state)
    : state_(state)
{
    rows_.reserve(state.records.size());
    for (const auto& [id, record] : state.records) {
        auto& row = rows_.emplace_back();
        row.id = &id;
        row.state = &record;
        for (const auto& counting : counting_deletes(state, id, record)) {
            row.against.push_back({.counting = counting});
        }
        row.kept_down_by = row.against.size();
    }
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        for (std::size_t by = 0; by < rows_[i].against.size(); ++by) {
            link({i, by});
        }
    }
}

std::optional<std::size_t> Judge::find(const RecordId& id) const
{
    const auto it = std::ranges::lower_bound(rows_, id, {}, [](const Row& r) -> const RecordId& { return *r.id; });
    if (it == rows_.end() || *it->id != id) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(std::distance(rows_.begin(), it));
}

std::optional<std::size_t> Judge::find_alive(const RecordId& id) const
{
    const auto at = find(id);
    return at && rows_[*at].alive() ? at : std::nullopt;
}

/// The delete ``deleted`` as it counts against ``record``; null when it does
/// not.
Judge::Against* Judge::against(std::size_t record, const FileId& deleted)
{
    auto& all = rows_[record].against;
    const auto id_of = [](const Against& a) -> const FileId& { return *a.counting.id; };
    const auto it = std::ranges::lower_bound(all, deleted, {}, id_of);
    return it == all.end() || id_of(*it) != deleted ? nullptr : &*it;
}

/// Has the records that bring ``taken`` back along with them know of it.
void Judge::link(const Taken& taken)
{
    const auto& id = *rows_[taken.record].id;
    auto& mine = rows_[taken.record].against[taken.by];
    const auto& deleted = *mine.counting.id;
    for (const auto& [field, owner] : mine.ties(id).owners) {
        if (const auto at = find(owner)) {
            if (auto* its = against(*at, deleted)) {
                its->owned.push_back(taken);
            }
        }
    }
    for (const auto& named : named_in_key(id)) {
        const auto at = find(named.id);
        if (!at || !rows_[*at].state->deleted_by.contains(deleted)) {
            continue;
        }
        // One the delete does not count against (it was added again) is never
        // rescued from it, and the entry then waits for good.
        ++mine.waits_for;
        if (auto* its = against(*at, deleted)) {
            its->entries.push_back(taken);
        }
    }
}

void Judge::rescue(std::size_t record, Against& from)
{
    if (from.rescued || db::stays_deleted(rows_[record].id->table)) {
        return;
    }
    from.rescued = true;
    --rows_[record].kept_down_by;
    rescues_.push_back({record, static_cast<std::size_t>(&from - rows_[record].against.data())});
}

/// 1: work that no deleter who had the record knew of.
void Judge::rescue_worked_on(std::size_t record)
{
    auto& row = rows_[record];
    const bool worked_on = std::ranges::any_of(row.state->touches, [&](const auto& touch) {
        return std::ranges::none_of(row.against, [&](const Against& a) {
            return saw_some(a.seen(), row.state->first_creates) && saw(a.seen(), {touch.first, touch.second});
        });
    });
    if (row.state->exists() && worked_on) {
        for (auto& a : row.against) {
            rescue(record, a);
        }
    }
}

/// 5: the owners that ``row``, worked on, may bring back. No delete it was
/// rescued from changes which.
std::vector<Judge::OwnerBack> Judge::owners_back(const Row& row) const
{
    std::vector<OwnerBack> out;
    for (const auto& ref : db::owner_references(row.id->table)) {
        const auto kept = kept_owner_writes(state_, *row.state, std::string(ref.field));
        const auto target = [&](const FieldWrite* w) {
            return owner_in(*w) != nullptr ? find({std::string(ref.target), *owner_in(*w)}) : std::nullopt;
        };
        const auto owner = kept.empty() ? std::nullopt : target(kept.front());
        if (!owner || !rows_[*owner].state->exists()) {
            continue;
        }
        // It was moved nowhere else since.
        if (std::ranges::all_of(kept, [&](const FieldWrite* w) { return w->value == kept.front()->value; })) {
            out.push_back({.owner = *owner, .moves = kept});
        }
        // Moved into several at once, each deleted by someone who had seen it
        // there: it goes with the later move.
        if (kept.size() > 1 && std::ranges::all_of(kept, [&](const FieldWrite* w) {
                const auto at = target(w);
                return at && std::ranges::any_of(rows_[*at].against, [&](const Against& a) {
                           return saw(a.seen(), w->by.file);
                       });
            })) {
            out.push_back({.owner = *owner, .moves = {kept.front()}});
        }
    }
    return out;
}

/// 5: ``back``, rescued by 1 or this, brings back what it is worked on in: from
/// the delete that took both, when its deleter knew it there, and from every
/// delete that knew of none of its moves there. Someone who knew and deleted
/// the owner after all gets the delete.
void Judge::bring_back_owners(const Taken& back)
{
    auto& row = rows_[back.record];
    const auto& via = row.against[back.by];
    if (!row.owners_back) {
        row.owners_back = owners_back(row);
    }
    for (auto& back_with : *row.owners_back) {
        const auto saw_move = [](const Against& a) {
            return [&a](const FieldWrite* move) { return saw(a.seen(), move->by.file); };
        };
        auto* its = against(back_with.owner, *via.counting.id);
        if (its == nullptr || !std::ranges::all_of(back_with.moves, saw_move(via))) {
            continue;
        }
        rescue(back_with.owner, *its);
        if (std::exchange(back_with.from_all, true)) {
            continue;
        }
        for (auto& a : rows_[back_with.owner].against) {
            if (std::ranges::none_of(back_with.moves, saw_move(a))) {
                rescue(back_with.owner, a);
            }
        }
    }
}

/// 2 and 4: what comes back from a delete with ``back``.
void Judge::bring_back_with_its_delete(const Taken& back)
{
    const auto& from = rows_[back.record].against[back.by];
    for (const auto& owned : from.owned) {
        rescue(owned.record, rows_[owned.record].against[owned.by]);
    }
    for (const auto& entry : from.entries) {
        auto& its = rows_[entry.record].against[entry.by];
        if (--its.waits_for == 0) {
            rescue(entry.record, its);
        }
    }
}

/// 3: what ``record``, which is alive, names.
void Judge::bring_back_named(std::size_t record)
{
    const auto& row = rows_[record];
    for (const auto& a : row.against) {
        for (const auto& name : a.ties(*row.id).names) {
            if (const auto at = find(name)) {
                if (auto* its = against(*at, *a.counting.id)) {
                    rescue(*at, *its);
                }
            }
        }
    }
    for (const auto& named : named_in_key(*row.id)) {
        const auto at = named.owner ? std::nullopt : find(named.id);
        if (!at) {
            continue;
        }
        for (auto& its : rows_[*at].against) {
            if (std::ranges::any_of(row.state->touches, [&](const auto& touch) {
                    return !saw(its.seen(), {touch.first, touch.second});
                })) {
                rescue(*at, its);
            }
        }
    }
}

void Judge::read_owners(Row& row) const
{
    for (const auto& ref : db::owner_references(row.id->table)) {
        const std::string field(ref.field);
        const auto kept = kept_owner_writes(state_, *row.state, field);
        const auto alive = std::ranges::find_if(kept, [&](const FieldWrite* w) {
            const auto* key = owner_in(*w);
            return key == nullptr || find_alive({std::string(ref.target), *key});
        });
        auto& owner = row.view.owners[field];
        if (!kept.empty()) {
            const auto* key = owner_in(alive != kept.end() ? **alive : *kept.front());
            owner = key != nullptr ? std::optional(*key) : std::nullopt;
        }
    }
}

/// Cuts each circle the folders of one table make by their ``parent``.
void Judge::cut_circles(const db::SyncReference& parent)
{
    const std::string field(parent.field);
    const auto parent_of = [&](std::size_t folder) {
        const auto& key = rows_[folder].view.owners.at(field);
        return key ? find_alive({std::string(parent.table), *key}) : std::nullopt;
    };
    // The walk up that came by each folder; 0 for none yet.
    std::vector<std::size_t> walks(rows_.size());
    std::size_t walk = 0;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].id->table != parent.table || !rows_[i].alive() || walks[i] != 0) {
            continue;
        }
        ++walk;
        std::optional<std::size_t> at = i;
        while (at && walks[*at] == 0) {
            walks[*at] = walk;
            at = parent_of(*at);
        }
        if (!at || walks[*at] != walk) {
            continue;
        }
        // Round the circle from here; the rows are in the order of their uids.
        auto smallest = *at;
        for (auto next = parent_of(*at); next && *next != *at; next = parent_of(*next)) {
            smallest = std::min(smallest, *next);
        }
        auto& cut = rows_[smallest].view;
        cut.cut_from = std::exchange(cut.owners.at(field), std::nullopt);
    }
}

/// Shows each record that is alive once all it is shown with is.
void Judge::show()
{
    // For each record, those shown only with it, and how many it waits for.
    std::vector<std::vector<std::size_t>> shown_with(rows_.size());
    std::vector<std::size_t> waits_for(rows_.size());
    std::vector<std::size_t> shown;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const auto& row = rows_[i];
        if (!row.alive()) {
            continue;
        }
        const auto needs = [&](const RecordId& id) {
            ++waits_for[i];
            if (const auto at = find_alive(id)) {
                shown_with[*at].push_back(i);
            }
        };
        for (const auto& ref : db::owner_references(row.id->table)) {
            if (const auto& owner = row.view.owners.at(std::string(ref.field))) {
                needs({std::string(ref.target), *owner});
            } else if (ref.required) {
                ++waits_for[i];  // for a write of it
            }
        }
        for (const auto& named : named_in_key(*row.id)) {
            if (!named.owner) {
                needs(named.id);
            }
        }
        if (waits_for[i] == 0) {
            shown.push_back(i);
        }
    }
    while (!shown.empty()) {
        const auto at = shown.back();
        shown.pop_back();
        rows_[at].view.shown = true;
        for (const auto i : shown_with[at]) {
            if (--waits_for[i] == 0) {
                shown.push_back(i);
            }
        }
    }
}

StateView Judge::view()
{
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        rescue_worked_on(i);
    }
    // Only what work rescued brings its owners back, so all of that is found
    // before anything comes back by a tie.
    for (std::size_t i = 0; i < rescues_.size(); ++i) {
        bring_back_owners(Taken(rescues_[i]));
    }
    // An entry no delete counts against brings back its file all the same.
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].against.empty() && rows_[i].alive()) {
            bring_back_named(i);
        }
    }
    std::vector<bool> brought_back(rows_.size());
    for (std::size_t i = 0; i < rescues_.size(); ++i) {
        const auto back = rescues_[i];
        bring_back_with_its_delete(back);
        if (rows_[back.record].alive() && !brought_back[back.record]) {
            brought_back[back.record] = true;
            bring_back_named(back.record);
        }
    }

    for (auto& row : rows_) {
        read_owners(row);
    }
    for (const auto& ref : db::k_sync_references) {
        if (ref.owner && ref.table == ref.target) {
            cut_circles(ref);
        }
    }
    show();

    StateView out;
    for (auto& row : rows_) {
        row.view.alive = row.alive();
        for (const auto& a : row.against) {
            if (a.rescued) {
                out.rescued[*a.counting.id].insert(*row.id);
            }
        }
        out.records.emplace_hint(out.records.end(), *row.id, std::move(row.view));
    }
    return out;
}

}  // namespace

std::vector<NamedInKey> named_in_key(const RecordId& entry)
{
    std::vector<NamedInKey> out;
    if (!db::is_entry(entry.table)) {
        return out;
    }
    const auto add = [&](std::string_view column, std::string_view target, bool owner) {
        if (const auto key = db::key_column_value(entry.table, entry.key, column); !key.empty()) {
            out.push_back({{std::string(target), std::string(key)}, owner});
        }
    };
    for (const auto& owner : db::owner_references(entry.table)) {
        add(owner.field, owner.target, true);
    }
    for (const auto& name : db::k_sync_key_names) {
        if (name.table == entry.table) {
            add(name.column, name.target, false);
        }
    }
    return out;
}

bool StateView::shows(const RecordId& id) const
{
    const auto it = records.find(id);
    return it != records.end() && it->second.shown;
}

StateView view_of(const ReplicatedState& state)
{
    return Judge(state).view();
}

std::vector<const FieldWrite*> kept_owner_writes(const ReplicatedState& state, const RecordState& record,
                                                 const std::string& field)
{
    std::vector<const FieldWrite*> out;
    const auto it = record.owners.find(field);
    if (it == record.owners.end()) {
        return out;
    }
    const auto& writes = it->second;
    for (const auto& [machine, write] : writes) {
        const bool seen = std::ranges::any_of(writes, [&](const auto& other) {
            return other.first != machine && saw(state.contexts.at(other.second.by.file), write.by.file);
        });
        if (!seen) {
            out.push_back(&write);
        }
    }
    std::ranges::sort(out, std::greater{}, &FieldWrite::by);
    return out;
}

std::vector<std::string> read_words(const WordList& list)
{
    std::vector<std::string> present;
    for (const auto& [word, marks] : list.words) {
        if (marks.present()) {
            present.push_back(word);
        }
    }
    // ``present`` is in the order of its bytes, as the map is.
    if (list.order) {
        auto ordered = list.order->words;
        std::ranges::sort(ordered);
        if (ordered == present) {
            return list.order->words;
        }
    }
    return present;
}

namespace {

/// The references inside the JSON of ``field`` of record ``id``.
auto references_in(const RecordId& id, std::string_view field)
{
    return db::k_sync_references | std::views::filter([&id, field](const db::SyncReference& ref) {
               if (ref.table != id.table || ref.in == db::RefIn::Column) {
                   return false;
               }
               return ref.in == db::RefIn::Setting ? field == "value" && ref.field == id.key
                                                   : ref.field.substr(0, ref.field.find('.')) == field;
           });
}

/// The member of a JSON column's object ``ref`` is in, or the list it is in.
std::string member_of(const db::SyncReference& ref)
{
    const auto path = ref.field.substr(ref.field.find('.') + 1);
    return std::string(path.substr(0, path.find('.')));
}

/// The JSON ``value``, a column's, holds as text; nullopt for what is not JSON.
std::optional<json> parsed(const json& value)
{
    const auto* text = value.get_ptr<const std::string*>();
    return text != nullptr ? seventhslide::json::parse_limited(*text, seventhslide::json::k_max_depth) : std::nullopt;
}

/// The record ``key`` names by ``ref``; nullopt for what is no key.
std::optional<RecordId> named_by(const db::SyncReference& ref, const json& key)
{
    const auto* name = key.get_ptr<const std::string*>();
    return name != nullptr ? std::optional(RecordId{std::string(ref.target), *name}) : std::nullopt;
}

/// The record ``entry`` of a list names by ``ref`` (``RefIn::JsonMembers``);
/// nullopt for one that names none.
std::optional<RecordId> named_by_entry(const db::SyncReference& ref, const json& entry)
{
    const std::string member(ref.field.substr(ref.field.rfind('.') + 1));
    return entry.is_object() && entry.contains(member) ? named_by(ref, entry.at(member)) : std::nullopt;
}

}  // namespace

json without_names(const RecordId& id, std::string_view field, const json& value, const NamePredicate& keep)
{
    auto references = references_in(id, field);
    if (references.empty()) {
        return value;
    }
    auto held = parsed(value);
    if (!held) {
        return value;
    }
    bool changed = false;
    for (const auto& ref : references) {
        const auto kept = [&keep](const std::optional<RecordId>& named) { return !named || keep(*named); };
        if (ref.in == db::RefIn::Setting) {
            if (!kept(named_by(ref, *held))) {
                return json(nullptr).dump();
            }
            continue;
        }
        const auto it = held->is_object() ? held->find(member_of(ref)) : held->end();
        if (it == held->end()) {
            continue;
        }
        if (it->is_object() && ref.in == db::RefIn::JsonKeys) {
            for (auto entry = it->begin(); entry != it->end();) {
                if (kept(named_by(ref, entry.key()))) {
                    ++entry;
                } else {
                    entry = it->erase(entry);
                    changed = true;
                }
            }
        } else if (it->is_array() && ref.in == db::RefIn::JsonMembers) {
            json left = json::array();
            std::ranges::copy_if(*it, std::back_inserter(left),
                                 [&](const json& entry) { return kept(named_by_entry(ref, entry)); });
            changed = changed || left.size() != it->size() || left.empty();
            if (left.empty()) {
                held->erase(it);
            } else {
                *it = std::move(left);
            }
        }
    }
    return changed ? json(held->dump()) : value;
}

json with_names(const RecordId& id, std::string_view field, const json& value, const json& from,
                const NamePredicate& put)
{
    auto references = references_in(id, field);
    if (references.empty()) {
        return value;
    }
    auto held = parsed(value);
    const auto had = parsed(from);
    if (!held || !had) {
        return value;
    }
    bool changed = false;
    for (const auto& ref : references) {
        const auto back = [&put](const std::optional<RecordId>& named) { return named && put(*named); };
        const auto member = member_of(ref);
        const auto old = had->is_object() ? had->find(member) : had->end();
        if (!held->is_object() || old == had->end()) {
            continue;
        }
        if (ref.in == db::RefIn::JsonKeys && old->is_object()) {
            for (const auto& [key, what] : old->items()) {
                if (!back(named_by(ref, key))) {
                    continue;
                }
                auto& now = (*held)[member];
                if (now.is_null() || (now.is_object() && !now.contains(key))) {
                    now[key] = what;
                    changed = true;
                }
            }
        } else if (ref.in == db::RefIn::JsonMembers && old->is_array()) {
            const auto here = held->find(member);
            json now = here != held->end() && !here->is_null() ? *here : json::array();
            if (!now.is_array()) {
                continue;
            }
            // Where each entry is, the last first.
            std::map<json, std::vector<std::size_t>> places;
            for (auto i = now.size(); i > 0; --i) {
                places[now[i - 1]].push_back(i - 1);
            }
            // What is put back before each entry, and at the end.
            std::map<std::size_t, json::array_t> before;
            std::size_t next = 0;
            for (const auto& entry : *old) {
                if (const auto at = places.find(entry); at != places.end() && !at->second.empty()) {
                    next = at->second.back() + 1;
                    at->second.pop_back();
                } else if (back(named_by_entry(ref, entry))) {
                    before[next].push_back(entry);
                }
            }
            if (!before.empty()) {
                json all = json::array();
                for (std::size_t i = 0; i <= now.size(); ++i) {
                    if (const auto put_here = before.find(i); put_here != before.end()) {
                        std::ranges::move(put_here->second, std::back_inserter(all));
                    }
                    if (i < now.size()) {
                        all.push_back(std::move(now[i]));
                    }
                }
                (*held)[member] = std::move(all);
                changed = true;
            }
        }
    }
    return changed ? json(held->dump()) : value;
}

std::set<NameInPlace> names_in_json(const RecordId& id, std::string_view field, const json& value)
{
    std::set<NameInPlace> out;
    auto references = references_in(id, field);
    if (references.empty()) {
        return out;
    }
    const auto held = parsed(value);
    if (!held) {
        return out;
    }
    for (const auto& ref : references) {
        const auto add = [&](std::optional<RecordId> named) {
            if (named) {
                out.emplace(ref.field, std::move(*named));
            }
        };
        if (ref.in == db::RefIn::Setting) {
            add(named_by(ref, *held));
            continue;
        }
        const auto it = held->is_object() ? held->find(member_of(ref)) : held->end();
        if (it == held->end()) {
            continue;
        }
        if (ref.in == db::RefIn::JsonKeys) {
            if (it->is_object()) {
                for (const auto& entry : it->items()) {
                    add(named_by(ref, entry.key()));
                }
            }
        } else if (ref.in == db::RefIn::JsonMembers && it->is_array()) {
            for (const auto& entry : *it) {
                add(named_by_entry(ref, entry));
            }
        }
    }
    return out;
}

bool names_are_keys(const RecordId& id, std::string_view field, const json& value, const NamePredicate& is_key)
{
    auto references = references_in(id, field);
    const auto held = references.empty() ? std::nullopt : parsed(value);
    if (!held) {
        return true;
    }
    return std::ranges::all_of(references, [&](const db::SyncReference& ref) {
        const auto good = [&](const json& key) {
            const auto named = named_by(ref, key);
            return named && is_key(*named);
        };
        if (ref.in == db::RefIn::Setting) {
            return held->is_null() || good(*held);
        }
        const auto it = held->is_object() ? held->find(member_of(ref)) : held->end();
        if (it == held->end()) {
            return true;
        }
        if (ref.in == db::RefIn::JsonKeys) {
            return !it->is_object()
                   || std::ranges::all_of(it->items(), [&](const auto& entry) { return good(entry.key()); });
        }
        const std::string member(ref.field.substr(ref.field.rfind('.') + 1));
        return !it->is_array() || std::ranges::all_of(*it, [&](const json& entry) {
            return !entry.is_object() || !entry.contains(member) || good(entry.at(member));
        });
    });
}

std::optional<json> read_field(const ReplicatedState& state, const StateView& view, const RecordId& id,
                               const std::string& field)
{
    if (const auto* ref = db::column_reference(id.table, field); ref != nullptr && ref->owner) {
        if (!state.records.at(id).owners.contains(field)) {
            return std::nullopt;
        }
        const auto& owner = view.records.at(id).owners.at(field);
        return owner ? json(*owner) : json(nullptr);
    }
    const auto values = state.values.find(id);
    if (values == state.values.end()) {
        throw std::logic_error("A record is read whose values were not: " + id.table + " " + id.key);
    }
    if (db::is_word_list(id.table, field)) {
        const auto list = values->second.words.find(field);
        return list == values->second.words.end() ? std::nullopt
                                                  : std::optional<json>(json(read_words(list->second)).dump());
    }
    const auto write = values->second.fields.find(field);
    if (write == values->second.fields.end()) {
        return std::nullopt;
    }
    return without_names(id, field, write->second.value, [&](const RecordId& named) { return view.shows(named); });
}

void drop_values_past_rescue(ReplicatedState& state)
{
    for (const auto table : db::k_sync_names_nothing) {
        for (auto it = state.records.lower_bound({std::string(table), {}});
             it != state.records.end() && it->first.table == table; ++it) {
            const auto values = state.values.find(it->first);
            if (values != state.values.end() && !counting_deletes(state, it->first, it->second).empty()) {
                values->second = {};
            }
        }
    }
}

}  // namespace seventhslide::sync
