#pragma once

// A store that fails as a disk or a synced folder can, for the sync tests:
// ``FaultStore`` passes every call to a library's real store, and fails the
// ones a ``FaultPlan`` names the way that store fails when the disk under it
// does. Each fault is one ``FolderStore`` gives (a folder that cannot be read,
// one that takes no new file, a file gone, damaged or read wrong); a call the
// folder answers whatever the disk (a file there already, a bad name) is the
// folder's; where the folder answers a changed disk itself, the fault changes
// the disk and lets the folder answer. What is thrown is the folder's words,
// with the real path. A plan is one computer's: every store of it goes by the
// same rules, each rule may name which (``StoreRole``), and the plan keeps
// every call made, with what came of it, for the test to read.
//
// Not in the plan: what a library's thread asks of the folder itself
// (``FolderStore::remove_old_temps``, which can put back a part a stopped
// remove left as ``.going``, and ``remove_old_snapshots``), and the
// ``FolderStore``s no ``LibrarySync::Options::store`` reaches: the server's
// leave path and the app's ``synced_as``. ``SyncNode``'s hold check is
// reached, as ``StoreRole::Hold``.
//
// Permissions are compared with these faults by the fault store's own tests
// alone, on POSIX and not as root (tests/test_fault_store.cpp).

#include <seventhslide/link/library_sync.hpp>
#include <seventhslide/sync/sync_store.hpp>
#include <seventhslide/util/enum_names.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <atomic>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace seventhslide::test {

using link::StoreRole;

/// A call of ``sync::SyncStore``, by what it does. ``WritePart`` is
/// ``write_part`` and ``write_checked_part`` alike.
enum class StoreOp {
    Machines,
    Sequences,
    Read,
    Write,
    SetAside,
    DropChangesThrough,
    DroppedThrough,
    Snapshots,
    ReadSnapshot,
    WriteSnapshot,
    RemoveSnapshot,
    SetAsideSnapshot,
    Parts,
    KeepPart,
    ReadPart,
    WritePart,
    RemovePart,
    SetAsidePart,
    AdminKeys,
    ReadAdminKey,
    WriteAdminKey,
};

/// Whether ``table`` has a row for each enumerator up to ``last``, in turn.
template <class Table, class E>
[[nodiscard]] consteval bool in_order(const Table& table, E last)
{
    std::size_t i = 0;
    for (const auto& row : table) {
        if (static_cast<std::size_t>(row.value) != i++) {
            return false;
        }
    }
    return i == static_cast<std::size_t>(last) + 1;
}

/// Every op, in turn, and its name.
inline constexpr util::Named<StoreOp> k_store_ops[] = {
    {StoreOp::Machines, "Machines"},
    {StoreOp::Sequences, "Sequences"},
    {StoreOp::Read, "Read"},
    {StoreOp::Write, "Write"},
    {StoreOp::SetAside, "SetAside"},
    {StoreOp::DropChangesThrough, "DropChangesThrough"},
    {StoreOp::DroppedThrough, "DroppedThrough"},
    {StoreOp::Snapshots, "Snapshots"},
    {StoreOp::ReadSnapshot, "ReadSnapshot"},
    {StoreOp::WriteSnapshot, "WriteSnapshot"},
    {StoreOp::RemoveSnapshot, "RemoveSnapshot"},
    {StoreOp::SetAsideSnapshot, "SetAsideSnapshot"},
    {StoreOp::Parts, "Parts"},
    {StoreOp::KeepPart, "KeepPart"},
    {StoreOp::ReadPart, "ReadPart"},
    {StoreOp::WritePart, "WritePart"},
    {StoreOp::RemovePart, "RemovePart"},
    {StoreOp::SetAsidePart, "SetAsidePart"},
    {StoreOp::AdminKeys, "AdminKeys"},
    {StoreOp::ReadAdminKey, "ReadAdminKey"},
    {StoreOp::WriteAdminKey, "WriteAdminKey"},
};
static_assert(in_order(k_store_ops, StoreOp::WriteAdminKey));

/// Whether ``op`` reads a file, writes one, or sets one aside.
[[nodiscard]] bool is_read(StoreOp op);
[[nodiscard]] bool is_write(StoreOp op);
[[nodiscard]] bool is_set_aside(StoreOp op);

/// How the folder names its file ``number`` (``0000000003.json``).
[[nodiscard]] std::string numbered_file_name(std::int64_t number);
/// Likewise a member list entry.
[[nodiscard]] std::string entry_file_name(std::int64_t number, const std::string& digest);

/// How a call fails, each as ``FolderStore`` does when the disk under it
/// does (``FaultPlan::add`` refuses the others):
/// - ``Unreadable``: the folder cannot be read at all (``chmod 000``, or
///   held by another program). A listing or read throws
///   ``StoreUnreadable``; a change file's write and ``DropChangesThrough``
///   too (``dropped`` could not be read); ``KeepPart`` answers false; any
///   other write throws ``std::runtime_error``, whatever is there; a remove
///   answers false and a set-aside does nothing.
/// - ``WriteFails``: the folder is read-only (or the disk full, for its
///   writes): a write throws ``std::runtime_error`` and nothing lands; a
///   remove answers false and a set-aside does nothing, the file staying. A
///   call the folder answers without writing is the folder's: a write of a
///   file there already, or of a change file let go of (``AlreadyThere``), of
///   a part there with the same bytes (it returns), a remove or a set-aside
///   of a file not there.
/// - ``LandedThenFails``: the write lands, then throws: a process stopped
///   just after its rename. Of ``DropChangesThrough``, the mark is written
///   and no file goes, then it throws ``StoreUnreadable``. A write the folder
///   answers without writing is the folder's, as for ``WriteFails``.
/// - ``Vanished``: the file is removed from the disk, then read (which throws
///   ``StoreUnreadable``); of a set-aside, the move fails and the file is
///   removed instead, and the folder is not called.
/// - ``Damaged``: the file on the disk is damaged (``FaultRule::damage``), for
///   good, then read.
/// - ``MisRead``: this read is damaged likewise; the file stays whole.
/// - ``Slow``: the call waits ``FaultRule::slow`` first (``FaultPlan::clear``
///   cuts it short).
/// - ``Held``: the call waits until the plan lets it (``FaultPlan::let``).
/// ``Vanished``, ``Damaged`` and ``MisRead`` act only on a file that is there.
/// Whether the folder answers a call itself, or its file is there, is looked
/// at on the disk as the call begins, before the plan's lock, and again once
/// its ``before`` hooks have run: one the folder answers by then goes to the
/// folder, though the rule counted it as met (``fired``, and the call's
/// ``fault``).
enum class Fault { Unreadable, WriteFails, LandedThenFails, Vanished, Damaged, MisRead, Slow, Held };

/// What ``Damaged`` and ``MisRead`` do to a file:
/// - ``Changed``: one byte of it changes, its length kept (bit rot, or a read
///   given stale bytes). In a JSON file, a letter or digit of its longest
///   string value changes to another of its kind (a hex digit stays one), so
///   the file still parses and only its hash tells.
/// - ``Cut``: it is cut to its first half (a write or read cut short).
enum class Damage { Changed, Cut };

/// "Permission denied", as a folder that cannot be listed says it: the same
/// words (``std::errc::permission_denied``'s) on every platform. A real
/// Windows folder may say it in the system's words; the fault store does not
/// try to.
[[nodiscard]] std::string denied();

[[nodiscard]] std::string op_name(StoreOp op);
[[nodiscard]] std::string fault_name(Fault fault);
[[nodiscard]] const char* role_name(StoreRole role);

/// Which calls a rule fails, and how. A call matches when its op is one of
/// ``ops``, it is ``under`` (``under_path``), and its store is one of
/// ``stores``. Paths name what a call is about as the folder does, numbers
/// as numbers: ``changes/`` (its machines), ``changes/<m>/`` (their
/// numbers), ``changes/<m>/<n>``, ``changes/<m>/dropped``; likewise
/// ``members/`` and ``log/``; ``snapshot_index/`` (which lists each
/// ``snapshot_index/<m>/`` too), ``snapshot_index/<m>/<files>``;
/// ``snapshot_parts/``, ``snapshot_parts/<sha256>``; ``admin_keys/``,
/// ``admin_keys/<fingerprint>``.
///
/// The rules are asked in the order added. The first whose fault a call meets
/// decides it: a later rule with a fault neither fails that call nor counts
/// it (so two faults do not compose, and a later rule's ``skip`` counts only
/// the calls earlier ones let by); a later rule without a fault still runs
/// its ``before``.
struct FaultRule {
    /// None: every op ``fault`` can happen to.
    std::vector<StoreOp> ops;
    /// A folder (ending in ``/``): every path in it; else one path, whole.
    /// Empty: any path.
    std::string under;
    /// None: every store.
    std::vector<StoreRole> stores;
    /// Matching calls let by first, among them calls the folder answers
    /// whatever the disk (``Fault``).
    int skip = 0;
    /// How many matching calls it fails, then it is spent; -1 until removed.
    /// A call the folder answers whatever the disk (``Fault``) is let by, and
    /// not counted here.
    int times = -1;
    /// Of each matching call: drawn from the plan's seed, the rule, the op,
    /// the path and how many calls of that op on that path the same store
    /// (role and folder) made before, so calls of other files and other
    /// stores do not change which fail. Two threads calling one store for one
    /// file do share that count.
    double chance = 1.0;
    /// ``skip`` and ``times`` counted for each path apart.
    bool each_path = false;
    /// None: ``before`` alone.
    std::optional<Fault> fault;
    std::chrono::milliseconds slow{};
    /// Of ``Damaged`` and ``MisRead``.
    Damage damage = Damage::Changed;
    /// Run at each call the rule fails, before anything else, outside the
    /// plan's lock: it may call the store again, and what it throws goes to
    /// the caller as it is.
    std::function<void(StoreOp, const std::string& path)> before;
};

/// A file a fault removed, damaged or read damaged.
struct Touched {
    std::filesystem::path root;
    std::string path;
    StoreOp op = StoreOp::Read;
    Fault fault = Fault::Vanished;
    StoreRole store = StoreRole::Link;
    std::chrono::steady_clock::time_point time;
};

/// A call made, as the plan saw it.
struct Call {
    StoreOp op = StoreOp::Read;
    std::string path;
    /// The folder of the store it was made on.
    std::filesystem::path root;
    StoreRole store = StoreRole::Link;
    std::thread::id thread;
    /// Made on the plan's own thread (the test's, every window's).
    bool window_thread = false;
    std::chrono::steady_clock::time_point begun;
    std::chrono::steady_clock::time_point ended;
    bool over = false;
    /// The fault it met, and the rule's id; none, -1.
    std::optional<Fault> fault;
    int rule = -1;
    /// What it answered, of a remove or ``KeepPart``.
    std::optional<bool> answer;
    /// What it threw: ``StoreUnreadable``, ``AlreadyThere``,
    /// ``runtime_error``, ``invalid_argument`` or ``exception``; empty when
    /// it returned.
    std::string threw;
    std::string message;
    /// Of ``DropChangesThrough``, the number it was given.
    std::int64_t through = 0;
    /// Of a set-aside or ``DropChangesThrough``, its files still in the
    /// folder after it (the paths of the change files up to ``through``).
    std::vector<std::string> still_there;
};

class FaultPlan;

/// Rules that go when this does (or at ``end``).
class Scoped {
public:
    Scoped(FaultPlan& plan, std::vector<int> ids) : plan_(&plan), ids_(std::move(ids)) {}
    Scoped(const Scoped&) = delete;
    Scoped& operator=(const Scoped&) = delete;
    Scoped(Scoped&& other) noexcept : plan_(std::exchange(other.plan_, nullptr)), ids_(std::move(other.ids_)) {}
    Scoped& operator=(Scoped&&) = delete;
    ~Scoped() { end(); }

    [[nodiscard]] const std::vector<int>& ids() const noexcept { return ids_; }
    /// The rules go now.
    void end();

private:
    FaultPlan* plan_;
    std::vector<int> ids_;
};

/// SplitMix64's step: what a plan draws its chances from, and what a test
/// that needs a seed of its own from one seed may draw it from.
[[nodiscard]] std::uint64_t splitmix(std::uint64_t x);

/// Whether ``path`` is ``under`` (``FaultRule::under``).
[[nodiscard]] bool under_path(std::string_view path, std::string_view under);

/// One computer's faults: its rules, and every call of its stores. Any thread
/// may use it. A test ends it with ``clear()`` before what calls its stores
/// waits for its threads: every store holds the plan, so nothing else lets a
/// held call go.
class FaultPlan {
public:
    /// Made on the test's thread, which is every window's: what is slowed or
    /// held is never slowed or held there.
    explicit FaultPlan(std::uint64_t seed = 1);
    FaultPlan(const FaultPlan&) = delete;
    FaultPlan& operator=(const FaultPlan&) = delete;

    /// The rule's id. Throws ``std::invalid_argument`` for a fault the folder
    /// cannot give on one of its ops.
    int add(FaultRule rule);
    [[nodiscard]] Scoped scoped(FaultRule rule);
    /// The rule goes. Calls it holds still wait: ``let_all`` or ``clear``
    /// lets them go.
    void remove(int id);
    /// Every rule goes; every call held is let go, and every slow call cut
    /// short. What was called and touched stays.
    void clear();

    /// Let the next ``n`` held calls go, of any rule, in the order they
    /// began: those held now first, then the next to come.
    void let(int n);
    /// Let the calls held now go (each that has met a ``Held`` rule, waiting
    /// or about to); one held later still waits.
    void let_all();
    /// How many calls are held now, waiting or about to.
    [[nodiscard]] int held() const;

    /// The calls of ``op`` begun on a path ``under`` (``under_path``).
    [[nodiscard]] int calls(StoreOp op, std::string_view under = {}) const;
    /// Likewise, ended, whether or not they threw.
    [[nodiscard]] int done(StoreOp op, std::string_view under = {}) const;
    /// Likewise, begun on the plan's own thread, whatever rule they met.
    [[nodiscard]] int on_window_thread(StoreOp op, std::string_view under = {}) const;
    /// Whether a rule there is now may fail an ``op``, or hold one.
    [[nodiscard]] bool asks_of(StoreOp op) const;
    /// How many calls rule ``rule`` failed (each of every rule, for -1).
    [[nodiscard]] int fired(int rule = -1) const;
    /// How many calls rule ``rule``, ``Slow`` or ``Held``, would have slowed
    /// or held but let by on the plan's own thread.
    [[nodiscard]] int passed(int rule) const;
    /// Every file a fault removed, damaged or read damaged, in turn.
    [[nodiscard]] std::vector<Touched> touched() const;
    /// Every call, in the order begun.
    [[nodiscard]] std::vector<Call> calls_made() const;
    /// How many shared log entries each ``write_log`` was given, in turn.
    [[nodiscard]] std::vector<std::size_t> log_writes() const;
    /// ``calls_made``, a line each.
    [[nodiscard]] std::string trace() const;

private:
    friend class FaultStore;

    struct Rule {
        int id = 0;
        FaultRule rule;
        /// Calls it matched, and calls it failed: of all paths, and of each.
        std::pair<int, int> counts;
        std::map<std::string, std::pair<int, int>> by_path;
    };
    /// What a call is to meet: the rule that fails it, and the ``before``s
    /// to run.
    struct Meeting {
        std::size_t call = 0;
        std::optional<Fault> fault;
        int rule = -1;
        std::chrono::milliseconds slow{};
        Damage damage = Damage::Changed;
        /// Of a listing that lists folders in it too, which of ``within``
        /// the rule named; -1, the call's own.
        int within = -1;
        /// Of a held call, its turn, taken as it began; of a slow one, how
        /// many times the plan was cleared then.
        long long turn = 0;
        long long cleared = 0;
        std::vector<std::function<void(StoreOp, const std::string&)>> before;
    };

    /// ``shows``: whether a fault would be seen on this call, or the folder
    /// answers it whatever the disk; it looks at nothing on the disk, as it
    /// is called under the lock.
    Meeting begin(StoreOp op, const std::string& path, std::span<const std::string> within,
                  const std::filesystem::path& root, StoreRole store, const std::function<bool(Fault)>& shows);
    void end(std::size_t call, Call outcome);
    void hold(long long turn);
    void slow(std::chrono::milliseconds time, long long cleared);
    void touch(const std::filesystem::path& root, const std::string& path, StoreOp op, Fault fault, StoreRole store);
    [[nodiscard]] bool chance(const Rule& rule, StoreOp op, const std::string& path, int k) const;
    template <class Count>
    [[nodiscard]] int count(Count&& counted) const;

    const std::uint64_t seed_;
    const std::thread::id window_;
    mutable std::mutex mutex_;
    std::condition_variable let_go_;
    int next_id_ = 0;
    std::vector<Rule> rules_;
    std::vector<Call> calls_;
    std::vector<std::size_t> log_writes_;
    std::vector<Touched> touched_;
    std::map<std::tuple<StoreOp, std::string, StoreRole, std::filesystem::path>, int> earlier_;
    /// By rule id, kept once a rule goes.
    std::map<int, int> fired_;
    std::map<int, int> passed_;
    /// How many rules have a fault ``shows`` looks at the disk for: none, and
    /// a call looks at nothing.
    std::atomic<int> looking_ = 0;
    long long turns_ = 0;
    long long let_through_ = 0;
    /// How many times the plan was cleared: a slow call waits until it is.
    long long cleared_ = 0;
};

/// A library's store that fails as its plan says, passing every call to
/// ``inner``, whose folder is ``root``.
class FaultStore final : public sync::SyncStore {
public:
    FaultStore(std::shared_ptr<sync::SyncStore> inner, std::filesystem::path root, std::shared_ptr<FaultPlan> plan,
               StoreRole role = StoreRole::Link);
    FaultStore(const std::shared_ptr<sync::FolderStore>& folder, std::shared_ptr<FaultPlan> plan,
               StoreRole role = StoreRole::Link);
    /// Over a store of its own on ``root``, by a plan of its own unless given.
    explicit FaultStore(const std::filesystem::path& root, std::shared_ptr<FaultPlan> plan = nullptr,
                        StoreRole role = StoreRole::Link);

    [[nodiscard]] FaultPlan& plan() const noexcept { return *plan_; }
    [[nodiscard]] const std::shared_ptr<FaultPlan>& shared_plan() const noexcept { return plan_; }
    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }
    [[nodiscard]] sync::SyncStore& inner() const noexcept { return *inner_; }

    [[nodiscard]] std::vector<std::string> machines(sync::Numbered kind) override;
    [[nodiscard]] std::vector<std::int64_t> sequences(sync::Numbered kind, std::string_view machine) override;
    [[nodiscard]] std::string read(sync::Numbered kind, std::string_view machine, std::int64_t sequence) override;
    void write(sync::Numbered kind, std::string_view machine, std::int64_t sequence,
               std::string_view contents) override;
    /// Each a ``write``, written together while no rule asks of one.
    [[nodiscard]] std::vector<util::NewFile> write_log(std::span<const sync::LogFile> entries) override;
    void set_aside(sync::Numbered kind, std::string_view machine, std::int64_t sequence) override;
    void set_aside_snapshot(const sync::SnapshotName& name) override;
    /// ``StoreOp::Machines`` of "members/". An entry is "members/<machine>/<number>".
    [[nodiscard]] std::vector<sync::EntryName> entries() override;
    [[nodiscard]] std::string read_entry(const sync::EntryName& name) override;
    void write_entry(const sync::EntryName& name, std::string_view contents) override;
    void replace_entry(const sync::EntryName& name, std::string_view contents) override;
    void set_aside_entry(const sync::EntryName& name) override;
    void drop_changes_through(std::string_view machine, std::int64_t sequence) override;
    [[nodiscard]] std::int64_t dropped_through(std::string_view machine) override;
    [[nodiscard]] std::vector<sync::SnapshotName> snapshots() override;
    [[nodiscard]] std::string read_snapshot(const sync::SnapshotName& name) override;
    void write_snapshot(const sync::SnapshotName& name, std::string_view contents) override;
    bool remove_snapshot(const sync::SnapshotName& name) override;
    [[nodiscard]] std::vector<sync::PartFile> parts() override;
    [[nodiscard]] bool keep_part(std::string_view sha256) override;
    [[nodiscard]] std::string read_part(std::string_view sha256) override;
    void write_part(std::string_view sha256, std::string_view contents) override;
    void write_checked_part(std::string_view sha256, std::string_view contents) override;
    bool remove_part(std::string_view sha256, std::filesystem::file_time_type touched_before) override;
    void set_aside_part(std::string_view sha256) override;
    [[nodiscard]] std::vector<std::string> admin_keys() override;
    [[nodiscard]] std::string read_admin_key(std::string_view fingerprint) override;
    void write_admin_key(std::string_view fingerprint, std::string_view contents) override;

private:
    /// What a call is about, as the plan names it and as the folder holds it.
    struct Target {
        StoreOp op;
        std::string path;
        /// The file or folder on the disk.
        std::filesystem::path file;
        /// What the folder calls it in its messages ("A sync change file").
        std::string what;
        /// Of ``DropChangesThrough``, the number it is given.
        std::int64_t through = 0;
        /// False when the folder refuses what it was given first
        /// (``std::invalid_argument``): no fault is met.
        bool valid = true;
        /// Of a change file's write, its number; of a part's, its bytes.
        std::int64_t change = 0;
        std::string_view contents;
        /// Of a write, that a file there already is written over.
        bool replaces = false;
        /// Of ``Snapshots``, the folders it lists in it, as paths and on the
        /// disk.
        std::vector<std::string> within;
        std::vector<std::filesystem::path> within_files;
    };
    template <class Result, class Forward>
    Result run(const Target& target, Forward&& forward);
    /// ``after`` fills in what the call left, once it is over.
    template <class Result, class Forward, class After>
    Result run(const Target& target, Forward&& forward, After&& after);
    template <class Result, class Forward>
    Result meet(const Target& target, const FaultPlan::Meeting& meeting, Call& call, Forward&& forward);
    /// What the disk holds for a call, looked at outside the plan's lock.
    struct Look {
        /// Its file is there.
        bool there = false;
        /// Of a write, the folder answers it without writing.
        bool answered = false;
    };
    [[nodiscard]] Look look(const Target& target) const;
    /// Whether ``fault`` would be seen on the call, or the folder answers it
    /// whatever the disk (``Fault``), by ``seen``; none looked at, it would.
    [[nodiscard]] static bool shows(const Target& target, Fault fault, const std::optional<Look>& seen);
    /// Whether the folder answers the write ``target`` without writing.
    [[nodiscard]] bool answered_without_writing(const Target& target) const;
    [[nodiscard]] Target numbered_target(StoreOp op, sync::Numbered kind, std::string_view machine,
                                         std::int64_t sequence) const;
    [[nodiscard]] Target entry_target(StoreOp op, const sync::EntryName& name) const;
    [[nodiscard]] Target snapshot_target(StoreOp op, const sync::SnapshotName& name) const;
    [[nodiscard]] Target admin_key_target(StoreOp op, std::string_view fingerprint) const;
    [[nodiscard]] Target part_target(StoreOp op, std::string_view sha256, std::string_view contents = {}) const;

    std::shared_ptr<sync::SyncStore> inner_;
    std::filesystem::path root_;
    std::shared_ptr<FaultPlan> plan_;
    StoreRole role_;
};

/// What taking every permission off the folder ``under`` does
/// (``chmod 000``): every call under it is ``Unreadable``, and the listing
/// of ``snapshot_index/`` fails as it reaches that folder in it.
[[nodiscard]] Scoped unlistable(FaultPlan& plan, std::string under);

/// ``link::LibrarySync::Options::store`` for a computer whose stores all go
/// by ``plan``.
[[nodiscard]] std::function<std::shared_ptr<sync::SyncStore>(std::shared_ptr<sync::FolderStore>, StoreRole)>
faulty(std::shared_ptr<FaultPlan> plan);

}  // namespace seventhslide::test
