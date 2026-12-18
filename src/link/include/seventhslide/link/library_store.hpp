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
// there is always a view to read.
//
// Seam: Qt Core (a thread pool), the sync store and member list.

#include "seventhslide/link/put.hpp"
#include "seventhslide/sync/member_list.hpp"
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
#include <string>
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
    /// Its shared log entries and its change files (its member list entries
    /// are ``members.entries()``).
    Numbers log;
    Numbers changes;
    /// How far each computer's change files were let go of here, for those
    /// let go of at all.
    std::map<std::string, std::int64_t> dropped;
    std::vector<sync::SnapshotName> snapshots;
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
    /// Whether a read or a put is waiting or under way.
    [[nodiscard]] bool busy() const noexcept { return reads_ > 0 || puts_ > 0; }
    /// Wait for every read and put asked so far to end. Their replies come
    /// once this thread goes back to its events.
    void wait_for_writes();

private:
    /// What the worker reads with: shared with each read, so none needs this
    /// object to outlive it.
    struct Core {
        std::string uid;
        std::shared_ptr<sync::SyncStore> store;
        mutable std::mutex mutex;
        std::shared_ptr<const StoreView> view;

        /// Read the folder and publish what was found.
        void read();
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

    /// ``refresh``; ``anyway`` as ``Then``'s.
    void read_then(QObject* context, std::function<void()> then, bool anyway);

    std::string uid_;
    std::shared_ptr<Core> core_;
    std::shared_ptr<Waiting> waiting_;
    /// Every read asked whose reply has not come.
    std::vector<std::shared_ptr<Waiting>> asked_;
    int reads_ = 0;
    int puts_ = 0;
    /// One thread: the reads and puts run one at a time, in the order asked.
    QThreadPool pool_;
};

}  // namespace seventhslide::link
