#pragma once

// One library's sync folder, as everything off the library's own thread sees
// it: the link and its connections, the node, the window and the server. A
// worker of its own reads the folder, and publishes what it found as a view
// that never changes once made (``StoreView``): the member list, resolved, and
// the numbered files, snapshots and admin keys there; or why the folder could
// not be read. Any thread reads the view, and none of them touches a file to
// do so.
//
// What another computer sent is put in the folder through it (``put``), on
// the same worker, in turn with the reads, and told once the view holds it.
// Whoever writes to the folder otherwise (the library's thread, after each
// piece of its work; the node, posting to the shared log) asks for it to be
// read again (``refresh``), and tells anyone else of the write only once the
// view holds it. So whoever hears of a write sees it.
//
// The first read is made where the object is made, before it returns, so
// there is always a view to read. It reads names and the member list alone: what
// the change files and snapshots say of themselves (``sync::StoreLabels``) is read
// on the worker, from the next read on (``StoreView::labeled``).
//
// Seam: Qt Core (a thread pool), the sync store and member list.

#include "seventhslide/link/fetch_plan.hpp"
#include "seventhslide/link/put.hpp"
#include "seventhslide/sync/gate.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/store_labels.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <QObject>
#include <QPointer>
#include <QThreadPool>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::link {

/// What one read of a library's sync folder found.
struct StoreView {
    /// The member list as that read found it: decided by only while it can be
    /// read now (``sync::MemberList``).
    sync::MemberList members;
    /// Why the rest of the folder could not be listed, in words naming the
    /// folder; empty when it was. While it is not, the listings below are
    /// those of the last read that could list it.
    std::string unlisted;
    /// Each computer's file numbers of one kind here, lowest first.
    using Numbers = std::map<std::string, std::shared_ptr<const std::vector<std::int64_t>>>;
    /// Its shared log entries and its change files.
    Numbers log;
    Numbers changes;
    /// How far each computer's change files were let go of here, for those
    /// let go of at all.
    std::map<std::string, std::int64_t> dropped;
    /// Whether what the change files and snapshots say of themselves was read
    /// (by the member list, so not while it cannot be). Until then nothing can be
    /// said of what is here.
    bool labeled = false;
    /// The snapshots here that can be read, and how many files of each computer
    /// each holds.
    std::vector<SnapshotCounts> snapshots;
    /// How many files of each computer those that may be joined hold together.
    sync::FileCounts in_snapshots;
    /// What proves the content of the change files here (``sync::StoreLabels::stamps``).
    std::shared_ptr<const sync::Stamps> stamps = std::make_shared<const sync::Stamps>();
    /// A change file here is damaged: the library's next sync sets it aside, for it
    /// to be fetched again.
    bool damaged = false;
    /// Something of the folder could not be read just now: it is at the next read.
    bool unread = false;
    /// The fingerprints of the locked admin keys here.
    std::vector<std::string> admin_keys;

    /// The list read now. Throws ``sync::StoreUnreadable``, saying why, while
    /// it cannot be read: for work that says what it could not do.
    [[nodiscard]] const sync::Members& members_now() const;
    /// How many change files are here, of every computer. Throws
    /// ``sync::StoreUnreadable`` while the folder cannot be listed.
    [[nodiscard]] std::int64_t change_files() const;
};

class LibraryStore final : public QObject {
    Q_OBJECT
public:
    /// The store of library ``uid``, read once here before this returns.
    LibraryStore(std::string uid, std::shared_ptr<sync::SyncStore> store, QObject* parent = nullptr);
    /// Waits for the reads and puts asked of it.
    ~LibraryStore() override;
    LibraryStore(const LibraryStore&) = delete;
    LibraryStore& operator=(const LibraryStore&) = delete;

    [[nodiscard]] const std::string& uid() const noexcept { return uid_; }
    /// The newest view. Any thread; reads no file.
    [[nodiscard]] std::shared_ptr<const StoreView> view() const;
    /// How far the files here vouch for each computer's, for every gate, as the
    /// newest view has it. Any thread; it may outlive this.
    [[nodiscard]] std::shared_ptr<sync::Vouches> vouches() const;
    /// Read the folder again, on the worker; ``then``, on this object's thread
    /// while ``context`` lives, once the view holds what was in the folder
    /// when this was called (a read that fails past saying why leaves the
    /// view it found, said in the log, and still tells). A call made while
    /// another waits to begin joins it: one read for both.
    void refresh(QObject* context = nullptr, std::function<void()> then = {});
    /// Put something another computer sent in the folder, on the worker:
    /// ``work`` decides whether it is let in and writes it (``link::put``),
    /// saying what came of it; whatever it throws is ``Ours``. Then ``done``,
    /// on ``context``'s thread (which must be given) while it lives, once the
    /// view holds the folder as the put left it: with a read waiting to begin
    /// if there is one, so a burst of puts shares its reads. Told all the same
    /// if this store goes first (its library let go of), as no view is waited
    /// for then. Puts and reads run in the order asked.
    void put(std::function<Taken(sync::SyncStore& store)> work, QObject* context,
             std::function<void(const Taken&)> done);
    /// A shared log entry another computer sent.
    struct LogEntryIn {
        std::string machine;
        std::int64_t sequence = 0;
        std::shared_ptr<const std::string> text;
        /// Set to the member list it was let in by, or not.
        std::shared_ptr<sync::MemberList> by;
        /// Told what came of it.
        std::function<void(const Taken&)> done;
    };
    /// ``put`` of ``entry``, if the gate lets it in. Entries put while the worker is
    /// busy are written together, unless another ``put`` came between: after years a
    /// log has tens of thousands.
    void put_log(LogEntryIn entry, QObject* context);
    /// Whether a read or a put is waiting or under way.
    [[nodiscard]] bool busy() const noexcept { return reads_ > 0 || puts_ > 0; }
    /// Wait for every read and put asked so far to end. Their replies come
    /// once this thread goes back to its events.
    void wait_for_writes();

signals:
    /// A read of the folder just now could not tell the member list
    /// (``sync::MemberList::now``), or something else of it (``StoreView::unread``).
    /// Before those who asked for it are told.
    void not_all_read();

private:
    /// What the worker reads with: shared with each read, so none needs this
    /// object to outlive it.
    struct Core {
        std::string uid;
        std::shared_ptr<sync::SyncStore> store;
        mutable std::mutex mutex;
        std::shared_ptr<const StoreView> view;
        /// Only the worker touches it, but for its vouches.
        sync::StoreLabels labels;

        Core(std::string uid_, std::shared_ptr<sync::SyncStore> store_)
            : uid(std::move(uid_)), store(std::move(store_)), labels(*store, nullptr)
        {
        }
        /// Read the folder and publish what was found; ``labeled``, what its files
        /// say of themselves too.
        void read(bool labeled);
    };
    /// What waits for a read: told while its context lives, when it was
    /// given one. A put's (``anyway``) is told even if this store goes
    /// before the read's reply comes.
    struct Then {
        QPointer<QObject> context;
        bool tied = false;
        bool anyway = false;
        std::function<void()> then;
    };
    /// A read asked for, with what waits for it. Only this object's thread
    /// touches ``then``; the worker says when the read begins.
    struct Waiting {
        std::atomic<bool> begun = false;
        std::vector<Then> then;
    };

    /// Shared log entries that wait to be written.
    struct LogBatch {
        std::mutex mutex;
        /// The worker has them: no more come to it.
        bool begun = false;
        std::vector<LogEntryIn> entries;
        /// Of each entry, once written.
        std::vector<Taken> taken;
    };
    /// On the worker.
    static void write_log(const Core& core, LogBatch& batch);

    /// ``refresh``; ``anyway`` as ``Then``'s.
    void read_then(QObject* context, std::function<void()> then, bool anyway);

    std::string uid_;
    std::shared_ptr<Core> core_;
    std::shared_ptr<Waiting> waiting_;
    /// Null once something else was put after it.
    std::shared_ptr<LogBatch> log_;
    /// Every read asked whose reply has not come.
    std::vector<std::shared_ptr<Waiting>> asked_;
    int reads_ = 0;
    int puts_ = 0;
    /// One thread: the reads and puts run one at a time, in the order asked.
    QThreadPool pool_;
};

}  // namespace seventhslide::link
