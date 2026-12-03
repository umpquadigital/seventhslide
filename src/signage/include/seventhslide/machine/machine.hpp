#pragma once

// A signage machine, ``seventhslide --signage``: a member of the one library
// it is linked to, holding nothing of it but its member list, there to be
// sent programs and play them on its screens. This is what it is without its
// screens: its data folder, its sync, its library, its name, its PIN and its
// status. Linked to a library, it takes no invite for another until it has
// left that one.
//
// Its sync is the one every SeventhSlide runs (``link::SyncNode``), in
// signage mode: its library's member list alone, so it knows who may send it
// a program; its own entries on it (its name, where it is), and nothing else
// written to any store. It tells the members connected, on any network,
// its status (``signage_status``): what it is called, the SeventhSlide it
// runs, its hardware (displays, sound outputs, capture and DeckLink devices,
// the NDI sources it sees), what its platform cannot do, and what it plays.
//
// It plays one program at a time: the one the newest Send it was handed sent,
// once all of it is here (``SyncNode::edition_arrived``), until a newer Send
// comes, or a Stop. Any computer of its library hands it Sends, from any
// network; each is sealed by the editor that made it, and checked against
// its own member list (``Peer::stands``). An edition all here is read
// from its parts, its files laid out for it by their names in the library
// (hard links to the folder by digest), and handed to what plays it
// (``IPlayer``). What it plays is kept (``active.json``), and played again
// when it starts, before it goes on with a Send it had not done as it said
// when it ended (``EditionsIn::resume``); how it went is in its status.
//
// It keeps itself at the version its editors run (``MachineUpdater``): it
// hears which that is from each editor of its library on its network, as the
// connection opens, whatever protocol that one speaks. Update Now, how its
// updates are set and when to check for one are an editor's to say
// (``Peer::update_asked``, ``update_settings_set``, ``update_check_asked``),
// the first from its own network alone. While an
// update is installed it plays nothing; installed, the program ends, for the
// service that keeps it running to start the new one, which plays what this
// one did.
//
// Its data folder holds:
//
//   machine.json         its machine id (``library::MachineStore``)
//   sync_settings.json   its sync settings, its name among them
//   computer_key.pem     its key: who it is to every computer
//   signage.lock         one machine per data folder
//   control              where the commands find it (``link::LocalControl``)
//   held.json            the library it is linked to
//   pin.json             its PIN, locked under itself, once one is set
//   sync_heard.json      when each computer was last heard from
//   sync_addresses.json  where it last reached each computer
//   libraries/<uid>/     its library's member list (its ``sync/`` folder)
//   left/<uid>-<when>/   one it left, kept until deleted
//   editions/            the programs it was sent: their parts and files by
//                        digest (``link::EditionsIn``), and each edition's
//                        index and files laid out (``editions/<hash>/``)
//   active.json          what it plays, and who sent it when
//   signage_status.json  how far its statuses are numbered
//   updates.json         how its updates are set
//
// machine.json, sync_settings.json, computer_key.pem, held.json, pin.json and
// updates.json are never written over unread (``library::StoreFile``). It does
// not start with one of the first four that cannot be read, or is damaged. A
// PIN that cannot be read opens for none, and update settings that cannot
// install nothing by themselves. The rest is what it was sent and said, which
// its library has: written over whatever it holds.
//
// Its controls (renaming it, leaving its library, restarting) are behind its
// PIN on its own screen; where a terminal can
// reach it, ``seventhslide --signage join|status|leave`` ask it over its
// control socket.
//
// Seam: Qt Core and Network (the link, the commands' local socket).

#include "seventhslide/library/store_file.hpp"
#include "seventhslide/link/discovery.hpp"
#include "seventhslide/link/local_control.hpp"
#include "seventhslide/link/pairing.hpp"
#include "seventhslide/link/reach.hpp"
#include "seventhslide/link/sync_node.hpp"
#include "seventhslide/machine/updater.hpp"
#include "seventhslide/model/signage_machine.hpp"
#include "seventhslide/signage/edition.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/util/file_lock.hpp"

#include <QHostAddress>
#include <QObject>
#include <QThreadPool>
#include <QTimer>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::machine {

/// The name a machine's control socket is made from, where its data folder's
/// path is too long for one (``link::local_control_name``).
inline constexpr std::string_view k_control_prefix = "seventhslide-signage";
/// How often it looks at its hardware again: an NDI source or a capture
/// device comes and goes without a word.
inline constexpr int k_hardware_look_ms = 60 * 1000;
/// How often it tells how much of a program on its way has come.
inline constexpr int k_progress_ms = 1000;
/// How long after a program could not play it is tried again.
inline constexpr int k_play_again_ms = 5 * 60 * 1000;
/// The shortest PIN taken.
inline constexpr std::size_t k_shortest_pin = 4;

/// What plays the machine's programs on its screens (``Player``).
class IPlayer {
public:
    IPlayer() = default;
    virtual ~IPlayer() = default;
    IPlayer(const IPlayer&) = delete;
    IPlayer& operator=(const IPlayer&) = delete;
    IPlayer(IPlayer&&) = delete;
    IPlayer& operator=(IPlayer&&) = delete;

    /// Play ``content``, its files under the media folder ``media``, in
    /// place of what plays. Empty when it plays; else why not, in words for
    /// the editor that sent it.
    [[nodiscard]] virtual std::string play(const signage::EditionContent& content,
                                           const std::filesystem::path& media) = 0;
    /// Play nothing: its screens show black.
    virtual void stop() = 0;
};

/// The program a machine plays, as it was sent.
struct Playing {
    std::string library;
    /// The edition's hash.
    std::string edition;
    /// The program's uid, and its name.
    std::string program;
    std::string name;
    /// The computer that sent it: its machine id, and its name then.
    std::string from;
    std::string from_name;
    /// When it came: ISO 8601, UTC.
    std::string received_at;
    /// The Send it plays: its uid, and when it was made (``signage::Send``).
    std::string send;
    std::string sent_at;

    [[nodiscard]] nlohmann::json to_json() const;
    /// None for what is no such record.
    [[nodiscard]] static std::optional<Playing> from_json(const nlohmann::json& j);
    friend bool operator==(const Playing&, const Playing&) = default;
};

struct MachineOptions {
    std::filesystem::path data;
    QHostAddress listen = QHostAddress::Any;
    /// None: as its settings say, or ``link::k_usual_port``; 0 for any free one.
    std::optional<std::uint16_t> port;
    /// What it is called the first time it runs; then as its settings say
    /// (``rename``). None: this computer's name.
    std::string name;
    /// Whether to listen for the commands.
    bool control = true;
    bool discovery = true;
    link::Discovery::Options discovery_options;
    link::Reach::Options reach_options;
    /// What it has now (``HardwareWatch``); asked when it starts, when
    /// ``refresh_hardware`` says, and every ``k_hardware_look_ms``, on this
    /// thread: its screens and NDI sources, or all of it. And, when given,
    /// its devices (sound outputs, capture and DeckLink devices), asked off
    /// this thread, as a listing may take a while.
    std::function<model::MachineHardware()> hardware;
    std::function<model::MachineHardware()> devices;
    /// What its platform cannot play, as an entry's content kind names it
    /// ("web": web pages), said in its status.
    std::vector<std::string> cannot;
    /// What plays its programs; none plays nothing, and a program sent is
    /// kept as if it played.
    IPlayer* player = nullptr;
    /// How it updates itself: ``kept`` and ``busy`` are the machine's own.
    MachineUpdater::Options updates;
    /// How often it hears again what the computers connected run.
    int hear_again_ms = 30 * 1000;
    /// How often a library that could not be read is tried again.
    int hold_again_ms = 60 * 1000;
};

/// The library the machine is linked to.
struct HeldLibrary {
    std::string uid;
    /// As the invite that let it in named it.
    std::string name;
    /// When it joined: ISO 8601, UTC.
    std::string since;
};

class Machine final : public QObject {
    Q_OBJECT
public:
    /// Throws ``std::runtime_error``, in words for the person at the machine,
    /// when another machine runs with the same data folder, or the folder,
    /// the key or a port cannot be had.
    explicit Machine(MachineOptions options, QObject* parent = nullptr);
    ~Machine() override;
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;

    [[nodiscard]] const sync::Identity& identity() const noexcept { return node_->identity(); }
    [[nodiscard]] link::SyncNode& node() noexcept { return *node_; }
    [[nodiscard]] quint16 port() const { return node_->port(); }
    /// How computers reach it, "host:port" each.
    [[nodiscard]] std::vector<std::string> addresses() const { return node_->addresses(); }
    /// Its library; none before it is linked to one.
    [[nodiscard]] const std::optional<HeldLibrary>& library() const noexcept { return held_; }
    /// Its pairing, while it waits to be paired: the code it shows, and for
    /// which computer (``link::PairingHost``).
    [[nodiscard]] const link::PairingHost& pairing() const noexcept { return *pairing_; }
    [[nodiscard]] const model::MachineHardware& hardware() const noexcept { return hardware_; }
    /// What it plays; none for nothing.
    [[nodiscard]] const std::optional<Playing>& playing() const noexcept { return playing_; }
    /// Why its library is not synced, or the last edition sent did not play;
    /// empty when neither is so.
    [[nodiscard]] const std::string& problem() const noexcept { return unheld_.empty() ? problem_ : unheld_; }
    [[nodiscard]] const MachineUpdater& updater() const noexcept { return *updater_; }

    /// Join the library the invite ``code`` is for, as a signage machine;
    /// ``done`` gets the reply: its ``library``, or why not. Refused while it
    /// is linked to a library.
    void join(const std::string& code, std::function<void(nlohmann::json)> done);
    /// Leave its library: off the link, its folder moved to ``left/``. The
    /// library still lists it until an editor removes it; the reply says so
    /// (``still_listed``).
    [[nodiscard]] nlohmann::json leave();
    /// Be called ``name`` (trimmed; refused unless it is one a computer may
    /// go by, ``sync::is_computer_name``), on its library's list and to every
    /// computer. Empty when kept; else why not.
    [[nodiscard]] std::string rename(const std::string& name);

    /// Whether a PIN is set: the controls ask for it.
    [[nodiscard]] bool has_pin() const;
    /// Whether ``pin`` is the one set; any is, while none is.
    [[nodiscard]] bool check_pin(const std::string& pin) const;
    /// Make ``next`` the PIN: who asks has given the one set, if any
    /// (``MachineController``). Empty when kept; else why not.
    [[nodiscard]] std::string set_pin(const std::string& next);

    /// Look at the hardware again: its status goes to the editors when it
    /// changed.
    void refresh_hardware();
    /// Whether its library's list has it removed: it takes nothing more sent
    /// there, until it leaves and joins again.
    [[nodiscard]] bool removed() const;
    /// What it says of itself to library ``uid``'s members
    /// (``Peer::share_signage_status``); none for a library it does
    /// not belong to.
    [[nodiscard]] std::optional<nlohmann::json> signage_status(const std::string& uid) const;
    /// Everything ``seventhslide --signage status`` and its status screen
    /// show: what it is, the library it belongs to and who of it is
    /// connected, its hardware.
    [[nodiscard]] nlohmann::json status() const;

signals:
    /// Something its screens show changed: a library joined or left, a
    /// connection, its name, its hardware.
    void changed();
    /// Its command asked it to end (``seventhslide --signage quit``), and
    /// was answered: the program ends.
    void quit_asked();
    /// An update was installed: the program ends, and starts again as the
    /// new version.
    void updated();

private:
    /// Have the node hold its library, unless it does, or could not for what
    /// only a person can put right. Whether it holds it now and did not.
    bool hold_library();
    /// Keep itself at its editors' version.
    void start_updates();
    /// The key's fingerprint of ``peer``, an editor of its library on its own
    /// network; none for any other.
    [[nodiscard]] std::optional<std::string> editor_here(const link::Peer& peer) const;
    /// Have the updater count no editor that left its library.
    void keep_listed_editors();
    /// What ``peer`` runs counts, if it is such an editor.
    void hear_version(const link::Peer& peer);
    /// What went wrong is ``why`` (empty: nothing): said, if it is news.
    void set_problem(std::string why);
    /// Play again what it played when it last stopped, unless it was stopped
    /// since.
    void play_kept();
    /// What it plays when it starts is nothing.
    void forget_kept();
    /// Go on with the newest Send taken, if it has not done as it says.
    void go_on();
    /// Nothing is being made ready to play any more.
    void cancel_preparing();
    /// Wait to be paired while linked to no library: say so on the network,
    /// and let pairing connections in.
    void follow_pairing();
    /// What it has is ``now``: said, if it is news.
    void take_hardware(model::MachineHardware now);
    /// The edition ``send`` sends of ``uid`` is all here: played.
    void edition_arrived(const std::string& uid, const signage::Send& send, const signage::EditionIndex& index);
    /// Play ``next``, read from its edition (``index``): off this thread,
    /// then on it. ``done`` gets why it does not play, or nothing.
    void play(Playing next, const signage::EditionIndex& index, std::function<void(std::string)> done);
    /// Have the player play ``content``: why it does not, or nothing.
    [[nodiscard]] std::string show(const signage::EditionContent& content, const std::filesystem::path& media);
    void stop_player();
    /// It plays ``now``: kept, and its Send done.
    void now_playing(Playing now);
    /// ``send``, a Stop of ``uid``, was taken: it plays nothing.
    void stop_asked(const std::string& uid, const signage::Send& send);
    /// What member ``machine`` of ``uid`` is called on its list.
    [[nodiscard]] std::string member_name(const std::string& uid, const std::string& machine) const;
    /// Throws when the file is there and cannot be used: linked to none, it
    /// would be written over.
    void load_registry();
    void save_registry() const;
    /// What the commands ask over the control socket.
    void answer(const nlohmann::json& request, const std::function<void(nlohmann::json)>& reply);

    MachineOptions options_;
    /// Its folder's (``signage.lock``): one machine runs with it.
    util::FileLock lock_;
    library::JsonStoreFile held_file_;
    library::JsonStoreFile pin_file_;
    /// Its machine ids (``SyncNode::Options::machines``): outlives the node.
    std::unique_ptr<library::MachineStore> machines_;
    /// Outlives the node, whose status says how it stands.
    std::unique_ptr<MachineUpdater> updater_;
    std::unique_ptr<link::SyncNode> node_;
    std::unique_ptr<link::PairingHost> pairing_;
    /// How often the versions of those connected are heard again: one may
    /// turn out to be on this network, or become an editor, while connected.
    QTimer hear_again_;
    std::optional<HeldLibrary> held_;
    /// Why the node does not hold its library; empty while it does.
    std::string unheld_;
    QTimer hold_again_;
    model::MachineHardware hardware_;
    QTimer hardware_look_;
    std::unique_ptr<link::LocalControl> control_;
    std::optional<Playing> playing_;
    /// The player plays what ``playing_`` says: not while an update is
    /// installed, nor after it could not.
    bool shows_ = false;
    /// Each edition made ready to play takes a turn: one whose turn has
    /// passed by the time it is ready does not play. And the library of the
    /// one being made ready; empty for none.
    std::uint64_t turn_ = 0;
    std::string preparing_;
    /// Why the last program sent did not play; empty when it did.
    std::string problem_;
    QTimer progress_;
    QTimer play_again_;
    /// Its devices are listed here.
    QThreadPool hardware_pool_;
    /// Each edition is read and laid out here, one at a time.
    QThreadPool editions_pool_;
};

/// Ask the machine running with ``data``. Throws ``link::NobodyListening``,
/// said for the person, when none runs there, and ``std::runtime_error``
/// when it gave no answer.
[[nodiscard]] nlohmann::json ask_machine(const std::filesystem::path& data, const nlohmann::json& request,
                                         int timeout_ms = 120000);

}  // namespace seventhslide::machine
