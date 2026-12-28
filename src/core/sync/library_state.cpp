#include "seventhslide/sync/library_state.hpp"

#include "seventhslide/db/query.hpp"
#include "seventhslide/db/schema.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/sync/capture.hpp"
#include "seventhslide/sync/projection.hpp"
#include "seventhslide/sync/rows.hpp"
#include "signed_body.hpp"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <map>
#include <memory>
#include <ranges>
#include <stdexcept>
#include <string>
#include <utility>

namespace seventhslide::sync {

using nlohmann::json;

namespace {

/// How often the rows are read with no lock, when another connection writes each
/// time meanwhile, before they are read with the others kept waiting.
constexpr int k_reads_unlocked = 3;

/// The fields ``change`` says its user wrote.
std::vector<std::string> fields_written(const RecordChanges& change)
{
    std::vector<std::string> out;
    for (const auto& [field, write] : change.fields) {
        if (!write.cut) {
            out.push_back(field);
        }
    }
    for (const auto& [field, words] : change.words) {
        out.push_back(field);
    }
    return out;
}

/// The fields that ``files`` say this computer's user wrote, of each record they
/// worked on; none for one deleted.
LeftRecords worked_on(const std::vector<FileChanges>& files)
{
    LeftRecords out;
    for (const auto& file : files) {
        for (const auto& [id, change] : file.records) {
            const auto fields = fields_written(change);
            if (change.created || !fields.empty()) {
                out[id].insert(fields.begin(), fields.end());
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

/// What ``files`` and ``snapshots`` say. A snapshot is large, and goes once it
/// is joined.
ReplicatedState said_by(const std::vector<FileChanges>& files, std::vector<ReplicatedState> snapshots = {})
{
    ReplicatedState out;
    for (auto& snapshot : snapshots) {
        if (out.absorbed.empty()) {
            out = std::move(snapshot);
        } else {
            join(out, std::exchange(snapshot, {}));
        }
    }
    for (const auto& file : files) {
        join(out, changes_of(file));
    }
    return out;
}

/// The files that end what was sent in one go with ``last``, the last of it that
/// is stored; they say nothing.
std::vector<FileChanges> rest_after(const FileChanges& last)
{
    std::vector<FileChanges> out;
    for (auto next = last.file.sequence + 1; next <= last.last; ++next) {
        out.push_back({.file = {last.file.machine, next},
                       .last = last.last,
                       .counter = last.counter + next - last.file.sequence,
                       .seen = last.seen});
    }
    return out;
}

/// ``sync_state``'s key for the file a send began with, until that is folded in,
/// and for the media files that could not be read when a record came to own them.
constexpr std::string_view k_sending = "sending";
constexpr std::string_view k_undeclared = "undeclared";

std::string text_of(const FileId& file)
{
    return file.machine + "/" + std::to_string(file.sequence);
}

/// The media files kept as undeclared that no computer has declared since.
std::set<std::string> undeclared_media(db::SyncBookkeeping& kept)
{
    std::set<std::string> out;
    if (const auto text = kept.state(k_undeclared)) {
        out = json::parse(*text).get<std::set<std::string>>();
        std::erase_if(out, [&](const std::string& path) { return kept.media_digest(path).has_value(); });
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

SyncWork LibraryState::join_library(std::string_view library, Arrived arrived)
{
    db::Transaction together(db_);
    if (!state().absorbed.empty() || db::has_records(db_)) {
        throw NotEmpty("Only a new, empty library joins a synced library");
    }
    db::exec(db_, QStringLiteral("INSERT OR REPLACE INTO library_meta (key, value) VALUES (?, ?)"),
             {db::sql_text(db::k_library_uid_key), db::sql_text(library)}, "take the library's uid");
    auto work = start_from(std::move(arrived));
    loaded_ = false;
    together.commit();
    loaded_ = true;
    return work;
}

void LibraryState::check_begun() const
{
    if (!begun_) {
        throw std::logic_error("No sync has begun");
    }
}

/// The library holds, or is about to, ``held`` of this computer's files, which
/// sent ``sent``.
void LibraryState::check_not_put_back(std::int64_t held, std::int64_t sent) const
{
    if (computer_.edits && sent > held) {
        throw PutBack("The library holds " + std::to_string(held) + " of the " + std::to_string(sent)
                      + " files this computer sent");
    }
}

/// Whoever writes a snapshot needs the stamp of each computer's last file, and
/// one that has left sends no other.
void LibraryState::check_stamps()
{
    const auto stamps = storage_.stamps();
    for (const auto& [machine, count] : state_.absorbed) {
        if (!stamps.contains({machine, count})) {
            throw std::logic_error("No stamp came with file " + std::to_string(count) + " of " + machine);
        }
    }
}

SyncWork LibraryState::begin(ThisComputer computer, OwnFiles own_files)
{
    static_cast<void>(state());
    begun_ = false;
    computer_ = std::move(computer);
    if (computer_.joined && state_.absorbed.empty()) {
        throw std::logic_error("A library that was joined holds nothing yet");
    }
    const auto& own = own_files.files;
    const auto& machine = computer_.machines.back();
    auto held = count_of(state_.absorbed, machine);
    for (const auto& file : own) {
        if (file.file != FileId{machine, ++held}) {
            throw std::logic_error("This computer's own files do not go on from those in its library");
        }
    }
    check_not_put_back(held, own_files.sent);
    if (!own.empty() && own.back().last > held && own_files.sent > held) {
        throw std::logic_error("What this computer sent in one go is begun, and has files past those there");
    }
    const bool discards = db_.query_int("SELECT EXISTS (SELECT 1 FROM sync_state WHERE key = 'discard_unsent')") != 0;
    if (own.empty() && !discards) {
        begun_ = true;
        return {};
    }

    loaded_ = false;
    LeftRecords left;
    const auto together = read_then_lock(
        [&] {
            left = discards ? LeftRecords() : left_since(own);
            return true;
        },
        [] {}, [] {});
    if (state_.absorbed.empty()) {
        // The library's first files, which compared every record. What they
        // lack, were they not stored to the end, no mark says.
        db::SyncBookkeeping(db_).mark_everything();
    }
    const auto before = view_;
    ReplicatedState folded;
    fold(said_by(own), folded);
    if (!own.empty()) {
        storage_.keep_stamps({{own.back().file, own_files.stamp}});
        if (auto rest = rest_after(own.back()); !rest.empty()) {
            send(outgoing(std::move(rest)), folded);
        }
    }
    keep_media(folded);
    view_ = view_of(state_);
    auto rows_written = write_projection(
        db_, storage_, state_,
        {before, view_, folded, discards ? every_record(db_, view_) : std::set<RecordId>(), left});
    if (discards) {
        db::SyncBookkeeping(db_).clear_marks();
        db_.exec("DELETE FROM sync_state WHERE key = 'discard_unsent'");
    }
    db_.exec("DELETE FROM sync_state WHERE key = 'sending'");
    check_stamps();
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
    return {std::move(rows_written.records), std::move(rows_written.media_let_go), {}};
}

bool LibraryState::was_sending(const std::string& machine)
{
    const FileId next{machine, count_of(state().absorbed, machine) + 1};
    return db::SyncBookkeeping(db_).state(k_sending) == text_of(next);
}

/// Calls ``read``, then ``make``, and begins a transaction with nothing written
/// since. The app's own writes wait only for what is done after; or for both,
/// when it writes each time and ``read`` says that no media file is to be read.
std::unique_ptr<db::Transaction> LibraryState::read_then_lock(const std::function<bool()>& read,
                                                              const std::function<void()>& read_media,
                                                              const std::function<void()>& make)
{
    // Of the database, changed by a commit on any other connection.
    const auto version = [this] { return db_.query_int64("PRAGMA data_version"); };
    for (int reads = 1;; ++reads) {
        const auto began = std::chrono::steady_clock::now();
        std::int64_t read_at = 0;
        {
            const db::ReadTransaction at_once(db_);
            read_at = version();
            static_cast<void>(read());
        }
        auto took = std::chrono::steady_clock::now() - began;
        read_media();
        const auto goes_on = std::chrono::steady_clock::now();
        make();
        took += std::chrono::steady_clock::now() - goes_on;
        {
            auto together = std::make_unique<db::Transaction>(db_);
            if (version() == read_at) {
                return together;
            }
            if (reads >= k_reads_unlocked && read()) {
                make();
                return together;
            }
        }
        if (reads + 1 == k_reads_unlocked) {
            send_with_.last_try(took);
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

/// ``files``, this computer's next, written. A library's first are large, and
/// each goes as soon as it is.
LibraryState::Outgoing LibraryState::outgoing(std::vector<FileChanges> files) const
{
    Outgoing out;
    for (auto& changes : files) {
        const auto file = std::exchange(changes, {});
        auto written = send_with_.write(file);
        join(out.changes, changes_of(file, std::exchange(written.parts, {})));
        out.files.push_back(std::move(written));
    }
    return out;
}

void LibraryState::send(Outgoing sent, ReplicatedState& folded)
{
    send_with_.store(sent.files);
    storage_.keep_stamps({{sent.files.back().file, sent.files.back().stamp}});
    sent.files.clear();  // large, of a library's first
    storage_.fold(state_, sent.changes);
    join(folded, std::move(sent.changes));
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

/// This computer's next file, which says nothing.
FileChanges LibraryState::next_file(std::int64_t counter_read) const
{
    const auto& machine = computer_.machines.back();
    const auto sequence = count_of(state_.absorbed, machine) + 1;
    FileChanges out{.file = {machine, sequence},
                    .last = sequence,
                    .counter = next_counter(counter_read),
                    .seen = state_.absorbed};
    out.seen.erase(machine);
    return out;
}

/// What the rows say was done, for files from ``counter`` on.
std::optional<LibraryState::Done> LibraryState::done_here(std::int64_t counter)
{
    const auto compared = to_compare();
    if (compared.empty()) {
        return std::nullopt;
    }
    storage_.load_values(state_, compared);
    auto rows = read_rows(db_, view_, compared);
    rows.hidden_by_own = hidden_by_own_;
    const auto& machine = computer_.machines.back();
    auto changes = capture(state_, view_, rows, {machine, count_of(state_.absorbed, machine) + 1}, counter,
                           [this](ReplicatedState& after, const std::set<RecordId>& records) {
                               storage_.load_contexts(after, records);
                           });
    if (!changes) {
        return std::nullopt;
    }
    std::vector<NotedRecord> notes;
    const auto before = [&](const RecordId& id) {
        return written_as(state_, view_, rows.placed, id, rows.defaults.at(id.table));
    };
    if (changes->deleted) {
        for (const auto& [id, ties] : changes->deleted->records) {
            notes.push_back(noted_record(id.table, id.key, before(id), nullptr, {}));
        }
    }
    for (const auto& [id, change] : changes->records) {
        auto fields = fields_written(change);
        if (!change.created && fields.empty()) {
            continue;  // used, or above one that was worked on
        }
        const auto was = change.created ? json() : goes_by_before(id.table) ? before(id) : json::object();
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): one without a row was deleted, not changed
        notes.push_back(noted_record(id.table, id.key, was, rows.records.at(id).value(), std::move(fields)));
    }
    return Done{std::move(*changes), std::move(notes), std::move(rows.records)};
}

SyncWork LibraryState::take(Arrived arrived, std::int64_t counter_read, bool vouches)
{
    check_begun();
    vouches = vouches && computer_.edits;
    const bool to_settle =
        db_.query_int("SELECT EXISTS (SELECT 1 FROM sync_outbox) OR EXISTS (SELECT 1 FROM sync_placed)") != 0;
    const bool came = !arrived.files.empty() || !arrived.snapshots.empty();
    db::SyncBookkeeping kept(db_);
    const auto undeclared_before = computer_.edits ? undeclared_media(kept) : std::set<std::string>();
    // By path: one that cannot be read is tried once.
    std::map<std::string, std::optional<db::MediaDigest>> media;
    const auto read_media = [&](const std::set<std::string>& paths) {
        if (paths.empty()) {
            return;
        }
        auto read = send_with_.read_media(paths);
        for (const auto& path : paths) {
            const auto it = read.find(path);
            media.emplace(path, it != read.end() ? std::optional(std::move(it->second)) : std::nullopt);
        }
    };
    if (!came && !to_settle && !vouches && !state_.absorbed.empty()) {
        read_media(undeclared_before);
        if (std::ranges::none_of(media, [](const auto& file) { return file.second.has_value(); })) {
            return {};
        }
    }

    begun_ = false;
    for (auto& snapshot : arrived.snapshots) {
        const auto& mine = computer_.machines.back();
        check_not_put_back(count_of(state_.absorbed, mine), count_of(snapshot.absorbed, mine));
        // With no lock yet: of a large library this takes a while.
        storage_.leave_out_known(state_, snapshot);
    }
    const auto changes = said_by(arrived.files, std::move(arrived.snapshots));
    loaded_ = false;
    std::optional<Done> done;
    Outgoing own;
    auto undeclared = undeclared_before;
    bool tried = false;
    // Written though nothing of theirs is folded in: one left hidden that its
    // user changed back is in no file and goes, and where nothing is sent, what is
    // done is undone.
    auto also = hidden_by_own_;
    const auto together = read_then_lock(
        [&] {
            if (!computer_.edits) {
                also = records_to_compare(db_, view_);
                return true;
            }
            done = done_here(next_counter(counter_read));
            if (done) {
                for (const auto& file : done->changes.media) {
                    undeclared.insert(file.path);
                }
            }
            return std::ranges::all_of(undeclared, [&](const auto& path) { return media.contains(path); });
        },
        [&] {
            std::set<std::string> unread;
            std::ranges::copy_if(undeclared, std::inserter(unread, unread.end()),
                                 [&](const auto& path) { return !media.contains(path); });
            read_media(unread);
        },
        [&] {
            own = {};
            auto unread = undeclared_before;
            std::vector<db::MediaDigest> declared;
            for (const auto& path : undeclared) {
                if (const auto& read = media.at(path)) {
                    declared.push_back(*read);
                } else {
                    unread.insert(path);
                }
            }
            if (done || !declared.empty()) {
                // Before the file is stored, which may be all that is there after
                // a crash; one declared by it is found so then.
                if (const auto text = json(unread).dump(); text != kept.state(k_undeclared).value_or("[]")) {
                    kept.set_state(k_undeclared, text);
                }
                auto sent = done ? std::move(done->changes) : next_file(counter_read);
                sent.media = std::move(declared);
                own = outgoing(split(std::move(sent), file_bytes_));
            } else if (vouches) {
                own = outgoing({next_file(counter_read)});
            }
            // One file is stored whole or not at all. What arrived may ask for
            // copies, in any number of files. The third time this may be in the
            // transaction, too late to be kept.
            const bool several = own.files.size() > 1 || (came && computer_.edits) || std::exchange(tried, true);
            if (const auto first = text_of({computer_.machines.back(),
                                            count_of(state_.absorbed, computer_.machines.back()) + 1});
                several && kept.state(k_sending) != first) {
                kept.set_state(k_sending, first);
            }
        });
    const auto before = view_;
    ReplicatedState folded;
    if (!own.files.empty()) {
        send(std::move(own), folded);
        view_ = view_of(state_);
    }
    std::vector<RecordId> copied;
    if (came) {
        copied = fold_with_copies(changes, counter_read, folded);
        storage_.keep_stamps(arrived.stamps);
    }
    keep_media(folded);
    // The rows that ``done`` was told from are still so, whatever the app saved
    // meanwhile: ``read_then_lock`` began this transaction with nothing written since
    // it last read them, and nothing here has written one.
    const auto* rows_read = done && !came ? &done->rows : nullptr;
    auto written = write_projection(db_, storage_, state_,
                                    {before, view_, folded, std::move(also), {}, came, rows_read});
    kept.clear_marks();
    SyncWork out{std::move(written.records), std::move(written.media_let_go),
                 done ? std::move(done->notes) : std::vector<NotedRecord>()};
    db::RecordRows rows(db_);
    for (const auto& id : copied) {
        if (const auto row = rows.read(id.table, id.key)) {
            out.sent.push_back(noted_record(id.table, id.key, nullptr, *row, {}));
        }
    }
    db_.exec("DELETE FROM sync_state WHERE key = 'sending'");
    check_stamps();
    together->commit();
    state_.values.clear();
    hidden_by_own_.clear();
    loaded_ = true;
    begun_ = true;
    return out;
}

SyncWork LibraryState::start_from(Arrived arrived)
{
    begun_ = false;
    loaded_ = false;
    state_ = said_by(arrived.files, std::move(arrived.snapshots));
    if (state_.absorbed.empty()) {
        throw std::logic_error("A library starts from nothing");
    }
    view_ = view_of(state_);
    db::Transaction together(db_);
    storage_.replace(state_);
    storage_.keep_stamps(arrived.stamps);
    db_.exec("DELETE FROM sync_media");
    db_.exec("DELETE FROM sync_state WHERE key IN ('discard_unsent', 'sending', 'undeclared')");
    const StateView nothing;
    // All that is here is new, and each row is looked at.
    auto written = write_projection(db_, storage_, state_, {nothing, view_, state_, every_record(db_, view_), {}});
    keep_media(state_);
    db::SyncBookkeeping(db_).clear_marks();
    check_stamps();
    together.commit();
    state_.values.clear();
    hidden_by_own_.clear();
    loaded_ = true;
    return {std::move(written.records), std::move(written.media_let_go), {}};
}

std::string LibraryState::write_snapshot(FileOrigin origin, const crypto::SigningKey& key,
                                         const SnapshotWriter::Emit& on_part)
{
    check_begun();
    SnapshotLabel label{.schema = db::k_schema_version,
                        .origin = std::move(origin),
                        .machine = computer_.machines.back(),
                        .counter = state_.greatest_counter,
                        .files = files_in(state_, storage_.stamps())};
    if (const auto name = label.name(); label.counter > most_counter(name.files)) {
        // Before the parts, which are most of the work.
        refuse_file(snapshot_file_name(label.origin.library, name), "Its counter is above what others take");
    }
    SnapshotWriter writer(on_part);
    storage_.write(writer, state_);
    label.parts = writer.finish();
    return write_snapshot_index(label, key);
}

void LibraryState::fold(const ReplicatedState& changes, ReplicatedState& folded)
{
    storage_.fold(state_, changes);
    join(folded, changes);
}

/// Folds in ``changes``, others', and the copies they ask for, in files of their
/// own; ``view_`` is then of the state with them.
std::vector<RecordId> LibraryState::fold_with_copies(const ReplicatedState& changes, std::int64_t counter_read,
                                                     ReplicatedState& folded)
{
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
        return {};
    }
    auto copies = copies_of({before, shown_before}, {state_, view_}, changes, computer_, defaults);
    if (copies.empty()) {
        return {};
    }
    std::vector<RecordId> copied;
    std::ranges::copy_if(copies | std::views::keys, std::back_inserter(copied),
                         [&copies](const RecordId& id) { return copies.at(id).created; });
    auto made = next_file(counter_read);
    made.records = std::move(copies);
    send(outgoing(split(std::move(made), file_bytes_)), folded);
    view_ = view_of(state_);
    return copied;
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
