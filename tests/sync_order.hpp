#pragma once

// The arrival-order test's replay and judge (test_sync_engine.cpp, "[.order]"):
// every change file and snapshot a history of editing computers made, kept
// (the SET); fresh computers that hold the library fed them in other orders,
// batchings and through snapshots; what every computer ends with, compared;
// and the report. It knows nothing of the history's computers but their
// stores and libraries. The bodies are in sync_order.cpp.

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/sync/sync_engine.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "test_temp_dir.hpp"

#include <nlohmann/json.hpp>

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace seventhslide::test::order {

// ---- The SET: every change file and snapshot a history made ----

/// A change file's name in a store: its writer and its number.
struct FileName {
    std::string machine;
    std::int64_t sequence = 0;

    friend auto operator<=>(const FileName&, const FileName&) = default;
};

/// A change file kept, with what the report shows of it.
struct ArchivedFile {
    std::string bytes;
    /// What it was made on top of.
    std::map<std::string, std::int64_t> seen;
    /// What one of its changes did to a record.
    struct Touch {
        std::string table;
        std::string key;
        bool deleted = false;
        /// The fields it set.
        std::vector<std::string> fields;
        nlohmann::json document;
    };
    std::vector<Touch> changes;
    /// The media files it declares.
    std::vector<db::MediaDigest> media;
};

/// A snapshot kept: its index and parts as stored, and what it holds.
struct ArchivedSnapshot {
    sync::SnapshotName name;
    std::string index;
    /// Its parts' bytes, by SHA-256.
    std::map<std::string, std::string> parts;
    /// Its label's change files, by computer.
    std::map<std::string, std::int64_t> files;
    /// Written before the history settled.
    bool mid_history = false;
    /// The newest once the history ended, holding every file.
    bool final = false;
};

/// Every change file and snapshot any store of a history ever had.
struct Archive {
    std::map<FileName, ArchivedFile> files;
    /// Oldest first (``sync::older``).
    std::vector<ArchivedSnapshot> snapshots;

    /// Take in what ``store`` has and this lacks.
    void harvest(sync::SyncStore& store);
    [[nodiscard]] const ArchivedSnapshot* snapshot(const sync::SnapshotName& name) const;
    /// Each computer's last change file.
    [[nodiscard]] std::map<std::string, std::int64_t> last() const;
    /// Every snapshot kept so far was written before the history settled.
    void mark_mid_history();
    /// The newest snapshot is the final one when it holds every file;
    /// whether it does.
    bool mark_final();
    /// The snapshots written before the history settled, oldest first.
    [[nodiscard]] std::vector<const ArchivedSnapshot*> mid_history() const;
    [[nodiscard]] const ArchivedSnapshot* final_snapshot() const;
};

/// Whether ``snapshot`` holds change file ``file``.
[[nodiscard]] bool holds(const ArchivedSnapshot& snapshot, const FileName& file);

/// How many Bibles one editor deleted while another renamed or used them,
/// neither having seen the other's change (``seen``): the case where an
/// edit or a use keeps a deleted Bible.
[[nodiscard]] int bible_pairs(const Archive& archive);

/// How many fields of records were last set by two computers or more at
/// once: writes of the field that no other write of it had seen. The
/// order such writes arrive in must not decide the field's value; that is
/// what the merge's "a later change to it is here already" settles.
[[nodiscard]] int split_fields(const Archive& archive);

// ---- Scripts: what a fresh computer is fed, in what order ----

/// The computer syncs; ``may_catch_up`` as the link says nothing more is on
/// its way.
struct Sync {
    bool may_catch_up = false;

    friend bool operator==(const Sync&, const Sync&) = default;
};

/// A change file arriving, a snapshot arriving, or a sync.
using Arrival = std::variant<FileName, sync::SnapshotName, Sync>;

/// How the ``catch-up`` holder's script was made: every file but
/// ``machine``'s from ``from`` on, then ``snapshot``, which holds file
/// ``from``, then the rest.
struct CatchUpPlan {
    sync::SnapshotName snapshot;
    std::string machine;
    std::int64_t from = 0;

    friend bool operator==(const CatchUpPlan&, const CatchUpPlan&) = default;
};

/// A snapshot to join from, if any, then the arrivals in order.
struct Script {
    std::optional<sync::SnapshotName> join;
    std::vector<Arrival> arrivals;
    std::optional<CatchUpPlan> catch_up;

    friend bool operator==(const Script&, const Script&) = default;
};

/// The kinds of fresh computer, by number (``holder_kind``).
enum class HolderKind : std::uint8_t { AtOnce, OneByOne, MidSnapshot, JoinsFinal, CatchUp, Random };

[[nodiscard]] HolderKind holder_kind(int h);
/// Holder ``h``'s name in the report, which says how its script is made.
[[nodiscard]] std::string holder_label(int h);

/// One draw below ``n``: the generator's number taken modulo, as
/// ``RandomEdits::below`` draws, the same with every standard library.
[[nodiscard]] int below(std::mt19937& rng, int n);

/// ``items`` in an order drawn from ``rng`` (Fisher-Yates, by ``below``).
template <class T>
void shuffle(std::vector<T>& items, std::mt19937& rng)
{
    for (auto i = static_cast<int>(items.size()); i > 1; --i) {
        std::swap(items[static_cast<std::size_t>(i - 1)], items[static_cast<std::size_t>(below(rng, i))]);
    }
}

/// Whether a store holding ``there`` stores ``name``: only one newer than
/// all of them.
[[nodiscard]] bool stores(const std::vector<sync::SnapshotName>& there, const sync::SnapshotName& name);

/// A script for a fresh computer of ``kind``, drawn from ``rng``, of
/// ``archive``'s files and snapshots.
[[nodiscard]] Script make_script(const Archive& archive, HolderKind kind, std::mt19937& rng);

/// ``script`` in a line: ``join <snapshot>``, then ``m#n`` for a file,
/// ``[m/files]`` for a snapshot, ``|`` for a sync and ``|+`` for one that
/// may catch up.
[[nodiscard]] std::string describe(const Script& script);

// ---- What a library holds, compared ----

/// What two libraries are compared by, in the order a record's difference
/// is named by (``compare``).
enum class Aspect : std::uint8_t { Applied, Alive, Document, Versions, Held, Media, Counter, Rows, Marked };

[[nodiscard]] std::string_view aspect_name(Aspect a);

/// Where a library holds a value: an aspect of ``table``'s ``key``. The
/// table is "-" for what is no record's: a computer's files applied (the
/// key the computer), a media file (its path), the counter (key "-").
struct Place {
    Aspect aspect = Aspect::Applied;
    std::string table;
    std::string key;

    friend auto operator<=>(const Place&, const Place&) = default;
};

/// What two computers that applied the same files must agree on, as text
/// by place; nothing where a library holds nothing.
///
/// - Applied: each computer's change files applied (none left out as 0).
/// - Alive, Document, Versions: each shared copy, "live" or "deleted", its
///   document and its versions. A blank copy (only an id kept) is none.
/// - Held: the changes held for the record, each with its file.
/// - Media: each media declaration's size, root and version.
/// - Counter: the version counter, where it is compared (not an editor's).
/// - Rows: each record as read here ("none" when it reads as none).
/// - Marked: "marked" for each record marked as changed here.
struct LibraryState {
    std::map<Place, std::string> values;

    [[nodiscard]] std::string value(const Place& place) const;
    [[nodiscard]] std::string value(Aspect aspect, const std::string& table, const std::string& key) const
    {
        return value({aspect, table, key});
    }
    /// The files applied, by computer.
    [[nodiscard]] std::map<std::string, std::int64_t> applied() const;
    /// Everything held in ``aspect`` let go of.
    void forget(Aspect aspect);

    friend bool operator==(const LibraryState&, const LibraryState&) = default;
};

[[nodiscard]] LibraryState state_of(db::Database& db);

/// One way two libraries differ: in ``aspect``, at ``table``'s ``key``.
struct Difference {
    Aspect aspect = Aspect::Applied;
    std::string table;
    std::string key;

    friend bool operator==(const Difference&, const Difference&) = default;
};

/// Every way ``a`` and ``b`` differ: a key once, by the first aspect it
/// differs in; and each record marked on one and not the other, besides (a
/// record marked here reads as it does here, so its row differs too). The
/// counter only when both have one.
[[nodiscard]] std::vector<Difference> compare(const LibraryState& a, const LibraryState& b);

// ---- Holders: fresh computers fed a script ----

/// A computer new to the library that holds it and edits nothing, as a
/// server does: its own folder, store, library in memory and engine.
struct Holder {
    TempDir root;
    sync::FolderStore store{root.path / "sync"};
    db::Database db;
    sync::SyncEngine engine;

    explicit Holder(const std::string& machine);
};

/// What a holder ended with after its script.
struct HolderRun {
    LibraryState state;
    /// After one more sync with nothing new: the same, or the engine changed
    /// the library while idle.
    LibraryState after_idle;
    /// The sync that ``state`` was taken after.
    sync::SyncResult last;
    /// The files applied once joined, and after each sync (the last is the
    /// closing one, after every file was brought).
    std::map<std::string, std::int64_t> applied_at_join;
    std::vector<std::map<std::string, std::int64_t>> applied_by_sync;
    /// Whether any of its syncs caught up from a snapshot, and how many did
    /// onto a library with files applied already.
    bool caught_up = false;
    int partial_catch_ups = 0;
    /// The script was not played as written, or the catch-up holder's
    /// construction did not hold: the harness's fault.
    std::string harness;
    /// By step ("Join", "CatchUp"): what the engine did not do of what the
    /// script set up, and why, as it said.
    std::map<std::string, std::string> refused;
};

/// Feed ``holder`` ``script`` of ``archive``'s files, as computers of
/// ``library``: its join snapshot, the join, then each arrival (a snapshot
/// stored only when newer than any there, parts first); then every file not
/// yet delivered and a sync. The state is taken then, and again after a sync
/// with nothing new. What each step was to do is checked as it goes.
[[nodiscard]] HolderRun run_script(Holder& holder, const Archive& archive, const Script& script,
                                   std::string_view library);

// ---- Findings ----

/// What a compared computer is in the history.
enum class ActorRole : std::uint8_t { Editor, Server, Holder };

/// A computer whose library is compared: a history's, or a holder.
struct Actor {
    std::string label;
    ActorRole role = ActorRole::Holder;
    LibraryState state;
    /// Why it has not applied the whole SET; empty when it has.
    std::string incomplete;
    /// A holder's state after an idle sync.
    std::optional<LibraryState> after_idle;
};

/// Why a computer that ended with ``state`` after ``last`` has not applied
/// every file of ``archive``; empty when it has.
[[nodiscard]] std::string incomplete_of(const LibraryState& state, const sync::SyncResult& last,
                                        const Archive& archive);

/// What the run found wrong: of ``kind`` (the report's class: which
/// invariant, or what else went wrong), in ``aspect`` of ``table``, the
/// computers split into classes of equal state; one ``key`` it differs at,
/// and its value in each class.
struct Finding {
    std::string kind;
    std::string aspect;
    std::string table;
    std::vector<std::vector<std::string>> classes;
    std::string key;
    std::vector<std::string> values;
    /// What else is known: a message, a reason.
    std::string note;

    friend bool operator==(const Finding&, const Finding&) = default;
};

/// ``classes`` as ``{a, b} | {c}``.
[[nodiscard]] std::string partition_text(const std::vector<std::vector<std::string>>& classes);
[[nodiscard]] std::string finding_text(const Finding& f);

/// What ``actors``, every one fed the same SET, disagree on, and which
/// invariant each disagreement breaks. A record is named once: by the first
/// aspect the holders and the server split on (``order``), else by the
/// first any computer differs in (``live``).
[[nodiscard]] std::vector<Finding> classify(const std::vector<Actor>& actors);

/// The finding of a seed that threw.
[[nodiscard]] Finding threw(const std::string& what);

// ---- A seed's run, and many ----

/// What one seed's history made: the H1 quantities.
struct Counts {
    int files = 0;
    int mid_snapshots = 0;
    /// Whether the newest snapshot at the end held every file.
    bool final_snapshot = false;
    int let_go = 0;
    /// Syncs that caught up onto a library with files applied already: by
    /// holders, and in the history.
    int holder_catch_ups = 0;
    int history_catch_ups = 0;
    /// Bibles deleted on one editor and renamed or used on another, neither
    /// knowing (``bible_pairs``).
    int bible_pairs = 0;
    /// Fields last set on two computers at once (``split_fields``).
    int split_fields = 0;
    /// Change files written while settling.
    int settling_files = 0;
};

/// One seed of the arrival-order test.
struct SeedRun {
    unsigned seed = 0;
    Counts counts;
    std::vector<Finding> findings;
    std::vector<Actor> actors;
    /// The holders' scripts, by label.
    std::map<std::string, Script> scripts;
    Archive archive;
    double seconds = 0;
};

/// ``label`` without the "+catch-up" a random holder's label gains when it
/// caught up, which the engine decides.
[[nodiscard]] std::string plain_label(std::string label);

/// Feed fresh holders ``archive``'s files of ``library``: ``holders`` of them
/// by the kinds ``holder_kind`` gives, each drawing from ``{seed, h}``, and
/// one by the server's own arrivals (``server``); then judge every actor.
void replay(SeedRun& run, std::string_view library, int holders, const Script& server);

/// The change files of ``archive`` that touch ``table``'s ``key``, and the
/// snapshots that hold it.
[[nodiscard]] std::string trace(const Archive& archive, const std::string& table, const std::string& key);

/// The red seed's block in the report: its numbers and findings, and with
/// ``detail`` each finding's example key, its trace and the scripts of the
/// holders outside the largest class.
[[nodiscard]] std::string seed_report(const SeedRun& run, bool detail);

/// A red seed as one JSON line, to compare the red seeds of two commits:
/// labels without "+catch-up", and which holders caught up apart.
[[nodiscard]] std::string json_line(const SeedRun& run);

/// What many seeds found, and how much their histories exercised.
class Summary {
public:
    void add(const SeedRun& run);
    [[nodiscard]] int red() const { return red_; }
    [[nodiscard]] std::string text() const;

private:
    using Seeds = std::map<std::string, std::vector<unsigned>>;

    int seeds_ = 0;
    int red_ = 0;
    double seconds_ = 0;
    Counts total_;
    int seeds_no_mid_ = 0;
    int seeds_no_final_ = 0;
    int seeds_let_go_ = 0;
    int seeds_bible_ = 0;
    int seeds_split_ = 0;
    Seeds by_class_;
    Seeds by_place_;
    Seeds by_partition_;
};

}  // namespace seventhslide::test::order
