#pragma once

// This computer's sync, whatever runs it: the app with its window on top,
// or ``seventhslide --server`` with none (docs/SERVER.md). Every SeventhSlide
// is the same kind of computer to the others; what differs is a setting
// here (``Options``), not another kind of host.
//
// The node owns the link (taking connections and reaching out), the
// announcing on the church network (``Discovery``), keeping connected to
// each library's other computers (``Reach``), and one ``LibrarySync`` per
// library it syncs, each on a thread of its own, taking turns
// (``SyncTurns``). It wires them as every computer needs: what a connection
// stores is synced soon, a media file that comes is no longer missing, what
// a member said it has applied is kept, what the engine wrote is told to
// every connection, media still missing after a sync is asked for, and this
// computer's name, its picture and the addresses typed for it are put on each
// library's member list. Paused, nothing syncs and nothing moves over any
// connection but each library's shared log, where a message posted here
// (``post_message``) goes at once, and a signage machine's editions.
//
// Whether it may sync now is asked here, once: not while its host holds it
// back (``set_paused``: something live on the window), and, when it does not
// sync automatically (``SyncSettings::sync_automatically``), only from Sync Now
// until everything has moved (``sync_now``).
//
// What its host adds: the app, which libraries (its registry) and the open
// one's window; the server, which libraries it keeps, and its commands; a
// signage machine, its status.
//
// A signage machine's node (``Options::signage``) keeps each library's member
// list alone (``LibrarySync::Options::list_only``), posts nothing, and tells
// the members connected, on any network, its status (``set_signage_status``,
// ``Peer::share_signage_status``). Any node keeps the signage machines heard
// so, while they are connected (``found_machines``); one that edits a library
// writes what a machine has (``model::SignageMachine``) to the library when it
// differs from its row (``LibrarySync::record_machine``).
//
// A library this computer is apart from the others in (``sync/housekeeping.hpp``)
// syncs no more, and its host decides (``apart``): to take the library as the
// others have it, its work kept first in a copy or not (``refresh``).
//
// An editor's node sends a signage machine of a library a program, wherever
// either is (``send``): a Send written to the library, which syncs. Every
// node that holds the library hands each machine connected to it the newest
// Send the library has for it (``LibrarySync::sends``, ``Peer::offer_send``),
// now and whenever that changes. A signage machine's node takes the newest
// Send it is offered, and keeps the editions sent in its folder by digest
// (``Options::editions``, ``EditionsIn``); it says when one is all here
// (``edition_arrived``) or a Stop came (``stop_asked``), and its host plays it.
// The changes to a program with automatic sending on, an editor's node sends by
// itself to the machines that play it (``AutoSender``).
//
// In its data folder it keeps where it last reached each computer
// (``sync_addresses.json``) and when it last heard from each
// (``sync_heard.json``, by key). It says in the log when the disk under it is
// nearly full (``disk_nearly_full``).
//
// Seam: Qt Network, the link.

#include "seventhslide/crypto/password_box.hpp"
#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/library/machine_store.hpp"
#include "seventhslide/link/auto_sender.hpp"
#include "seventhslide/link/discovery.hpp"
#include "seventhslide/link/editions_in.hpp"
#include "seventhslide/link/library_sync.hpp"
#include "seventhslide/link/link.hpp"
#include "seventhslide/link/reach.hpp"
#include "seventhslide/link/sync_settings.hpp"
#include "seventhslide/link/sync_turns.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/member_list.hpp"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QNetworkAddressEntry>
#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::link {

/// The port computers look for each other on unless told otherwise.
inline constexpr std::uint16_t k_usual_port = 8766;

/// Whether a disk with ``free`` of ``total`` bytes left is nearly full: under
/// 5%, or under 2 GB. Unknown (negative) is not.
[[nodiscard]] bool disk_nearly_full(std::int64_t free, std::int64_t total);

/// ``address`` as the member list keeps one, with ``port`` when it gives none:
/// "host:port" or "[v6 address]:port". Empty when it cannot be one.
[[nodiscard]] std::string address_with_port(const std::string& address, std::uint16_t port);

/// Whether ``entry``, one of this computer's addresses, is an IPv6 one to give the
/// others when none was typed: global (not unique local, a network's own as
/// 192.168 is, which Qt counts as global), not yet given up, and not one of those
/// a computer makes up for privacy and changes each day. Qt marks those as not for
/// DNS; its ``isTemporary`` is any address that ends, as most others do.
[[nodiscard]] bool ipv6_to_give(const QNetworkAddressEntry& entry);

/// Addresses as typed for "Routable address", by commas or spaces. When one
/// is no address ``not_an_address`` says which, and ``too_many`` when there are more
/// than a member list keeps.
struct TypedAddresses {
    std::vector<std::string> addresses;
    std::string not_an_address;
    bool too_many = false;
};
[[nodiscard]] TypedAddresses read_typed_addresses(std::string_view text);

/// Addresses typed for another computer, or for a computer invited, to reach it at
/// from here (``Reach::set_typed_addresses``, ``Reach::set_invite_addresses``):
/// each as "host:port", the usual port when none is given, once each. When one is
/// no address ``not_an_address`` says which; ``its_own`` names one the computer
/// gave itself, which it is reached at anyway; ``too_many`` when there are more
/// than ``sync::k_most_addresses``.
struct AddressesFor {
    std::vector<std::string> addresses;
    std::string not_an_address;
    std::string its_own;
    bool too_many = false;
};
[[nodiscard]] AddressesFor read_addresses_for(const std::vector<std::string>& typed,
                                              const std::vector<std::string>& its_own = {});

/// Whether every folder of library ``root``'s member list can be looked into
/// (none there counts): ``sync::FolderStore`` takes one that cannot for empty.
[[nodiscard]] bool can_list_members(const std::filesystem::path& root);

class SyncNode final : public QObject {
    Q_OBJECT
public:
    struct Options {
        /// Where this computer's machine id in each library is kept
        /// (``hold``, ``hold_new``): its host's, which outlives the node. Read
        /// and written on this thread, as the host's settings are.
        library::MachineStore& machines;
        /// Where the node keeps what is its own.
        std::filesystem::path data;
        /// Take connections, announce itself and reach out; off in tests
        /// that keep to one computer.
        bool network = true;
        QHostAddress listen = QHostAddress::Any;
        /// 0 for any free one.
        std::uint16_t port = k_usual_port;
        /// When ``port`` is taken: listen on another free one (a desktop,
        /// found on the church network wherever it listens) rather than
        /// refuse (a server, whose address the others were given).
        bool any_port_when_taken = false;
        /// How the others reach it, "host" or "host:port", as typed: said on
        /// each library's member list, for the others to reach it there and
        /// invites to name it.
        std::vector<std::string> addresses;
        /// With none typed, say this computer's addresses on its networks on
        /// the list instead: a computer always on, on a network it stays on.
        /// Never a laptop's, which would write an entry at every move.
        bool publish_found_addresses = false;
        /// Off, it syncs only when asked (``sync_now``).
        bool sync_automatically = true;
        /// The upload speed cap, in kilobits a second (``SyncSettings``); 0
        /// for none.
        std::int64_t upload_cap_kbit = 0;
        /// Ask to be introduced to the others of each library
        /// (``SyncSettings::share_address``).
        bool share_address = true;
        /// This computer's picture on each library's member list; none for
        /// none.
        sync::Picture picture;
        /// Asked to sync when it does not automatically: nothing having moved
        /// for this long, it has synced.
        int sync_now_quiet_ms = 3000;
        /// ... once it has looked this long for the computers not connected:
        /// long enough for one that answers to be reached.
        int sync_now_reach_ms = 20000;
        /// ... and once each computer connected has said it holds what this
        /// one made (``Link::others_lack_own``), or this long has gone by
        /// since this computer last had work of its own (a sync, a join, a
        /// file going or coming): one may never fetch it, and one holding
        /// this computer's change file for media from elsewhere is not waited
        /// for past this.
        int sync_now_answer_ms = 30000;
        /// Announce itself on the church network and hear the others.
        bool discovery = true;
        Discovery::Options discovery_options;
        Reach::Options reach_options;
        /// How many libraries sync at once.
        int syncs_at_once = 2;
        /// Send what is edited in each library here (a window's); a
        /// computer nobody edits on makes no changes of its own.
        bool watch_edits = false;
        /// How a new admin key is locked (tests lock quicker).
        crypto::BoxParams box_params = crypto::k_box_params;
        /// How long a library joining waits with none of its files coming
        /// (``LibrarySync::Options::join_wait_ms``; tests wait less).
        qint64 join_wait_ms = 60LL * 1000;
        /// As ``LibrarySync::Options::after_move``: tests fail a refresh there.
        std::function<void()> after_move;
        /// A signage machine's node: the member lists alone.
        bool signage = false;
        /// A signage machine's: where the editions it is sent are kept
        /// (``EditionsIn``). None are taken without one.
        std::filesystem::path editions;
        /// How long a library is quiet before its machines are sent its
        /// changes (``AutoSender``; tests wait less).
        AutoSender::Waits auto_send;
    };

    /// A signage machine heard, as it said itself last.
    struct FoundMachine {
        std::string machine;
        /// Its status (``Peer::signage_status``).
        nlohmann::json status;
        /// When it was last heard: ISO 8601, UTC.
        std::string heard;
        /// The computer that passed its status on, by name; empty when it
        /// came from the machine itself.
        std::string through;
        /// It is connected to this computer now.
        bool connected = false;
        /// It speaks another protocol, so all that is known of it is the
        /// SeventhSlide it runs (``status["app"]``), from the opening of a
        /// connection: it syncs with this computer again once both run the
        /// same.
        bool other_protocol = false;
    };

    /// Listens at once, when on the network; whether it could is
    /// ``listening``, for its host to say in its own words.
    SyncNode(sync::Identity me, Options options, QObject* parent = nullptr);
    /// Each library off the link first, then let go of, its thread waited
    /// for.
    ~SyncNode() override;
    SyncNode(const SyncNode&) = delete;
    SyncNode& operator=(const SyncNode&) = delete;

    /// This computer: its machine id, name and key, as it connects.
    [[nodiscard]] const sync::Identity& identity() const noexcept { return link_->identity(); }
    /// This computer as it writes in library ``uid``, which is held: its
    /// machine id there, with its name and key.
    [[nodiscard]] sync::Identity identity(const std::string& uid) const;
    [[nodiscard]] Link& link() noexcept { return *link_; }
    [[nodiscard]] const Link& link() const noexcept { return *link_; }
    [[nodiscard]] Reach& reach() noexcept { return *reach_; }
    [[nodiscard]] const Reach& reach() const noexcept { return *reach_; }
    /// The addresses typed here for ``computer`` (``Reach::typed_addresses``)
    /// beyond those it gives itself now: one typed when its own changed, and
    /// since given by it too, is no longer one of this computer's alone.
    [[nodiscard]] std::vector<std::string> typed_addresses(const sync::Member& computer) const;
    /// Null when it does not announce itself.
    [[nodiscard]] Discovery* discovery() noexcept { return discovery_.get(); }
    [[nodiscard]] quint16 port() const { return link_->port(); }
    /// Whether it takes connections.
    [[nodiscard]] bool listening() const { return link_->port() != 0; }
    /// How the others reach it, "host:port" each: those given, at the port it
    /// is set to when they say none (where a router forwards, whatever port it
    /// had to take today), else this computer's IPv4 addresses on its networks
    /// and its global IPv6 ones (``ipv6_to_give``; none on a computer without).
    [[nodiscard]] std::vector<std::string> addresses() const;
    /// Say ``addresses`` from now on (``Options::addresses``): none to say it
    /// takes none, unless it publishes those it finds.
    void set_addresses(std::vector<std::string> addresses);
    /// Those given that cannot be addresses, for its host to say so. They are
    /// not said; what the list has stands if none of those given can be.
    [[nodiscard]] std::vector<std::string> unusable_addresses() const;
    /// What this computer is called, from now on: to every connection, in
    /// what each library writes, and on each library's member list; as a
    /// computer may go by it (``sync::fit_computer_name``), as is the name
    /// it is made with.
    void set_computer_name(std::string name);
    /// This computer's picture, from now on, on each library's member list.
    void set_computer_picture(sync::Picture picture);
    [[nodiscard]] const sync::Picture& computer_picture() const noexcept { return options_.picture; }

    /// This computer's status as a signage machine, for each library
    /// (``PeerShared::signage_status``): told to the members connected, now
    /// and whenever ``signage_status_changed`` says.
    void set_signage_status(std::function<std::optional<nlohmann::json>(const std::string& library)> status);
    void signage_status_changed();
    /// The signage machines of ``uid`` heard, connected here or through
    /// another computer, by machine id.
    [[nodiscard]] std::map<std::string, FoundMachine> found_machines(const std::string& uid) const;

    /// Tell signage machine ``machine`` of ``uid`` to update to ``version``
    /// now, over its connection (empty: to the SeventhSlide this computer
    /// runs), or, where it speaks another protocol, to this computer's, as
    /// the next one opens. It listens to an editor on its own network alone.
    /// Why not, in words for the operator; empty when it is told.
    [[nodiscard]] std::string update_machine(const std::string& uid, const std::string& machine,
                                             const std::string& version = {});
    /// Tell ``machine`` of ``uid``, connected here, how its updates are set,
    /// and to check for one now. Why not, or empty.
    [[nodiscard]] std::string set_update_settings(const std::string& uid, const std::string& machine,
                                                  const update::UpdateSettings& settings);
    [[nodiscard]] std::string check_machine_updates(const std::string& uid, const std::string& machine);

    /// Send signage machine ``machine`` of library ``uid`` ``edition`` of the
    /// program whose uid is ``program``, wherever it is: a Send written to
    /// the library (``LibrarySync::write_send``), refused unless this
    /// computer may send and ``machine`` is a signage machine of the library.
    /// ``replaces``: only in place of that Send (``LibrarySync::NewSend``).
    /// ``done`` gets why not, in words for the operator, or nothing.
    void send(const std::string& uid, const std::string& machine, const std::string& program,
              std::shared_ptr<const signage::Edition> edition, std::function<void(std::string)> done,
              const std::string& replaces = {});
    /// Send ``machine`` a Stop: it plays nothing of ``uid``.
    void stop_signage(const std::string& uid, const std::string& machine, std::function<void(std::string)> done);
    /// The newest Send library ``uid`` has for ``machine``, as read here;
    /// null for none.
    [[nodiscard]] std::shared_ptr<const SentSend> newest_send(const std::string& uid,
                                                              const std::string& machine) const;
    /// What sends by itself; null for a signage machine's node.
    [[nodiscard]] AutoSender* auto_sender() noexcept { return auto_sender_.get(); }
    /// A signage machine's editions on their way; null for another node.
    [[nodiscard]] EditionsIn* editions() noexcept { return editions_in_.get(); }

    /// Post ``text`` to library ``uid``'s shared log, off this thread (not
    /// behind a sync), and tell every connection; ``done`` gets why it could
    /// not, or nothing. Not syncing automatically, it syncs now too.
    void post_message(const std::string& uid, std::string text, std::function<void(std::string)> done);

    /// Sync library ``uid``, whose folder is ``root``, as this computer's
    /// machine id there (``Options::machines``), which all it writes there
    /// goes under. The library is shared over the link at once, paused when
    /// the node is; one held already is let go of first. Null, the library
    /// not held, when this computer has no machine id there, or the library's
    /// folder holds no entry founding or joining it under that id (a copy
    /// from before then): it is to join again by a new invite. But for a move
    /// to a new id cut short before its entry was written (``refresh``, noted
    /// under way: ``MachineStore::start_move_in``), from an id of this
    /// computer's on the list: the move is given up, and the library held as
    /// that id, which it writes under only while it still sends as it
    /// (``sync::SyncEngine::taken_as_another``). Null too when its list names
    /// that id with another key than this computer's (nothing it wrote there
    /// would count), or cannot be read; ``not_held`` says which.
    LibrarySync* hold(const std::string& uid, const std::filesystem::path& root);
    /// Why a library was not held (``hold``).
    enum class NotHeld {
        /// This computer has no place of its own in it.
        NoPlace,
        /// This computer's key is not the one it joined with: with that key
        /// put back, it is held again.
        AnotherKey,
        /// Its list of computers, or its folder, could not be read: perhaps
        /// only for now, so its host tries again (``hold``): the app when
        /// asked, as this may hold its window up, the server by itself.
        Unreadable,
    };
    /// Why ``uid`` was not held, when ``hold`` did not.
    [[nodiscard]] std::optional<NotHeld> not_held(const std::string& uid) const
    {
        const auto it = not_held_.find(uid);
        return it != not_held_.end() ? std::optional(it->second) : std::nullopt;
    }
    /// ``hold`` ``uid`` under a machine id new to it, kept from now on: as
    /// this computer founds or joins it, so nothing it writes there takes a
    /// number it wrote under before. Null when the id could not be kept.
    LibrarySync* hold_new(const std::string& uid, const std::filesystem::path& root);
    /// What ``refresh`` did.
    struct Refreshed {
        /// The copy asked for is there, whole.
        bool copied = false;
        /// Moved to the new id, the library is held again under it
        /// (``library(uid)`` is another object), whether or not it was taken.
        bool held_again = false;
        /// Why it could not, or could not finish; empty when it did.
        std::string problem;
    };
    /// Take library ``uid``, apart from the others, as they have it, under a
    /// machine id new to it, kept from now on (``LibrarySync::start_over``);
    /// with ``copy_to``, the library as it is here is copied there first, a
    /// library of its own (``LibrarySync::copy_to``), and is taken only once
    /// it is.
    void refresh(const std::string& uid, std::optional<std::filesystem::path> copy_to,
                 std::function<void(const Refreshed&)> done);
    /// Whether ``uid`` is being taken so now (``refresh``).
    [[nodiscard]] bool refreshing(const std::string& uid) const { return refreshing_.contains(uid); }
    /// Stop syncing ``uid``: off the link, its thread waited for.
    void let_go(const std::string& uid);
    /// Let go of ``uid`` for good, no longer synced here (stopped, deleted,
    /// left): this computer's machine id there is forgotten, so neither a
    /// copy of it found later nor a join again writes under it.
    void forget(const std::string& uid);
    [[nodiscard]] LibrarySync* library(const std::string& uid) const;
    [[nodiscard]] std::vector<std::string> library_uids() const;

    /// Its host holds syncing back, or no longer does: no library syncs, and
    /// nothing moves over any connection (``Link::set_paused``).
    void set_paused(bool paused);
    /// Whether nothing syncs now, for whichever reason.
    [[nodiscard]] bool paused() const noexcept { return link_->paused(); }
    /// Whether it syncs on its own, rather than only when asked.
    [[nodiscard]] bool sync_automatically() const noexcept { return options_.sync_automatically; }
    void set_sync_automatically(bool automatically);
    /// Hold media sent to computers not on this network to ``kbit`` kilobits
    /// a second, from now on; 0 for no cap.
    void set_upload_cap(std::int64_t kbit);
    [[nodiscard]] std::int64_t upload_cap() const noexcept { return options_.upload_cap_kbit; }
    /// Ask to be introduced to the others of each library, from now on, or not.
    void set_share_address(bool share);
    [[nodiscard]] bool share_address() const noexcept { return options_.share_address; }
    /// Whether it is waiting to be asked to sync, and nothing else holds it.
    [[nodiscard]] bool waiting_for_sync_now() const noexcept
    {
        return !options_.sync_automatically && !sync_now_ && !host_paused_;
    }
    /// Sync every library now, and look for the computers not connected. Not
    /// syncing automatically, it goes on until everything has moved, with a
    /// while to reach those not connected, for as long as a library is being
    /// joined, and until the computers connected have fetched what this one
    /// made (for a while at most), then waits again; held back by its host,
    /// it does so once that ends.
    void sync_now();
    /// Whether anything is on its way: over a connection, a sync, admin work.
    [[nodiscard]] bool busy() const;
    /// When the computer with ``key`` was last connected, ISO 8601 UTC; now
    /// when it is; empty when never, as far as this one knows.
    [[nodiscard]] std::string last_heard(const crypto::PublicKey& key) const;
    /// The sync as ``seventhslide --server status`` shows it: each library's
    /// state, computers (with the addresses each gave, and those typed for it
    /// here) and invites waiting (with the addresses they are reached out
    /// with from here) (``libraries``), who is connected now
    /// (``connections``) and who was heard on the network (``neighbours``).
    [[nodiscard]] nlohmann::json status() const;

signals:
    /// Something a page showing the sync would show again changed: a
    /// connection came or went, a file came, a library synced.
    void changed();
    /// Library ``uid``'s shared log has entries it had not: one that came, a
    /// note of what a sync here sent, a message posted here.
    void log_changed(const std::string& uid);
    /// Library ``uid`` is apart from the others and not being taken as they
    /// have it (``refresh``): said after each of its syncs until it is.
    void apart(const std::string& uid);
    /// The signage machines of ``uid`` heard changed: one said a new status,
    /// or its connection closed (``found_machines``).
    void machines_changed(const std::string& uid);
    /// The newest Sends of ``uid`` changed (``newest_send``).
    void sends_changed(const std::string& uid);
    /// The edition ``send`` sends (``index``) of ``uid`` is all here: this
    /// machine plays it.
    void edition_arrived(const std::string& uid, const seventhslide::signage::Send& send,
                         const seventhslide::signage::EditionIndex& index);
    /// ``send``, offered for this machine by an editor of ``uid``, sends a
    /// program this version cannot read; it is newer than the one taken.
    void send_unreadable(const std::string& uid, const seventhslide::signage::Send& send);
    /// ``send``, a Stop, of ``uid`` was taken: this machine plays nothing.
    void stop_asked(const std::string& uid, const seventhslide::signage::Send& send);

private:
    struct Held {
        std::unique_ptr<LibrarySync> sync;
        /// The name last put on its member list for this computer: not
        /// written again, even when that failed, until the name changes.
        std::string named_as;
        /// Likewise the picture with it.
        std::optional<sync::Picture> pictured_as;
        /// Likewise the addresses.
        std::optional<std::vector<std::string>> addressed_as;
    };

    LibrarySync& hold_as(const std::string& uid, const std::filesystem::path& root, std::string machine);
    /// The refresh of ``uid`` under way ends: what to say of it, once; none
    /// when none is under way.
    std::function<void(bool, const std::string&)> end_refresh(const std::string& uid);
    void share(const std::string& uid);
    /// Put the name this computer goes by on ``uid``'s member list, when
    /// the list has another (``MemberLog::rename``), and the addresses it
    /// says (``MemberLog::set_addresses``).
    void follow_self(const std::string& uid);
    /// What it says on the member list; empty for none.
    [[nodiscard]] std::vector<std::string> published_addresses() const;
    /// Whether it may sync now: held back, or waiting to be asked.
    void follow_pause();
    /// Asked to sync, not automatically: whether everything has moved.
    void watch_sync_now();
    /// Whether a library is being joined here, its invite still good.
    [[nodiscard]] bool joining() const;
    /// Say in the log when the disk becomes nearly full, and when it no
    /// longer is.
    void watch_disk();
    void heard(const Peer& peer);
    /// ``status`` of a signage machine of ``uid`` came over ``peer``, from the
    /// machine (``direct``) or passed on: kept when it is the newest heard,
    /// passed on, and its hardware written to the library when this computer
    /// edits it.
    void machine_heard(Peer& peer, const std::string& uid, const SignageStatus& status, bool direct);
    /// ``peer`` speaks another protocol: kept, when it is a signage machine
    /// of a library held.
    void hear_other_protocol(const Peer& peer);
    /// Why this computer may not set up ``machine`` of ``uid``: it is no
    /// editor, or that is no signage machine of it; empty when it may.
    [[nodiscard]] std::string why_not_machine(const std::string& uid, const std::string& machine) const;
    /// The connection to signage machine ``machine`` of ``uid``; null for none.
    [[nodiscard]] Peer* machine_peer(const std::string& uid, const std::string& machine) const;
    /// Hand ``peer``'s machine its newest Send, and hear what it is offered
    /// of Sends.
    void follow_editions(Peer& peer);
    /// Offer ``peer``, a signage machine of ``uid`` when it is one of
    /// ``machines``, its newest Send.
    void offer_sends(Peer& peer, const std::string& uid, const std::set<std::string>& machines);
    /// Offer ``peer``'s machine its newest Send in each library it shares.
    void offer_sends(Peer& peer);
    /// What is heard of each machine of ``uid``, passed on to ``peer``.
    void pass_on_statuses(Peer& peer, const std::string& uid);
    void load_heard();
    void save_heard() const;

    Options options_;
    std::unique_ptr<Link> link_;
    std::unique_ptr<Reach> reach_;
    std::unique_ptr<Discovery> discovery_;
    std::shared_ptr<SyncTurns> turns_;
    std::map<std::string, Held> held_;
    std::map<std::string, NotHeld> not_held_;
    /// The libraries being taken as the others have them (``refresh``).
    /// What to say when each ends (``end_refresh``).
    std::map<std::string, std::function<void(bool held_again, const std::string& problem)>> refreshing_;
    /// Last heard, by key fingerprint: ISO 8601 UTC.
    std::map<std::string, std::string> heard_;
    /// The signage machines found, by library and machine id, and the
    /// connection each was heard over.
    struct Found {
        FoundMachine machine;
        /// The newest status heard, sealed (passed on to computers that
        /// connect later).
        SignageStatus status;
        /// The connection to the machine itself; null when not connected.
        const Peer* over = nullptr;
    };
    /// The machines told to update as their next connection opens, by their
    /// keys' fingerprints (``update_machine``), and the connection whose
    /// opening told each: told once, however often it connects.
    std::map<std::string, QPointer<const Peer>> tell_to_update_;
    /// This computer's own status as a signage machine, by library, as last
    /// sealed (``set_signage_status``).
    std::map<std::string, SignageStatus> told_status_;
    /// The number its next status is numbered from, at least: past any it
    /// said before it started (``k_status_filename``).
    std::int64_t status_from_ = 0;
    /// The last one kept as used.
    std::int64_t status_kept_ = 0;
    /// The number of its next status.
    [[nodiscard]] std::int64_t next_status_number();
    std::map<std::string, std::map<std::string, Found>> found_;
    std::unique_ptr<EditionsIn> editions_in_;
    std::unique_ptr<AutoSender> auto_sender_;
    /// Its host holds syncing back (``set_paused``).
    bool host_paused_ = false;
    /// Asked to sync, not automatically, and not done yet.
    bool sync_now_ = false;
    QTimer sync_now_watch_;
    QElapsedTimer sync_now_quiet_;
    /// Since when it has been free to look for computers.
    QElapsedTimer sync_now_looking_;
    /// Since this computer last had work of its own, or was held back: how
    /// long the others have been waited for (``sync_now_answer_ms``).
    QElapsedTimer sync_now_answer_;
    QTimer disk_check_;
    bool disk_full_ = false;
    /// Messages are written here, one at a time.
    QThreadPool log_pool_;
};

}  // namespace seventhslide::link
