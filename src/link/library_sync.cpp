#include "seventhslide/link/library_sync.hpp"

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/schema.hpp"
#include "seventhslide/db/state_tables.hpp"
#include "seventhslide/db/signage_repository.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/library/library.hpp"
#include "seventhslide/util/atomic_file.hpp"
#include "seventhslide/util/error_text.hpp"
#include "seventhslide/util/read_file.hpp"
#include "seventhslide/link/admin.hpp"
#include "seventhslide/signage/send.hpp"
#include "seventhslide/sync/change_notes.hpp"
#include "seventhslide/sync/housekeeping.hpp"
#include "seventhslide/sync/library_media.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/now_utc.hpp"
#include "seventhslide/sync/shared_log.hpp"
#include "seventhslide/sync/state_storage.hpp"
#include "seventhslide/sync/sync_pass.hpp"

#include <QDateTime>
#include <QElapsedTimer>
#include <QLoggingCategory>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include <algorithm>
#include <string>

#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace seventhslide::link {
namespace {

Q_LOGGING_CATEGORY(lc_library_sync, "seventhslide.sync", QtInfoMsg)

/// Where library ``root`` keeps its media files' pieces' hashes: in its sync
/// folder, which is this computer's.
std::filesystem::path piece_hashes_folder(const std::filesystem::path& root)
{
    return library::sync_root(root) / "pieces";
}

/// What a sync freed goes back to the system. The C library keeps memory a
/// thread freed for that thread to use again; with a thread for every
/// library, a server holding many would keep the most each library ever
/// took, all at once (30 libraries: 900 MB rather than 200). Not under the
/// address or thread sanitizer, whose allocator is not the C library's:
/// malloc_trim then reads an arena that was never set up, and crashes.
void give_back_memory()
{
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
    (void)malloc_trim(0);
#endif
}

/// A sync waits this long for more to arrive...
constexpr int k_settle_ms = 300;
/// ...but no longer than this after the first thing that did.
constexpr qint64 k_longest_wait_ms = 2000;
/// A sync that failed, or could not read all that is here, is tried again after this...
constexpr int k_retry_first_ms = 2000;
/// ...and twice as long each time after, up to this.
constexpr int k_retry_most_ms = 60 * 1000;
/// How often a sync that waits for the computers connected looks at them.
constexpr int k_look_ms = 500;
/// The name, in what is kept of the other computers, of when this library began
/// to wait: none of theirs.
constexpr const char* k_waiting_since = "waiting_since";

using End = sync::Outcome::End;

/// The name of a computer on ``list`` that has some of what is waited for
/// (``waits``) and only views the library, so that it writes no snapshot, where no
/// editor on the list is known to have it, as one has what it made itself; empty for
/// none.
std::string only_viewer_with(const sync::FileCounts& waits, const sync::Members& list, const sync::Heard& heard)
{
    const auto has = [&](const std::string& machine, const auto& wait) {
        if (machine == wait.first) {
            return true;
        }
        const auto now = heard.has.find(machine);
        const auto said = heard.members.find(machine);
        return (now != heard.has.end() && sync::count_of(now->second, wait.first) >= wait.second)
               || (said != heard.members.end() && sync::count_of(said->second.applied, wait.first) >= wait.second);
    };
    for (const auto& wait : waits) {
        const sync::Member* viewer = nullptr;
        bool editor = false;
        for (const auto& [machine, member] : list.members) {
            if (!member.removed && has(machine, wait)) {
                editor = editor || sync::edits(member.role);
                viewer = &member;
            }
        }
        if (viewer != nullptr && !editor) {
            return viewer->name;
        }
    }
    return {};
}

/// Whether a library whose sync ended so waits for other computers.
bool waits_for_others(const sync::Outcome& outcome)
{
    return outcome.end == End::Arriving || outcome.end == End::WaitsForMove || outcome.end == End::WaitsForFiles
           || !outcome.waits.empty();
}

/// The library's files in ``folder``, read and written as ``options`` says
/// (``Options::store``).
std::shared_ptr<sync::SyncStore> store_for(const LibrarySync::Options& options,
                                           std::shared_ptr<sync::FolderStore> folder, StoreRole role)
{
    if (!options.store) {
        return folder;
    }
    auto store = options.store(std::move(folder), role);
    if (!store) {
        throw std::invalid_argument("A library's Options::store gave no store");
    }
    return store;
}

}  // namespace

/// What lives on the library's thread, and is touched only there.
struct LibrarySync::Work {
    Work(std::filesystem::path root_, std::string uid_, sync::Identity me_, Options options_)
        : root(std::move(root_)), uid(std::move(uid_)), me(std::move(me_)), options(options_),
          folder(std::make_shared<sync::FolderStore>(library::sync_root(root))),
          held(store_for(options, folder, StoreRole::Library))
    {
    }

    std::filesystem::path root;
    std::string uid;
    sync::Identity me;
    Options options;
    /// The folder, for its own housekeeping: what a crash left, and old
    /// formats.
    std::shared_ptr<sync::FolderStore> folder;
    /// Its files, as everything else here reads and writes them.
    std::shared_ptr<sync::SyncStore> held;
    sync::SyncStore& store{*held};
    std::optional<db::Database> db;
    std::optional<sync::SyncPass> pass;
    /// Told while a sync is under way that the library is held long, or no more.
    std::function<void(bool)> holds_long;
    /// Told the records whose rows a sync wrote, once they are committed.
    std::function<void(const sync::Changed&)> changed;
    /// The library is let go of: a sync ends at its next step.
    std::atomic<bool> stop = false;
    /// SQLite's count of commits by other connections, last looked at.
    int data_version = -1;
    QElapsedTimer edited;
    /// The last look for an edit failed (``look_for_edit``).
    bool look_failed = false;

    /// What a sync did, and what the library holds after it.
    struct Did {
        sync::Outcome outcome;
        /// A note of what it sent went in the shared log.
        bool logged = false;
        bool unsent = false;
        std::optional<std::vector<db::MediaDigest>> missing;
        std::optional<sync::MediaUse> media;
        std::vector<Report::Refused> refused;
    };

    /// The database open() opened; what works on the library asks for it
    /// only once it has.
    db::Database& opened_db()
    {
        if (!db) {
            throw std::logic_error("The library's database is not open.");
        }
        return *db;
    }

    /// Open the database; ``problem`` when it will not.
    std::string open()
    {
        // What a crash left of a write here.
        folder->remove_old_temps();
        if (options.list_only) {
            return {};  // the member list alone: no library to open
        }
        try {
            auto opened = db::Database::open_file(library::database_file(root));
            db::ensure_schema(opened);
            db::create_state_tables(opened);
            data_version = opened.query_int("PRAGMA data_version", -1);
            db.emplace(std::move(opened));
            make_pass();
            return {};
        } catch (const std::exception& ex) {
            pass.reset();
            db.reset();
            qCWarning(lc_library_sync).noquote() << "The database of library" << QString::fromStdString(uid)
                                                 << "could not be opened:" << ex.what();
            return "The library's database could not be opened. " + util::message_for_people(ex);
        }
    }

    void make_pass()
    {
        sync::SyncWith with{.media = library::media_root(root),
                            .pieces = sync::PieceHashes(piece_hashes_folder(root)),
                            .holds_long = holds_long,
                            .changed = changed,
                            .stop = [this] { return stop.load(); },
                            .snapshot_after = options.snapshot_after,
                            .now_and_then = std::chrono::milliseconds(options.now_and_then_ms)};
        pass.emplace(opened_db(), store, uid, me, std::move(with));
    }

    /// The library is in the database (``Report::arrived``).
    [[nodiscard]] bool arrived() { return db && db::library_uid(*db) == uid; }

    [[nodiscard]] bool unsent()
    {
        return db && db->query_int("SELECT EXISTS(SELECT 1 FROM sync_outbox)", 0) == 1;
    }

    /// The media its records own, against ``limit``, and what of it is not here.
    void look_at_media(std::int64_t limit, Did& did)
    {
        const auto media = library::media_root(root);
        const auto here = sync::media_here(opened_db());
        did.media = sync::media_use(opened_db(), media, here, limit);
        did.missing = sync::missing_media(media, here, *did.media);
    }

    /// Whether an edit made here has settled with something to send.
    bool edit_settled()
    {
        if (!arrived()) {
            return false;
        }
        const int version = opened_db().query_int("PRAGMA data_version", -1);
        if (version != data_version) {
            data_version = version;
            edited.start();
            return false;
        }
        if (!edited.isValid() || edited.elapsed() < options.edit_settle_ms) {
            return false;
        }
        // Settled only once it was read: a look that fails is made again.
        const bool any = unsent();
        edited.invalidate();
        return any;
    }

    /// ``edit_settled``, or a look that works again after one that failed:
    /// whether to sync. ``problem`` is why this one failed, in words.
    bool look_for_edit(std::string& problem)
    {
        try {
            const bool settled = edit_settled();
            return std::exchange(look_failed, false) || settled;
        } catch (const std::exception& ex) {
            if (!std::exchange(look_failed, true)) {
                qCWarning(lc_library_sync).noquote() << "Library" << QString::fromStdString(uid)
                                                     << "could not be looked at for edits:" << ex.what();
            }
            problem = util::message_for_people(ex);
            return false;
        }
    }

    /// Note in the shared log what a sync sent; whether it wrote. A note that
    /// cannot be written is only lost: what it notes went.
    bool note(const std::vector<sync::NotedRecord>& sent)
    {
        if (sent.empty()) {
            return false;
        }
        try {
            auto notes = sync::change_notes(opened_db(), sent);
            if (notes.items.empty()) {
                return false;
            }
            sync::LogBook(store, me, uid).post_changes(std::move(notes.items), std::move(notes.counts));
            return true;
        } catch (const std::exception& ex) {
            qCWarning(lc_library_sync).noquote() << "What was sent is not in the shared log:" << ex.what();
            return false;
        }
    }

    /// ``list``: the member list as last read, for its size limit and the names on
    /// it.
    Did sync(const sync::Heard& heard, const sync::MemberList& list)
    {
        Did did;
        if (options.list_only) {
            did.outcome.end = End::Synced;
            did.outcome.machine = me.machine;
            return did;  // nothing to fold in or send: the list is the store's
        }
        if (!pass) {
            did.outcome.machine = me.machine;
            did.outcome.problem = "The library's database is not open.";
            return did;
        }
        did.outcome = pass->run(heard);
        me.machine = did.outcome.machine;
        for (const auto& refused : did.outcome.refused) {
            const auto& machine = refused.file.machine;
            const auto* now = list.now();
            did.refused.push_back(
                {machine, now != nullptr ? sync::called_itself(*now, machine) : std::string(), refused.newer});
        }
        did.logged = note(did.outcome.sent);
        try {
            did.unsent = unsent();
            if (arrived()) {
                look_at_media(list.known().size_limit, did);
            }
        } catch (const std::exception& ex) {
            qCWarning(lc_library_sync).noquote() << "What library" << QString::fromStdString(uid)
                                                 << "holds could not be looked at:" << ex.what();
        }
        return did;
    }
};

LibrarySync::LibrarySync(std::filesystem::path root, std::string uid, sync::Identity me,
                         std::function<HeardOf()> heard, Options options, QObject* parent)
    : QObject(parent), root_(std::move(root)), uid_(std::move(uid)), machine_(me.machine),
      heard_(std::move(heard)), options_(options),
      store_(store_for(options_, std::make_shared<sync::FolderStore>(library::sync_root(root_)), StoreRole::Link)),
      files_(std::make_unique<LibraryStore>(uid_, store_)),
      work_(std::make_unique<Work>(root_, uid_, std::move(me), options))
{
    work_->store.share_member_cache(*store_);
    // Told in their turn: the rows a hold wrote are read again before it is over.
    work_->changed = [this](const sync::Changed& changed) {
        QMetaObject::invokeMethod(this, [this, changed] { emit applied(changed); }, Qt::QueuedConnection);
    };
    work_->holds_long = [this](bool holds) {
        QMetaObject::invokeMethod(this, [this, holds] {
            {
                const std::lock_guard lock(mutex_);
                report_.holds_long = holds;
            }
            emit reportChanged();
        }, Qt::QueuedConnection);
    };
    std::error_code ec;
    if (!options_.list_only) {
        std::filesystem::create_directories(media(), ec);
    }
    std::filesystem::create_directories(library::sync_root(root_), ec);
    load_progress();

    context_ = new QObject;
    context_->moveToThread(&thread_);
    thread_.setObjectName(QStringLiteral("library %1").arg(QString::fromStdString(uid_.substr(0, 8))));
    thread_.start();

    debounce_.setSingleShot(true);
    debounce_.setInterval(k_settle_ms);
    connect(&debounce_, &QTimer::timeout, this, &LibrarySync::start_sync);
    retry_.setSingleShot(true);
    connect(&retry_, &QTimer::timeout, this, &LibrarySync::start_sync);
    connect(files_.get(), &LibraryStore::not_all_read, this, [this] {
        // A sync under way sees to it at its end.
        if (!syncing_ && !retry_.isActive()) {
            if (const auto view = files_->view(); view->members.now() == nullptr) {
                follow_list(true, view->members.unreadable());
            }
            try_later();
        }
    });
    look_.setInterval(k_look_ms);
    connect(&look_, &QTimer::timeout, this, &LibrarySync::look_again);
    connect(&now_and_then_, &QTimer::timeout, this, &LibrarySync::schedule_sync);
    if (!options_.list_only && options_.now_and_then_ms > 0) {
        now_and_then_.start(std::chrono::milliseconds(options_.now_and_then_ms));
    }

    // Open on the library's thread, then catch up with what is in the store.
    syncing_ = true;
    QMetaObject::invokeMethod(context_, [this, work = work_.get(), limit = files_->view()->members.known().size_limit] {
        auto problem = work->open();
        const bool opened = problem.empty();
        bool arrived = false;
        sync::FileCounts held;
        Work::Did did;
        try {
            arrived = work->arrived();
            if (work->db) {
                held = sync::counts_held(*work->db);
            }
            did.unsent = work->unsent();
            if (arrived) {
                work->look_at_media(limit, did);
            }
        } catch (const std::exception& ex) {
            qCWarning(lc_library_sync).noquote() << "Library" << QString::fromStdString(uid_)
                                                 << "could not be read as it was opened:" << ex.what();
            problem = util::message_for_people(ex);
        }
        {
            const std::lock_guard lock(mutex_);
            report_.opened = opened;
            report_.arrived = arrived;
            report_.shared = !held.empty();
            report_.held = std::move(held);
            report_.problem = problem;
            report_.unsent = did.unsent;
            if (did.media) {
                report_.media = std::move(*did.media);
            }
            if (did.missing) {
                take_missing(std::move(*did.missing));
            }
        }
        if (work->options.watch_edits) {
            // On this thread: the database is looked at where it is used.
            auto* edits = new QTimer(context_);
            edits->setInterval(work->options.edit_check_ms);
            connect(edits, &QTimer::timeout, context_, [this, work] {
                const int before = work->data_version;
                std::string why;
                const bool settled = work->look_for_edit(why);
                if (!why.empty()) {
                    const std::lock_guard lock(mutex_);
                    // Said until a sync goes well, and again if it fails still.
                    if (report_.problem.empty()) {
                        report_.problem = why;
                        QMetaObject::invokeMethod(this, &LibrarySync::reportChanged, Qt::QueuedConnection);
                    }
                }
                if (work->data_version != before) {
                    QMetaObject::invokeMethod(this, [this] { emit edited(); }, Qt::QueuedConnection);
                }
                if (settled) {
                    QMetaObject::invokeMethod(this, [this] { schedule_sync(); }, Qt::QueuedConnection);
                }
            });
            edits->start();
        }
        QMetaObject::invokeMethod(this, [this] {
            syncing_ = false;
            emit reportChanged();
            schedule_sync();
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

LibrarySync::~LibrarySync()
{
    stop();
    debounce_.stop();
    look_.stop();
    now_and_then_.stop();
    if (options_.turns) {
        options_.turns->forget(this);
        if (std::exchange(holding_turn_, false)) {
            options_.turns->give();  // its sync's end will not come now
        }
    }
    // The database closes on the thread that opened it, after whatever is
    // under way there; the edit watch goes with the thread's objects.
    QMetaObject::invokeMethod(context_, [this, work = work_.get()] {
        qDeleteAll(context_->children());
        work->pass.reset();
        work->db.reset();
    }, Qt::BlockingQueuedConnection);
    thread_.quit();
    thread_.wait();
    delete context_;
}

void LibrarySync::stop()
{
    work_->stop.store(true);
}

std::filesystem::path LibrarySync::media() const
{
    return library::media_root(root_);
}

std::filesystem::path LibrarySync::pieces() const
{
    return piece_hashes_folder(root_);
}

std::vector<db::MediaDigest> LibrarySync::missing_media() const
{
    const std::lock_guard lock(mutex_);
    return missing_;
}

void LibrarySync::media_arrived(const std::string& path)
{
    const std::lock_guard lock(mutex_);
    std::erase_if(missing_, [&](const db::MediaDigest& d) { return d.path == path; });
    arrived_meanwhile_.insert(path);
}

void LibrarySync::take_missing(std::vector<db::MediaDigest> missing)
{
    // Under the lock. What came after the library's thread looked is here.
    std::erase_if(missing, [&](const db::MediaDigest& d) { return arrived_meanwhile_.contains(d.path); });
    missing_ = std::move(missing);
}

void LibrarySync::files_coming()
{
    if (join_wait_) {
        join_wait_ = join_now();
    }
}

void LibrarySync::schedule_sync()
{
    if (!debounce_.isActive()) {
        holding_since_ = QDateTime::currentDateTimeUtc();
        debounce_.start();
    } else if (holding_since_.msecsTo(QDateTime::currentDateTimeUtc()) < k_longest_wait_ms) {
        debounce_.start();  // more is arriving: wait for it
    }
}

void LibrarySync::sync_now()
{
    debounce_.stop();
    start_sync();
}

void LibrarySync::set_computer_name(std::string name)
{
    QMetaObject::invokeMethod(context_, [work = work_.get(), name = std::move(name)] {
        work->me.computer = name;
        if (work->pass) {
            work->pass->set_computer_name(name);
        }
    }, Qt::QueuedConnection);
}

void LibrarySync::set_paused(bool paused)
{
    if (paused_ == paused) {
        return;
    }
    paused_ = paused;
    if (paused_) {
        wanted_while_paused_ = std::exchange(held_back_, false) || wanted_while_paused_;
    } else if (std::exchange(wanted_while_paused_, false)) {
        schedule_sync();
    } else if (owed_) {
        look_.start();
    }
}

HeardOf LibrarySync::hear() const
{
    if (heard_) {
        return heard_();
    }
    HeardOf nobody;
    nobody.heard.settled = true;
    return nobody;
}

bool LibrarySync::busy() const
{
    return debounce_.isActive() || syncing_ || running_ > 0 || held_back_
           || (owed_ && !paused_ && hear().heard.settled);
}

bool LibrarySync::waits_nearby() const
{
    const auto waits = report().waits;
    if (waits.empty()) {
        return false;
    }
    const auto now = hear();
    return std::ranges::any_of(waits, [&](const auto& wait) {
        return std::ranges::any_of(now.heard.has, [&](const auto& has) {
            return sync::count_of(has.second, wait.first) >= wait.second;
        });
    });
}

std::string LibrarySync::only_viewer() const
{
    const auto waits = report().waits;
    if (waits.empty()) {
        return {};
    }
    auto heard = hear().heard;
    {
        const std::lock_guard lock(mutex_);
        heard.members = progress_;
    }
    return only_viewer_with(waits, files_->view()->members.known(), heard);
}

void LibrarySync::heard_from()
{
    if (options_.list_only) {
        return;
    }
    if (held_back_ || owed_) {
        look_.start();
        look_again();
    }
    const auto heard = hear().heard;
    // Not again once a sync has known of it, however often that computer comes and goes.
    const auto held = held_files();
    const bool lacks = std::ranges::any_of(heard.let_go, [&](const auto& gone) {
        return gone.second > std::max(sync::count_of(held, gone.first), sync::count_of(let_go_heard_, gone.first));
    });
    if (heard.waits != waits_heard_ || lacks) {
        schedule_sync();
    }
}

void LibrarySync::look_again()
{
    if (syncing_) {
        return;
    }
    const auto now = hear();
    if (!paused_ && (held_back_ ? !now.yet_to_say : owed_ && now.heard.settled)) {
        look_.stop();
        sync_now();
    } else if (paused_ || (!held_back_ && !now.connected)) {
        look_.stop();  // until a computer is heard from, or it goes on
    }
}

void LibrarySync::hold_back()
{
    held_back_ = true;
    look_.start();
}

void LibrarySync::start_sync()
{
    held_back_ = false;
    if (paused_) {
        wanted_while_paused_ = true;
        if (list_unreadable_) {
            // Only read again: tried later by ``not_all_read`` if it still can't be.
            files_->refresh(this, [this] {
                const auto view = files_->view();
                follow_list(view->members.now() == nullptr, view->members.unreadable());
            });
        }
        return;
    }
    if (syncing_) {
        again_ = true;
        return;
    }
    if (!options_.list_only) {
        const auto now = hear();
        if (now.yet_to_say) {
            hold_back();
            return;
        }
        // Still arriving: the newest snapshot may be among it. Given up on
        // only once nothing of it has come for a while (``files_coming``).
        if (!report().arrived && now.connected && !now.heard.settled) {
            if (!join_wait_) {
                join_wait_ = join_now();
            }
            if (join_now() - *join_wait_ < std::chrono::milliseconds(options_.join_wait_ms)) {
                debounce_.start();
                return;
            }
        }
    }
    join_wait_.reset();
    syncing_ = true;
    // Its turn among the libraries of this computer, now or when one is free.
    if (options_.turns) {
        options_.turns->take(this, [this] {
            holding_turn_ = true;
            run_sync();
        });
    } else {
        run_sync();
    }
}

void LibrarySync::end_turn()
{
    syncing_ = false;
    if (std::exchange(holding_turn_, false)) {
        options_.turns->give();
    }
}

void LibrarySync::run_sync()
{
    auto now = hear();
    if (now.yet_to_say && !options_.list_only) {
        // A computer connected while it waited for its turn.
        end_turn();
        hold_back();
        return;
    }
    auto& heard = now.heard;
    waits_heard_ = heard.waits;
    sync::raise(let_go_heard_, heard.let_go);
    owed_ = false;
    bool first = false;
    {
        const std::lock_guard lock(mutex_);
        // The library's thread looks at the disk from now on.
        arrived_meanwhile_.clear();
        heard.members = progress_;
        first = report_.arrived && !report_.shared;
        report_.first_share = first;
    }
    if (first) {
        emit reportChanged();  // said while it goes on
    }
    const auto list = files_->view()->members;
    QMetaObject::invokeMethod(context_, [this, work = work_.get(), heard = std::move(heard), list] {
        auto did = work->sync(heard, list);
        {
            const std::lock_guard lock(mutex_);
            take_report(did.outcome, did.refused, heard.settled);
            report_.unsent = did.unsent;
            if (did.media) {
                report_.media = std::move(*did.media);
            }
            if (did.missing) {
                take_missing(std::move(*did.missing));
            }
            report_.size = report_.arrived ? did.outcome.snapshot_bytes + report_.media.used : 0;
            if (std::exchange(progress_changed_, false)) {
                save_progress();
            }
        }
        give_back_memory();
        QMetaObject::invokeMethod(this, [this, outcome = std::move(did.outcome), logged = did.logged,
                                         settled = heard.settled] {
            // Whatever the turn did to the folder (wrote, let old files go,
            // set a damaged one aside) is read before anyone is told.
            files_->refresh(this, [this, outcome, logged, settled] { finish_sync(outcome, logged, settled); });
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void LibrarySync::take_report(const sync::Outcome& outcome, const std::vector<Report::Refused>& refused, bool settled)
{
    // Under the lock.
    const auto log_new = [this](const QString& what, bool is_new) {
        if (is_new) {
            qCWarning(lc_library_sync).noquote() << "Library" << QString::fromStdString(uid_) + ":" << what;
        }
    };
    report_.end = outcome.end;
    report_.problem = outcome.problem;
    report_.settled = settled;
    report_.arrived = report_.arrived || outcome.arrived;
    report_.shared = report_.shared || !outcome.held.empty();
    report_.held = outcome.held;
    // One that ran while more was to come, or that failed, does not know.
    const bool known = settled && (outcome.end == End::Synced || waits_for_others(outcome));
    if (known) {
        report_.waits = outcome.waits;
    } else {
        std::erase_if(report_.waits, [&](const auto& wait) {
            return sync::count_of(outcome.held, wait.first) >= wait.second;
        });
    }
    report_.files_applied += outcome.files_applied;
    report_.snapshots_written += outcome.snapshot ? 1 : 0;
    report_.changes_sent += static_cast<std::int64_t>(outcome.sent.size());
    if (outcome.end == End::Synced) {
        report_.last_sync = QDateTime::currentDateTimeUtc();
        log_new(QStringLiteral("no snapshot was written: ") + QString::fromStdString(outcome.snapshot_problem),
                !outcome.snapshot_problem.empty() && outcome.snapshot_problem != report_.snapshot_problem);
        report_.snapshot_problem = outcome.snapshot_problem;
        for (const auto& one : outcome.refused) {
            log_new(QStringLiteral("change file %1 of %2 cannot be read, nor what came after it from there: %3")
                        .arg(one.file.sequence)
                        .arg(QString::fromStdString(one.file.machine), QString::fromStdString(one.why)),
                    std::ranges::none_of(report_.refused,
                                         [&](const auto& had) { return had.machine == one.file.machine; }));
        }
        report_.refused = refused;
    }
    report_.too_large = outcome.too_large;
    if (waits_for_others(outcome)) {
        if (!report_.waiting_since.isValid()) {
            report_.waiting_since = QDateTime::currentDateTimeUtc();
            progress_changed_ = true;
        }
    } else if (known && report_.waiting_since.isValid()) {
        report_.waiting_since = {};
        progress_changed_ = true;
    }
}

void LibrarySync::finish_sync(const sync::Outcome& outcome, bool logged, bool settled)
{
    const bool unreadable = outcome.end == End::ListUnreadable;
    // Or read after it, which is all there is where the list alone is kept.
    const auto view = files_->view();
    const bool no_list = unreadable || view->members.now() == nullptr;
    follow_list(no_list, unreadable ? outcome.problem : view->members.unreadable());
    const bool unread = outcome.unread || view->unread;
    // A database busy for once, a disk full for now, a file that another program holds:
    // not left to the next edit.
    if (no_list || unread || (outcome.end == End::Failed && report().opened)) {
        try_later();
    } else {
        retrying_ = false;
        retry_.stop();
    }
    end_turn();
    // Changed by a sync, or by one that failed after it had folded in some files.
    const bool moved = std::exchange(machine_, outcome.machine) != outcome.machine;
    // A run while more was still to come sees to it once that is here: that is told
    // by no one.
    owed_ = !settled && !options_.list_only;
    if (owed_ && !paused_) {
        look_.start();
    }
    if (outcome.files_sent > 0 || outcome.snapshot || logged || moved || outcome.end == End::WaitsForMove) {
        emit wrote();
    }
    {
        // However it ended, and whatever it said of itself last.
        const std::lock_guard lock(mutex_);
        report_.first_share = false;
        report_.holds_long = false;
        report_.unread = unread;
    }
    if (outcome.discarded) {
        emit unsent_dropped();
    } else if (outcome.rebuilt) {
        emit rebuilt();
    }
    emit turn_ended(outcome.problem.empty());
    // Said once by ``follow_list``, not at every try.
    const auto problem = unreadable ? QString() : QString::fromStdString(outcome.problem);
    if (outcome.files_applied > 0 || outcome.snapshot || !problem.isEmpty()) {
        emit synced(outcome.files_applied, outcome.snapshot, problem);
    }
    emit reportChanged();
    if (std::exchange(again_, false)) {
        schedule_sync();
    }
    if (logged) {
        emit this->logged();
    }
}

void LibrarySync::try_later()
{
    retry_.setInterval(retrying_ ? std::min(retry_.interval() * 2, k_retry_most_ms) : k_retry_first_ms);
    retrying_ = true;
    retry_.start();
}

void LibrarySync::follow_list(bool unreadable, const std::string& problem)
{
    if (unreadable) {
        if (!std::exchange(list_unreadable_, true)) {
            qCWarning(lc_library_sync).noquote()
                << "Library" << QString::fromStdString(uid_) << "does not sync:" << QString::fromStdString(problem);
        }
        return;
    }
    if (std::exchange(list_unreadable_, false)) {
        qCInfo(lc_library_sync).noquote() << "Library" << QString::fromStdString(uid_)
                                          << "has a member list that can be read again, and syncs";
        emit listReadable();
    }
}

void LibrarySync::run(std::function<nlohmann::json(sync::SyncStore&, const sync::Identity&)> work,
                      std::function<void(nlohmann::json)> done)
{
    ++running_;
    QMetaObject::invokeMethod(context_, [this, w = work_.get(), work = std::move(work),
                                         done = std::move(done)]() mutable {
        nlohmann::json reply;
        try {
            reply = work(w->store, w->me);
        } catch (const std::exception& ex) {
            qCWarning(lc_library_sync).noquote() << "Work on library" << QString::fromStdString(uid_)
                                                 << "was not done:" << ex.what();
            reply = {{"ok", false}, {"error", util::message_for_people(ex)}};
        }
        const bool wrote = reply.value("wrote", false);
        QMetaObject::invokeMethod(this, [this, reply = std::move(reply), wrote,
                                         done = std::move(done)]() mutable {
            files_->refresh(this, [this, reply = std::move(reply), wrote, done = std::move(done)] {
                --running_;
                if (wrote) {
                    emit this->wrote();
                    schedule_sync();  // the list may say something new: a size limit, say
                }
                done(reply);
            });
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void LibrarySync::record_machine(model::SignageMachine machine)
{
    QMetaObject::invokeMethod(context_, [this, work = work_.get(), machine = std::move(machine)] {
        try {
            // Not before the library has arrived: a row then would stop the
            // join, or pass for the library having come. Let go of, not kept:
            // an editor that heard it records it, and this computer does at
            // the next new thing the machine says.
            if (!work->arrived()) {
                return;
            }
            if (db::SignageRepository(*work->db).record_machine(machine)) {
                QMetaObject::invokeMethod(this, [this] { schedule_sync(); }, Qt::QueuedConnection);
            }
        } catch (const std::exception& ex) {
            qCWarning(lc_library_sync).noquote() << "What a signage machine has was not kept:" << ex.what();
        }
    }, Qt::QueuedConnection);
}

void LibrarySync::read_auto_send(std::function<void(std::set<std::string>)> done)
{
    QMetaObject::invokeMethod(context_, [this, work = work_.get(), done = std::move(done)] {
        std::set<std::string> programs;
        if (work->db) {
            try {
                programs = db::SignageRepository(*work->db).auto_send_programs();
            } catch (const std::exception& ex) {
                qCWarning(lc_library_sync).noquote() << "The programs sent by themselves could not be read:" << ex.what();
            }
        }
        QMetaObject::invokeMethod(this, [done, programs = std::move(programs)] { done(programs); },
                                  Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

std::optional<sync::Members> LibrarySync::members() const
{
    const auto view = files_->view();
    if (const auto* now = view->members.now()) {
        return *now;
    }
    qCWarning(lc_library_sync).noquote() << "The library's member list could not be read:"
                                         << QString::fromStdString(view->members.unreadable());
    return std::nullopt;
}

void LibrarySync::make_edition(std::string program, std::string machine, std::function<void(MadeEdition)> done)
{
    QMetaObject::invokeMethod(
        context_,
        [this, work = work_.get(), program = std::move(program), machine = std::move(machine), done = std::move(done),
         media = media(), pieces = pieces()]() mutable {
            MadeEdition out;
            if (!work->db) {
                out.problem = "The library is not open on this computer.";
            } else {
                try {
                    db::SignageRepository repo(*work->db);
                    std::optional<std::int64_t> id;
                    for (const auto& row : repo.list_programs()) {
                        if (row.uid == program) {
                            id = row.id;
                        }
                    }
                    const auto content = id ? signage::read_edition_content(*work->db, *id, machine) : std::nullopt;
                    if (content) {
                        out.edition = std::make_shared<const signage::Edition>(
                            signage::make_edition(*content, uid_, machine, signage::digests_in(media, pieces)));
                    }
                } catch (const std::exception& ex) {
                    qCWarning(lc_library_sync).noquote() << "A program could not be made ready to send:" << ex.what();
                    out.problem = util::message_for_people(ex);
                }
            }
            QMetaObject::invokeMethod(
                this, [done = std::move(done), out = std::move(out)] { done(out); }, Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

namespace {

/// ``what`` written to ``db``, library ``uid``'s, as ``me`` sends it
/// (``LibrarySync::write_send``).
void add_send(db::Database& db, const sync::Identity& me, const std::string& uid, const LibrarySync::NewSend& what)
{
    db::Transaction tx(db);
    db::SignageRepository repo(db);
    auto newest = repo.newest_send(what.machine, false);
    if (!what.replaces.empty() && (!newest || newest->uid != what.replaces)) {
        throw std::runtime_error("Another was sent in place of what the signage machine plays.");
    }
    // Dated by a clock that is wrong: it would be the newest until then.
    const auto now = std::max<std::int64_t>(QDateTime::currentMSecsSinceEpoch(), what.machine_clock);
    while (newest && (!signage::is_send_time(newest->sent_at) || signage::is_ahead(newest->sent_at, now))) {
        repo.remove_send(newest->uid);
        newest = repo.newest_send(what.machine, false);
    }
    signage::Send send;
    send.uid = signage::new_send_uid();
    send.library = uid;
    send.machine = what.machine;
    if (what.edition) {
        send.program = what.program;
        send.edition = what.edition->hash;
    }
    send.sender = me.machine;
    // Newer than any other, whatever this computer's clock says.
    send.sent_at = signage::next_send_time(newest ? std::string_view(newest->sent_at) : std::string_view());
    repo.add_send(signage::send_row(send, me.key, what.edition.get()));
    const auto record = db::read_record(db, "signage_sends", send.uid);
    if (record && record->dump().size() > db::k_largest_record) {
        throw std::runtime_error("The program is too large to send to a signage machine.");
    }
    tx.commit();
}

}  // namespace

void LibrarySync::write_send(NewSend what, std::function<void(std::string)> done)
{
    QMetaObject::invokeMethod(
        context_,
        [this, work = work_.get(), what = std::move(what), done = std::move(done)]() mutable {
            std::string problem;
            if (!work->db) {
                problem = "The library is not open on this computer.";
            } else {
                try {
                    // Not before the library has arrived (``record_machine``).
                    if (!work->arrived()) {
                        problem = "This library has not all arrived on this computer yet.";
                    } else {
                        add_send(*work->db, work->me, uid_, what);
                    }
                } catch (const std::exception& ex) {
                    qCWarning(lc_library_sync).noquote() << "A Send could not be kept:" << ex.what();
                    problem = util::message_for_people(ex);
                }
            }
            QMetaObject::invokeMethod(
                this,
                [this, problem = std::move(problem), done = std::move(done)] {
                    if (problem.empty()) {
                        schedule_sync();
                        read_sends();
                    }
                    done(problem);
                },
                Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

namespace {

/// The edition ``row`` sends, of hash ``hash``; none where this version
/// cannot read it.
[[nodiscard]] std::shared_ptr<const signage::Edition> edition_of(const db::SignageSendRow& row, const std::string& hash)
{
    try {
        auto edition = signage::edition_from_json(
            json::parse_limited(row.edition, json::k_max_depth).value_or(nlohmann::json()));
        if (edition.hash != hash) {
            throw std::runtime_error("it is not the one its Send names");
        }
        return std::make_shared<const signage::Edition>(std::move(edition));
    } catch (const std::exception& ex) {
        qCWarning(lc_library_sync).noquote() << "A program sent to a signage machine could not be read:" << ex.what();
        return nullptr;
    }
}

}  // namespace

void LibrarySync::read_sends()
{
    if (reading_sends_) {
        read_sends_again_ = true;
        return;
    }
    reading_sends_ = true;
    QMetaObject::invokeMethod(
        context_,
        [this, work = work_.get(), known = sends_, media = media(), pieces = pieces()] {
            // Each machine's newest Send as read now; none where it has none.
            std::map<std::string, std::shared_ptr<const SentSend>> now;
            bool read = false;
            if (work->db) {
                try {
                    db::SignageRepository repo(*work->db);
                    std::optional<signage::DigestOf> digests;
                    for (const auto& [machine, row] : repo.newest_sends()) {
                        try {
                            auto sent = std::make_shared<SentSend>();
                            if (const auto was = known.find(machine);
                                was != known.end() && was->second->send.send.uid == row.uid) {
                                // Read already: only the files this computer
                                // has of it may differ.
                                sent->send = was->second->send;
                                sent->edition = was->second->edition;
                            } else {
                                const auto full = repo.newest_send(machine, true);
                                if (!full || full->uid != row.uid) {
                                    continue;  // another meanwhile: read next time
                                }
                                sent->send = signage::unseal_send(full->send);
                                const auto& send = sent->send.send;
                                if (send.uid != full->uid || send.machine != machine || send.library != uid_
                                    || send.sent_at != full->sent_at || send.sender != full->sender) {
                                    throw std::runtime_error("its row holds another Send");
                                }
                                if (!send.stop()) {
                                    sent->edition = edition_of(*full, send.edition);
                                }
                            }
                            if (sent->edition) {
                                if (!digests) {
                                    digests = signage::digests_in(media, pieces);
                                }
                                for (const auto& file : sent->edition->index.files) {
                                    if (const auto here = (*digests)(file.path);
                                        here && here->root == file.root && here->size == file.size) {
                                        sent->files.insert(file.path);
                                    }
                                }
                            }
                            now.emplace(machine, std::move(sent));
                        } catch (const std::exception& ex) {
                            qCWarning(lc_library_sync).noquote() << "A Send in the library could not be read:" << ex.what();
                        }
                    }
                    read = true;
                } catch (const std::exception& ex) {
                    qCWarning(lc_library_sync).noquote() << "The Sends could not be read:" << ex.what();
                }
            }
            QMetaObject::invokeMethod(
                this,
                [this, now = std::move(now), read] {
                    reading_sends_ = false;
                    if (read) {
                        std::set<std::string> machines;
                        for (const auto& [machine, sent] : sends_) {
                            const auto it = now.find(machine);
                            if (it == now.end() || it->second->send.send.uid != sent->send.send.uid
                                || it->second->files != sent->files) {
                                machines.insert(machine);
                            }
                        }
                        for (const auto& [machine, sent] : now) {
                            if (!sends_.contains(machine)) {
                                machines.insert(machine);
                            }
                        }
                        sends_ = now;
                        if (!machines.empty()) {
                            emit sends_changed(machines);
                        }
                    }
                    if (std::exchange(read_sends_again_, false)) {
                        read_sends();
                    }
                },
                Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

void LibrarySync::admin(nlohmann::json request, std::function<void(nlohmann::json)> done)
{
    const auto params = options_.box_params;
    const auto uid = uid_;
    run(
        [this, request = std::move(request), params, uid](sync::SyncStore& store, const sync::Identity& me) {
            auto reply = admin_work(
                store, me, uid, request, [this](const sync::Members& list) { return files_here(list); }, params);
            reply["wrote"] = reply.value("ok", false);
            return reply;
        },
        std::move(done));
}

sync::FileCounts LibrarySync::files_here(const sync::Members& list) const
{
    if (!work_->db) {
        throw std::runtime_error("This library could not be opened on this computer, so its list of computers "
                                 "can't be changed here.");
    }
    return sync::files_here(work_->store, list, sync::counts_held(*work_->db));
}

std::filesystem::path LibrarySync::progress_file() const
{
    return library::sync_root(root_) / "progress.json";
}

void LibrarySync::load_progress()
{
    const auto text = util::read_file(progress_file());
    if (!text) {
        return;
    }
    const auto j = nlohmann::json::parse(*text, nullptr, /*allow_exceptions=*/false);
    if (!j.is_object()) {
        return;
    }
    for (const auto& [machine, p] : j.items()) {
        if (!sync::is_machine_id(machine) || !p.is_object() || !p.contains("at") || !p["at"].is_string()) {
            continue;
        }
        sync::Progress progress{{}, p["at"].get<std::string>()};
        if (const auto applied = p.find("applied"); applied != p.end() && applied->is_object()) {
            for (const auto& [m, n] : applied->items()) {
                if (sync::is_machine_id(m) && n.is_number_integer()) {
                    progress.applied.emplace(m, n.get<std::int64_t>());
                }
            }
        }
        progress_.emplace(machine, std::move(progress));
    }
    if (const auto since = j.find(k_waiting_since); since != j.end() && since->is_string()) {
        report_.waiting_since = QDateTime::fromString(QString::fromStdString(since->get<std::string>()), Qt::ISODate);
    }
}

void LibrarySync::save_progress() const
{
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [machine, p] : progress_) {
        j[machine] = {{"applied", p.applied}, {"at", p.at}};
    }
    if (report_.waiting_since.isValid()) {
        j[k_waiting_since] = report_.waiting_since.toString(Qt::ISODate).toStdString();
    }
    (void)util::write_file_atomically(progress_file(), j.dump(2));
}

void LibrarySync::heard_progress(const std::string& machine, const std::map<std::string, std::int64_t>& applied)
{
    const std::lock_guard lock(mutex_);
    auto& p = progress_[machine];
    for (const auto& [m, n] : applied) {
        auto& had = p.applied[m];
        had = std::max(had, n);
    }
    p.at = sync::now_utc();
    progress_changed_ = true;
}

sync::FileCounts LibrarySync::held_files() const
{
    const std::lock_guard lock(mutex_);
    return report_.held;
}

sync::FileCounts LibrarySync::waits() const
{
    const std::lock_guard lock(mutex_);
    return report_.waits;
}

LibrarySync::Report LibrarySync::report() const
{
    const std::lock_guard lock(mutex_);
    return report_;
}

std::int64_t LibrarySync::size() const
{
    const std::lock_guard lock(mutex_);
    return report_.size;
}

std::int64_t LibrarySync::media_room() const
{
    const std::lock_guard lock(mutex_);
    const auto& media = report_.media;
    return media.limit > 0 ? std::max<std::int64_t>(0, media.limit - media.used) : -1;
}

}  // namespace seventhslide::link
