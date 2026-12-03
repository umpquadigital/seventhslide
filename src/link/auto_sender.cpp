// Automatic sending (see the header).

#include "seventhslide/link/auto_sender.hpp"

#include "seventhslide/link/sync_node.hpp"
#include "seventhslide/sync/member_list.hpp"

#include <QLoggingCategory>
#include <QPointer>

#include <algorithm>
#include <exception>

namespace seventhslide::link {
namespace {

Q_LOGGING_CATEGORY(lc_auto_send, "seventhslide.sync", QtInfoMsg)

}  // namespace

AutoSender::AutoSender(SyncNode& node, Waits waits) : node_(node), waits_(waits) {}

AutoSender::~AutoSender() = default;

bool AutoSender::caught_up(const std::string& uid) const
{
    const auto it = libraries_.find(uid);
    return it != libraries_.end() && it->second.caught_up;
}

void AutoSender::follow(LibrarySync& lib)
{
    const auto uid = lib.uid();
    auto& state = libraries_[uid];
    state.settle = std::make_unique<QTimer>();
    state.settle->setSingleShot(true);
    connect(state.settle.get(), &QTimer::timeout, this, [this, uid] { look(uid); });
    connect(&lib, &LibrarySync::turn_ended, this, [this, uid](bool ok) {
        const auto it = libraries_.find(uid);
        if (it == libraries_.end()) {
            return;
        }
        // Caught up: a turn ended with nothing more on its way from the
        // computers that hold it, or none but this one does.
        if (!it->second.caught_up && ok && (node_.link().caught_up(uid) || alone_in(uid))) {
            it->second.caught_up = true;
            changed(uid);
        }
    });
    connect(&lib, &LibrarySync::synced, this, [this, uid](int, bool, const QString&) { changed(uid); });
    connect(&lib, &LibrarySync::edited, this, [this, uid] { edited(uid); });
}

void AutoSender::forget(const std::string& uid)
{
    libraries_.erase(uid);
    std::erase_if(last_, [&](const auto& entry) { return entry.first.first == uid; });
}

void AutoSender::changed(const std::string& uid)
{
    const auto it = libraries_.find(uid);
    if (it == libraries_.end() || !it->second.settle) {
        return;
    }
    auto& state = it->second;
    if (!state.settle->isActive()) {
        state.unsettled.start();
    } else if (state.unsettled.hasExpired(waits_.longest_ms)) {
        return;  // it never settles (many files come, one by one): looked at all the same
    }
    // From now: it settles first.
    state.settle->start(state.edited ? waits_.settle_ms : waits_.stand_in_ms);
}

void AutoSender::edited(const std::string& uid)
{
    if (const auto it = libraries_.find(uid); it != libraries_.end()) {
        it->second.edited = true;
        changed(uid);
    }
}

void AutoSender::connections_changed()
{
    for (auto& [uid, state] : libraries_) {
        if (!state.caught_up) {
            continue;
        }
        const bool holder = std::ranges::any_of(node_.link().peers(), [&](const Peer* peer) {
            return peer->ready() && !peer->is_closed() && peer->holds_both(uid);
        });
        if (!holder && !alone_in(uid)) {
            state.caught_up = false;
        }
    }
}

bool AutoSender::sends_for(const std::string& uid) const
{
    auto* lib = node_.library(uid);
    if (lib == nullptr) {
        return false;
    }
    const auto list = lib->members();
    const auto* me = list ? list->find(lib->machine()) : nullptr;
    return me != nullptr && !me->removed && sync::may_send_to_signage(me->role);
}

bool AutoSender::alone_in(const std::string& uid) const
{
    auto* lib = node_.library(uid);
    if (lib == nullptr) {
        return false;
    }
    const auto list = lib->members();
    return list && std::ranges::none_of(list->members, [&](const auto& entry) {
        const auto& m = entry.second;
        return m.machine != lib->machine() && !m.removed && sync::holds_library(m.role);
    });
}

void AutoSender::look(const std::string& uid)
{
    const auto state = libraries_.find(uid);
    auto* lib = node_.library(uid);
    if (state == libraries_.end() || lib == nullptr || !state->second.caught_up || !sends_for(uid)) {
        return;
    }
    if (lib->busy()) {
        changed(uid);  // once the turn is over
        return;
    }
    state->second.edited = false;
    lib->read_auto_send([self = QPointer(this), uid](const std::set<std::string>& on) {
        auto* now = self ? self->node_.library(uid) : nullptr;
        if (now == nullptr) {
            return;
        }
        for (const auto& [machine, sent] : now->sends()) {
            // Sent nothing, or a Stop: it is let be.
            const auto& send = sent->send.send;
            if (send.stop() || !on.contains(send.program)) {
                continue;
            }
            now->make_edition(send.program, machine,
                              [self, uid, machine = machine, program = send.program](
                                  const LibrarySync::MadeEdition& made) {
                                  if (self) {
                                      self->made(uid, machine, program, made);
                                  }
                              });
        }
    });
}

void AutoSender::made(const std::string& uid, const std::string& machine, const std::string& program,
                      const LibrarySync::MadeEdition& edition)
{
    const struct Looked {
        AutoSender& self;
        const std::string& uid;
        const std::string& machine;
        ~Looked() { emit self.looked(uid, machine); }
    } looked{*this, uid, machine};
    // As it is now: its newest Send still of that program.
    const auto newest = node_.newest_send(uid, machine);
    if (!newest || newest->send.send.program != program) {
        return;
    }
    auto& last = last_[{uid, machine}];
    if (!edition.edition) {
        if (!edition.problem.empty()) {
            qCWarning(lc_auto_send).noquote() << "A signage machine's program could not be made to send:"
                                              << QString::fromStdString(edition.problem);
        }
        return;  // gone, or not made
    }
    // A file it uses has not come here yet: once it has (``changed``).
    if (!edition.edition->missing.empty()) {
        return;
    }
    const auto& hash = edition.edition->hash;
    // Sent it already, here or by another computer: only a change sends again.
    if (hash == last) {
        return;
    }
    if (hash == newest->send.send.edition) {
        last = hash;
        return;
    }
    // In place of the one looked at alone: a Stop, or another program, sent
    // meanwhile stands.
    node_.send(
        uid, machine, program, edition.edition,
        [self = QPointer(this), uid, machine, hash](const std::string& problem) {
            if (!self) {
                return;
            }
            if (!problem.empty()) {
                qCWarning(lc_auto_send).noquote() << "A program could not be sent:" << QString::fromStdString(problem);
                self->changed(uid);  // looked at again, as it is then
                return;
            }
            self->last_[{uid, machine}] = hash;
            emit self->sent(uid, machine, hash);
        },
        newest->send.send.uid);
}

}  // namespace seventhslide::link
