#pragma once

// Worlds of computers syncing one library over the real connections, each a
// ``SyncNode`` in this process on loopback (node_test_helpers.hpp), meeting
// events and failures a seed draws (``make_script``): edits, joins, leaves,
// removals, restarts, dropped connections, pauses, stores failing as a disk
// can (fault_store.hpp), clocks jumping, roles changed, an older copy of a
// library folder put back, computers split in two groups. A signage machine
// is beside them in some. Then every failure is healed, the
// computers settle in rounds, and what they end with is judged (``judge``),
// each finding classed by the rounds it was seen in (``classify``).
//
// The script is the seed's alone. What runs is not: threads, sockets, timers
// and which call a chance fault meets go as they go, and an event's target
// is taken among the computers it can be done to as the run has them then
// (which are joined, which have a ready connection, in what order), so the
// same seed can meet different computers in two runs. A seed is a scenario,
// not a trace. Each computer's chance faults are drawn from the seed and the
// computer (``FaultPlan``'s seed). A failing seed is said with its script,
// its events' outcomes, the link's and the sync's log, and each computer's
// last 2000 store calls (``SeedResult::trace``).
//
// Each computer has one clock (``FakeClock``) for its link and its join's
// wait, as the app has: a move of the join's wait moves the link's time to
// let go of what went unanswered too, and the heal's move past that time
// ends any join's wait still running.

#include <seventhslide/link/library_sync.hpp>
#include <seventhslide/sync/replicated_state.hpp>

#include "fault_store.hpp"
#include "node_test_helpers.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::test::world {

using node_fixture::NodeHost;
using Time = std::chrono::steady_clock::time_point;

// ---- The script ----

/// What a world is made of besides its seed.
struct WorldConfig {
    /// Computers, the founder among them: 3 to 5; 0 to draw it.
    int nodes = 0;
    int events = 60;
    /// Store failures, and the heals between them.
    bool faults = true;
    /// A joining computer's join clock moved on by the join's wait each time
    /// it looks (off for a test that moves it by hand).
    bool move_join_clocks = true;
    /// A computer's wait for anything to come before it joins with nothing
    /// (``LibrarySync::Options::join_wait_ms``), before ``scaled``.
    int join_wait_ms = 2000;
    /// The whole world, its computers' starts, its events and ``finish``,
    /// within this many ms (``Deadline``, so scaled); 0 for no bound on the
    /// events, and ``finish`` within 120 s scaled. A test ctest runs gives
    /// one, so a failure is said before ctest stops it.
    int deadline_ms = 0;
    /// Its trace made even when nothing is found.
    bool trace_always = false;
};

enum class EventKind : std::uint8_t {
    Edit,
    Join,
    EarlyJoin,
    Leave,
    Remove,
    Rejoin,
    Restart,
    Drop,
    Slowdown,
    Pause,
    Fault,
    Heal,
    ClockJump,
    SyncNow,
    /// The founder makes an editor a viewer, or a viewer an editor.
    Role,
    /// A computer's library folder as it was when it was last started again
    /// is put back, or the database alone.
    PutBack,
    /// Every connection between two groups of computers is closed, and closed
    /// again as soon as it is ready.
    Split,
};

/// The faults a Fault event puts on one computer's stores.
enum class FaultKind : std::uint8_t {
    /// What chmod 000 on ``members/`` does, for a while.
    UnlistableMembers,
    /// Every listing of the stores fails, for a while.
    UnlistableAny,
    /// A folder that takes no new file, under one prefix.
    FolderPermission,
    /// Every write of every store fails.
    DiskFull,
    /// Reads fail, now and then.
    Unreadable,
    /// Reads are short, now and then; the file stays whole.
    MisRead,
    /// A file read is gone, now and then.
    Vanished,
    /// A file read is damaged on the disk, now and then.
    Damaged,
    Slow,
    /// The link's reads wait (a hung mount), a few, until let go.
    Held,
    /// A change file the library's thread writes lands, then the process
    /// stops: the computer is started again as soon as one has, and the
    /// Restart that is the next event is of it (``Event::target`` -1).
    LandedThenFails,
    /// From one call of its library's thread on every one fails, wherever its
    /// sync is by then: started again as for ``LandedThenFails``.
    StopsAtCall,
};

struct Event {
    EventKind kind = EventKind::Edit;
    /// Which computer: taken modulo those it can be done to, when it is.
    int target = 0;
    /// The time after it, in ms.
    int gap_ms = 0;
    /// For how many events a pause, a fault or a hold lasts.
    int lasting = 0;
    FaultKind fault = FaultKind::Unreadable;
    /// Of a folder permission fault, which folder (``k_prefixes``).
    int prefix = 0;
    /// Of a chance fault, in hundredths.
    int chance = 100;
    int slow_ms = 0;
    /// Of ``StopsAtCall``, how many calls come first.
    int calls = 0;
    /// Of a Drop, which connection; of a ClockJump, 0 for the link's
    /// unanswered time and 1 for the join's wait; of a join, a viewer's when
    /// it leaves 1 by 3; of a PutBack, the database alone when odd.
    int other = 0;
    /// Wait until it has taken: a join until it has joined, anything else
    /// until the world is quiet. Scripts written by hand use it; random ones
    /// do not.
    bool wait = false;
};

/// The folders a folder permission fault is on.
inline constexpr std::array<const char*, 5> k_prefixes{"changes/", "members/", "log/", "snapshot_index/",
                                                       "snapshot_parts/"};

struct Script {
    unsigned seed = 0;
    WorldConfig config;
    int nodes = 3;
    /// A signage machine besides, on the list from the start.
    bool signage = false;
    /// Every computer's libraries': how many change files before a snapshot
    /// is due, and whether old files go after every sync or never.
    std::int64_t snapshot_after = 200;
    bool prune_every_sync = false;
    std::vector<Event> events;
};

/// The script of ``seed``, whole, before anything runs: drawn with
/// ``std::mt19937`` and ``%`` alone, the same with every standard library.
[[nodiscard]] Script make_script(unsigned seed, const WorldConfig& config);
/// The seed edit ``event`` of a world draws its own edits from.
[[nodiscard]] unsigned edit_seed(unsigned seed, std::size_t event);
[[nodiscard]] std::string event_name(EventKind kind);
[[nodiscard]] std::string fault_kind_name(FaultKind kind);
[[nodiscard]] std::string to_string(const Event& event);
/// The script, an event a line.
[[nodiscard]] std::string to_string(const Script& script);

/// Whether a library's problem (``LibrarySync::Report::problem``) is that
/// its member list cannot be read (``sync::MemberList::unreadable``): its
/// thread then waits for the list's own retry. By the words member_list.cpp
/// gives it, which a test reads back from a real read.
[[nodiscard]] bool list_unreadable_problem(std::string_view problem);

/// The store's path (fault_store.hpp) of what a connection names ``name``
/// (``change/<m>/<n>``, ``member/``, ``log/``, ``admin_key/``,
/// ``snapshot/``, ``part/``); the name as it is when it is none of those.
[[nodiscard]] std::string store_path(std::string_view name);

// ---- What the world ended with ----

/// One computer's store of the library, as read through a plain folder
/// store: each file by its path (``fault_store.hpp``), and whether the copy
/// is whole (a numbered file or a snapshot's index unseals, a part hashes to
/// its name).
struct StoreRead {
    std::map<std::string, bool> files;
    /// The member list entries, as a connection names them, and by their computer and number.
    std::map<std::string, std::string> entries;
    /// Change files let go of, by computer.
    std::map<std::string, std::int64_t> dropped_through;
    /// Of each whole snapshot index, by its path, the change files it holds,
    /// by computer, and its parts.
    std::map<std::string, std::map<std::string, std::int64_t>> snapshot_files;
    std::map<std::string, std::vector<std::string>> snapshot_parts;
    /// Whether the locked admin key, used here, is said to be damaged.
    bool says_key_damaged = false;
    /// Why it could not be read; empty when it could.
    std::string unreadable;
};

/// A Bad refusal one computer made (the link's debug line).
struct Refusal {
    Time at;
    /// What the connection named it, a member list entry by its computer and number, and
    /// the computer that sent it, by its hello (``Peer::machine``).
    std::string name;
    std::string sender;
    /// In the gate's words.
    std::string why{};
};

/// One computer as the world read it.
struct NodeRead {
    std::string name;
    /// Its machine id in the library now; empty when it holds none.
    std::string machine;
    /// It runs, and holds the library.
    bool holds = false;
    /// It holds the library, and is on the founder's list, not removed.
    bool live = false;
    /// Its library thread's report.
    bool joined = false;
    bool unsent = false;
    std::string problem;
    /// What the server's status would say of the library here.
    std::string words;
    /// A signage machine, which is to hold the list alone; whether it has a
    /// database or a media folder.
    bool list_only = false;
    bool more_than_the_list = false;
    /// The computers one of whose change files it refused, and those whose files
    /// it waits for.
    std::vector<std::string> refused;
    std::vector<std::string> waits;
    std::map<std::string, std::int64_t> applied;
    std::string trouble;
    bool not_held = false;
    /// The round's wait on its member list's own retry ran out of time
    /// before the retry was due: its findings are not judged, and it is
    /// reported (``notes``).
    bool still_waiting_on_list = false;
    /// Of each leave it made, the machine id that left, when the leave
    /// never reached the founder's list.
    std::vector<std::string> leaves_lost;
    StoreRead store;
    /// What its library's rows say, by a name for each: the records, the media
    /// files declared, and what is marked to be sent.
    std::optional<std::map<std::string, std::string>> library;
    /// The titles of the songs in it, by uid.
    std::map<std::string, std::string> songs;
    /// It holds the library, and is not on the founder's list at all.
    bool unlisted = false;
    /// Why it wrote no snapshot when one was due.
    std::string snapshot_problem;
    /// The media files whole in its folder, by path, and those it still misses.
    std::set<std::string> media;
    std::set<std::string> missing;
    /// What it holds of what was synced.
    seventhslide::sync::ReplicatedState state;
};

/// One computer over the whole run, its restarts and rejoins too.
struct Life {
    std::string name;
    /// What it says in its hello, the same at every start.
    std::string hello;
    /// Every machine id it held the library under.
    std::vector<std::string> machines;
    /// Every call of its stores, and every file a fault touched
    /// (``FaultPlan``).
    std::vector<Call> calls;
    std::vector<Touched> touched;
    /// Its stores' calls on the window's thread up to the heal, by op: the
    /// product's own, before the world's settle polls ``others_lack_own``.
    std::map<StoreOp, int> window_calls;
    /// When it was looked at, and whether it had a ready connection then.
    std::vector<std::pair<Time, bool>> ready;
    std::vector<Refusal> refusals;
    /// Every ``refused`` the link emitted, Bad or not.
    int refused = 0;
    /// Why each of its connections closed; to which computer (its hello's id,
    /// empty before one), and when.
    std::vector<std::string> closes;
    std::vector<std::pair<std::string, Time>> closed_at;
    /// Each library folder let go of for good, and when.
    std::vector<std::pair<std::filesystem::path, Time>> let_go;
};

/// What an event or a settle step threw out of the event loop.
struct Thrown {
    int event = -1;
    std::string what;
};

struct WorldState {
    std::vector<NodeRead> nodes;
    std::vector<Life> lives;
    /// The founder's final list: each computer on it by machine id, whether
    /// it is removed, and how many of its change files count.
    struct Listed {
        bool removed = false;
        std::int64_t files_kept = 0;
        bool editor = true;
    };
    std::map<std::string, Listed> listed;
    /// Why the founder's list could not be read; empty when it could.
    std::string list_unreadable;
    /// The parts of the settle that were still true at its end, by
    /// computer; none when it settled.
    std::map<std::string, std::string> never_quiet;
    /// By computer, how many of its change files an editor on the list held when
    /// everything was healed.
    std::map<std::string, std::int64_t> kept;
    /// A song that an edit added: which edit, the machine ids of its computer, and the
    /// title that computer gave it last, empty where that may not have been sent.
    struct Song {
        std::string edit;
        std::vector<std::string> machines;
        std::string title{};
    };
    /// Those that all are to hold, by uid.
    std::map<std::string, Song> songs;
    /// The machine ids of those made an editor on the way.
    std::set<std::string> made_editors;
    /// What computers did, by name, while there was nothing left to do.
    std::map<std::string, std::string> never_still;
    /// Those that waited for others, by name, and had no word for it.
    std::map<std::string, std::string> silent;
    /// Those told to join again though nothing had been done to them that calls for it.
    std::map<std::string, std::string> told_wrongly;
    std::vector<Thrown> thrown;
};

// ---- The judge ----

enum class Cause : std::uint8_t {
    ThrownOutOfLoop,
    NeverQuiet,
    StoresDiffer,
    LetGoNeeded,
    AppliedDiffer,
    NotJoined,
    RecordsDiffer,
    TroubleLeft,
    RefusedHonest,
    ClosedOnStore,
    /// The founder's own member list cannot be read after the heal.
    FounderListUnreadable,
    /// What an editor held is not held by all.
    Lost,
    /// It waits, or is not up to date, at the end; or waited and did not say so.
    Waits,
    /// It goes on syncing with nothing to do.
    NeverStill,
    /// A signage machine has another list, or more than it.
    ListWrong,
};

[[nodiscard]] std::string cause_name(Cause cause);

struct Finding {
    Cause cause = Cause::NeverQuiet;
    /// Its computer, and its file or peer: with the cause, what it is across
    /// rounds.
    std::string node;
    std::string what;
    /// How it showed: not part of what it is.
    std::string detail;
    /// Every file it names was lost to a fault, or waits on one: said, not
    /// counted.
    bool explained = false;

    [[nodiscard]] bool same(const Finding& other) const
    {
        return cause == other.cause && node == other.node && what == other.what;
    }
};

/// What ``state`` shows wrong. Pure.
[[nodiscard]] std::vector<Finding> judge(const WorldState& state);

/// A counted file no live store holds whose every copy a fault ended.
struct LostFile {
    std::string path;
    /// What ended each copy, a line each.
    std::vector<std::string> ended_by;
    /// How long it was the only copy while its writer had a ready connection.
    std::chrono::milliseconds alone{};
};

/// The counted files lost to faults (``judge``'s excuse). Pure.
[[nodiscard]] std::vector<LostFile> lost_to_fault(const WorldState& state);

/// What ``state`` shows that is reported and not judged: damaged copies
/// still listed, refusals, leaves that never arrived, computers still waiting
/// on their list, store calls on the window's thread. Pure.
[[nodiscard]] std::vector<std::string> notes(const WorldState& state);

/// How a finding showed over the rounds.
enum class Seen : std::uint8_t {
    /// At the end, after the drop too: by its cause.
    End,
    /// Only after every connection dropped.
    AfterDrop,
    /// In the last two rounds, gone after the drop.
    StallUntilReconnect,
    /// From round 0 to some round, then gone: gone at a Sync Now.
    StallUntilNudge,
    Flapping,
};

[[nodiscard]] std::string seen_name(Seen seen);

struct Judged {
    Finding finding;
    Seen seen = Seen::End;
    std::vector<int> rounds;
    bool in_drop = false;
};

/// Each finding of ``rounds`` (0 to the last, L) and ``drop`` once, by the
/// first rule that fits it: in the drop and in L; in the drop alone; in L
/// and L-1; in rounds 0 to k and none after; any other. Pure.
[[nodiscard]] std::vector<Judged> classify(const std::vector<std::vector<Finding>>& rounds,
                                           const std::vector<Finding>& drop);

// ---- Running ----

/// What came of one seed.
struct SeedResult {
    unsigned seed = 0;
    /// Every finding, explained ones too.
    std::vector<Judged> judged;
    std::vector<LostFile> lost;
    /// Reported, not judged: damaged copies still listed, refusals, leaves that
    /// never arrived, calls on the window's thread.
    std::vector<std::string> notes;
    std::vector<Thrown> thrown;
    /// What each event came to, in turn.
    std::vector<std::string> outcomes;
    /// How many events of each kind were done, by ``event_name``, and how many
    /// computers were stopped at a call of their store (``stopped``).
    std::map<std::string, int> done;
    /// The founder's list could not be read at the end: nobody was judged.
    bool not_judged = false;
    /// The computers round 0 stopped waiting on before their list's retry.
    std::vector<std::string> still_waiting_on_list;
    /// The script, each event's outcome, and the logs and calls before the
    /// first finding's round: made when something is found
    /// (``WorldConfig::trace_always``).
    std::string trace;
    std::chrono::milliseconds took{};

    /// Its findings that count: not explained.
    [[nodiscard]] std::vector<Judged> counted() const;
};

/// A world: its computers, made from a script, run event by event, then
/// healed, settled in rounds and judged.
class World {
public:
    explicit World(Script script);
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = delete;
    World& operator=(World&&) = delete;

    /// The founder's library is founded, filled from the seed, and put
    /// online; then each event, as the script has it.
    SeedResult run();

    // What a test that drives a world by hand needs.
    void found();
    /// Event ``i`` of the script, and its gap: false when it threw.
    bool apply(std::size_t i);
    [[nodiscard]] std::string uid() const;
    [[nodiscard]] NodeHost& host(int node);
    [[nodiscard]] const seventhslide::crypto::SigningKey& admin() const;
    /// The world healed, settled in rounds and judged.
    SeedResult finish();
    /// The world as it is now, read (``judge``'s input).
    [[nodiscard]] WorldState read();
    /// What is left of the world's deadline (``WorldConfig::deadline_ms``),
    /// in ms; a minute when it has none.
    [[nodiscard]] int left() const;
    /// When the world first logged a line ``matches`` takes, if it did.
    [[nodiscard]] std::optional<Time> logged(const std::function<bool(const std::string&)>& matches) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// The table of many seeds: a line per failing seed, then each cause with
/// its seeds and the track it points at, then the stalls, the flapping, the
/// files lost to faults and the notes.
[[nodiscard]] std::string report(const std::vector<SeedResult>& results);

}  // namespace seventhslide::test::world
