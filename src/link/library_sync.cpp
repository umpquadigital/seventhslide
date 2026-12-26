#include "seventhslide/link/library_sync.hpp"

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/query.hpp"
#include "seventhslide/db/schema.hpp"
#include "seventhslide/db/signage_repository.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/db/sync_outbox.hpp"
#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/library/library.hpp"
#include "seventhslide/util/atomic_file.hpp"
#include "seventhslide/util/error_text.hpp"
#include "seventhslide/util/read_file.hpp"
#include "seventhslide/link/admin.hpp"
#include "seventhslide/signage/send.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/housekeeping.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/now_utc.hpp"
#include "seventhslide/sync/shared_log.hpp"
#include "seventhslide/sync/snapshot.hpp"
#include "seventhslide/sync/sync_engine.hpp"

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
/// A sync that could not read the member list is tried again after this...
constexpr int k_list_retry_first_ms = 2000;
/// ...and twice as long each time after, up to this.
constexpr int k_list_retry_most_ms = 60 * 1000;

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
    /// Read only for a member whose files count by the member list alone no
    /// longer (``refuses``): rarely.
    sync::Vouches vouches{store};
    std::optional<db::Database> db;
    std::optional<sync::SyncEngine> engine;
    bool joined = false;
    /// Every record is to be marked to be sent, at the next sync that can.
    bool to_share = false;
    /// SQLite's count of commits by other connections, last looked at.
    int data_version = -1;
    QElapsedTimer edited;
    /// The last look for an edit failed (``look_for_edit``).
    bool look_failed = false;

    /// What a sync did.
    struct Outcome {
        bool wrote = false;
        int files_applied = 0;
        bool snapshot = false;
        int changes_sent = 0;
        bool joined = false;
        bool arrived = false;
        bool unsent = false;
        /// Apart from the others: nothing was applied or sent.
        bool apart = false;
        /// Behind the newest snapshot, and not caught up from it: files were
        /// still on their way (``SyncResult::behind``).
        bool behind = false;
        /// A note of what it sent went in the shared log.
        bool logged = false;
        std::string problem;
        /// The member list could not be read: nothing was done, and
        /// ``problem`` says why.
        bool list_unreadable = false;
        std::optional<std::vector<db::MediaDigest>> missing;
        std::optional<sync::MediaUse> media;
        /// ``Report::size``, as this sync found it.
        std::optional<std::int64_t> size;
        std::map<std::string, std::int64_t> applied;
        /// The computers files here wait on that the gate refuses
        /// (``SyncResult::waiting_on``).
        std::vector<Report::Computer> waiting_on;
        sync::Changed changed;
        std::vector<sync::TooLarge> too_large;
        int kept_with_too_large = 0;
        std::string snapshot_problem;
        /// What could not be applied, in words, each with what threw.
        std::vector<std::pair<std::string, std::string>> not_applied;
        std::size_t not_applied_count = 0;
    };

    /// When old files last went; invalid before they first did.
    QElapsedTimer pruned;

    /// The member list as the last sync read it.
    sync::MemberList members_read;

    /// Let old files go (``sync/housekeeping.hpp``), by what the members
    /// said (``heard``; one not heard yet is added, as noticed now), and by
    /// the list ``members`` as a sync just read it.
    void prune(const sync::Members& members, std::map<std::string, sync::Progress>& heard)
    {
        const auto now = sync::now_utc();
        for (const auto& [machine, m] : members.members) {
            if (!m.removed && machine != me.machine && !heard.contains(machine)) {
                heard[machine] = sync::Progress{{}, now};
            }
        }
        db::SyncBookkeeping book(opened_db());
        sync::let_go(store, sync::old_files(store, members, me.machine, book.applied(), book.counter(), heard, now));
        // Snapshots of the format before parts, which nothing reads now.
        if (folder->remove_old_snapshots()) {
            qCInfo(lc_library_sync).noquote()
                << "The old snapshots of library" << QString::fromStdString(uid) << "were removed";
        }
        pruned.start();
    }

    /// What the member list ``list`` says of how the engine goes about the
    /// library: the size limit, and whether this computer only views it.
    void read_list(const sync::Members& list)
    {
        if (!engine) {
            return;
        }
        auto& eng = *engine;
        eng.set_size_limit(list.size_limit);
        const auto* self = list.find(me.machine);
        const bool writes = self == nullptr || sync::writes_snapshots(self->role);
        eng.set_writes_snapshots(writes);
        eng.set_holds_only(self != nullptr && !sync::edits(self->role) && !self->has_edited);
        // Only an editor writes the snapshot that carries them.
        eng.set_refused_by_others(writes ? refused_by_others(list) : std::map<std::string, std::int64_t>{});
        eng.set_counts(counts(list));
    }

    /// Which change files count, as the gate decides (``Gate::may_count``),
    /// worked out once for a sync: an editor's every one, another member's
    /// as far as the list keeps them or another's file was made on top of
    /// one. One of a computer not on the list is here only as taken in before
    /// today's rules turned it away: it counts here, and goes in a snapshot
    /// (``SyncEngine::set_refused_by_others``).
    std::function<bool(const std::string&, std::int64_t)> counts(const sync::Members& list)
    {
        std::map<std::string, std::int64_t> limits;
        for (const auto& member : list.members) {
            if (list.counted(member.first) != sync::k_all_files) {
                limits.emplace(member.first, 0);
            }
        }
        if (!limits.empty()) {
            vouches.refresh();
            const sync::Gate gate(list, &vouches);
            for (auto& [machine, limit] : limits) {
                limit = gate.counted(machine);
            }
        }
        return [limits = std::move(limits)](const std::string& machine, std::int64_t n) {
            const auto it = limits.find(machine);
            return it == limits.end() || n <= it->second;
        };
    }

    /// Of what the other computers said they applied (``heard``), what the
    /// members on the list said: none other's word counts.
    std::map<std::string, sync::Progress> members_heard(const sync::Members& list,
                                                        const std::map<std::string, sync::Progress>& heard)
    {
        std::map<std::string, sync::Progress> out;
        for (const auto& [machine, said] : heard) {
            if (const auto* m = list.find(machine); m != nullptr && !m->removed) {
                out.emplace(machine, said);
            }
        }
        return out;
    }

    /// Whether the gate refuses ``machine``'s change file ``n`` now, as the
    /// link asks it (``Gate::may_count``). Another's file made on top of it
    /// counts for it only while ``machine`` is known and holds the library, so
    /// the store is read only then.
    bool refuses(const sync::Members& list, const std::string& machine, std::int64_t n)
    {
        if (list.may_have_written(machine, n)) {
            return false;
        }
        if (!list.holds_library(machine)) {
            return true;
        }
        vouches.refresh();
        return !sync::Gate(list, &vouches).may_count(machine, n);
    }

    /// The change files applied here that the gate would not let in now, by
    /// computer (``SyncEngine::set_refused_by_others``).
    std::map<std::string, std::int64_t> refused_by_others(const sync::Members& list)
    {
        std::map<std::string, std::int64_t> out;
        for (const auto& [machine, n] : db::SyncBookkeeping(opened_db()).applied()) {
            if (machine != me.machine && n > 0 && refuses(list, machine, n)) {
                out.emplace(machine, n);
            }
        }
        return out;
    }

    /// ``what``, in words for people: a change file named with its writer, by
    /// its name on ``list``.
    static std::string said(const sync::Members& list, const sync::NotApplied& what)
    {
        if (what.machine.empty()) {
            return what.why;
        }
        const auto* writer = list.find(what.machine);
        const auto who = writer != nullptr && !writer->name.empty() ? "\"" + writer->name + "\""
                                                                    : "computer " + what.machine.substr(0, 8);
        return "Change file " + std::to_string(what.file) + " from " + who
               + " is not applied, nor any after it from there, and is tried again at each sync: " + what.why;
    }

    /// What computer ``machine`` called itself in the member list entries it
    /// wrote for this library (counted or not: a refused join still says),
    /// among those ``read`` was read from; empty when none do.
    std::string name_of(const sync::MemberList& read, const std::string& machine)
    {
        std::string name;
        const auto mine = read.entries().find(machine);
        if (mine == read.entries().end()) {
            return name;
        }
        for (const auto n : mine->second) {
            try {
                const auto body = sync::unseal(store.read(sync::Numbered::Members, machine, n),
                                               "A member list entry")
                                      .body;
                if (body.value("library", std::string()) != uid) {
                    continue;
                }
                // A join or founding names the computer, and a rename names it again.
                const auto said = body.value("kind", std::string()) == "name"
                                      ? body
                                      : body.value("computer", nlohmann::json::object());
                if (const auto it = said.find("name");
                    it != said.end() && it->is_string() && !it->get_ref<const std::string&>().empty()) {
                    name = it->get<std::string>();
                }
            } catch (const std::exception&) {
                // not one to go by
            }
        }
        return name;
    }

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
            auto& database = db.emplace(std::move(opened));
            engine.emplace(database, store, library::media_root(root), me);
            engine->set_piece_hashes(piece_hashes_folder(root));
            engine->set_snapshot_after(options.snapshot_after);
            members_read = sync::member_list(store, uid);
            if (const auto* now = members_read.now()) {
                read_list(*now);
                // Founded here, and nothing sent yet: putting it online was cut
                // short, maybe before its records were marked. Marked again,
                // what is marked already stays as it is.
                const auto* self = now->find(me.machine);
                to_share = self != nullptr && self->founded && db::SyncBookkeeping(database).last_sent() == 0;
            }
            joined = db::library_uid(database) == uid;
            data_version = database.query_int("PRAGMA data_version", -1);
            return {};
        } catch (const std::exception& ex) {
            engine.reset();
            db.reset();
            qCWarning(lc_library_sync).noquote() << "The database of library" << QString::fromStdString(uid)
                                                 << "could not be opened:" << ex.what();
            return "The library's database could not be opened. " + util::message_for_people(ex);
        }
    }

    /// Joined, and the library is in it (``Report::arrived``): it holds
    /// records, the others' or (founded here) its own. A library joins
    /// empty, and is until the others' snapshot or change files are taken in.
    [[nodiscard]] bool arrived()
    {
        if (!db || !joined) {
            return false;
        }
        for (const auto table : db::record_tables_in_order()) {
            if (table != "library_meta"
                && db->query_int("SELECT EXISTS(SELECT 1 FROM " + std::string(table) + ")", 0) == 1) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool unsent()
    {
        return db && db->query_int("SELECT EXISTS(SELECT 1 FROM sync_outbox)", 0) == 1;
    }

    /// Whether anything is still to send after ``result``: a record marked,
    /// but not one it kept here as too large, or with one.
    [[nodiscard]] bool unsent_after(const sync::SyncResult& result)
    {
        if (result.too_large.empty()) {
            return unsent();
        }
        std::set<std::pair<std::string, std::string>> kept(result.kept_with_too_large.begin(),
                                                           result.kept_with_too_large.end());
        for (const auto& r : result.too_large) {
            kept.emplace(r.table, r.key);
        }
        return std::ranges::any_of(db::marked_records(opened_db()), [&](const db::MarkedRecord& m) {
            return !kept.contains({m.table, m.key});
        });
    }

    /// Whether an edit made here has settled with something to send.
    bool edit_settled()
    {
        if (!db || !joined) {
            return false;
        }
        const int version = db->query_int("PRAGMA data_version", -1);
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

    /// ``may_catch_up``: the link has nothing more on its way, so a file not
    /// here is not coming (``SyncEngine::sync``). ``heard``: what the other
    /// members said they have applied, for whether this computer is apart
    /// from them (``sync::apart``), which nothing syncs while it is.
    Outcome sync(bool may_join, bool may_catch_up, const std::map<std::string, sync::Progress>& heard)
    {
        Outcome out;
        if (options.list_only) {
            return out;  // nothing to apply or send: the list is the store's
        }
        if (!engine) {
            out.problem = "The library's database is not open.";
            return out;
        }
        sync::SyncEngine& eng = *engine;
        try {
            // Nothing at all while the list cannot be read: what it says
            // decides how every step goes (``sync::MemberList``).
            members_read = sync::member_list(store, uid);
            if (members_read.now() == nullptr) {
                out.joined = joined;
                out.problem = members_read.unreadable();
                out.list_unreadable = true;
                return out;
            }
            if (!joined) {
                if (!may_join || !members_read.now()->founded()) {
                    return out;  // nothing to be yet: the library has not come
                }
                eng.join(uid);
                joined = true;
            }
            out.joined = true;
            read_list(*members_read.now());
            if (to_share) {
                eng.share_everything();
                to_share = false;
            }
            const auto result = eng.sync(may_catch_up, members_heard(*members_read.now(), heard));
            if (result.apart) {
                // Off the list, or not on it, it has nothing to take as the
                // others have it, and asks nothing.
                const auto* self = members_read.now()->find(me.machine);
                out.apart = self != nullptr && !self->removed;
                out.unsent = unsent();
                out.arrived = arrived();
                out.applied = db::SyncBookkeeping(opened_db()).applied();
                return out;
            }
            out.files_applied = result.files_applied;
            out.snapshot = result.snapshot_written;
            out.behind = result.behind;
            if (result.files_applied > 0) {
                // The files just applied may be such files themselves. A list
                // that cannot be read now leaves the settings as they were,
                // and nothing is let go of by the list read before (``prune``):
                // the next sync waits for it.
                members_read = sync::member_list(store, uid);
                if (const auto* again = members_read.now()) {
                    read_list(*again);
                }
                out.snapshot = eng.snapshot_refused() || out.snapshot;
            }
            out.changes_sent = result.changes_sent;
            out.wrote = result.changes_sent > 0 || out.snapshot;
            out.logged = note(result.sent);
            out.wrote = out.wrote || out.logged;
            out.missing = result.media_missing;
            out.media = result.media;
            out.changed = result.changed;
            out.too_large = result.too_large;
            out.kept_with_too_large = static_cast<int>(result.kept_with_too_large.size());
            out.snapshot_problem = result.snapshot_problem;
            if (!result.not_applied.empty()) {
                for (const auto& n : result.not_applied) {
                    out.not_applied.emplace_back(said(members_read.known(), n), n.detail);
                }
            }
            out.not_applied_count = result.not_applied.size() + result.not_applied_more;
            out.unsent = unsent_after(result);
            out.arrived = arrived();
            out.size = out.arrived ? eng.newest_parts_bytes() + result.media.used : 0;
            out.applied = db::SyncBookkeeping(opened_db()).applied();
            // Only those it refuses: one whose files are on their way, or will
            // be once a connection is back, is not waited on for good.
            if (!result.waiting_on.empty()) {
                const auto applied = db::SyncBookkeeping(opened_db()).applied();
                for (const auto& machine : result.waiting_on) {
                    const auto next = applied.contains(machine) ? applied.at(machine) + 1 : 1;
                    if (refuses(members_read.known(), machine, next)) {
                        out.waiting_on.push_back({machine, name_of(members_read, machine)});
                    }
                }
            }
            // This connection's own commits leave data_version be; another's
            // during the sync is looked at next time.
        } catch (const std::exception& ex) {
            qCWarning(lc_library_sync).noquote() << "Library" << QString::fromStdString(uid) << "could not sync:"
                                                 << ex.what();
            out.joined = joined;
            out.problem = util::message_for_people(ex);
        }
        return out;
    }
};

LibrarySync::LibrarySync(std::filesystem::path root, std::string uid, sync::Identity me,
                         std::function<bool()> link_busy, Options options, QObject* parent)
    : QObject(parent), root_(std::move(root)), uid_(std::move(uid)), machine_(me.machine),
      link_busy_(std::move(link_busy)), options_(options),
      store_(store_for(options_, std::make_shared<sync::FolderStore>(library::sync_root(root_)), StoreRole::Link)),
      files_(std::make_unique<LibraryStore>(uid_, store_)),
      work_(std::make_unique<Work>(root_, uid_, std::move(me), options))
{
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
    list_retry_.setSingleShot(true);
    connect(&list_retry_, &QTimer::timeout, this, &LibrarySync::start_sync);
    once_quiet_.setInterval(k_settle_ms);
    connect(&once_quiet_, &QTimer::timeout, this, [this] {
        // Not while a sync is under way: a quiet one stops it, a busy one
        // leaves it to look again.
        if (!syncing_ && (!link_busy_ || !link_busy_())) {
            once_quiet_.stop();
            sync_now();
        }
    });

    // Open on the library's thread, then catch up with what is in the store.
    syncing_ = true;
    QMetaObject::invokeMethod(context_, [this, work = work_.get()] {
        const auto problem = work->open();
        {
            const std::lock_guard lock(mutex_);
            report_.opened = problem.empty();
            report_.joined = work->joined;
            report_.problem = problem;
            try {
                report_.arrived = work->arrived();
                report_.unsent = work->unsent();
            } catch (const std::exception& ex) {
                qCWarning(lc_library_sync).noquote() << "Library" << QString::fromStdString(uid_)
                                                     << "could not be read as it was opened:" << ex.what();
                report_.problem = util::message_for_people(ex);
            }
            if (work->db) {
                try {
                    report_.applied = db::SyncBookkeeping(*work->db).applied();
                } catch (const std::exception&) {
                    // the first sync says what is wrong
                }
            }
            if (work->engine && work->joined) {
                try {
                    report_.media = work->engine->media_use();
                    take_missing(work->engine->missing_media(report_.media));
                    if (report_.arrived) {
                        report_.size = work->engine->newest_parts_bytes() + report_.media.used;
                    }
                } catch (const std::exception&) {
                    // the first sync says what is wrong
                }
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
    debounce_.stop();
    once_quiet_.stop();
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
        work->engine.reset();
        work->db.reset();
    }, Qt::BlockingQueuedConnection);
    thread_.quit();
    thread_.wait();
    delete context_;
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

void LibrarySync::share_everything()
{
    // Queued before the sync it asks for, which marks them: what stops it is
    // said as any failed sync is, and the next goes on.
    QMetaObject::invokeMethod(context_, [work = work_.get()] { work->to_share = true; }, Qt::QueuedConnection);
    schedule_sync();
}

void LibrarySync::set_computer_name(std::string name)
{
    QMetaObject::invokeMethod(context_, [work = work_.get(), name = std::move(name)] {
        work->me.computer = name;
        if (work->engine) {
            work->engine->set_computer_name(name);
        }
    }, Qt::QueuedConnection);
}

void LibrarySync::set_paused(bool paused)
{
    if (paused_ == paused) {
        return;
    }
    paused_ = paused;
    if (!paused_ && std::exchange(wanted_while_paused_, false)) {
        schedule_sync();
    }
}

bool LibrarySync::busy() const
{
    // One that waits for the link is due once the link is done.
    return debounce_.isActive() || syncing_ || running_ > 0
           || (once_quiet_.isActive() && (!link_busy_ || !link_busy_()));
}

void LibrarySync::start_sync()
{
    if (starting_over_) {
        return;
    }
    if (paused_) {
        wanted_while_paused_ = true;
        return;
    }
    if (syncing_) {
        again_ = true;
        return;
    }
    bool joined = false;
    {
        const std::lock_guard lock(mutex_);
        joined = report_.joined;
    }
    if (!joined && link_busy_ && link_busy_()) {
        // Still arriving: the newest snapshot may be among it. Given up on
        // only once nothing of it has come for a while (``files_coming``).
        if (!join_wait_) {
            join_wait_ = join_now();
        }
        if (join_now() - *join_wait_ < std::chrono::milliseconds(options_.join_wait_ms)) {
            debounce_.start();
            return;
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

void LibrarySync::run_sync()
{
    const bool quiet = !link_busy_ || !link_busy_();
    if (quiet) {
        once_quiet_.stop();  // this one sees to it
    }
    {
        // The library's thread looks at the disk from now on.
        const std::lock_guard lock(mutex_);
        arrived_meanwhile_.clear();
    }
    std::map<std::string, sync::Progress> progress;
    {
        const std::lock_guard lock(mutex_);
        progress = progress_;
    }
    QMetaObject::invokeMethod(context_, [this, work = work_.get(), quiet, progress = std::move(progress)] {
        auto outcome = work->sync(true, quiet, progress);
        {
            const std::lock_guard lock(mutex_);
            report_.joined = outcome.joined;
            report_.problem = outcome.problem;
            // A sync cut short by a problem says nothing of whether it is apart.
            if (outcome.problem.empty()) {
                report_.apart = outcome.apart;
            }
            if (outcome.joined && outcome.problem.empty()) {
                report_.arrived = outcome.arrived;
                report_.last_sync = QDateTime::currentDateTimeUtc();
                report_.files_applied += outcome.files_applied;
                report_.snapshots_written += outcome.snapshot ? 1 : 0;
                report_.changes_sent += outcome.changes_sent;
                report_.unsent = outcome.unsent;
            }
            if (outcome.missing) {
                take_missing(std::move(*outcome.missing));
            }
            if (outcome.media) {
                report_.media = std::move(*outcome.media);
            }
            if (outcome.size) {
                report_.size = *outcome.size;
            }
            if (outcome.joined && outcome.problem.empty()) {
                report_.applied = outcome.applied;
                // Said once, when first found: it is not sent at every sync.
                for (const auto& r : outcome.too_large) {
                    if (std::ranges::none_of(report_.too_large, [&](const sync::TooLarge& had) {
                            return had.table == r.table && had.key == r.key;
                        })) {
                        qCWarning(lc_library_sync).nospace().noquote()
                            << "A record of library " << QString::fromStdString(uid_)
                            << " is too large to sync, and stays on this computer: " << r.table.c_str() << " "
                            << r.key.c_str() << " (" << QString::fromStdString(r.title) << "), " << r.bytes
                            << " bytes; the most is " << db::k_largest_record;
                    }
                }
                report_.too_large = std::move(outcome.too_large);
                report_.kept_with_too_large = outcome.kept_with_too_large;
                // Likewise, when it is new.
                if (!outcome.snapshot_problem.empty() && outcome.snapshot_problem != report_.snapshot_problem) {
                    qCWarning(lc_library_sync).noquote()
                        << "A snapshot of library" << QString::fromStdString(uid_)
                        << "was not written:" << QString::fromStdString(outcome.snapshot_problem);
                }
                report_.snapshot_problem = std::move(outcome.snapshot_problem);
                std::vector<std::string> not_applied;
                for (auto& [why, detail] : outcome.not_applied) {
                    if (std::ranges::find(report_.not_applied, why) == report_.not_applied.end()) {
                        qCWarning(lc_library_sync).nospace().noquote()
                            << "Library " << QString::fromStdString(uid_) << ": " << QString::fromStdString(why)
                            << " (" << QString::fromStdString(detail) << ")";
                    }
                    not_applied.push_back(std::move(why));
                }
                report_.not_applied = std::move(not_applied);
                report_.not_applied_count = outcome.not_applied_count;
                // Waiting for good only once nothing more is on its way; meanwhile
                // only what has come since lets one off.
                if (quiet) {
                    report_.waiting_on = outcome.waiting_on;
                } else {
                    std::erase_if(report_.waiting_on, [&](const Report::Computer& c) {
                        return std::ranges::none_of(outcome.waiting_on, [&](const Report::Computer& w) {
                            return w.machine == c.machine;
                        });
                    });
                }
            }
        }
        // Now and then, old files go; none while apart, when nothing moves;
        // and only by the member list this sync read (``sync::MemberList``).
        const auto* members = work->members_read.now();
        if (members != nullptr && outcome.joined && outcome.problem.empty() && !outcome.apart
            && (!work->pruned.isValid() || work->pruned.elapsed() >= work->options.prune_every_ms)) {
            std::map<std::string, sync::Progress> heard;
            {
                const std::lock_guard lock(mutex_);
                heard = progress_;
            }
            try {
                work->prune(*members, heard);
                const std::lock_guard lock(mutex_);
                for (auto& [machine, p] : heard) {
                    progress_.try_emplace(machine, std::move(p));  // those first noticed now
                }
                save_progress();
            } catch (const std::exception& ex) {
                qCWarning(lc_library_sync).noquote() << "Old sync files of library" << QString::fromStdString(uid_)
                                                     << "could not be let go of:" << ex.what();
                const std::lock_guard lock(mutex_);
                report_.problem = "Old sync files could not be let go of. " + util::message_for_people(ex);
            }
        }
        give_back_memory();
        QMetaObject::invokeMethod(this, [this, outcome, quiet] {
            // Whatever the turn did to the folder (wrote, let old files go,
            // set a damaged one aside) is read before anyone is told.
            files_->refresh(this, [this, outcome, quiet] {
                follow_list(outcome.list_unreadable, outcome.problem);
                // What it left as files were still on their way is seen to once
                // none are: the end of them is told by no one.
                if (!quiet && (outcome.behind || !outcome.waiting_on.empty())) {
                    once_quiet_.start();
                }
                // Said once by ``follow_list``, not at every try.
                finish_sync(outcome.wrote, outcome.files_applied, outcome.snapshot,
                            outcome.list_unreadable ? std::string() : outcome.problem, outcome.changed);
                if (outcome.logged) {
                    emit logged();
                }
            });
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void LibrarySync::finish_sync(bool wrote, int files_applied, bool snapshot,
                              const std::string& problem, const sync::Changed& changed)
{
    syncing_ = false;
    if (std::exchange(holding_turn_, false)) {
        options_.turns->give();
    }
    if (wrote) {
        emit this->wrote();
    }
    if (!changed.empty()) {
        emit applied(changed);
    }
    emit turn_ended(problem.empty());
    if (files_applied > 0 || snapshot || !problem.empty()) {
        emit synced(files_applied, snapshot, QString::fromStdString(problem));
    }
    emit reportChanged();
    if (std::exchange(again_, false)) {
        schedule_sync();
    }
}

void LibrarySync::follow_list(bool unreadable, const std::string& problem)
{
    if (unreadable) {
        if (!std::exchange(list_unreadable_, true)) {
            qCWarning(lc_library_sync).noquote()
                << "Library" << QString::fromStdString(uid_) << "does not sync:" << QString::fromStdString(problem);
            list_retry_.setInterval(k_list_retry_first_ms);
        } else {
            list_retry_.setInterval(std::min(list_retry_.interval() * 2, k_list_retry_most_ms));
        }
        list_retry_.start();
        return;
    }
    if (std::exchange(list_unreadable_, false)) {
        list_retry_.stop();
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

void LibrarySync::copy_to(std::filesystem::path to, std::function<void(std::string)> done)
{
    ++running_;
    QMetaObject::invokeMethod(context_, [this, work = work_.get(), to = std::move(to), done = std::move(done)] {
        namespace fs = std::filesystem;
        // Made beside where it goes, and named only once whole: a copy cut
        // short is never a library, nor one that syncs.
        auto staging = to;
        staging += ".copying";
        std::error_code ec;
        fs::remove_all(staging, ec);
        std::string problem;
        try {
            if (fs::exists(to)) {
                throw std::runtime_error("Something is in the way of the copy: " + to.string());
            }
            fs::create_directories(staging);
            // Through the connection, so the copy is the library as one
            // moment had it, whatever the window writes meanwhile.
            db::exec(work->opened_db(), QStringLiteral("VACUUM INTO ?"),
                     {db::sql_text(library::database_file(staging).string())}, "copy the library");
            {
                auto copy = db::Database::open_file(library::database_file(staging));
                db::SyncBookkeeping(copy).leave_synced_library();
            }
            if (!library::link_media(work->root, staging)) {
                throw std::runtime_error("Its media files could not all be copied.");
            }
            fs::rename(staging, to);
        } catch (const std::exception& ex) {
            qCWarning(lc_library_sync).noquote() << "The library could not be copied:" << ex.what();
            problem = util::message_for_people(ex);
            fs::remove_all(staging, ec);
        }
        QMetaObject::invokeMethod(this, [this, problem = std::move(problem), done] {
            --running_;
            done(problem);
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void LibrarySync::start_over(std::string machine, std::function<void(StartedOver)> done)
{
    starting_over_ = true;
    debounce_.stop();
    once_quiet_.stop();
    ++running_;
    QMetaObject::invokeMethod(context_, [this, work = work_.get(), machine = std::move(machine),
                                         done = std::move(done)] {
        StartedOver out;
        try {
            if (!work->engine || !work->joined) {
                throw std::runtime_error("The library's database is not open.");
            }
            // The snapshot a sync goes by as the others' library.
            const auto newest = work->engine->newest_snapshot();
            if (!newest) {
                throw std::runtime_error("No snapshot of the library is here yet; it is taken once one is.");
            }
            // Whole here, before anything is written: index and parts.
            const auto index = sync::snapshot_index_from_json(
                sync::unseal(work->store.read_snapshot(*newest), "A sync snapshot").body);
            if (!std::ranges::all_of(index.parts, [&](const auto& part) { return work->store.keep_part(part.sha256); })) {
                throw std::runtime_error("The library's newest snapshot is not all here yet; it is taken once it is.");
            }
            // Moved already, and the library not taken: taken now as the id it
            // moved to, with no move again.
            const auto& from = work->me.machine;
            const auto sender = work->engine->sends_as();
            const auto list = sync::member_list(work->store, work->uid);
            if (list.now() == nullptr) {
                throw sync::StoreUnreadable(list.unreadable());
            }
            const bool resume = sender && *sender != from && sync::moved_from(*list.now(), from) == sender;
            out.moved = resume;
            out.machine = resume ? from : machine;
            // The move written once the snapshot is worked out and written,
            // before that is committed: a snapshot that cannot be taken
            // writes none. Once it is written, this computer is that id here
            // (``SyncNode::hold``), and a library not taken stays apart until
            // it is (``SyncEngine::taken_as_another``).
            const bool taken = work->engine->refresh(out.machine, *newest, [&] {
                if (!resume) {
                    const auto of_mine = index.files.find(from);
                    auto moved = work->me;
                    moved.machine = machine;
                    sync::MemberLog(work->store, moved, work->uid)
                        .move(from, of_mine != index.files.end() ? of_mine->second : 0);
                }
                if (work->options.after_move) {
                    work->options.after_move();
                }
            });
            if (!taken) {
                throw std::runtime_error("The library's newest snapshot here was damaged, and set aside; it is "
                                         "fetched again.");
            }
            out.moved = true;
            out.taken = true;
        } catch (const std::exception& ex) {
            qCWarning(lc_library_sync).noquote()
                << "The library could not be taken as the others have it:" << ex.what();
            out.problem = util::message_for_people(ex);
            // A move written, and what came after it failed (the commit, say):
            // moved all the same, as the store says, to be taken again.
            if (const auto list = sync::member_list(work->store, work->uid); list.now() != nullptr) {
                out.moved = !out.machine.empty() && sync::came_in_here(*list.now(), out.machine);
            } else {
                // Unread, it counts as not moved.
                qCWarning(lc_library_sync).noquote()
                    << "Whether this computer moved could not be read:" << QString::fromStdString(list.unreadable());
                out.moved = false;
            }
        }
        QMetaObject::invokeMethod(this, [this, out = std::move(out), done] {
            files_->refresh(this, [this, out, done] {
                --running_;
                if (!out.moved) {
                    starting_over_ = false;
                    schedule_sync();
                }
                if (out.taken) {
                    // Whatever shows the library reads all of it again.
                    sync::Changed all;
                    for (const auto table : db::record_tables_in_order()) {
                        all.add_all(table);
                    }
                    emit applied(all);
                }
                done(out);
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
        [request = std::move(request), params, uid](sync::SyncStore& store, const sync::Identity& me) {
            auto reply = admin_work(store, me, uid, request, params);
            reply["wrote"] = reply.value("ok", false);
            return reply;
        },
        std::move(done));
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
}

void LibrarySync::save_progress() const
{
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [machine, p] : progress_) {
        j[machine] = {{"applied", p.applied}, {"at", p.at}};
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
}

std::optional<std::map<std::string, std::int64_t>> LibrarySync::applied_files() const
{
    const std::lock_guard lock(mutex_);
    if (report_.apart) {
        return std::nullopt;
    }
    return report_.applied;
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
