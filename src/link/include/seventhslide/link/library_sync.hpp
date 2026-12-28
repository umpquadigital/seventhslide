#pragma once

// One synced library on this computer: an ordinary library folder (database,
// media, ``sync/``) that syncs on a thread of its own, so a large
// library applying never holds up the network, the window, or the other
// libraries. The app keeps one for every synced library, open or not; the
// server one for every library it holds.
//
// The link fills the store and reads it through ``store()``, on the main
// thread and on threads of its own. The node, the window, the server and the
// link's own bookkeeping read the folder through ``files()``
// (``LibraryStore``), which the library's thread asks to read it again at the
// end of each piece of its work, before it says what it did. The library's
// thread has a store of its own on the same folder: a file is written whole
// under a name no listing takes, then renamed into place. What the two keep in
// memory of the member list is one (``SyncStore::share_member_cache``). The
// database connection is the thread's alone; the app's window has its own on
// the same file (SQLite, WAL), so the two take turns writing.
//
// One sync is one ``sync::SyncPass::run``, which says what it does in which
// order, and what it came to (``sync::Outcome``). While the library's member
// list cannot be read (``sync::MemberList``) it does nothing, and is tried
// again, less often each time, whoever found that and with nobody connected too;
// once the list reads, ``listReadable`` says so.
//
// **When one runs.** Soon after something new: an edit here, a file, or another
// computer that waits for something (``heard_from``); and every hour. None runs
// between a connection and the first word of what that computer has
// (``HeardOf::yet_to_say``): it could give a number that was given before. It
// is held back until then, which the link sees to. One that ran while there was
// still something to come (``sync::Heard::settled``) is run once more when there
// is not.
//
// **Joining.** A library that was not joined yet waits while the computers
// connected have more of it to give, so that it is made once, of the newest
// snapshot, and goes on without once nothing has come for a while
// (``files_coming``, ``Options::join_wait_ms``). Until it has arrived
// (``Report::arrived``), nothing but sync writes its database: a record there
// before would stop the join. Until then, what a signage machine has
// (``record_machine``) is let go of, and a Send (``write_send``) is refused.
//
// **While a sync holds the library long** (``Report::holds_long``), what others
// write to it is refused soon: it would wait longer than they do. The end of a
// sync ends that, however it ended.
//
// A signage machine keeps the member list of a library alone
// (``Options::list_only``): no database is opened, no media folder made, and
// nothing applied, sent or let go of; its store holds the list, which the
// link fills, and this computer's own entries.
//
// Seam: Qt Core (a thread, timers), ``sync::SyncPass``.

#include "seventhslide/crypto/password_box.hpp"
#include "seventhslide/link/heard_of.hpp"
#include "seventhslide/link/library_store.hpp"
#include "seventhslide/link/sync_turns.hpp"
#include "seventhslide/model/signage_machine.hpp"
#include "seventhslide/link/sent_send.hpp"
#include "seventhslide/signage/edition.hpp"
#include "seventhslide/sync/changed.hpp"
#include "seventhslide/sync/housekeeping.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/library_media.hpp"
#include "seventhslide/sync/sync_pass.hpp"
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
        /// How often a library syncs with nothing new, and what a sync does now
        /// and then is done (``sync::SyncWith::now_and_then``).
        qint64 now_and_then_ms = 60LL * 60 * 1000;
        /// How many change files come before a snapshot is due
        /// (tests write one sooner).
        std::int64_t snapshot_after = 200;
        /// Shared by the libraries of this computer: how many sync at once.
        /// None: each syncs when it will.
        std::shared_ptr<SyncTurns> turns;
        /// What the library's files are read and written through: the
        /// folder's store unless given; tests put one in front of it that
        /// fails as a disk can (tests/fault_store.hpp). One given must give a
        /// store: none throws ``std::invalid_argument`` as the library is made.
        std::function<std::shared_ptr<sync::SyncStore>(std::shared_ptr<sync::FolderStore>, StoreRole)> store;
    };

    /// ``root`` is the library's folder, made when it is not there. ``me`` is
    /// this computer as it writes there: its machine id in the library.
    /// ``heard`` says what the computers connected said of the library
    /// (``Link::heard``); without it there are none, and all is here.
    LibrarySync(std::filesystem::path root, std::string uid, sync::Identity me, std::function<HeardOf()> heard,
                Options options, QObject* parent = nullptr);
    /// Stops the sync under way (``stop``), and waits for it.
    ~LibrarySync() override;
    LibrarySync(const LibrarySync&) = delete;
    LibrarySync& operator=(const LibrarySync&) = delete;

    [[nodiscard]] const std::string& uid() const noexcept { return uid_; }
    /// This computer's machine id in the library. A sync may change it
    /// (``sync::Outcome::machine``), said by ``wrote`` and ``reportChanged``.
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
    /// ``Report::held`` and ``Report::waits``, for the link to tell the others.
    [[nodiscard]] sync::FileCounts held_files() const;
    [[nodiscard]] sync::FileCounts waits() const;
    /// What the computers connected say of the library may have changed
    /// (``Link::heard_from``): a sync held back may go on, and one is due when
    /// another computer waits for something new, or let go of files that the library
    /// lacks.
    void heard_from();
    /// The library is let go of soon: a sync under way ends at its next step, and
    /// the next start goes on from there. Nothing else stops one.
    void stop();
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
    /// What this computer is called in what it writes from now on.
    void set_computer_name(std::string name);
    /// While paused, no sync runs; one asked for runs when it ends.
    void set_paused(bool paused);
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    /// Whether a sync is due, held back or under way, or admin work. Not one that
    /// waits for a pause to end (``put_off``).
    [[nodiscard]] bool busy() const;
    /// Whether a sync, asked for or owed, waits for the pause to end: what came
    /// since the last one is not in the library yet.
    [[nodiscard]] bool put_off() const noexcept { return paused_ && (wanted_while_paused_ || owed_); }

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
    /// Run ``work`` with the library's store on its thread (writing this
    /// computer's own member list entries, say); ``done`` gets what it
    /// returned, or ``{"ok": false, "error": why}`` when it threw.
    void run(std::function<nlohmann::json(sync::SyncStore&, const sync::Identity&)> work,
             std::function<void(nlohmann::json)> done);
    /// For ``work`` of ``run``, on the library's thread: how many change files of
    /// each computer on ``list`` are here (``sync::files_here``). Throws where the
    /// library cannot be read: it may hold more than its store has files of.
    [[nodiscard]] sync::FileCounts files_here(const sync::Members& list) const;

    /// A computer connected now has some of ``Report::waits``: they come by a snapshot
    /// of it, or of an editor.
    [[nodiscard]] bool waits_nearby() const;
    /// Where only a computer that views the library has some of those, its name: it
    /// writes no snapshot, so they come once it is an editor. Empty for none.
    [[nodiscard]] std::string only_viewer() const;

    struct Report {
        /// Whether the database opened: when it did not, ``problem`` says
        /// why, and the store is still passed on.
        bool opened = false;
        /// The library is in the database: founded here, or joined.
        bool arrived = false;
        /// It was put online, or joined: the first sync of one founded here is
        /// done.
        bool shared = false;
        /// That first sync is under way.
        bool first_share = false;
        /// The sync under way holds the library long, or is about to
        /// (``sync::SyncWith::holds_long``).
        bool holds_long = false;
        /// How the last sync ended; none before the first.
        std::optional<sync::Outcome::End> end;
        /// What went wrong at the last open or sync, in words; empty for
        /// nothing.
        std::string problem;
        /// Nothing was still to come from another computer when the last sync
        /// began (``sync::Heard::settled``).
        bool settled = false;
        /// When one last ended well.
        QDateTime last_sync;
        /// Since this object started.
        std::int64_t files_applied = 0;
        std::int64_t snapshots_written = 0;
        std::int64_t changes_sent = 0;
        /// Changes here not sent yet, as of the last look.
        bool unsent = false;
        /// The media against the size limit.
        sync::MediaUse media;
        /// The library's size here, in bytes, as far as a computer joining
        /// goes: its largest snapshot's parts (``sync::Outcome::snapshot_bytes``)
        /// and the media that fit (``media.used``). Change files and the member
        /// list are small beside them, and left out. As of the last sync; 0 until
        /// the library has arrived here: a computer still joining offers no size.
        std::int64_t size = 0;
        /// The record that is too large to sync: nothing syncs until it is
        /// smaller, or gone.
        std::optional<sync::NotedRecord> too_large;
        /// Why no snapshot is written while one is due, in words; empty for
        /// nothing. Syncing goes on meanwhile, but old change files are not let
        /// go of.
        std::string snapshot_problem;
        /// A computer one of whose change files cannot be read here: nothing
        /// newer from it arrives.
        struct Refused {
            std::string machine;
            /// As it called itself; empty when nothing here says.
            std::string name;
            /// A newer SeventhSlide made the file: this one is to be updated.
            bool newer = false;
        };
        std::vector<Refused> refused;
        /// How many change files of each computer the library holds.
        sync::FileCounts held;
        /// For each computer some of whose files are needed here and no computer
        /// connected can give, the last of them (``sync::Outcome::waits``). As of the
        /// last sync that knew, less what has come since.
        sync::FileCounts waits;
        /// Since when the library waits for another computer: for those, for a
        /// place on its list, or to be joined. Not valid while it does not.
        QDateTime waiting_since;
        /// A file here could not be read just now, and was passed over. Nobody is to do
        /// anything about it: a sync a while later tries again.
        bool unread = false;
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
    /// This computer only views the library now, and what its user had not sent
    /// yet is gone.
    void unsent_dropped();
    /// The library was built anew from what the other computers have, and nothing
    /// made here is gone by it.
    void rebuilt();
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
    [[nodiscard]] HeardOf hear() const;
    void start_sync();
    /// The sync ``start_sync`` began, on its turn.
    void run_sync();
    /// It is over, or not to run now.
    void end_turn();
    /// A sync is due once the computers connected have said what they have.
    void hold_back();
    /// Runs the sync held back, or owed, when it may.
    void look_again();
    /// What a sync that began ``settled`` came to; under ``mutex_``.
    void take_report(const sync::Outcome& outcome, const std::vector<Report::Refused>& refused, bool settled);
    /// ``missing`` as the library's thread found it; under ``mutex_``.
    void take_missing(std::vector<db::MediaDigest> missing);
    [[nodiscard]] std::filesystem::path progress_file() const;
    void load_progress();
    /// Under ``mutex_``.
    void save_progress() const;
    void finish_sync(const sync::Outcome& outcome, bool logged, bool settled);
    /// The member list could be read (``unreadable`` false) or not, saying so:
    /// tried again a while later while it cannot, and told once it can again
    /// (``listReadable``).
    void follow_list(bool unreadable, const std::string& problem);
    /// A sync a while later, less often each time (``retry_``).
    void try_later();

    std::filesystem::path root_;
    /// The newest Send for each machine, as last read (``read_sends``).
    std::map<std::string, std::shared_ptr<const SentSend>> sends_;
    /// A read of the Sends is under way, and another was asked for since.
    bool reading_sends_ = false;
    bool read_sends_again_ = false;
    std::string uid_;
    std::string machine_;
    std::function<HeardOf()> heard_;
    Options options_;
    std::shared_ptr<sync::SyncStore> store_;
    std::unique_ptr<LibraryStore> files_;
    QThread thread_;
    /// Lives on ``thread_``: what runs there runs in its name.
    QObject* context_ = nullptr;
    std::unique_ptr<Work> work_;
    QTimer debounce_;
    /// Syncs again after one that failed or could not read all that is here, less often
    /// each time (``finish_sync``).
    QTimer retry_;
    bool retrying_ = false;
    /// The member list could not be read when last looked at (``follow_list``).
    bool list_unreadable_ = false;
    /// Syncs now and then with nothing new.
    QTimer now_and_then_;
    /// Looks whether a sync held back, or owed, may run (``look_again``): while a
    /// computer is connected.
    QTimer look_;
    bool held_back_ = false;
    /// The last sync ran while more was still to come: one is owed once it is here.
    bool owed_ = false;
    /// What others waited for when the last sync began.
    sync::FileCounts waits_heard_;
    /// The most that others let go of, by a sync that knew.
    sync::FileCounts let_go_heard_;
    bool syncing_ = false;
    /// Whether a turn (``Options::turns``) is this library's now.
    bool holding_turn_ = false;
    bool again_ = false;
    bool paused_ = false;
    bool wanted_while_paused_ = false;
    int running_ = 0;
    /// When the sync now waiting was first asked for.
    QDateTime holding_since_;
    /// When joining was first held back, or files last came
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
    /// It, or ``Report::waiting_since``, is not kept on the disk yet.
    bool progress_changed_ = false;
};

}  // namespace seventhslide::link
