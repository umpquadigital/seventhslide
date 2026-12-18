#include "seventhslide/link/library_store.hpp"

#include "seventhslide/link/off_thread.hpp"

#include <QLoggingCategory>
#include <QString>

#include <exception>
#include <utility>
#include <vector>

namespace seventhslide::link {
namespace {

Q_LOGGING_CATEGORY(lc_library_store, "seventhslide.sync", QtInfoMsg)

}  // namespace

const sync::Members& StoreView::members_now() const
{
    if (const auto* now = members.now()) {
        return *now;
    }
    throw sync::StoreUnreadable(members.unreadable());
}

std::int64_t StoreView::change_files() const
{
    if (!unlisted.empty()) {
        throw sync::StoreUnreadable(unlisted);
    }
    std::int64_t count = 0;
    for (const auto& [machine, numbers] : changes) {
        count += static_cast<std::int64_t>(numbers->size());
    }
    return count;
}

void LibraryStore::Core::read()
{
    std::shared_ptr<const StoreView> before;
    {
        const std::lock_guard lock(mutex);
        before = view;
    }
    auto out = std::make_shared<StoreView>();
    // Not a folder that cannot be read (that is an answer): a fault here,
    // said once, and taken as a folder that cannot be read.
    const auto fault = [&](const std::string& said_before, const char* what) {
        if (said_before != what) {
            qCWarning(lc_library_store).noquote() << "The sync folder of library" << QString::fromStdString(uid)
                                                  << "could not be read:" << what;
        }
    };
    try {
        out->members = sync::member_list(*store, uid);
    } catch (const std::exception& ex) {
        const auto last = before ? before->members : sync::MemberList();
        fault(last.unreadable(), ex.what());
        out->members = sync::MemberList::cannot_read(last, ex.what());
    }
    try {
        // Made whole before it is taken: a read cut short leaves the last one.
        StoreView listed;
        const auto list_numbers = [&](sync::Numbered kind) {
            StoreView::Numbers by_machine;
            for (const auto& machine : store->machines(kind)) {
                by_machine.emplace(machine,
                                   std::make_shared<const std::vector<std::int64_t>>(store->sequences(kind, machine)));
            }
            return by_machine;
        };
        listed.log = list_numbers(sync::Numbered::Log);
        // Every computer whose change files are here or were let go of here.
        listed.changes = list_numbers(sync::Numbered::Changes);
        for (const auto& [machine, numbers] : listed.changes) {
            if (const auto through = store->dropped_through(machine); through > 0) {
                listed.dropped.emplace(machine, through);
            }
        }
        listed.snapshots = store->snapshots();
        listed.admin_keys = store->admin_keys();
        out->log = std::move(listed.log);
        out->changes = std::move(listed.changes);
        out->dropped = std::move(listed.dropped);
        out->snapshots = std::move(listed.snapshots);
        out->admin_keys = std::move(listed.admin_keys);
    } catch (const std::exception& ex) {
        if (dynamic_cast<const sync::StoreUnreadable*>(&ex) == nullptr) {
            fault(before ? before->unlisted : std::string(), ex.what());
        }
        out->unlisted = ex.what();
        if (before) {
            out->log = before->log;
            out->changes = before->changes;
            out->dropped = before->dropped;
            out->snapshots = before->snapshots;
            out->admin_keys = before->admin_keys;
        }
    }
    const std::lock_guard lock(mutex);
    view = std::move(out);
}

LibraryStore::LibraryStore(std::string uid, std::shared_ptr<sync::SyncStore> store, QObject* parent)
    : QObject(parent), uid_(std::move(uid)), core_(std::make_shared<Core>())
{
    core_->uid = uid_;
    core_->store = std::move(store);
    core_->read();
    // One thread, and jobs of one priority: they run in the order asked, and
    // each one's reply comes back in that order.
    pool_.setMaxThreadCount(1);
}

LibraryStore::~LibraryStore()
{
    pool_.waitForDone();
    // What was put is told all the same, once this is gone: no view is
    // waited for, as the library is let go of.
    for (const auto& waiting : asked_) {
        for (auto& t : waiting->then) {
            if (t.anyway && t.context) {
                QMetaObject::invokeMethod(t.context, std::move(t.then), Qt::QueuedConnection);
            }
        }
    }
}

std::shared_ptr<const StoreView> LibraryStore::view() const
{
    const std::lock_guard lock(core_->mutex);
    return core_->view;
}

void LibraryStore::refresh(QObject* context, std::function<void()> then)
{
    read_then(context, std::move(then), false);
}

void LibraryStore::read_then(QObject* context, std::function<void()> then, bool anyway)
{
    if (waiting_ && !waiting_->begun.load()) {
        if (then) {
            waiting_->then.push_back({context, context != nullptr, anyway, std::move(then)});
        }
        return;
    }
    auto waiting = std::make_shared<Waiting>();
    if (then) {
        waiting->then.push_back({context, context != nullptr, anyway, std::move(then)});
    }
    waiting_ = waiting;
    asked_.push_back(waiting);
    ++reads_;
    run_off_thread(
        this, pool_,
        [core = core_, waiting] {
            // A refresh asked from now on reads again after this one: what was
            // written before it began is in this read.
            waiting->begun.store(true);
            // What waits is told whatever this comes to: none waits for good.
            try {
                core->read();
            } catch (...) {
                qCWarning(lc_library_store).noquote()
                    << "The sync folder of library" << QString::fromStdString(core->uid) << "could not be read";
            }
            return true;
        },
        [this, waiting](bool) {
            --reads_;
            if (waiting_ == waiting) {
                waiting_.reset();
            }
            std::erase(asked_, waiting);
            for (auto& t : waiting->then) {
                if (!t.tied || t.context) {
                    t.then();
                }
            }
        });
}

void LibraryStore::put(std::function<Taken(sync::SyncStore& store)> work, QObject* context,
                       std::function<void(const Taken&)> done)
{
    ++puts_;
    // Told on ``context``: the reply comes whether or not this store lasts.
    run_off_thread(
        context, pool_,
        [core = core_, work = std::move(work)] {
            try {
                return work(*core->store);
            } catch (const std::exception& ex) {
                return Taken{Put::Ours, ex.what()};
            } catch (...) {
                return Taken{Put::Ours, "The sync folder could not be written"};
            }
        },
        [here = QPointer(this), context, done = std::move(done)](const Taken& taken) {
            if (!here) {
                done(taken);
                return;
            }
            --here->puts_;
            // With a read waiting to begin, if one is: a burst of puts shares
            // its reads.
            here->read_then(context, [done, taken] { done(taken); }, true);
        });
}

void LibraryStore::wait_for_writes()
{
    pool_.waitForDone();
}

}  // namespace seventhslide::link
