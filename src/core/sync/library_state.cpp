#include "seventhslide/sync/library_state.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/sync/capture.hpp"
#include "seventhslide/sync/projection.hpp"
#include "seventhslide/sync/rows.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace seventhslide::sync {

using nlohmann::json;

namespace {

/// How often the rows are read with no lock, when another connection writes each
/// time meanwhile, before they are read with the others kept waiting.
constexpr int k_reads_unlocked = 3;

/// The fields that ``files`` say this computer's user wrote, of each record they
/// worked on; none for one deleted.
LeftRecords worked_on(const std::vector<FileChanges>& files)
{
    LeftRecords out;
    for (const auto& file : files) {
        for (const auto& [id, change] : file.records) {
            std::set<std::string> fields;
            for (const auto& [field, write] : change.fields) {
                if (!write.cut) {
                    fields.insert(field);
                }
            }
            for (const auto& [field, words] : change.words) {
                fields.insert(field);
            }
            if (change.created || !fields.empty()) {
                out[id].merge(fields);
            }
        }
        if (file.deleted) {
            for (const auto& [id, ties] : file.deleted->records) {
                out[id];
            }
        }
    }
    return out;
}

/// What ``files`` say.
ReplicatedState said_by(const std::vector<FileChanges>& files)
{
    ReplicatedState out;
    for (const auto& file : files) {
        join(out, changes_of(file));
    }
    return out;
}

bool deleted_in(const std::vector<FileChanges>& files, const RecordId& id)
{
    return std::ranges::any_of(
        files, [&id](const FileChanges& file) { return file.deleted && file.deleted->records.contains(id); });
}

}  // namespace

void LibraryState::load()
{
    state_ = storage_.load();
    view_ = view_of(state_);
    loaded_ = true;
}

const ReplicatedState& LibraryState::state()
{
    if (!loaded_) {
        load();
    }
    return state_;
}

const StateView& LibraryState::view()
{
    static_cast<void>(state());
    return view_;
}

void LibraryState::discard_unsent()
{
    db::exec(db_, QStringLiteral("INSERT OR REPLACE INTO sync_state (key, value) VALUES ('discard_unsent', '1')"), {},
             "keep that unsent work goes");
}

std::set<RecordId> LibraryState::begin(ThisComputer computer, std::vector<FileChanges> own)
{
    static_cast<void>(state());
    begun_ = false;
    computer_ = std::move(computer);
    const bool discards = db_.query_int("SELECT EXISTS (SELECT 1 FROM sync_state WHERE key = 'discard_unsent')") != 0;
    if (own.empty() && !discards) {
        begun_ = true;
        return {};
    }

    loaded_ = false;
    LeftRecords left;
    const auto together = read_then_lock([&] { left = discards ? LeftRecords() : left_since(own); });
    if (state_.absorbed.empty()) {
        // The library's first files, which compared every record. What they
        // lack, were they not stored to the end, no mark says.
        db::SyncBookkeeping(db_).mark_everything();
    }
    end_last(own);
    const auto before = view_;
    ReplicatedState folded;
    fold(said_by(own), folded);
    keep_media(folded);
    view_ = view_of(state_);
    auto written = write_projection(
        db_, storage_, state_,
        {before, view_, folded, discards ? every_record(db_, view_) : std::set<RecordId>(), left});
    if (discards) {
        db::SyncBookkeeping(db_).clear_marks();
        db_.exec("DELETE FROM sync_state WHERE key = 'discard_unsent'");
    }
    std::set<RecordId> hidden;
    db::RecordRows rows(db_);
    for (const auto& [id, fields] : left) {
        if (before.shows(id) && !view_.shows(id) && !deleted_in(own, id) && rows.holds(id.table, id.key)) {
            hidden.insert(id);
        }
    }
    together->commit();
    if (discards) {
        hidden_by_own_.clear();
    }
    hidden_by_own_.merge(hidden);
    state_.values.clear();
    loaded_ = true;
    begun_ = true;
    return written;
}

/// Calls ``read``, and begins a transaction with nothing written since. The app's
/// own writes wait only for what is done after.
std::unique_ptr<db::Transaction> LibraryState::read_then_lock(const std::function<void()>& read)
{
    // Of the database, changed by a commit on any other connection.
    const auto version = [this] { return db_.query_int64("PRAGMA data_version"); };
    for (int reads = 1;; ++reads) {
        std::int64_t read_at = 0;
        {
            const db::ReadTransaction at_once(db_);
            read_at = version();
            read();
        }
        auto together = std::make_unique<db::Transaction>(db_);
        if (version() == read_at) {
            return together;
        }
        if (reads == k_reads_unlocked) {
            read();
            return together;
        }
    }
}

/// The records worked on since the state here, that ``own`` was told from: each
/// one ``own`` works on, and each whose row is not as it was written then. The
/// work may have been before ``own`` was stored or after; the next capture
/// tells, and sends what ``own`` does not say.
LeftRecords LibraryState::left_since(const std::vector<FileChanges>& own)
{
    const auto compared = to_compare();
    storage_.load_values(state_, compared);
    const auto rows = read_rows(db_, view_, compared);
    const auto sent = worked_on(own);
    LeftRecords out;
    for (const auto& [id, row] : rows.records) {
        const auto in_own = sent.find(id);
        std::set<std::string> fields = in_own != sent.end() ? in_own->second : std::set<std::string>();
        const bool had_row = view_.shows(id) || rows.placed.contains(id);
        bool worked = in_own != sent.end() || had_row != row.has_value();
        if (row) {
            const auto was = had_row ? written_as(state_, view_, rows.placed, id, rows.defaults.at(id.table)) : json();
            for (const auto& [field, now] : row->items()) {
                if (!had_row || !same_value(id, field, now, was.at(field))) {
                    fields.insert(field);
                    worked = true;
                }
            }
        }
        if (worked) {
            out.emplace(id, std::move(fields));
        }
    }
    return out;
}

/// Ends what was sent in one go last, when its last files were not stored.
void LibraryState::end_last(std::vector<FileChanges>& own)
{
    std::vector<FileChanges> rest;
    while (!own.empty() && own.back().file.sequence < own.back().last) {
        const auto& last = own.back();
        own.push_back({.file = {last.file.machine, last.file.sequence + 1},
                       .last = last.last,
                       .counter = last.counter + 1,
                       .seen = last.seen});
        rest.push_back(own.back());
    }
    if (!rest.empty()) {
        store_files_(rest);
    }
}

/// The records whose rows may not be as they were written.
std::set<RecordId> LibraryState::to_compare()
{
    // The schema fills some rows before a trigger marks them.
    return state_.absorbed.empty() ? every_record(db_, view_) : records_to_compare(db_, view_);
}

/// The counter of this computer's next file: past all in the state, and past
/// ``counter_read`` as far as others, holding what the state holds, take it.
std::int64_t LibraryState::next_counter(std::int64_t counter_read) const
{
    const auto most = most_counter(files_counted(state_.absorbed) + 1);
    return std::max(state_.greatest_counter + 1, std::min(counter_read + 1, most));
}

/// What the rows say was done, for files from ``counter`` on.
std::optional<FileChanges> LibraryState::done_here(std::int64_t counter)
{
    const auto compared = to_compare();
    if (compared.empty()) {
        return std::nullopt;
    }
    storage_.load_values(state_, compared);
    auto rows = read_rows(db_, view_, compared);
    rows.hidden_by_own = hidden_by_own_;
    const auto& machine = computer_.machines.back();
    return capture(state_, view_, rows, {machine, count_of(state_.absorbed, machine) + 1}, counter,
                   [this](ReplicatedState& after, const std::set<RecordId>& records) {
                       storage_.load_contexts(after, records);
                   });
}

std::set<RecordId> LibraryState::take(const std::vector<FileChanges>& files, std::int64_t counter_read)
{
    if (!begun_) {
        throw std::logic_error("A sync that failed goes on");
    }
    const bool to_settle =
        db_.query_int("SELECT EXISTS (SELECT 1 FROM sync_outbox) OR EXISTS (SELECT 1 FROM sync_placed)") != 0;
    if (files.empty() && !to_settle && !state_.absorbed.empty()) {
        return {};
    }

    begun_ = false;
    loaded_ = false;
    std::optional<FileChanges> done;
    // Written though nothing of theirs is folded in: one left hidden that its
    // user changed back is in no file and goes, and where nothing is sent, what is
    // done is undone.
    auto also = hidden_by_own_;
    const auto together = read_then_lock([&] {
        if (computer_.edits) {
            done = done_here(next_counter(counter_read));
        } else {
            also = records_to_compare(db_, view_);
        }
    });
    const auto before = view_;
    ReplicatedState folded;
    if (done) {
        const auto sent = split(std::move(*done), file_bytes_);
        store_files_(sent);
        fold(said_by(sent), folded);
        view_ = view_of(state_);
    }
    if (!files.empty()) {
        fold_with_copies(files, counter_read, folded);
    }
    keep_media(folded);
    auto written = write_projection(db_, storage_, state_, {before, view_, folded, std::move(also), {}});
    db::SyncBookkeeping(db_).clear_marks();
    together->commit();
    state_.values.clear();
    hidden_by_own_.clear();
    loaded_ = true;
    begun_ = true;
    return written;
}

void LibraryState::fold(const ReplicatedState& changes, ReplicatedState& folded)
{
    storage_.fold(state_, changes);
    join(folded, changes);
}

/// Folds in ``files``, others', and a file of the copies they ask for;
/// ``view_`` is then of the state with them.
void LibraryState::fold_with_copies(const std::vector<FileChanges>& files, std::int64_t counter_read,
                                    ReplicatedState& folded)
{
    const auto changes = said_by(files);
    std::set<RecordId> kept_both;
    if (computer_.edits) {
        for (const auto& [id, record] : changes.records) {
            if (!db::copy_name_field(id.table).empty() && view_.shows(id)) {
                kept_both.insert(id);
            }
        }
    }
    storage_.load_values(state_, kept_both);
    storage_.load_contexts(state_, kept_both);
    ReplicatedState before;
    if (!kept_both.empty()) {
        before.absorbed = state_.absorbed;
        before.contexts = state_.contexts;
    }
    std::map<std::string, json> defaults;
    db::RecordRows rows(db_);
    for (const auto& id : kept_both) {
        before.records.emplace(id, state_.records.at(id));
        before.values.emplace(id, state_.values.at(id));
        defaults.try_emplace(id.table, rows.defaults(id.table));
    }
    fold(changes, folded);
    const auto shown_before = std::exchange(view_, view_of(state_));
    if (kept_both.empty()) {
        return;
    }
    auto copies = copies_of({before, shown_before}, {state_, view_}, changes, computer_, defaults);
    if (copies.empty()) {
        return;
    }
    const auto& machine = computer_.machines.back();
    FileChanges made{.file = {machine, count_of(state_.absorbed, machine) + 1},
                     .counter = next_counter(counter_read),
                     .seen = state_.absorbed,
                     .records = std::move(copies)};
    made.seen.erase(machine);
    const auto sent = split(std::move(made), file_bytes_);
    store_files_(sent);
    fold(said_by(sent), folded);
    view_ = view_of(state_);
}

/// Keeps how the media files that ``folded`` declares were declared.
void LibraryState::keep_media(const ReplicatedState& folded)
{
    db::SyncBookkeeping kept(db_);
    for (const auto& [path, digest] : folded.media) {
        kept.set_media_digest(digest);
    }
    state_.media.clear();
}

}  // namespace seventhslide::sync
