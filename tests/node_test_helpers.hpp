#pragma once

// A computer as the app or the server runs one, for the tests of many
// computers over real connections: a ``SyncNode`` on this computer's loopback,
// at a port of its own, in a data folder of its own, its
// libraries' stores failing as its plan says (fault_store.hpp), on a clock the
// test moves on (``FakeClock``), with the waits the tests give it.

#include <seventhslide/library/library.hpp>
#include <seventhslide/library/machine_store.hpp>
#include <seventhslide/link/library_sync.hpp>
#include <seventhslide/link/sync_node.hpp>
#include <seventhslide/sync/identity.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "fault_store.hpp"
#include "link_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::test::node_fixture {

using seventhslide::link::LibrarySync;
using seventhslide::link::SyncNode;
using seventhslide::sync::Identity;
using seventhslide::test::MemberLog;

/// How a node's libraries go, beyond what every test node shares.
struct NodeTimes {
    std::int64_t snapshot_after = 200;
    qint64 now_and_then_ms = 60LL * 60 * 1000;
    /// Its libraries' wait for anything to come before a join goes on with
    /// nothing, before ``scaled``.
    int join_wait_ms = 2000;
    /// ``Reach::Options::left_out_ms``.
    int left_out_ms = 60000;
    /// A signage machine's node: the member lists alone.
    bool signage = false;
    /// What its plan draws its chance faults from (``FaultPlan``).
    std::uint64_t fault_seed = 1;
    /// Its libraries' stores, in place of ones that fail by its plan.
    decltype(LibrarySync::Options::store) store = nullptr;
};

/// What ``run`` on a library's thread answered, waited for: none when it did
/// not answer in time.
inline std::optional<nlohmann::json> run_on(LibrarySync& lib,
                                            std::function<nlohmann::json(seventhslide::sync::SyncStore&,
                                                                         const Identity&)>
                                                work,
                                            int ms)
{
    auto reply = std::make_shared<std::optional<nlohmann::json>>();
    lib.run(std::move(work), [reply](nlohmann::json r) { *reply = std::move(r); });
    if (!seventhslide::test::wait_until([&] { return reply->has_value(); }, ms)) {
        return std::nullopt;
    }
    return *reply;
}

/// A computer running a ``SyncNode``, made again on the same data folder at
/// each ``start``: its libraries held again, each where it was.
class NodeHost {
public:
    /// ``dir`` is the computer's own folder: its data folder and libraries
    /// go in it.
    NodeHost(std::string name, std::filesystem::path dir, NodeTimes times)
        : name_(std::move(name)), dir_(std::move(dir)),
          me_{name_, name_, seventhslide::crypto::SigningKey::generate()}, machines_(dir_ / "node"), times_(times),
          faults_(std::make_shared<FaultPlan>(times.fault_seed))
    {
        seventhslide::test::ensure_qt_application();
        std::filesystem::create_directories(dir_ / "node");
        machines_.load();
        clock_.follow_real_time();
    }
    NodeHost(const NodeHost&) = delete;
    NodeHost& operator=(const NodeHost&) = delete;
    NodeHost(NodeHost&&) = delete;
    NodeHost& operator=(NodeHost&&) = delete;
    /// A held call let go first: the node waits for its threads.
    ~NodeHost()
    {
        faults_->clear();
        node_.reset();
    }

    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    /// What it says in its hello (``Peer::machine``): the same at every start.
    [[nodiscard]] const std::string& hello() const noexcept { return me_.machine; }
    [[nodiscard]] const std::filesystem::path& dir() const noexcept { return dir_; }
    [[nodiscard]] FaultPlan& faults() noexcept { return *faults_; }
    [[nodiscard]] link_fixture::FakeClock& clock() noexcept { return clock_; }
    /// How many times its libraries looked at the join wait's clock.
    [[nodiscard]] int join_looks() const { return join_looks_->load(); }
    [[nodiscard]] bool running() const noexcept { return node_ != nullptr; }
    [[nodiscard]] SyncNode& node() { return *node_; }
    /// The library ``uid`` held now; null for none.
    [[nodiscard]] LibrarySync* library(const std::string& uid) const
    {
        return node_ ? node_->library(uid) : nullptr;
    }
    /// Where library ``uid`` is kept here; none when this computer keeps it
    /// nowhere.
    [[nodiscard]] std::optional<std::filesystem::path> root(const std::string& uid) const
    {
        const auto it = roots_.find(uid);
        return it == roots_.end() ? std::nullopt : std::optional(it->second);
    }
    /// The address it says on its lists, at the port it took this start.
    [[nodiscard]] std::string address() const { return "127.0.0.1:" + std::to_string(node_->port()); }

    /// Made, on its data folder, at the port it had, and each library it
    /// keeps held: returns once each held names this start's address on its
    /// member list, or ``ms`` have passed. Whether every library was held,
    /// and named its address.
    bool start(int ms)
    {
        auto options = link_fixture::node_options(machines_, dir_ / "node", true);
        options.addresses = {"127.0.0.1"};
        options.signage = times_.signage;
        // As a computer does: one that joins as this one starts again finds it.
        options.port = port_;
        options.any_port_when_taken = true;
        options.reach_options.check_ms = 200;
        options.reach_options.first_retry_ms = 200;
        options.reach_options.longest_retry_ms = 2000;
        options.reach_options.lan_grace_ms = 0;
        options.reach_options.left_out_ms = times_.left_out_ms;
        options.reach_options.startup_wait_ms = 0;
        options.reach_options.attempt_ms = seventhslide::test::scaled(3000);
        options.library.watch_edits = true;
        options.library.edit_settle_ms = 200;
        options.library.edit_check_ms = 100;
        options.library.join_wait_ms = seventhslide::test::scaled(times_.join_wait_ms);
        options.library.clock = [looks = join_looks_, this] {
            looks->fetch_add(1);
            return clock_.now();
        };
        options.library.store = times_.store ? times_.store : faulty(faults_);
        options.library.snapshot_after = times_.snapshot_after;
        options.library.now_and_then_ms = times_.now_and_then_ms;
        node_ = std::make_unique<SyncNode>(me_, std::move(options));
        port_ = node_->port();
        clock_.use_for(node_->link());
        node_->link().set_keep_alive(seventhslide::test::scaled(1000), seventhslide::test::scaled(20000));
        node_->link().set_hold_for_media(seventhslide::test::scaled(3000));
        if (on_start) {
            on_start();
        }
        bool all = true;
        for (const auto& [uid, root] : roots_) {
            if (node_->hold(uid, root) == nullptr) {
                all = false;
            }
        }
        return all && says_address(ms);
    }
    /// Gone, as a computer switched off: its held calls let go first.
    void stop()
    {
        faults_->let_all();
        node_.reset();
    }
    /// Library ``uid``, not held now, held again where it is kept: whether it
    /// was.
    bool hold_again(const std::string& uid)
    {
        const auto at = root(uid);
        return at && node_ && node_->hold(uid, *at) != nullptr;
    }
    /// Hold ``uid`` under a machine id new to it, in ``root``: as this
    /// computer founds it. Kept there from now on.
    LibrarySync* hold_new(const std::string& uid, const std::filesystem::path& root)
    {
        roots_.insert_or_assign(uid, root);
        return node_->hold_new(uid, root);
    }
    /// Hold the library ``invite`` is for, as this computer joins it, in
    /// ``root``. Kept there from now on.
    LibrarySync* hold_joining(const seventhslide::sync::Invite& invite, const std::filesystem::path& root)
    {
        roots_.insert_or_assign(invite.library, root);
        return node_->hold_joining(invite, root);
    }
    /// Let go of ``uid`` for good (``SyncNode::forget``): its folder is left
    /// as it is, and kept nowhere from now on.
    void forget(const std::string& uid)
    {
        roots_.erase(uid);
        if (node_) {
            node_->forget(uid);
        }
    }
    /// Whether each library held names this start's address on its member
    /// list, as read through a plain store of its folder, within ``ms``.
    bool says_address(int ms)
    {
        return seventhslide::test::wait_until(
            [&] {
                for (const auto& [uid, root] : roots_) {
                    const auto* lib = node_->library(uid);
                    if (lib == nullptr) {
                        continue;
                    }
                    try {
                        seventhslide::sync::FolderStore store(seventhslide::library::sync_root(root));
                        const auto list = seventhslide::sync::read_members(store, uid);
                        const auto* self = list.find(lib->machine());
                        if (self == nullptr
                            || std::ranges::find(self->addresses, address()) == self->addresses.end()) {
                            return false;
                        }
                    } catch (const std::exception&) {
                        return false;
                    }
                }
                return true;
            },
            ms);
    }

    /// Run as the node is made, before anything is held (a test follows its
    /// signals there).
    std::function<void()> on_start;

private:
    std::string name_;
    std::filesystem::path dir_;
    Identity me_;
    seventhslide::library::MachineStore machines_;
    NodeTimes times_;
    std::shared_ptr<FaultPlan> faults_;
    link_fixture::FakeClock clock_;
    std::shared_ptr<std::atomic<int>> join_looks_ = std::make_shared<std::atomic<int>>(0);
    std::map<std::string, std::filesystem::path> roots_;
    std::unique_ptr<SyncNode> node_;
    std::uint16_t port_ = 0;
};

/// ``founder`` puts the library ``uid`` in ``root`` online as the app does: none when it did
/// not within ``ms``.
inline std::optional<MemberLog::Founded> put_online(NodeHost& founder, const std::string& uid,
                                                    const std::filesystem::path& root, int ms)
{
    auto* library = founder.hold_new(uid, root);
    if (library == nullptr) {
        return std::nullopt;
    }
    auto founded = std::make_shared<std::optional<MemberLog::Founded>>();
    const auto reply = run_on(
        *library,
        [uid, founded](seventhslide::sync::SyncStore& store, const Identity& me) {
            *founded = MemberLog(store, me, uid).found(link_fixture::k_passphrase, link_fixture::k_quick);
            return nlohmann::json{{"ok", true}, {"wrote", true}};
        },
        ms);
    return reply && reply->value("ok", false) ? *founded : std::nullopt;
}

/// What an invite and a join by it came to.
struct Joined {
    /// The joiner's library, held; null when it is not.
    LibrarySync* library = nullptr;
    /// Why not, in words; empty when it joined.
    std::string problem;
};

/// ``founder`` invites with ``admin`` as the app does (on the library's
/// thread), and ``joiner`` joins by that invite in a new library folder at
/// ``root``, as the app does: held under the machine id the invite gives it, its join entry
/// written on its library's thread, then Reach looks for the computers the
/// invite names. Each wait is ``ms`` at most. The invite is good until ``expires``.
inline Joined join_by_invite(NodeHost& founder, const std::string& uid, const seventhslide::crypto::SigningKey& admin,
                             NodeHost& joiner, const std::filesystem::path& root, int ms,
                             seventhslide::sync::Role role = seventhslide::sync::Role::Editor,
                             const std::string& expires = link_fixture::k_expires)
{
    auto* at_founder = founder.library(uid);
    if (at_founder == nullptr) {
        return {nullptr, "the founder does not hold the library"};
    }
    const auto invited = run_on(
        *at_founder,
        [uid, admin, role, expires](seventhslide::sync::SyncStore& store, const Identity& me) {
            const auto code = MemberLog(store, me, uid).invite(role, expires, admin);
            return nlohmann::json{{"ok", true}, {"wrote", true}, {"code", code}};
        },
        ms);
    if (!invited || !invited->value("ok", false)) {
        return {nullptr, "the invite failed: " + (invited ? invited->value("error", std::string()) : "no answer")};
    }
    const auto code = invited->value("code", std::string());
    auto* lib = joiner.hold_joining(seventhslide::sync::read_invite(code).invite, root);
    if (lib == nullptr) {
        joiner.forget(uid);
        return {nullptr, "the joiner could not hold the library"};
    }
    const auto joined = run_on(
        *lib,
        [uid, code](seventhslide::sync::SyncStore& store, const Identity& me) {
            MemberLog(store, me, uid).join(seventhslide::sync::read_invite(code));
            return nlohmann::json{{"ok", true}, {"wrote", true}};
        },
        ms);
    if (!joined || !joined->value("ok", false)) {
        // Not joined: let go of, as the app does.
        joiner.forget(uid);
        return {nullptr, "the join failed: " + (joined ? joined->value("error", std::string()) : "no answer")};
    }
    joiner.node().reach().check();
    return {lib, {}};
}

}  // namespace seventhslide::test::node_fixture
