#include "seventhslide/sync/capture.hpp"

#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/sync/file_bytes.hpp"
#include "seventhslide/sync/projection.hpp"
#include "seventhslide/sync/record_json.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

namespace seventhslide::sync {

using nlohmann::json;

namespace {

/// Every reference a value holds, without a choice.
bool any_name(const RecordId& /*named*/)
{
    return true;
}

class Capture {
public:
    Capture(const ReplicatedState& state, const StateView& view, RowsRead& rows, const FileId& file,
            std::int64_t counter, const LoadContexts& load_contexts)
        : state_(state)
        , before_(view)
        , rows_(rows)
        , load_contexts_(load_contexts)
        , view_(view)
    {
        changes_.file = file;
        changes_.last = file.sequence;
        changes_.counter = counter;
        changes_.seen = state.absorbed;
        changes_.seen.erase(file.machine);
    }

    std::optional<FileChanges> run()
    {
        find_deleted();
        for (auto& [id, row] : rows_.records) {
            if (row) {
                compare(id, *row);
            }
        }
        touch_owners_of_deleted();
        write_cuts();
        forget_touches_said();
        for (const auto& path : new_files_) {
            changes_.media.push_back({path, 0, {}, std::nullopt});
        }
        if (changes_.records.empty() && !changes_.deleted) {
            return std::nullopt;
        }
        return std::move(changes_);
    }

private:
    [[nodiscard]] const json* row_of(const RecordId& id) const;
    [[nodiscard]] std::vector<RecordId> owners_of(const RecordId& id) const;
    [[nodiscard]] std::vector<RecordId> owners_written(const RecordId& id) const;
    [[nodiscard]] std::vector<RecordId> owners_now(const RecordId& id) const;

    void find_deleted();
    [[nodiscard]] Ties ties_of(const RecordId& id) const;

    void compare(const RecordId& id, json& row);
    void create(const RecordId& id, json& row);
    void write(const RecordId& id, const std::string& field, const json& now, const json& was);
    void write_words(const RecordId& id, const std::string& field, const std::vector<std::string>& now,
                     const std::vector<std::string>& was);
    void create_words(const RecordId& id, const std::string& field, const std::vector<std::string>& now);
    [[nodiscard]] json with_hidden(const RecordId& id, const std::string& field, const json& value) const;

    void touch(const RecordId& id) { changes_.records[id].touched = true; }
    void touch_above(const RecordId& id);
    void use(const RecordId& id);
    void use_named(const RecordId& id, const std::string& field, const json& now, const json& was);
    [[nodiscard]] std::set<RecordId> files_named(const RecordId& id, const std::string& field, const json& value,
                                                 const NamePredicate& is_file) const;
    void touch_owners_of_deleted();

    void write_cuts();
    [[nodiscard]] bool at_top_for_a_cut(const RecordId& id, const RecordView& record) const;
    [[nodiscard]] bool goes_round(const RecordId& folder, const RecordId& parent) const;
    [[nodiscard]] StateView view_after() const;
    void forget_touches_said();

    const ReplicatedState& state_;
    /// What the rows were written as.
    const StateView& before_;
    RowsRead& rows_;
    const LoadContexts& load_contexts_;
    /// That, less what was deleted.
    StateView view_;
    std::set<RecordId> deleted_;
    /// Records whose owners, up to the top, are touched.
    std::set<RecordId> touched_above_;
    /// The media files that records own and did not.
    std::set<std::string> new_files_;
    FileChanges changes_;
};

/// The row of ``id``, when it was read.
const json* Capture::row_of(const RecordId& id) const
{
    const auto it = rows_.records.find(id);
    return it != rows_.records.end() && it->second ? &*it->second : nullptr;
}

/// The records ``id`` is in, as the state has it.
std::vector<RecordId> Capture::owners_of(const RecordId& id) const
{
    std::vector<RecordId> out;
    const auto record = before_.records.find(id);
    for (const auto& ref : db::owner_references(id.table)) {
        if (record == before_.records.end()) {
            break;
        }
        if (const auto& owner = record->second.owners.at(std::string(ref.field))) {
            out.push_back({std::string(ref.target), *owner});
        }
    }
    return out;
}

/// The records ``id``'s row was written in.
std::vector<RecordId> Capture::owners_written(const RecordId& id) const
{
    const auto placed = rows_.placed.find(id);
    if (placed == rows_.placed.end()) {
        return owners_of(id);
    }
    std::vector<RecordId> out;
    for (const auto& ref : db::owner_references(id.table)) {
        const auto written = placed->second.find(std::string(ref.field));
        const auto& owner = written != placed->second.end()
                                ? written->second
                                : before_.records.at(id).owners.at(std::string(ref.field));
        if (owner) {
            out.push_back({std::string(ref.target), *owner});
        }
    }
    return out;
}

/// The records ``id`` is in, as its user has it.
std::vector<RecordId> Capture::owners_now(const RecordId& id) const
{
    const auto* row = row_of(id);
    if (row == nullptr) {
        return owners_written(id);
    }
    std::vector<RecordId> out;
    for (const auto& ref : db::owner_references(id.table)) {
        if (const auto key = db::key_column_value(id.table, id.key, ref.field); !key.empty()) {
            out.push_back({std::string(ref.target), std::string(key)});
        } else if (const auto& owner = row->at(std::string(ref.field)); owner.is_string()) {
            out.push_back({std::string(ref.target), owner.get<std::string>()});
        }
    }
    return out;
}

/// What went: each record shown with no row, and every one with no row that
/// the state has in one of those. One that has its row was moved out first.
void Capture::find_deleted()
{
    std::map<RecordId, std::vector<RecordId>> held;
    std::vector<RecordId> found;
    for (const auto& [id, row] : rows_.records) {
        if (row || !before_.records.contains(id)) {
            continue;
        }
        if (before_.shows(id)) {
            found.push_back(id);
        }
        for (auto& owner : owners_of(id)) {
            held[std::move(owner)].push_back(id);
        }
    }
    while (!found.empty()) {
        const auto id = std::move(found.back());
        found.pop_back();
        if (!deleted_.insert(id).second) {
            continue;
        }
        view_.records.at(id).shown = false;
        if (const auto in_it = held.find(id); in_it != held.end()) {
            found.insert(found.end(), in_it->second.begin(), in_it->second.end());
        }
    }
    if (deleted_.empty()) {
        return;
    }
    changes_.deleted = DeletedRecords{.first = changes_.file, .seen = changes_.seen, .records = {}};
    for (const auto& id : deleted_) {
        changes_.deleted->records.emplace(id, ties_of(id));
    }
}

/// What ``id`` was tied to, as the state has it, shown or not.
Ties Capture::ties_of(const RecordId& id) const
{
    Ties out;
    for (const auto& ref : db::owner_references(id.table)) {
        const std::string field(ref.field);
        if (const auto& owner = before_.records.at(id).owners.at(field)) {
            out.owners[field] = {std::string(ref.target), *owner};
        }
    }
    const auto known = [this](const RecordId& named) { return state_.records.contains(named); };
    for (const auto& [field, write] : state_.values.at(id).fields) {
        for (auto& [place, named] : names_in_json(id, field, write.value)) {
            out.names.insert(named);
        }
        out.names.merge(files_named(id, field, write.value, known));
    }
    for (auto& named : named_in_key(id)) {
        if (!named.owner) {
            out.names.insert(std::move(named.id));
        }
    }
    return out;
}

void Capture::compare(const RecordId& id, json& row)
{
    if (!view_.shows(id) && !rows_.placed.contains(id) && !rows_.hidden_by_own.contains(id)) {
        create(id, row);
        return;
    }
    const auto written = written_as(state_, view_, rows_.placed, id, rows_.defaults.at(id.table));
    bool changed = false;
    for (const auto& [field, was] : written.items()) {
        const auto& now = row.at(field);
        if (same_value(id, field, now, was)) {
            continue;
        }
        write(id, field, now, was);
        changed = true;
    }
    if (changed) {
        touch_above(id);
        const auto files = db::files_owned(id.table, id.key, row);
        const auto before = db::files_owned(id.table, id.key, written);
        std::ranges::set_difference(files, before, std::inserter(new_files_, new_files_.end()));
    }
}

void Capture::create(const RecordId& id, json& row)
{
    changes_.records[id].created = true;
    for (auto it = row.begin(); it != row.end(); ++it) {
        const auto& field = it.key();
        auto& now = it.value();
        if (db::is_part_of(field, id.table)) {
            changes_.records[id].fields[field].value = std::move(now);
        } else if (db::is_word_list(id.table, field)) {
            create_words(id, field, words_in(now));
        } else {
            write(id, field, now, nullptr);
        }
    }
    for (const auto& named : named_in_key(id)) {
        if (!named.owner) {
            use(named.id);
        }
    }
    touch_above(id);
    const auto files = db::files_owned(id.table, id.key, row);
    new_files_.insert(files.begin(), files.end());
}

/// ``id``'s ``field`` now holds ``now``, and is shown as ``was``.
void Capture::write(const RecordId& id, const std::string& field, const json& now, const json& was)
{
    if (db::is_word_list(id.table, field)) {
        write_words(id, field, words_in(now), words_in(was));
        return;
    }
    changes_.records[id].fields[field] = {db::is_json_column(id.table, field) ? with_hidden(id, field, now) : now};
    use_named(id, field, now, was);
}

void Capture::write_words(const RecordId& id, const std::string& field, const std::vector<std::string>& now,
                          const std::vector<std::string>& was)
{
    if (now == was) {
        return;
    }
    const std::set<std::string_view> words_now(now.begin(), now.end());
    const std::set<std::string_view> words_before(was.begin(), was.end());
    auto& change = changes_.records[id].words[field];
    for (const auto& word : now) {
        if (!words_before.contains(word)) {
            change.added.insert(word);
        }
    }
    for (const auto& word : was) {
        if (!words_now.contains(word)) {
            change.removed[word] = state_.values.at(id).words.at(field).words.at(word).added;
        }
    }
    change.order = now;
}

/// ``now``, a new record's words. The state may still have some of a record
/// that was here before.
void Capture::create_words(const RecordId& id, const std::string& field, const std::vector<std::string>& now)
{
    const auto known = state_.records.contains(id) ? read_field(state_, view_, id, field) : std::nullopt;
    write_words(id, field, now, words_in(known.value_or(nullptr)));
    if (!now.empty()) {
        auto& change = changes_.records[id].words[field];
        change.added.insert(now.begin(), now.end());
        change.order = now;
    }
}

/// ``value``, a JSON column's, with the references the state has there that
/// are not shown.
json Capture::with_hidden(const RecordId& id, const std::string& field, const json& value) const
{
    const auto written = without_names(id, field, value, any_name);
    const auto values = state_.values.find(id);
    if (values == state_.values.end()) {
        return written;
    }
    const auto kept = values->second.fields.find(field);
    return kept == values->second.fields.end()
               ? written
               : with_names(id, field, written, kept->second.value,
                            [this](const RecordId& named) { return !view_.shows(named); });
}

/// Touches the records ``id`` is in, up to the top.
void Capture::touch_above(const RecordId& id)
{
    std::vector<RecordId> under{id};
    while (!under.empty()) {
        const auto at = std::move(under.back());
        under.pop_back();
        if (!touched_above_.insert(at).second) {
            continue;
        }
        for (auto& owner : owners_now(at)) {
            touch(owner);
            under.push_back(std::move(owner));
        }
    }
}

void Capture::use(const RecordId& id)
{
    touch(id);
    touch_above(id);
}

/// Uses what ``now`` names in ``field`` of ``id`` and ``was`` does not: each
/// reference judged where it is, and the media files shown.
void Capture::use_named(const RecordId& id, const std::string& field, const json& now, const json& was)
{
    const auto old_names = names_in_json(id, field, was);
    for (const auto& name : names_in_json(id, field, now)) {
        if (!old_names.contains(name)) {
            use(name.second);
        }
    }
    const auto shown = [this](const RecordId& file) { return view_.shows(file); };
    const auto old_files = files_named(id, field, was, shown);
    for (const auto& file : files_named(id, field, now, shown)) {
        if (!old_files.contains(file)) {
            use(file);
        }
    }
}

/// The media files ``field`` of ``id`` names, holding ``value``, that
/// ``is_file`` says are.
std::set<RecordId> Capture::files_named(const RecordId& id, const std::string& field, const json& value,
                                        const NamePredicate& is_file) const
{
    std::set<RecordId> out;
    if (!db::names_files(id.table, field)) {
        return out;
    }
    for (const auto& name : db::names_in(id.table, id.key, json{{field, value}})) {
        for (const auto& files : db::k_sync_files) {
            RecordId file{std::string(files.table), name};
            if (files.in == db::FileIn::Key && is_file(file)) {
                out.insert(std::move(file));
            }
        }
    }
    return out;
}

/// The file that ``entry``'s key names; nullopt for one of no file, and for a
/// record that is no entry.
std::optional<RecordId> file_of(const RecordId& entry)
{
    for (auto& named : named_in_key(entry)) {
        if (!named.owner) {
            return std::move(named.id);
        }
    }
    return std::nullopt;
}

/// Taking a record out of what it was in is work on that, up to the top. A
/// file filed elsewhere is not taken out: its entry there says it moved.
void Capture::touch_owners_of_deleted()
{
    std::set<RecordId> filed;
    if (!deleted_.empty()) {
        for (const auto& [id, change] : changes_.records) {
            if (auto file = change.created ? file_of(id) : std::nullopt) {
                filed.insert(std::move(*file));
            }
        }
    }
    std::vector<RecordId> above;
    const auto add_owners = [&](const RecordId& id) {
        std::ranges::move(owners_written(id), std::back_inserter(above));
    };
    for (const auto& id : deleted_) {
        const auto file = file_of(id);
        if (before_.shows(id) && !(file && filed.contains(*file))) {
            add_owners(id);
        }
    }
    std::set<RecordId> seen;
    while (!above.empty()) {
        const auto id = std::move(above.back());
        above.pop_back();
        if (seen.insert(id).second) {
            if (!deleted_.contains(id)) {
                touch(id);
            }
            add_owners(id);
        }
    }
}

/// Whether ``folder``, whose parent the state has as ``parent``, would be in a
/// circle there as its user has the rows.
bool Capture::goes_round(const RecordId& folder, const RecordId& parent) const
{
    std::set<RecordId> above;
    for (std::optional<RecordId> at = parent; at && above.insert(*at).second;) {
        if (*at == folder) {
            return true;
        }
        const auto owners = owners_now(*at);
        const auto next = std::ranges::find(owners, folder.table, &RecordId::table);
        at = next != owners.end() ? std::optional(*next) : std::nullopt;
    }
    return false;
}

/// Whether ``id``, a folder shown, is at the top, where its user left it, only
/// because a circle was cut there: one of the state's, or one that the rows as
/// they were written would have had, and that its user opened since.
bool Capture::at_top_for_a_cut(const RecordId& id, const RecordView& record) const
{
    const std::string field(db::parent_reference(id.table)->field);
    if (const auto* row = row_of(id); row != nullptr && !row->at(field).is_null()) {
        return false;
    }
    if (record.cut_from) {
        return true;
    }
    const auto placed = rows_.placed.find(id);
    const auto& parent = record.owners.at(field);
    return placed != rows_.placed.end() && placed->second.contains(field) && !placed->second.at(field) && parent
           && !goes_round(id, {id.table, *parent});
}

/// A folder at the top only because a circle was cut there stays there when
/// its user opens the circle: its parent is written as none, once this
/// capture would show it elsewhere.
void Capture::write_cuts()
{
    if (changes_.records.empty() && !changes_.deleted) {
        return;
    }
    std::vector<RecordId> cut;
    for (const auto& [id, record] : view_.records) {
        if (record.shown && (record.cut_from || rows_.placed.contains(id)) && at_top_for_a_cut(id, record)) {
            cut.push_back(id);
        }
    }
    for (bool wrote = !cut.empty(); wrote;) {
        wrote = false;
        const auto after = view_after();
        std::erase_if(cut, [&](const RecordId& id) {
            const std::string field(db::parent_reference(id.table)->field);
            if (after.shows(id) && !after.records.at(id).owners.at(field)) {
                return false;
            }
            changes_.records[id].fields[field] = {nullptr, true};
            wrote = true;
            return true;
        });
    }
}

/// What the state would show with the changes so far.
StateView Capture::view_after() const
{
    // Values decide nothing of it.
    ReplicatedState after;
    after.absorbed = state_.absorbed;
    after.contexts = state_.contexts;
    after.records = state_.records;
    after.deletes = state_.deletes;
    auto changes = changes_of(changes_);
    changes.values.clear();
    join(after, changes);
    std::set<RecordId> changed;
    for (const auto& [id, record] : changes.records) {
        changed.insert(id);
    }
    load_contexts_(after, changed);
    return view_of(after);
}

/// A change says of itself that it touches its record.
void Capture::forget_touches_said()
{
    for (auto& [id, change] : changes_.records) {
        change.touched = change.touched && !change.created && change.words.empty()
                         && std::ranges::all_of(change.fields, [](const auto& field) { return field.second.cut; });
    }
}

/// The room a file has besides its entries: more than its label takes, with the
/// counts of ``k_most_computers``.
constexpr std::int64_t k_room_beside_entries = 3LL * 1024 * 1024;
// A record as large as may be sent has a file it fits in alone.
static_assert(static_cast<std::int64_t>(db::k_largest_record + db::k_record_allowance) + k_room_beside_entries
              <= k_largest_store_file);

}  // namespace

std::optional<FileChanges> capture(const ReplicatedState& state, const StateView& view, RowsRead& rows,
                                   const FileId& file, std::int64_t counter, const LoadContexts& load_contexts)
{
    return Capture(state, view, rows, file, counter, load_contexts).run();
}

std::vector<FileChanges> split(FileChanges changes, std::size_t bytes)
{
    std::vector<FileChanges> out;
    std::size_t held = 0;
    // The file that has room for an entry of ``size``.
    const auto file_for = [&](std::size_t size) -> FileChanges& {
        const auto with_comma = size + 1;
        if (out.empty() || held + with_comma > bytes) {
            const auto after = static_cast<std::int64_t>(out.size());
            out.push_back({.file = {changes.file.machine, changes.file.sequence + after},
                           .counter = changes.counter + after,
                           .seen = changes.seen});
            held = 0;
        }
        held += with_comma;
        return out.back();
    };
    if (changes.deleted) {
        int parts = 0;
        for (auto& [id, ties] : changes.deleted->records) {
            auto& deleted = file_for(entry_size(id, ties)).deleted;
            if (!deleted) {
                deleted = DeletedRecords{.first = changes.file, .seen = changes.seen, .part = ++parts, .records = {}};
            }
            deleted->records.emplace(id, std::move(ties));
        }
        for (auto& file : out) {
            if (file.deleted) {
                file.deleted->parts = parts;
            }
        }
    }
    std::ranges::sort(changes.media, {}, &db::MediaDigest::path);
    for (auto& media : changes.media) {
        media.version.reset();
        file_for(entry_size(media)).media.push_back(std::move(media));
    }
    for (auto& [id, change] : changes.records) {
        file_for(entry_size(id, change)).records.emplace(id, std::move(change));
    }
    for (auto& file : out) {
        file.last = out.back().file.sequence;
    }
    return out;
}

}  // namespace seventhslide::sync
