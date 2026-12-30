#include "seventhslide/sync/sync_pass.hpp"

#include "seventhslide/db/schema.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/sync/file_bytes.hpp"
#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/letting_go.hpp"
#include "seventhslide/sync/library_media.hpp"
#include "seventhslide/sync/library_state.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/now_utc.hpp"
#include "seventhslide/sync/record_json.hpp"
#include "seventhslide/sync/store_labels.hpp"
#include "seventhslide/sync/sync_start.hpp"
#include "seventhslide/util/error_text.hpp"

#include <QLoggingCategory>

#include <algorithm>
#include <iterator>
#include <numeric>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace seventhslide::sync {
namespace {

Q_LOGGING_CATEGORY(lc_pass, "seventhslide.sync", QtInfoMsg)

using Clock = std::chrono::steady_clock;

/// ``sync_state``'s keys: whether this computer was an editor at its last sync,
/// and, with a machine id of its after it, how many files it sent as that, where
/// one of them was damaged here before it was folded in; how many of those others
/// said they have, by who said so, where its library held fewer; and whether it gave
/// a number twice.
constexpr std::string_view k_edited = "edited";
constexpr std::string_view k_sent = "sent/";
constexpr std::string_view k_said = "said/";
constexpr std::string_view k_twice = "twice/";

/// How often the media files let go of are looked for while the app writes.
constexpr int k_media_tries = 3;

/// What writing a record takes beside its text, as bytes of text: a song, which is made
/// ready to be searched too, takes as long as this much of a long one's words; most
/// others half of it.
constexpr std::int64_t k_record_bytes = 3200;

/// How long a file of ``changes``, of ``size`` bytes, holds the library as it is
/// folded in (``SyncWith::long_go_bytes``).
std::int64_t weight_of(const FileChanges& changes, std::int64_t size)
{
    const auto records = changes.records.size() + (changes.deleted ? changes.deleted->records.size() : 0);
    return size + k_record_bytes * static_cast<std::int64_t>(records);
}

/// ``record`` is larger than a file may be: nothing is sent until it is smaller.
struct RecordTooLarge : std::runtime_error {
    RecordTooLarge(NotedRecord noted, const std::string& why) : std::runtime_error(why), record(std::move(noted)) {}
    NotedRecord record;
};

/// ``SyncWith::stop`` said so.
struct StopAsked {};

/// Whether the file of ``label``, the next of its writer's for a library that
/// holds ``held``, waits only for more files: its counter is far ahead.
bool is_far_ahead(const FileLabel& label, const FileCounts& held)
{
    return label.file.sequence == count_of(held, label.file.machine) + 1
           && label.counter > most_counter(files_counted(held) + 1);
}

/// The machine ids this computer, which has or had ``machine``, wrote files
/// under: the one it has now last.
std::vector<std::string> ids_here(const Members& list, const std::string& machine, const crypto::PublicKey& key)
{
    if (const auto* member = list.find(machine)) {
        return ids_of(list, member->joined_as, key);
    }
    const auto known = list.never_on.find(machine);
    return ids_of(list, known != list.never_on.end() ? known->second.joined_as : machine, key);
}

/// What a sync folds in next.
struct Chosen {
    std::vector<SnapshotName> snapshots;
    std::vector<FileId> files;
    /// The greatest counter among them.
    std::int64_t counter = 0;
    /// Of the files needed, those of these computers are nowhere, up to these.
    FileCounts missing;

    [[nodiscard]] bool empty() const { return snapshots.empty() && files.empty(); }
};

}  // namespace

struct SyncPass::State {
    State(db::Database& database, SyncStore& files, std::string uid, Identity computer, SyncWith options)
        : db(database)
        , store(files)
        , library(std::move(uid))
        , me(std::move(computer))
        , with(std::move(options))
        , kept(db)
        , state(db,
                SendWith{[this](const std::set<std::string>& paths) { return read_media(paths); },
                         [this](const FileChanges& changes) { return write_file(changes); },
                         [this](const std::vector<WrittenFile>& sent) { store_files(sent); },
                         [this](Clock::duration took) {
                             if (took > with.long_read) {
                                 announce();
                             }
                         }},
                with.file_bytes)
        , labels(store, [this](const FileId& file) { keep_number(file); })
    {
        out.machine = me.machine;
    }

    Outcome run(const Heard& what_was_heard);

    /// One time through the steps; whether that was all.
    bool pass();
    void join(const Gate& gate);
    void check_numbers(const std::vector<std::string>& ids);
    void keep_role(bool editing);
    bool move(const Gate& gate, const std::vector<std::string>& ids);
    void build_anew(const Gate& gate, const std::vector<std::string>& ids);
    void fold_in(const Gate& gate, ThisComputer who, bool vouches);

    [[nodiscard]] Chosen choose(const FileCounts& held, const Gate& gate, const FileCounts& also_needed = {}) const;
    void cut_to_batch(Chosen& chosen) const;
    std::optional<Arrived> read(const Chosen& chosen, const Members& list, const HeldContent& held = {});
    bool read_go(const std::vector<FileId>& go, const Members& list, Arrived& into);
    OwnFiles own_files(const Members& list, std::int64_t counted, bool may_end);
    std::int64_t others_have(const Members& list, const std::string& id, std::int64_t held_here);
    [[nodiscard]] FileCounts lacking(const FileCounts& held, const Gate& gate, FileCounts most) const;

    void write_snapshot_when_due(const Gate& gate);
    [[nodiscard]] bool snapshot_is_due(const Gate& gate, bool& for_another) const;
    void remove_media();
    void let_go(const Gate& gate);
    void tell(const Gate& gate);

    WrittenFile write_file(const FileChanges& changes);
    void store_files(const std::vector<WrittenFile>& sent);
    void keep_number(const FileId& file);

    void stop_if_asked() const
    {
        if (with.stop()) {
            throw StopAsked();
        }
    }
    [[nodiscard]] const FileCounts& held() { return state.state().absorbed; }
    /// What one transaction did, which is committed.
    void note(SyncWork work);
    [[nodiscard]] bool a_while_since(const std::optional<Clock::time_point>& at) const
    {
        return !at || Clock::now() - *at >= with.now_and_then;
    }
    /// Reading them may take minutes, and keeps nobody waiting: what was announced is
    /// taken back until all are read.
    std::map<std::string, db::MediaDigest> read_media(const std::set<std::string>& paths)
    {
        const bool to_go_on = std::exchange(announced, false);
        if (to_go_on) {
            with.holds_long(false);
        }
        auto digests = read_digests(with.media, with.pieces, paths, [this] { stop_if_asked(); });
        if (to_go_on) {
            announce();
        }
        // One that is not there is not to be read.
        for (const auto& path : paths) {
            std::error_code ec;
            media_unread = media_unread || (!digests.contains(path) && std::filesystem::exists(with.media / path, ec));
        }
        return digests;
    }
    void announce()
    {
        if (!announced) {
            announced = true;
            with.holds_long(true);
        }
    }
    /// Change files of ``weight`` in all are folded in by the next ``hold``, or by
    /// this one.
    void take_in_hand(std::int64_t weight)
    {
        in_hand += weight;
        if (in_hand > with.long_go_bytes) {
            announce();
        }
    }
    /// ``work()``, a transaction or more; ``holds_long`` is told once it is over,
    /// if it was told that it may be long.
    template <class Work>
    void hold(Work work)
    {
        struct Over {
            State& in;
            explicit Over(State& of) : in(of) {}
            Over(const Over&) = delete;
            Over& operator=(const Over&) = delete;
            Over(Over&&) = delete;
            Over& operator=(Over&&) = delete;
            ~Over()
            {
                in.in_hand = 0;
                in.written.clear();
                in.from_the_first = false;
                if (std::exchange(in.announced, false)) {
                    in.with.holds_long(false);
                }
            }
        };
        const Over over(*this);
        work();
    }
    /// Likewise one that folds in files of others.
    template <class Work>
    void apply(Work work)
    {
        const auto before = held();
        hold(work);
        for (const auto& [machine, count] : held()) {
            if (machine != out.machine) {
                out.files_applied += static_cast<int>(std::max<std::int64_t>(0, count - count_of(before, machine)));
            }
        }
    }

    db::Database& db;
    SyncStore& store;
    std::string library;
    Identity me;
    SyncWith with;
    db::SyncBookkeeping kept;
    LibraryState state;
    StoreLabels labels;

    // Of the run going on.
    Heard heard;
    Outcome out;
    /// The change files of what was sent in one go and is no such thing, and why;
    /// and those that cannot be read now, with nothing.
    std::map<FileId, std::string> passed_over;
    /// A media file that is there could not be read.
    bool media_unread = false;
    /// Also of the runs before that did not come to their end.
    std::set<std::string> media_let_go;
    /// The id a move was written from.
    std::string moved_from;
    /// Written, and not stored yet.
    struct Written {
        FileLabel label;
        std::int64_t size = 0;
        std::int64_t weight = 0;
    };
    std::map<FileId, Written> written;
    bool announced = false;
    /// To be announced as soon as a file is written, however little is in it.
    bool from_the_first = false;
    std::int64_t in_hand = 0;
    /// The files said to be far ahead.
    std::set<FileId> far_ahead;

    std::optional<Clock::time_point> let_go_at;
    std::optional<Clock::time_point> answered_at;
    std::optional<Clock::time_point> snapshot_failed_at;
    std::string snapshot_problem;
};

Outcome SyncPass::State::run(const Heard& what_was_heard)
{
    heard = what_was_heard;
    // What was known, should this one fail before it knows.
    out = Outcome{.machine = std::move(out.machine),
                  .arrived = out.arrived,
                  .held = std::move(out.held),
                  .in_snapshots = std::move(out.in_snapshots),
                  .snapshot_bytes = out.snapshot_bytes};
    passed_over.clear();
    media_unread = false;
    moved_from.clear();
    const auto ended = [this](Outcome::End end, const std::exception& ex) {
        out.end = end;
        out.problem = util::message_for_people(ex);
    };
    try {
        while (!pass()) {
        }
    } catch (const StopAsked&) {
        out.end = Outcome::End::Interrupted;
    } catch (const PutBack& ex) {
        ended(Outcome::End::PutBack, ex);
    } catch (const NotEmpty& ex) {
        ended(Outcome::End::NotEmpty, ex);
    } catch (const RecordTooLarge& ex) {
        ended(Outcome::End::TooLarge, ex);
        out.too_large = ex.record;
    } catch (const std::exception& ex) {
        ended(Outcome::End::Failed, ex);
    }
    try {
        out.held = held();
        out.arrived = out.arrived || !out.held.empty();
    } catch (const std::exception&) {  // NOLINT(bugprone-empty-catch): said already
    }
    out.unread = labels.unread() || media_unread
                 || std::ranges::any_of(passed_over, [](const auto& file) { return file.second.empty(); });
    return out;
}

bool SyncPass::State::pass()
{
    stop_if_asked();
    const auto read = member_list(store, library);
    if (read.now() == nullptr) {
        out.end = Outcome::End::ListUnreadable;
        out.problem = read.unreadable();
        return true;
    }
    const Members& list = *read.now();
    const auto ids = ids_here(list, me.machine, me.key.public_key());
    const auto& id = ids.back();
    out.machine = id;
    labels.look(list);
    const Gate gate(list, &labels.vouches());
    const auto end = [&](Outcome::End how) {
        out.end = how;
        tell(gate);
        return true;
    };

    const auto owed = owed_by(id, held(), gate);
    if (owed == Owed::Stop) {
        return end(held().empty() && !list.turned_away(id) ? Outcome::End::Arriving : Outcome::End::Removed);
    }
    const auto& self = list.members.at(id);
    if (!self.founded && held().empty()) {
        join(gate);
        return held().empty() && end(Outcome::End::Arriving);
    }
    out.arrived = true;
    check_numbers(ids);
    if (owed == Owed::Move) {
        return !move(gate, ids) && end(Outcome::End::WaitsForMove);
    }
    keep_role(edits(self.role));
    if (owed == Owed::Rebuild) {
        build_anew(gate, ids);
        return !out.rebuilt && end(Outcome::End::WaitsForFiles);
    }
    fold_in(gate, {.machines = ids, .name = me.computer, .edits = edits(self.role), .joined = !self.founded},
            owed == Owed::Vouch);
    remove_media();
    out.waits = lacking(held(), gate, heard.let_go);
    if (edits(self.role)) {
        write_snapshot_when_due(gate);
    }
    let_go(gate);
    return end(Outcome::End::Synced);
}

/// Makes a library that was joined and holds nothing of the first batch here, if
/// there is one.
void SyncPass::State::join(const Gate& gate)
{
    for (auto chosen = choose({}, gate); !chosen.empty(); chosen = choose({}, gate)) {
        cut_to_batch(chosen);
        if (auto arrived = read(chosen, gate.members())) {
            announce();
            apply([&] { note(state.join_library(library, std::move(*arrived))); });
            return;
        }
    }
    out.waits = lacking({}, gate, heard.let_go);
}

/// Throws ``PutBack`` once this computer, which has or had ``ids``, is known to have
/// given a number twice. That is kept: once the others' files have filled the gap,
/// nothing else shows it. Joining again gives it a new id.
void SyncPass::State::check_numbers(const std::vector<std::string>& ids)
{
    for (const auto& id : ids) {
        const auto key = std::string(k_twice) + id;
        const bool kept_before = kept.state(key).has_value();
        if (!kept_before && !heard.given_twice.contains(id)) {
            continue;
        }
        if (!kept_before) {
            kept.set_state(key, "1");
        }
        throw PutBack("Other computers hold files that this one sent as " + id + " and does not have");
    }
}

/// Keeps whether this computer edits. What one that edited did not send goes once
/// it only views.
void SyncPass::State::keep_role(bool editing)
{
    const std::string now = editing ? "1" : "0";
    const auto before = kept.state(k_edited);
    if (before == now) {
        return;
    }
    db::Transaction together(db);
    if (before && !editing) {
        out.discarded = db.query_int("SELECT EXISTS (SELECT 1 FROM sync_outbox)") != 0;
        state.discard_unsent();
    }
    kept.set_state(k_edited, now);
    together.commit();
}

/// Goes on under the next machine id, with the files folded in under this one
/// counting; false while the list still gives this one.
bool SyncPass::State::move(const Gate& gate, const std::vector<std::string>& ids)
{
    const auto& id = ids.back();
    if (moved_from == id) {
        return false;
    }
    // One that had learned that it only views sends no more of what it wrote
    // before.
    const bool edited = kept.state(k_edited) == "1";
    const bool joined = !gate.members().members.at(id).founded;
    auto own = own_files(gate.members(), edited ? k_all_files : gate.counted(id), edited);
    hold([&] {
        note(state.begin({.machines = ids, .name = me.computer, .edits = false, .joined = joined}, std::move(own)));
    });
    // Others may hold more of them, when this library was put back from an older
    // copy: by a snapshot that may be joined, all of those can be had.
    const auto count = std::max(count_of(held(), id), count_of(held_together(labels.joinable(gate)), id));
    const Identity next{moved_id(id, me.key.public_key()), me.computer, me.key};
    MemberLog(store, next, library).move(id, count);
    moved_from = id;
    return true;
}

/// Builds the library anew from all that counts, when that is here. Work this
/// computer sent under ``ids`` that does not count goes.
void SyncPass::State::build_anew(const Gate& gate, const std::vector<std::string>& ids)
{
    if (out.rebuilt) {
        throw std::logic_error("A library built anew is to be built anew");
    }
    const auto before = held();
    const auto counts = counting(before, gate);
    for (;;) {
        const auto chosen = choose({}, gate, counts);
        if (chosen.empty() || !chosen.missing.empty()) {
            out.waits = chosen.missing.empty() ? lacking({}, gate, heard.let_go) : chosen.missing;
            if (!heard.settled) {
                out.waits.clear();
            }
            return;
        }
        if (auto arrived = read(chosen, gate.members())) {
            announce();
            apply([&] { note(state.start_from(std::move(*arrived))); });
            out.rebuilt = true;
            const auto now = held();
            out.discarded = out.discarded || std::ranges::any_of(ids, [&](const auto& id) {
                                return count_of(now, id) < count_of(before, id);
                            });
            return;
        }
    }
}

void SyncPass::State::fold_in(const Gate& gate, ThisComputer who, bool vouches)
{
    auto own = own_files(gate.members(), gate.counted(out.machine), who.edits);
    // A save meanwhile would have all of a large library read and written again. Its
    // media files, which may take minutes, are read before any of it is written.
    from_the_first = held().empty()
                     && db.query_int64("SELECT page_count * page_size FROM pragma_page_count, pragma_page_size")
                            > 2 * with.long_go_bytes;
    hold([&] {
        note(state.begin(std::move(who), std::move(own)));
        note(state.take({}, choose(held(), gate).counter, vouches));
    });
    for (auto chosen = choose(held(), gate); !chosen.empty(); chosen = choose(held(), gate)) {
        stop_if_asked();
        const auto counter = chosen.counter;
        cut_to_batch(chosen);
        auto arrived = read(chosen, gate.members(), [this](const auto& id, const auto& part, const auto& fingerprint) {
            return state.names_content(id, part, fingerprint);
        });
        if (!arrived) {
            continue;
        }
        for (const auto& file : arrived->files) {
            take_in_hand(weight_of(file, labels.files().at(file.file).size));
        }
        if (!chosen.snapshots.empty()) {
            announce();
        }
        apply([&] { note(state.take(std::move(*arrived), counter)); });
    }
}

/// What a library that holds ``held`` folds in of what is here: what the joinable
/// snapshots hold, ``also_needed``, and all that goes on from it.
Chosen SyncPass::State::choose(const FileCounts& held, const Gate& gate, const FileCounts& also_needed) const
{
    std::map<std::string, std::set<std::int64_t>> numbers;
    std::map<FileId, FileLabel> files;
    FileCounts counted;
    for (const auto& [file, there] : labels.files()) {
        if (there.newer || passed_over.contains(file) || there.label.last <= count_of(held, file.machine)) {
            continue;
        }
        const auto [counts, first] = counted.try_emplace(file.machine, 0);
        if (first) {
            counts->second = gate.counted(file.machine);
        }
        if (file.sequence <= counts->second) {
            numbers[file.machine].insert(file.sequence);
            files.emplace(file, there.label);
        }
    }
    const auto joinable = labels.joinable(gate);
    auto needed = held_together(joinable);
    raise(needed, also_needed);
    auto from = sources_of(needed, held, joinable, numbers);
    Chosen chosen{.snapshots = std::move(from.snapshots)};
    for (const auto& machine : from.missing) {
        chosen.missing.emplace(machine, needed.at(machine));
    }
    auto then = held;
    for (const auto& name : chosen.snapshots) {
        const auto& label = labels.snapshots().at(name).label;
        chosen.counter = std::max(chosen.counter, label.counter);
        raise(then, counts_in(label));
    }
    chosen.files = ready_of(std::move(then), files);
    for (const auto& file : chosen.files) {
        chosen.counter = std::max(chosen.counter, files.at(file).counter);
    }
    return chosen;
}

/// Leaves in ``chosen`` its snapshots, or if it has none its first files: as many
/// as a batch holds, and all of a go.
void SyncPass::State::cut_to_batch(Chosen& chosen) const
{
    if (!chosen.snapshots.empty()) {
        chosen.files.clear();
        return;
    }
    std::int64_t bytes = 0;
    for (auto go = chosen.files.begin(); go != chosen.files.end();) {
        const auto last = labels.files().at(*go).label.last;
        const auto end = std::next(std::ranges::find(go, chosen.files.end(), FileId{go->machine, last}));
        for (auto file = go; file != end; ++file) {
            bytes += labels.files().at(*file).size;
        }
        if (go != chosen.files.begin() && bytes > with.batch_bytes) {
            chosen.files.erase(go, chosen.files.end());
            return;
        }
        go = end;
    }
}

/// All that ``chosen`` holds; nullopt when some of it is not to be folded in after
/// all, and will not be chosen again. ``held`` as ``read_snapshot_state`` has it.
std::optional<Arrived> SyncPass::State::read(const Chosen& chosen, const Members& list, const HeldContent& held)
{
    Arrived arrived;
    for (const auto& name : chosen.snapshots) {
        for (const auto& [machine, writer] : labels.snapshots().at(name).label.files) {
            arrived.stamps.emplace(FileId{machine, writer.count}, writer.stamp);
        }
        auto snapshot = labels.read_state(name, held);
        if (!snapshot) {
            return std::nullopt;
        }
        arrived.snapshots.push_back(std::move(*snapshot));
    }
    for (auto go = chosen.files.begin(); go != chosen.files.end();) {
        const auto last = labels.files().at(*go).label.last;
        const auto end = std::next(std::ranges::find(go, chosen.files.end(), FileId{go->machine, last}));
        if (!read_go({go, end}, list, arrived)) {
            return std::nullopt;
        }
        go = end;
    }
    return arrived;
}

/// Reads ``go``, what one computer sent in one go; false when it is not that, or
/// cannot be read now.
bool SyncPass::State::read_go(const std::vector<FileId>& go, const Members& list, Arrived& into)
{
    std::vector<FileChanges> files;
    for (const auto& file : go) {
        std::optional<ReadChangeFile> read;
        try {
            read = labels.read(list, file);
        } catch (const StoreUnreadable& ex) {
            qCWarning(lc_pass) << "A change file is tried again at the next sync:" << ex.what();
            passed_over.emplace(file, "");
        }
        if (!read) {
            return false;
        }
        into.stamps.emplace(file, std::move(read->stamp));
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): only a newer file has none, and none is read here
        files.push_back(std::move(read->changes.value()));
    }
    try {
        check_capture(files);
    } catch (const RefusedFile& ex) {
        // A snapshot may have been joined that ends within it: for now.
        for (const auto& file : go) {
            passed_over.emplace(file, ex.what());
        }
        return false;
    }
    std::ranges::move(files, std::back_inserter(into.files));
    return true;
}

/// This computer's own files that are stored and not folded in, of those the first
/// ``counted``. What it sent in one go is among them if it is all there, or if it
/// ``may_end`` it and no other file of it may still come.
OwnFiles SyncPass::State::own_files(const Members& list, std::int64_t counted, bool may_end)
{
    const auto& id = out.machine;
    const auto before = count_of(held(), id);
    OwnFiles own;
    std::vector<Stamp> stamps;
    for (auto next = before + 1; next <= counted; ++next) {
        const auto there = labels.files().find({id, next});
        if (there == labels.files().end() || there->second.newer) {
            break;
        }
        auto read = labels.read(list, {id, next});
        if (!read) {
            break;
        }
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): only a newer file has none, and none is read here
        own.files.push_back(std::move(read->changes.value()));
        stamps.push_back(std::move(read->stamp));
    }
    const auto sent = [&](std::int64_t count) { own.sent = std::max(own.sent, count); };
    std::ranges::for_each(store.sequences(Numbered::Changes, id), sent);
    sent(store.dropped_through(id));
    for (const auto& [name, snapshot] : labels.snapshots()) {
        sent(count_of(counts_in(snapshot.label), id));
    }
    sent(others_have(list, id, before + static_cast<std::int64_t>(own.files.size())));
    sent(std::stoll(kept.state(std::string(k_sent) + id).value_or("0")));

    if (!own.files.empty()) {
        const auto last = own.files.back().last;
        const auto stored = own.files.back().file.sequence;
        const bool ends = may_end && own.sent <= stored && state.was_sending(id);
        while (stored < last && !ends && !own.files.empty() && own.files.back().last == last) {
            own.files.pop_back();
        }
    }
    if (!own.files.empty()) {
        own.stamp = std::move(stamps[own.files.size() - 1]);
    }
    for (const auto& file : own.files) {
        take_in_hand(weight_of(file, labels.files().at(file.file).size));
    }
    return own;
}

/// The most of this computer's files, sent as ``id``, that one on the list says it
/// has, or said at an earlier sync where the library held fewer: ``held_here``. It
/// may not be connected the next time.
std::int64_t SyncPass::State::others_have(const Members& list, const std::string& id, std::int64_t held_here)
{
    const auto key = std::string(k_said) + id;
    const auto text = kept.state(key).value_or("{}");
    auto said = nlohmann::json::parse(text).get<FileCounts>();
    for (const auto& [machine, has] : heard.has) {
        if (const auto count = count_of(has, id); count > held_here) {
            raise(said, {{machine, count}});
        }
    }
    if (const auto now = nlohmann::json(said).dump(); now != text) {
        kept.set_state(key, now);
    }
    std::int64_t most = 0;
    for (const auto& [machine, count] : said) {
        // Under the id it had then, or one it moved to since. One that joined again
        // may have none of them.
        const auto* member = list.find(machine);
        if (member != nullptr && std::ranges::any_of(list.on_list(member->key), [&](const Member* now) {
                return now->joined_as == member->joined_as;
            })) {
            most = std::max(most, count);
        }
    }
    return most;
}

/// The files a library that holds ``held`` lacks and no computer connected can
/// give, by computer, the last: of those here, in any snapshot here, or in
/// ``most``. None while there may be one to give them.
FileCounts SyncPass::State::lacking(const FileCounts& held, const Gate& gate, FileCounts most) const
{
    if (!heard.settled) {
        return {};
    }
    // Those that are here and cannot be read are in no snapshot either.
    std::set<std::string> stopped;
    const auto stop = [&](const FileId& file) {
        if (file.sequence > count_of(held, file.machine)) {
            stopped.insert(file.machine);
        }
    };
    for (const auto& [file, why] : labels.refused()) {
        stop(file);
    }
    for (const auto& [file, there] : labels.files()) {
        if (there.newer || is_far_ahead(there.label, held)) {
            stop(file);
        }
        raise(most, {{file.machine, there.label.last}});
    }
    for (const auto& [name, snapshot] : labels.snapshots()) {
        raise(most, counts_in(snapshot.label));
    }
    FileCounts lacks;
    for (const auto& [machine, count] : most) {
        const auto last = std::min(count, gate.counted(machine));
        if (last > count_of(held, machine) && !stopped.contains(machine)) {
            lacks.emplace(machine, last);
        }
    }
    return lacks;
}

bool SyncPass::State::snapshot_is_due(const Gate& gate, bool& for_another) const
{
    const auto& holds = out.held;
    const auto together = held_together(labels.joinable(gate));
    std::int64_t beyond = 0;
    bool due = false;
    for (const auto& [machine, count] : holds) {
        const auto there = count_of(together, machine);
        beyond += std::max<std::int64_t>(0, count - there);
        for (auto next = there + 1; next <= count && !due; ++next) {
            due = !labels.files().contains({machine, next});
        }
        for_another = for_another || (count > there && count_of(heard.waits, machine) > there);
    }
    due = due || beyond >= with.snapshot_after;
    for_another = for_another && !due;
    return due || (for_another && a_while_since(answered_at));
}

void SyncPass::State::write_snapshot_when_due(const Gate& gate)
{
    out.held = held();
    bool for_another = false;
    if (!snapshot_is_due(gate, for_another) || labels.snapshots().contains({out.machine, files_counted(out.held)})) {
        snapshot_failed_at.reset();
        return;
    }
    if (snapshot_failed_at && !a_while_since(snapshot_failed_at)) {
        out.snapshot_problem = snapshot_problem;
        return;
    }
    try {
        const auto on_part = [this](const SnapshotPartRef& part, std::string_view bytes) {
            stop_if_asked();
            store.write_checked_part(part.sha256, bytes);
        };
        const auto index = state.write_snapshot({library, me.computer, now_utc()}, me.key, on_part);
        const SnapshotName name{out.machine, files_counted(out.held)};
        store.set_aside_snapshot(name);  // one there cannot be read, or its label were here
        store.write_snapshot(name, index);
        labels.add(read_snapshot_index(library, name, me.key.public_key(), index));
        out.snapshot = true;
        snapshot_failed_at.reset();
        if (for_another) {
            answered_at = Clock::now();
        }
    } catch (const std::exception& ex) {
        // The sync itself stands.
        snapshot_failed_at = Clock::now();
        snapshot_problem = util::message_for_people(ex);
        out.snapshot_problem = snapshot_problem;
    }
}

/// Takes the media files off the disk that a row let go of and no record owns now.
/// After a crash before this they stay, which does no harm.
void SyncPass::State::remove_media()
{
    const auto version = [this] { return db.query_int64("PRAGMA data_version"); };
    try {
        // Of a large library the read takes a while, so the app's writes do not wait
        // for it.
        for (int tries = 0; !media_let_go.empty() && tries < k_media_tries; ++tries) {
            std::int64_t read_at = 0;
            std::vector<std::string> owned;
            {
                const db::ReadTransaction at_once(db);
                read_at = version();
                owned = files_owned(db);
            }
            // The app writes no row that names one meanwhile.
            const db::Transaction held_still(db);
            if (version() != read_at) {
                continue;
            }
            for (const auto& path : std::exchange(media_let_go, {})) {
                if (!std::ranges::binary_search(owned, path)) {
                    std::error_code ec;
                    std::filesystem::remove(with.media / path, ec);
                    with.pieces.forget(path);
                }
            }
        }
    } catch (const std::exception& ex) {
        qCWarning(lc_pass) << "Media files that no record names were left on the disk:" << ex.what();
    }
}

void SyncPass::State::let_go(const Gate& gate)
{
    if (!a_while_since(let_go_at)) {
        return;
    }
    stop_if_asked();
    let_go_at = Clock::now();
    try {
        let_files_go(store, labels, gate, out.machine, held(), heard.members, now_utc());
    } catch (const std::exception& ex) {
        qCWarning(lc_pass) << "The sync folder of a library could not let go of old files:" << ex.what();
    }
}

/// Fills in what is so whatever the sync came to.
void SyncPass::State::tell(const Gate& gate)
{
    const auto joinable = labels.joinable(gate);
    out.in_snapshots = held_together(joinable);
    out.snapshot_bytes = 0;
    if (!joinable.empty()) {
        for (const auto& part : joinable.back().parts) {  // the oldest are first
            out.snapshot_bytes += part.size;
        }
    }
    std::map<std::string, Outcome::Refused> first;
    const auto refuse = [&](const FileId& file, const std::string& why, bool newer) {
        if (file.sequence <= count_of(held(), file.machine) || !gate.may_count(file.machine, file.sequence)) {
            return;
        }
        const auto [it, added] = first.try_emplace(file.machine, Outcome::Refused{file, why, newer});
        if (!added && file.sequence < it->second.file.sequence) {
            it->second = {file, why, newer};
        }
    };
    for (const auto& [file, why] : labels.refused()) {
        refuse(file, why, false);
    }
    for (const auto& [file, why] : passed_over) {
        if (!why.empty()) {
            refuse(file, why, false);
        }
    }
    for (const auto& [file, there] : labels.files()) {
        if (there.newer) {
            refuse(file, NewerFormat().what(), true);
        } else if (is_far_ahead(there.label, held()) && far_ahead.insert(file).second) {
            qCWarning(lc_pass) << "A change file waits for more files, its counter is far ahead:"
                               << change_file_name(library, file).name.c_str();
        }
    }
    std::ranges::transform(first, std::back_inserter(out.refused), [](auto& refused) { return refused.second; });
}

WrittenFile SyncPass::State::write_file(const FileChanges& changes)
{
    FileLabel label{.schema = db::k_schema_version,
                    .origin = {library, me.computer, now_utc()},
                    .file = changes.file,
                    .last = changes.last,
                    .counter = changes.counter,
                    .seen = changes.seen};
    if (from_the_first) {
        announce();
    }
    WrittenFile file;
    try {
        file = write_change_file(label.origin, changes, me.key);
    } catch (const RefusedFile& ex) {
        for (const auto& [id, change] : changes.records) {
            if (entry_size(id, change) > db::k_largest_record) {
                const auto row = db::read_record(db, id.table, id.key);
                throw RecordTooLarge(
                    noted_record(id.table, id.key, nullptr, row.value_or(nlohmann::json::object()), {}), ex.what());
            }
        }
        throw;
    }
    // When they are written again, the first is so first.
    written.erase(written.lower_bound(changes.file), written.end());
    const auto size = static_cast<std::int64_t>(file.text.size());
    written.emplace(changes.file, Written{std::move(label), size, weight_of(changes, size)});
    const auto weight = [](std::int64_t sum, const auto& one) { return sum + one.second.weight; };
    if (std::accumulate(written.begin(), written.end(), in_hand, weight) > with.long_go_bytes) {
        announce();
    }
    return file;
}

void SyncPass::State::store_files(const std::vector<WrittenFile>& sent)
{
    for (const auto& file : sent) {
        store.write(Numbered::Changes, file.file.machine, file.file.sequence, file.text);
        auto& there = written.at(file.file);
        take_in_hand(there.weight);
        labels.add(std::move(there.label), there.size);
        ++out.files_sent;
    }
    written.clear();
}

/// ``file`` is damaged here. Were it one this computer sent and has not folded in,
/// nothing else might say that its number was given.
void SyncPass::State::keep_number(const FileId& file)
{
    if (file.machine != out.machine || file.sequence <= count_of(held(), file.machine)) {
        return;
    }
    const auto key = std::string(k_sent) + file.machine;
    if (file.sequence > std::stoll(kept.state(key).value_or("0"))) {
        kept.set_state(key, std::to_string(file.sequence));
    }
}

void SyncPass::State::note(SyncWork work)
{
    media_let_go.merge(work.media_let_go);
    std::ranges::move(work.sent, std::back_inserter(out.sent));
    Changed changed;
    for (const auto& record : work.written) {
        changed.add(record.table, record.key);
    }
    if (!changed.empty()) {
        with.changed(changed);
    }
}

SyncPass::SyncPass(db::Database& db, SyncStore& store, std::string library, Identity me, SyncWith with)
    : state_(std::make_unique<State>(db, store, std::move(library), std::move(me), std::move(with)))
{
}

SyncPass::~SyncPass() = default;

Outcome SyncPass::run(const Heard& heard)
{
    return state_->run(heard);
}

void SyncPass::set_computer_name(std::string name)
{
    state_->me.computer = std::move(name);
}

}  // namespace seventhslide::sync
