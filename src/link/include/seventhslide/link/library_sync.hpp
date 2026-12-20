#pragma once

// One synced library on this computer: an ordinary library folder (database,
// media, ``sync/``) whose engine runs on a thread of its own, so a large
// library applying never holds up the network, the window, or the other
// libraries. The app keeps one for every synced library, open or not; the
// server one for every library it holds.
//
// The link fills the store and reads it through ``store()``, on the main
// thread and on threads of its own. The node, the window, the server and the
// link's own bookkeeping read the folder through ``files()``
// (``LibraryStore``), which the library's thread asks to read it again at the
// end of each piece of its work, before it says what it did. The library's
// thread has a store of its own on the same folder (a store keeps nothing in
// memory, and a file is written whole under a name no listing takes, then
// renamed into place). The database connection is the thread's alone; the
// app's window has its own on the same file (SQLite, WAL), so the two take
// turns writing.
//
// A sync applies what arrived and sends what changed here, and notes what it
// sent in the library's shared log. It runs a moment after files arrive
// (``schedule_sync``), a moment after an edit here settles
// (``Options::watch_edits``: another connection to the database committed,
// and something is marked to send), and when asked (``sync_now``). Paused (``set_paused``), it waits; files still arrive.
//
// While the library's member list cannot be read (``sync::MemberList``), a
// sync does nothing at all, the report's problem says why, and it is tried
// again, less often each time; once the list reads, ``listReadable`` says so.
//
// A sync while the link has anything on its way does not catch up from a
// snapshot (``SyncEngine::sync``), nor say which computers it waits on for
// good (``Report::waiting_on``): the files it lacks may be coming. One that
// left either runs again once the link has nothing more on its way.
//
// While this computer is apart from the others (``sync/housekeeping.hpp``), a
// sync applies and sends nothing, and the others are told nothing of what it
// has applied (``applied_files``), which no longer moves: heard from as one
// that is away, it holds up their letting old files go no longer than one
// away does. That lasts until it takes the library as they have it
// (``start_over``), its work kept first in a copy if wanted (``copy_to``).
//
// The library is joined (``SyncEngine::join``) the first time it syncs with
// its member list here, once the link has nothing more on its way, so it
// starts from the newest snapshot rather than replaying every change file.
// It waits while the library's files go on coming (``files_coming``), and
// joins anyway once none has come for a while (``Options::join_wait_ms``).
// Until the library has arrived (``Report::arrived``), nothing but sync
// writes its database: a record there before the join would stop it, and
// one after it would pass for the library having come. Until then, what a
// signage machine has (``record_machine``) is let go of, and a Send
// (``write_send``) is refused.
//
// A signage machine keeps the member list of a library alone
// (``Options::list_only``): no database is opened, no media folder made, and
// nothing applied, sent or let go of; its store holds the list, which the
// link fills, and this computer's own entries.
//
// Seam: Qt Core (a thread, timers), the sync engine.

#include "seventhslide/crypto/password_box.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/link/library_store.hpp"
#include "seventhslide/link/sync_turns.hpp"
#include "seventhslide/model/signage_machine.hpp"
#include "seventhslide/link/sent_send.hpp"
#include "seventhslide/signage/edition.hpp"
#include "seventhslide/sync/changed.hpp"
#include "seventhslide/sync/housekeeping.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/sync_engine.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QThread>
#include <QTimer>

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::link {

/// Which of a computer's stores of a library a store is: the link's
/// (``LibrarySync::store``), the library thread's, or the one ``SyncNode``
/// reads the member list through before it holds the library.
enum class StoreRole { Link, Library, Hold };

class LibrarySync final : public QObject {
    Q_OBJECT
public:
    struct Options {
        /// How a new admin key is locked (tests lock quicker).
        crypto::BoxParams box_params = crypto::k_box_params;
        /// Send what is edited here: the app's libraries; not the server's,
        /// where nothing is.
        bool watch_edits = false;
        /// Keep the member list alone: a signage machine's.
        bool list_only = false;
        /// How long an edit here settles before it is sent.
        int edit_settle_ms = 1500;
        /// How often the library's thread looks for an edit made here.
        int edit_check_ms = 1000;
        /// Joining gives up waiting for the link after this long with none of
        /// the library's files coming.
        qint64 join_wait_ms = 60LL * 1000;
        /// The time ``join_wait_ms`` is counted by: the steady clock unless
        /// given (tests move one on by hand). Read on this object's thread.
        std::function<std::chrono::steady_clock::time_point()> clock;
        /// How often old files go (``sync/housekeeping.hpp``), after a sync.
        qint64 prune_every_ms = 60LL * 60 * 1000;
        /// How many change files come before a snapshot is due
        /// (``sync::k_snapshot_after``; tests write one sooner).
        std::int64_t snapshot_after = sync::k_snapshot_after;
        /// Shared by the libraries of this computer: how many sync at once.
        /// None: each syncs when it will.
        std::shared_ptr<SyncTurns> turns;
        /// Run as ``start_over`` has written the move, before the library is
        /// taken: tests fail there by throwing. None: nothing.
        std::function<void()> after_move;
        /// What the library's files are read and written through: the
        /// folder's store unless given; tests put one in front of it that
        /// fails as a disk can (tests/fault_store.hpp). One given must give a
        /// store: none throws ``std::invalid_argument`` as the library is made.
        std::function<std::shared_ptr<sync::SyncStore>(std::shared_ptr<sync::FolderStore>, StoreRole)> store;
    };

    /// ``root`` is the library's folder, made when it is not there. ``me`` is
    /// this computer as it writes there: its machine id in the library.
    /// ``link_busy`` says whether the link has anything on its way, which
    /// holds back joining (above).
    LibrarySync(std::filesystem::path root, std::string uid, sync::Identity me,
                std::function<bool()> link_busy, Options options, QObject* parent = nullptr);
    /// Waits for work under way on the library's thread.
    ~LibrarySync() override;
    LibrarySync(const LibrarySync&) = delete;
    LibrarySync& operator=(const LibrarySync&) = delete;

    [[nodiscard]] const std::string& uid() const noexcept { return uid_; }
    /// This computer's machine id in the library.
    [[nodiscard]] const std::string& machine() const noexcept { return machine_; }
    [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }
    [[nodiscard]] std::filesystem::path media() const;
    /// Where the pieces' hashes of its media files are kept
    /// (``sync::PieceHashes``): this computer's own, in its sync folder.
    [[nodiscard]] std::filesystem::path pieces() const;
    /// The store, for the link and anything else on this thread.
    [[nodiscard]] sync::SyncStore& store() noexcept { return *store_; }
    /// Likewise, for the link to hold while it works on it elsewhere.
    [[nodiscard]] const std::shared_ptr<sync::SyncStore>& shared_store() const noexcept
    {
        return store_;
    }
    /// The folder as read off the library's thread, through ``store()``.
    [[nodiscard]] LibraryStore& files() noexcept { return *files_; }

    /// The media files the library's records own that are not on the disk,
    /// as the last sync found them, less those that have come since
    /// (``media_arrived``). Asked for often (the link, the window), so it
    /// does not look at the disk.
    [[nodiscard]] std::vector<db::MediaDigest> missing_media() const;
    /// The media file ``path`` came (``Link::media_stored``).
    void media_arrived(const std::string& path);
    /// More of the library's files came (``Link::files_coming``): joining
    /// waits on for the rest.
    void files_coming();
    /// Member ``machine``, connected, said what it has applied
    /// (``Link::progress``): kept (``<sync>/progress.json``), for old files
    /// to go once every member has them.
    void heard_progress(const std::string& machine, const std::map<std::string, std::int64_t>& applied);
    /// What this library has applied of each computer's change files, as of
    /// the last sync, for the link to tell the others; none while it is apart
    /// (``Report::apart``), when it applies nothing.
    [[nodiscard]] std::optional<std::map<std::string, std::int64_t>> applied_files() const;
    /// The bytes of media the size limit has room for, as of the last sync;
    /// -1 for no limit. The link fetches no file a change brings that is
    /// larger, before storing the change.
    [[nodiscard]] std::int64_t media_room() const;
    /// ``Report::size``, for the link to tell a computer joining.
    [[nodiscard]] std::int64_t size() const;

    /// Sync soon: what arrived is applied once a moment has passed with
    /// nothing more.
    void schedule_sync();
    /// Sync now (unless paused).
    void sync_now();
    /// Mark every record to be sent, then sync: a library put online.
    void share_everything();
    /// What this computer is called in what it writes from now on.
    void set_computer_name(std::string name);
    /// While paused, no sync runs; one asked for runs when it ends.
    void set_paused(bool paused);
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    /// Whether a sync is due or under way, or admin work.
    [[nodiscard]] bool busy() const;

    /// Keep what signage machine ``machine`` said it has, on the library's
    /// thread, when it differs from its row (``db::SignageRepository::record_machine``);
    /// what was written goes with the next sync. Nothing until the library
    /// has arrived here.
    void record_machine(model::SignageMachine machine);
    /// The programs whose changes are sent by themselves, by uid
    /// (``db::SignageRepository::auto_send_programs``), read on the library's
    /// thread; ``done`` gets them, back on this thread: none when they could
    /// not be read.
    void read_auto_send(std::function<void(std::set<std::string>)> done);
    /// An edition made on the library's thread (``make_edition``); none
    /// when the library has no such program.
    struct MadeEdition {
        std::shared_ptr<const signage::Edition> edition;
        /// Why it could not be made; empty when it was, or the library has
        /// no such program.
        std::string problem;
    };
    /// Make, on the library's thread, the edition of the program whose uid is
    /// ``program`` for signage machine ``machine``, as the library has it
    /// now; ``done`` gets it, back on this thread.
    void make_edition(std::string program, std::string machine, std::function<void(MadeEdition)> done);
    /// The library's member list as ``files()`` read it now; none, and the
    /// reason logged, when it could not be read.
    [[nodiscard]] std::optional<sync::Members> members() const;
    /// What a signage machine is sent.
    struct NewSend {
        std::string machine;
        /// The program's uid, and the edition of it; none for a Stop.
        std::string program;
        std::shared_ptr<const signage::Edition> edition;
        /// The uid of the Send it is made in place of, which the library must
        /// still hold as its newest for the machine; empty for whichever.
        std::string replaces;
        /// The machine's clock when it was last heard, in ms since the epoch;
        /// 0 when it was not.
        std::int64_t machine_clock = 0;
    };
    /// Write ``send`` to the library on its thread, sealed as this computer
    /// in the library, newer than any it holds for the machine that counts
    /// (``signage::is_ahead``, by this computer's clock or the machine's,
    /// whichever is later; one that does not is let go of). It goes with the
    /// next sync, and is read back (``sends``). ``done`` gets why it could
    /// not, for people, or nothing. It is refused until the library has
    /// arrived here.
    void write_send(NewSend send, std::function<void(std::string)> done);
    /// The newest Send the library has for each machine, as last read
    /// (``read_sends``): what this computer hands on.
    [[nodiscard]] const std::map<std::string, std::shared_ptr<const SentSend>>& sends() const noexcept
    {
        return sends_;
    }
    /// Read the newest Sends again, on the library's thread; ``sends_changed``
    /// says when they differ. Each sync turn and each Send written here reads
    /// them; an edition is read only for a Send new here.
    void read_sends();
    /// Admin work (``admin_work``) on the library's thread; ``done`` gets the
    /// reply here.
    void admin(nlohmann::json request, std::function<void(nlohmann::json)> done);
    /// Copy the library as it is to ``to``, where nothing is yet: its database
    /// (through the library's thread's connection, as one moment had it), made
    /// a library of its own, synced with no one, at once
    /// (``db::SyncBookkeeping::leave_synced_library``), then its media files,
    /// each a hard link where it can be (none is written in place). It is made
    /// beside ``to`` and named so only once whole, so a copy cut short is no
    /// library. ``done`` gets why it could not, for people, or nothing.
    void copy_to(std::filesystem::path to, std::function<void(std::string)> done);
    /// What ``start_over`` did.
    struct StartedOver {
        /// Whether the library was moved to the new machine id on its member
        /// list (``sync::MemberLog::move``): from then on this computer writes
        /// there only under that one, and this object no more.
        bool moved = false;
        /// The id it sends under from then on, once moved: ``start_over``'s
        /// own when it had moved already.
        std::string machine;
        /// Whether the library was taken as the others have it, under the new
        /// id (``sync::SyncEngine::refresh``); it was read again (``applied``).
        bool taken = false;
        /// Why it could not, or could not finish; empty when it did.
        std::string problem;
    };
    /// Take the library as the others have it (``sync::SyncEngine::refresh``),
    /// apart from them, under ``machine``, an id new to it: the snapshot a
    /// sync goes by (``sync::SyncEngine::newest_snapshot``), once whole here,
    /// with the move on the member list written in the same step, before it
    /// is committed. One that moved already, and was not taken, is only
    /// taken, under the id it moved to. No sync runs here from now on, unless
    /// it did not move. A move written, and the step failing after it (the
    /// commit, say), counts as moved (the store says so): the library stays
    /// apart under the new id, to be taken again.
    void start_over(std::string machine, std::function<void(StartedOver)> done);
    /// Run ``work`` with the library's store on its thread (writing this
    /// computer's own member list entries, say); ``done`` gets what it
    /// returned, or ``{"ok": false, "error": why}`` when it threw.
    void run(std::function<nlohmann::json(sync::SyncStore&, const sync::Identity&)> work,
             std::function<void(nlohmann::json)> done);

    struct Report {
        /// Whether the database opened: when it did not, ``problem`` says
        /// why, and the store is still passed on.
        bool opened = false;
        /// Whether it is the library its store holds yet.
        bool joined = false;
        /// Whether, joined, the library is in it: the others' records taken
        /// in (from a snapshot or change files), or its own when it was
        /// founded here. A library joins empty, and a window opening it
        /// before then would make a library of its own in it (a profile, an
        /// output) for every computer to get.
        bool arrived = false;
        /// What went wrong at the last open or sync, in words; empty for
        /// nothing.
        std::string problem;
        QDateTime last_sync;
        /// Since this object started.
        std::int64_t files_applied = 0;
        std::int64_t snapshots_written = 0;
        std::int64_t changes_sent = 0;
        /// Changes here not sent yet, as of the last look; after a sync, not
        /// counting what it kept as too large, or with one.
        bool unsent = false;
        /// Whether this computer is apart from the others
        /// (``sync/housekeeping.hpp``), as of the last sync, which applied and
        /// sent nothing: it is to take the library as they have it
        /// (``SyncNode::refresh``), leaving behind what it holds that they
        /// never had.
        bool apart = false;
        /// The media against the size limit (``SyncEngine::media_use``).
        sync::MediaUse media;
        /// The library's size here, in bytes, as far as a computer joining
        /// goes: the newest snapshot's parts
        /// (``SyncEngine::newest_parts_bytes``) and the media that fit
        /// (``media.used``). What a computer joining takes from here is
        /// those; change files and the member list are small beside them, and
        /// left out. 0 until the library has arrived here: a computer still
        /// joining offers no size. As of the last open or sync.
        std::int64_t size = 0;
        /// The records here too large to sync, as of the last sync
        /// (``SyncResult::too_large``).
        std::vector<sync::TooLarge> too_large;
        /// The records kept here with those (``SyncResult::kept_with_too_large``).
        int kept_with_too_large = 0;
        /// Why no snapshot is written while one is due, in words, as of the
        /// last sync (``SyncResult::snapshot_problem``); empty for nothing.
        /// Syncing goes on meanwhile, but old change files are not let go of.
        std::string snapshot_problem;
        /// What could not be applied, in words, as of the last sync
        /// (``SyncResult::not_applied``, the first of them); the rest syncs
        /// meanwhile.
        std::vector<std::string> not_applied;
        /// How many things could not be applied, those said among them.
        std::size_t not_applied_count = 0;
        /// What it has applied of each computer's change files.
        std::map<std::string, std::int64_t> applied;
        struct Computer {
            std::string machine;
            /// As it called itself; empty when nothing here says.
            std::string name;
        };
        /// The computers change files here wait on that this computer refuses
        /// (``SyncResult::waiting_on``), as of the last sync with nothing more
        /// on its way: what they wrote is not here, and the files made on top
        /// of it wait until a snapshot holding it comes.
        std::vector<Computer> waiting_on;
    };
    [[nodiscard]] Report report() const;

signals:
    /// The library's thread wrote to the store: a change file, a snapshot,
    /// or admin work.
    void wrote();
    /// A sync turn ended, whatever it did: ``ok``, it did not fail.
    void turn_ended(bool ok);
    /// A sync finished: what it did, for the log. ``problem`` is why it
    /// could not, in words; empty when it could.
    void synced(int files_applied, bool snapshot_written, const QString& problem);
    /// A note of what a sync sent went into the shared log
    /// (``sync/change_notes.hpp``).
    void logged();
    /// Changes from other computers went into these records: whatever shows
    /// them reads them again.
    void applied(const seventhslide::sync::Changed& changed);
    /// ``report()`` changed.
    void reportChanged();
    /// Another connection to the library's database committed: an edit
    /// made here (``Options::watch_edits``).
    void edited();
    /// The newest Sends (``sends``) changed: for each machine in
    /// ``machines``, another, or none.
    void sends_changed(const std::set<std::string>& machines);
    /// The library's member list could be read again after a sync found it
    /// could not (``sync::MemberList``): what waited for it goes on.
    void listReadable();

private:
    struct Work;

    /// The time by ``Options::clock``.
    [[nodiscard]] std::chrono::steady_clock::time_point join_now() const
    {
        return options_.clock ? options_.clock() : std::chrono::steady_clock::now();
    }
    void start_sync();
    /// The sync ``start_sync`` began, on its turn.
    void run_sync();
    /// ``missing`` as the library's thread found it; under ``mutex_``.
    void take_missing(std::vector<db::MediaDigest> missing);
    [[nodiscard]] std::filesystem::path progress_file() const;
    void load_progress();
    /// Under ``mutex_``.
    void save_progress() const;
    void finish_sync(bool wrote, int files_applied, bool snapshot, const std::string& problem,
                     const sync::Changed& changed);
    /// A sync found the member list could be read (``unreadable`` false) or
    /// not, saying so: tried again a while later while it cannot, and told
    /// once it can again (``listReadable``).
    void follow_list(bool unreadable, const std::string& problem);

    std::filesystem::path root_;
    /// The newest Send for each machine, as last read (``read_sends``).
    std::map<std::string, std::shared_ptr<const SentSend>> sends_;
    /// A read of the Sends is under way, and another was asked for since.
    bool reading_sends_ = false;
    bool read_sends_again_ = false;
    std::string uid_;
    std::string machine_;
    std::function<bool()> link_busy_;
    Options options_;
    std::shared_ptr<sync::SyncStore> store_;
    std::unique_ptr<LibraryStore> files_;
    QThread thread_;
    /// Lives on ``thread_``: what runs there runs in its name.
    QObject* context_ = nullptr;
    std::unique_ptr<Work> work_;
    QTimer debounce_;
    /// Syncs again while the member list cannot be read, less often each
    /// time (``follow_list``).
    QTimer list_retry_;
    bool list_unreadable_ = false;
    /// Syncs again once the link has nothing more on its way, after a sync that
    /// left something for then: a snapshot to catch up from, or a computer its
    /// files wait on for good.
    QTimer once_quiet_;
    bool syncing_ = false;
    /// Whether a turn (``Options::turns``) is this library's now.
    bool holding_turn_ = false;
    bool again_ = false;
    bool paused_ = false;
    bool wanted_while_paused_ = false;
    /// ``start_over`` was asked: nothing syncs here again.
    bool starting_over_ = false;
    int running_ = 0;
    /// When the sync now waiting was first asked for.
    QDateTime holding_since_;
    /// When joining was first held back for the link, or files last came
    /// since (``Options::clock``); none when not held back.
    std::optional<std::chrono::steady_clock::time_point> join_wait_;

    mutable std::mutex mutex_;
    Report report_;
    std::vector<db::MediaDigest> missing_;
    /// Media that came while the library's thread was working out what is
    /// missing: it may have looked before they did.
    std::set<std::string> arrived_meanwhile_;
    /// What each other member said it has applied, and when.
    std::map<std::string, sync::Progress> progress_;
};

}  // namespace seventhslide::link
