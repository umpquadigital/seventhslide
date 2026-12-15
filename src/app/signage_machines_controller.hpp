#pragma once

// The open library's signage machines, as the Signage page lists them, and
// what each shows a program on and from (``session.signageMachines``).
//
// A machine is known to the library when it is on its member list as one,
// or has a row in ``signage_machines``; it is found when it said its status
// over a connection to this computer, on any network (``set_network``: the
// sync's ``SyncNode::found_machines``). What it has (its displays, sound outputs,
// capture and DeckLink devices, the NDI sources it saw) is what it last
// said, so its destinations and sources are set against it from any
// computer, whether or not it is reachable now.
//
// A machine's destinations are its own, set up once whatever it plays
// (``destinationEditor``, MachineDestinations), in ``signage_destinations``;
// which of a program's outputs drives each, in ``signage_routes``, and what
// the machine shows for each live source a program names, in
// ``signage_sources``, both picked as the program is sent there
// (``sendPlan``, ``send``). None of it is ever in this
// computer's own destinations (``DestinationsController``), which are the
// operator's. On a library this computer only views, nothing changes.
//
// A machine removed from the list takes its rows with it: the first computer
// that edits the library to see the removal deletes them, and the deletion
// syncs.
//
// To any machine of the library, wherever it is, an editor sends a program
// (``send``): the edition this computer makes of it as it stands here
// (EditionMaker), kept in the library as a Send (``link::SyncNode::send``),
// which every computer of the library hands on.
// It sends a Stop (``stop``). What the library last sent each machine (its
// newest Send) is listed beside what the machine says it plays
// (signage_machine_rows.hpp), and compared with what this computer would send
// it (EditionComparer): Up to date, or Changes not sent (``upToDate``).
//
// A machine updates itself from SeventhSlide's releases on GitHub, so what
// it says of that is listed too, with the version it runs. From a computer
// connected to it an editor has it check (``checkNow``), and says whether it
// updates by itself (``setUpdateAutomatic``), when (``setUpdateHours``) and
// from which release channel (``setUpdateChannel``); one on its own network
// tells it to at once (``updateNow``), which reaches even a machine too old
// to sync with this computer.
//
// Seam: Qt Core + Qt Sql through db/.

#include "edition_comparer.hpp"
#include "edition_maker.hpp"
#include "machine_destinations.hpp"
#include "signage_machine_rows.hpp"

#include <seventhslide/model/signage_machine.hpp>
#include <seventhslide/signage/edition.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/update/update_settings.hpp>

#include <QDeadlineTimer>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::app {

class OpenLibrary;

class SignageMachinesController final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The session has the signage machines: session.signageMachines")

    /// ``[{machine, name, found, heardThrough, heardAt, onList, reportedAt,
    /// app, versions, otherProtocol, update, updateAutomatic, updateHours, cannot, hardware,
    /// sent, playing, delivered, fetching, upToDate, problem}]``: each
    /// machine known, by name; ``hardware`` is ``{displays: [{key, label}],
    /// sound, capture, decklink: [{id, label}], ndi: [names]}``. ``sent``,
    /// what the library last sent it (``{send, stop, programId, program,
    /// edition, name, fromName, sentAt, mine, gone}``; null for nothing);
    /// whether that is what this computer would send it (``upToDate``: true,
    /// false, or null while not known). ``found``: connected here; else
    /// ``heardThrough`` names the computer its status last came through,
    /// ``heardAt`` when. Of one heard either way: ``playing``, what it
    /// plays (``{programId, program, edition, name, fromName, receivedAt,
    /// send}``; null for nothing), whether that is what was sent
    /// (``delivered``), how much of it is still to come (``fetching``:
    /// ``{parts, files}``, or null), the trouble it reports, how its updates
    /// stand (``update``: ``{state, version, why, from, channel, checking,
    /// checked, trouble}``, as ``machine::MachineUpdater::status``; empty for
    /// nothing heard), whether it updates by itself (``updateAutomatic``),
    /// and when it may (``updateHours``: ``{from, to}``, each HH:MM; null for
    /// at any time). ``versions``: its SeventhSlide beside
    /// this computer's: ``older``, ``newer``, ``same``, or empty for not
    /// known. ``otherProtocol``: it speaks another protocol, so ``app`` is all
    /// that is heard of it until it or this computer is updated.
    Q_PROPERTY(QVariantList all READ all NOTIFY machinesChanged)
    /// Machines may be set up here: a library is open and this computer may
    /// write it.
    Q_PROPERTY(bool editable READ editable NOTIFY machinesChanged)
    /// A machine's destinations, for the destinations table: set its
    /// ``machine``.
    Q_PROPERTY(seventhslide::app::MachineDestinations* destinationEditor READ destinationEditor CONSTANT)

public:
    using Heard = MachineHeard;
    /// What the sync says of library ``uid``: its member list, and the
    /// machines heard, by machine id.
    struct Network {
        std::function<std::optional<sync::Members>(const std::string& uid)> members;
        std::function<std::map<std::string, Heard>(const std::string& uid)> found;
        /// This computer's machine id in library ``uid``.
        std::function<std::string(const std::string& uid)> me;
        /// Where library ``uid`` keeps its media files' hashes (``sync::PieceHashes``).
        std::function<std::filesystem::path(const std::string& uid)> pieces;
        /// Send ``machine`` of ``uid`` ``edition``, of the program whose uid
        /// is ``program``, or a Stop (none) (``link::SyncNode::send``);
        /// ``done`` gets why not, or nothing.
        std::function<void(const std::string& uid, const std::string& machine, const std::string& program,
                           std::shared_ptr<const signage::Edition> edition, std::function<void(std::string)> done)>
            send;
        /// Tell ``machine`` of ``uid`` to update to ``version`` now, to check
        /// for an update, and how its updates are set (``link::SyncNode``);
        /// empty when told, else why not.
        std::function<std::string(const std::string& uid, const std::string& machine, const std::string& version)>
            update_now;
        std::function<std::string(const std::string& uid, const std::string& machine)> check_updates;
        std::function<std::string(const std::string& uid, const std::string& machine,
                                  const update::UpdateSettings& settings)>
            set_update_settings;
    };

    explicit SignageMachinesController(OpenLibrary& library, QObject* parent = nullptr);
    ~SignageMachinesController() override;
    SignageMachinesController(const SignageMachinesController&) = delete;
    SignageMachinesController& operator=(const SignageMachinesController&) = delete;
    SignageMachinesController(SignageMachinesController&&) = delete;
    SignageMachinesController& operator=(SignageMachinesController&&) = delete;

    [[nodiscard]] QVariantList all() const { return all_; }
    [[nodiscard]] bool editable() const;
    [[nodiscard]] MachineDestinations* destinationEditor() noexcept { return &destinations_; }

    /// The sync's view of the libraries; none while sync is off.
    void set_network(Network network);
    /// Read again: a library opened, the member list or a program changed, a
    /// machine was found or lost, or rows arrived by sync.
    Q_INVOKABLE void refresh();
    /// The library changed, here or by sync: what each machine plays is
    /// compared again with what this computer would send it.
    void library_changed();

    /// What sending program ``program_id`` to ``machine`` asks:
    /// ``{outputs: [{id, name}], destinations: [{id, type, name, output}],
    /// sources: [{key, kind, name, mapped}], sourceChoices}``: the output
    /// that drives each destination, as last sent (never sent there: each
    /// takes the output in its place, in order), and the live sources that
    /// want a device of the machine's own (``sources``, ``sourceChoices``).
    Q_INVOKABLE [[nodiscard]] QVariantMap sendPlan(qint64 program_id, const QString& machine);

    /// The live sources program ``program_id``'s entries name, and what
    /// ``machine`` shows for each: ``[{key, kind, name, mapped: {kind, name}
    /// or null}]``. An NDI source or a stream with none shows itself there.
    Q_INVOKABLE [[nodiscard]] QVariantList sources(qint64 program_id, const QString& machine);
    /// What ``machine`` has to show for a source: ``[{kind, name, label}]``.
    Q_INVOKABLE [[nodiscard]] QVariantList sourceChoices(const QString& machine) const;
    /// Send program ``program_id`` to ``machine``, wherever it is, to play
    /// in place of what it was sent: ``routes`` the output that drives each
    /// destination (by destination id; none, or empty, leaves it dark),
    /// ``live`` the machine's own device for each live source that wants
    /// one (by key: ``{kind, name}``), both kept for the program on the
    /// machine. Empty when it is made and sent (what came of it is told by
    /// ``machinesChanged``, and ``errorOccurred`` when it could not be);
    /// else why not.
    Q_INVOKABLE QString send(qint64 program_id, const QString& machine, const QVariantMap& routes,
                             const QVariantMap& live);
    /// Send ``machine`` a Stop: it plays nothing.
    Q_INVOKABLE QString stop(const QString& machine);
    /// Program ``uid``, whose changes were sent by themselves, was deleted
    /// here: the machines sent it last are sent a Stop.
    void stop_deleted(const QString& uid);
    /// Tell ``machine`` to update now: to the version it says it may, or,
    /// saying none, to this computer's. Empty when it is told; else why not.
    Q_INVOKABLE QString updateNow(const QString& machine);
    /// Tell ``machine`` to check for an update. Empty when it is told; else
    /// why not.
    Q_INVOKABLE QString checkNow(const QString& machine);
    /// Let ``machine`` update by itself, or not. Empty when it is told; else
    /// why not.
    Q_INVOKABLE QString setUpdateAutomatic(const QString& machine, bool on);
    /// Let ``machine`` update by itself only from ``from`` to ``to``, each
    /// HH:MM on its own clock; both empty: at any time. Empty when it is
    /// told; else why not.
    Q_INVOKABLE QString setUpdateHours(const QString& machine, const QString& from, const QString& to);
    /// Have ``machine`` take betas as well as final releases, or final
    /// releases only. Empty when it is told; else why not.
    Q_INVOKABLE QString setUpdateChannel(const QString& machine, bool beta);

signals:
    void machinesChanged();
    void errorOccurred(const QString& message);

private:
    /// A Send as its row seals it; none when that could not be read.
    struct Unsealed {
        std::string sealed;
        std::optional<signage::Send> send;
    };
    /// What a machine's updates were just told to be.
    struct ToldSettings {
        update::UpdateSettings settings;
        QDeadlineTimer until;
    };

    /// What the list is made from, of library ``uid``.
    [[nodiscard]] SignageMachineSources read_sources(db::SignageRepository& repo, const std::string& uid);
    [[nodiscard]] static Unsealed unseal(const db::SignageSendRow& row);
    /// Let go of the rows of machines removed from the list.
    void forget_removed(db::SignageRepository& repo, SignageMachineSources& sources);
    /// ``machine`` as listed; null when it is not.
    [[nodiscard]] const SignageMachineRow* row_of(const std::string& machine) const;

    /// Why nothing can be changed here now; empty when it can.
    [[nodiscard]] QString why_not_change() const;
    /// What ``machine`` is called, as listed.
    [[nodiscard]] QString name_of(const std::string& machine) const;
    /// What ``machine`` last said it has; empty when it said nothing.
    [[nodiscard]] model::MachineHardware hardware_of(const std::string& machine) const;
    /// What ``machine`` shows for source ``key`` of program ``program_id``
    /// if ``kind``/``name`` is picked (null for none) into ``data``; why not,
    /// or empty. ``named`` is ``sources``, ``choices`` ``sourceChoices``.
    [[nodiscard]] QString source_pick(const QVariantList& named, const QVariantList& choices, const QString& key,
                                      const QString& kind, const QString& name, nlohmann::json& data) const;

    /// Send ``machine`` program ``program_id`` as it is kept for it.
    QString send_now(qint64 program_id, const QString& machine);
    /// Send ``machine`` of library ``uid`` ``edition``.
    void send_made(const std::string& uid, const std::string& machine,
                   std::shared_ptr<const signage::Edition> edition);
    /// What a Send answers with: why not, said, and the list read again.
    [[nodiscard]] std::function<void(std::string)> sent();
    /// Why ``send`` and ``stop`` cannot, now; empty when they can.
    [[nodiscard]] QString why_not_send() const;
    /// Why a machine cannot be told of its updates, now; empty when it can.
    [[nodiscard]] QString why_not_tell() const;
    /// Tell ``machine`` how its updates are set: as it last said, ``change``d.
    QString set_updates(const QString& machine, const std::function<void(update::UpdateSettings&)>& change);
    /// What ``machine`` of ``uid`` last said; an empty object for nothing.
    [[nodiscard]] nlohmann::json status_of(const std::string& uid, const std::string& machine) const;

    OpenLibrary& library_;
    Network network_;
    std::vector<SignageMachineRow> rows_;
    QVariantList all_;
    bool notified_editable_ = false;
    /// The newest Sends as last read, by uid.
    std::map<std::string, Unsealed> unsealed_;
    std::map<std::string, ToldSettings> told_settings_;
    EditionMaker maker_;
    EditionComparer comparer_;
    MachineDestinations destinations_;
};

}  // namespace seventhslide::app
