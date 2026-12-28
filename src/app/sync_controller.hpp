#pragma once

// SyncController - this computer's sync, for the window. main() makes the one,
// beside the web remote, and hands it to the QML as Main.qml's ``sync``.
//
// It keeps every synced library in step, open or not, on this computer's
// sync node (``link::SyncNode``, the one ``seventhslide --server`` runs too,
// with the same settings, ``link::SyncSettings``; set here as a desktop's: a
// window's edits sent, another port when the usual one is taken and none was
// chosen): every synced library in the registry is held there.
// A library is synced when its folder holds a member list
// (``<library>/sync/members``); the registry needs no mark of its own.
//
// For the open library it also keeps its shared log for the Collaboration
// window (``log``, ``CollaborationLog``), and: has the window read again what an
// incoming sync changed (``SessionFacade::reload_after_sync``); holds syncing back while
// something is live, when the operator wants that, and for a moment after the
// last live item closes, as the next is often about to start; and opens a
// viewer's library read-only (``SessionFacade::set_read_only``).
//
// A library this computer is apart from the others in (``link::SyncNode::apart``)
// holds what they never had, which taking it as they have it leaves behind: the
// window asks (``refreshLibrary``), never while something is live (``askNow``),
// whether to keep a copy of it as it is here first, a library of its own.
// Edits made between the copy and taking the library are in neither.
//
// The Sync page's work: putting the open library online, joining one by an
// invite, and stopping syncing one; the admin work on the open library
// (invites, roles, the password, a viewer's copy of the admin key, ...) is its ``admin``'s
// (``SyncAdmin``). Each ends with ``finished(action, result)``:
// ``result.ok``, or ``result.error`` in words, and what the action gives (a
// ``recoveryCode`` to write down, a joined library's ``id``).
//
// Seam: the link (Qt Network), the registry, the session facade.

#include "collaboration_log.hpp"
#include "signage_pairing.hpp"
#include "sync_admin.hpp"

#include <seventhslide/crypto/password_box.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/link/library_sync.hpp>
#include <seventhslide/link/link.hpp>
#include <seventhslide/link/sync_node.hpp>
#include <seventhslide/sync/identity.hpp>

#include <QtQml/qqmlregistration.h>
#include <QDateTime>
#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::app {

class SessionFacade;

class SyncController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("main() creates the one sync controller")

    /// What this computer is called to the others.
    Q_PROPERTY(QString computerName READ computerName NOTIFY settingsChanged)
    /// What the others show beside it (``picture_map``): empty for its
    /// initials.
    Q_PROPERTY(QVariantMap computerPicture READ computerPicture NOTIFY settingsChanged)
    /// Whether changes from the others wait while something is live.
    Q_PROPERTY(bool pauseDuringServices READ pauseDuringServices NOTIFY settingsChanged)
    /// Whether it syncs on its own, rather than only at Sync Now.
    Q_PROPERTY(bool syncAutomatically READ syncAutomatically NOTIFY settingsChanged)
    /// How others reach this computer, as typed: said on the list of every
    /// library it syncs.
    Q_PROPERTY(QStringList reachAddresses READ reachAddresses NOTIFY settingsChanged)
    /// The port chosen for it, as for a forward on a router; 0 for none.
    Q_PROPERTY(int chosenPort READ chosenPort NOTIFY settingsChanged)
    /// A port chosen differs from the one in use until the next start.
    Q_PROPERTY(bool portPending READ portPending NOTIFY settingsChanged)
    /// Why computers outside may not reach it at its port, in words; empty for
    /// no reason.
    Q_PROPERTY(QString portProblem READ portProblem NOTIFY settingsChanged)
    /// The upload speed cap, in megabits a second as typed ("5", "0.5"); empty
    /// for none.
    Q_PROPERTY(QString uploadCap READ uploadCap NOTIFY settingsChanged)
    /// Whether the others of its libraries may be told where it is, and it
    /// where they are.
    Q_PROPERTY(bool shareAddress READ shareAddress NOTIFY settingsChanged)
    /// Work under way that the page waits for (a password being tried).
    Q_PROPERTY(bool working READ working NOTIFY workingChanged)
    /// The open library as the Sync page shows it: ``synced``, ``name``,
    /// ``role`` ("editor" / "viewer"), ``state`` and ``text`` (as for
    /// ``libraryStates``), ``sizeLimit`` (bytes, 0 for none), ``computers``
    /// (those on the list: ``key``, ``machine``, ``name``, ``role``,
    /// ``holdsAdminKey``, ``connected``, ``thisComputer``, ``lastHeard``,
    /// ``joined`` (when it joined, as its entry says; empty when it does not
    /// say), ``earlierEntry`` (its computer is on the list under a later
    /// machine id too: ``sync::Members::earlier_entry``), ``founded`` (the
    /// first computer, which founded the library rather
    /// than joining it), ``addresses`` (those it gave), ``typedAddresses``
    /// (those typed for it here), ``picture``; then a row for each invite
    /// waiting for its computer: ``key``, ``invite`` (its id), ``name``,
    /// ``role``, ``expires``, ``holdsAdminKey`` and ``addresses`` (none),
    /// ``typedAddresses`` (where it is reached out with)), ``sizeUsed``
    /// (bytes of media the size limit counts) and ``utilization`` (the two
    /// in words: "1.2 of 5.0 GB used").
    Q_PROPERTY(QVariantMap openLibrary READ openLibrary NOTIFY stateChanged)
    /// Each synced library's state by registry id: ``state`` ("starting",
    /// "uptodate", "sending", "downloading", "joining", "waiting", "paused",
    /// "apart" (apart from the others too long to combine their changes:
    /// nothing syncs until it is taken as they have it, ``refreshLibrary``;
    /// ``askApart`` while that is to be asked, and ``askNow`` while nothing
    /// is live too, nor was for a moment (``live_grace_ms``), when the window
    /// asks by itself), "refreshing" (being taken so), "blocked" (waiting on
    /// changes from a computer this one does not accept),
    /// "earlier" (shared by an earlier version, which this one does not sync
    /// with: to be put online again, or joined again),
    /// "missing" (files no connected computer has), "elsewhere" (files not here
    /// that a connected computer is itself still getting), "full" (over its size
    /// limit: files not syncing), "problem", "removed" (off the list, or
    /// never let on it: ``sync::Members::turned_away``)), ``trouble`` (shown
    /// as a warning: "problem", "earlier", "removed", "full", "missing", "blocked", and
    /// "apart" while it is to be asked),
    /// ``text`` (for the operator),
    /// ``viewOnly``, ``active`` (something under way now: a sync, a file going
    /// either way), ``arriving`` (joined here, and not all of it here yet:
    /// it cannot be opened, and the bar shows it coming), ``progress`` (how
    /// far that has come, 0 to 1, ``join_progress``; not given while it is
    /// not known), ``name`` (the
    /// library's, as the list of libraries has it), ``missing`` (how many
    /// files no computer has),
    /// ``elsewhere`` (how many are on their way to another computer),
    /// ``tooLarge`` (what is too large to sync, in words, whatever the state;
    /// the state is "problem" for it once nothing passing outranks it) and
    /// ``snapshotProblem`` (why no snapshot is written, in words, likewise,
    /// below ``tooLarge``). ``joinedAgain``, of an "earlier" one: the library
    /// that came of it is here too.
    Q_PROPERTY(QVariantMap libraryStates READ libraryStates NOTIFY stateChanged)
    /// The libraries an earlier version shared that the window is yet to tell
    /// of, by name: once ``told``, not again on this computer.
    Q_PROPERTY(QStringList notTold READ notTold NOTIFY stateChanged)
    /// The admin work on the open library.
    Q_PROPERTY(seventhslide::app::SyncAdmin* admin READ admin CONSTANT)
    /// Adding a signage machine on this network to the open library.
    Q_PROPERTY(seventhslide::app::SignagePairing* pairing READ pairing CONSTANT)
    /// The open library's shared log.
    Q_PROPERTY(seventhslide::app::CollaborationLog* log READ log CONSTANT)

public:
    struct Options {
        /// The data folder: this computer's key and the addresses it
        /// remembers live here.
        std::filesystem::path data_dir;
        /// Take connections and reach out to the other computers; off in
        /// tests that only need the page.
        bool network = true;
        /// Announce this computer on the church network and hear the
        /// others; off in tests, which keep to this computer.
        bool announce = true;
        /// How, as it does.
        link::Discovery::Options discovery;
        /// The address to take connections at: every one this computer has, or
        /// one of them (tests, which then need no network).
        QHostAddress listen = QHostAddress::Any;
        /// Where to listen unless a port was chosen (``SyncSettings::port``);
        /// another free one when it is taken.
        quint16 port = 8766;
        crypto::BoxParams box_params = crypto::k_box_params;
        /// How long stopping waits for another computer to take this one's
        /// leave from the list.
        int leave_wait_ms = 15000;
        /// How long syncing still waits after the last live item closes, so a
        /// quick change between items does not start it.
        int live_grace_ms = 15000;
        /// Sync Now, not syncing automatically: nothing having moved for this
        /// long, it has synced.
        int sync_now_quiet_ms = 3000;
        /// ... once it has looked this long for the computers not connected.
        int sync_now_reach_ms = 20000;
        /// ... and once the computers connected have fetched what this one
        /// made and said what they have, or this long has gone by since it had
        /// anything to do.
        int sync_now_answer_ms = 30000;
        /// Files arriving for the open library are told to the window this
        /// long after the first of them.
        int arrived_ms = 250;
        /// How long an edit in the window settles before it is sent
        /// (``link::LibrarySync::Options``; tests wait less).
        int edit_settle_ms = 1500;
        /// How often the libraries look for an edit in the window
        /// (``link::LibrarySync::Options``; tests look more often).
        int edit_check_ms = 1000;
    };

    SyncController(SessionFacade& facade, Options options, QObject* parent = nullptr);
    ~SyncController() override;

    [[nodiscard]] QString computerName() const;
    [[nodiscard]] QVariantMap computerPicture() const { return picture_map(settings_.picture); }
    [[nodiscard]] bool pauseDuringServices() const;
    [[nodiscard]] bool syncAutomatically() const noexcept { return node_->sync_automatically(); }
    [[nodiscard]] QStringList reachAddresses() const;
    [[nodiscard]] int chosenPort() const noexcept { return settings_.port.value_or(0); }
    [[nodiscard]] bool portPending() const noexcept;
    [[nodiscard]] QString portProblem() const;
    [[nodiscard]] QString uploadCap() const
    {
        return QString::fromStdString(link::upload_cap_text(settings_.upload_cap_kbit));
    }
    [[nodiscard]] bool shareAddress() const noexcept { return settings_.share_address; }
    [[nodiscard]] bool paused_now() const noexcept { return node_->paused(); }
    [[nodiscard]] bool working() const noexcept { return working_ > 0; }
    [[nodiscard]] QVariantMap openLibrary() const;
    [[nodiscard]] QVariantMap libraryStates() const;
    [[nodiscard]] QStringList notTold() const;
    [[nodiscard]] link::SyncNode& node() noexcept { return *node_; }
    [[nodiscard]] link::Link& link() noexcept { return node_->link(); }
    [[nodiscard]] SyncAdmin* admin() const noexcept { return admin_; }
    [[nodiscard]] SignagePairing* pairing() const noexcept { return pairing_; }
    [[nodiscard]] CollaborationLog* log() const noexcept { return log_; }

    // For ``admin``.
    /// The open library's sync; null when it is not synced.
    [[nodiscard]] link::LibrarySync* open_sync() const;
    /// What the open library is called here.
    [[nodiscard]] std::string open_name() const;
    /// Whether this computer takes connections and reaches out.
    [[nodiscard]] bool network() const noexcept { return options_.network; }
    /// Work the page waits for began (``working``); it ends with ``done``.
    void began();
    /// Work began ended: ``finished(action, reply)``.
    void done(const QString& action, const nlohmann::json& reply);

    /// Empty return = done, as for every command here that returns a string.
    Q_INVOKABLE QString setComputerName(const QString& name);
    /// This computer's picture: ``glyph`` (a glyph's name) on ``colour``
    /// ("#rrggbb"); an empty glyph for its initials.
    Q_INVOKABLE QString setComputerPicture(const QString& glyph, const QString& colour);
    /// This computer's picture from the image file at ``url``, its middle cut
    /// to a circle.
    Q_INVOKABLE QString setComputerPictureFile(const QString& url);
    Q_INVOKABLE QString setPauseDuringServices(bool pause);
    Q_INVOKABLE QString setSyncAutomatically(bool automatically);
    /// How others reach this computer: names or addresses, each with ``:port``
    /// when not the one it is set to, apart by commas or spaces; empty for none.
    Q_INVOKABLE QString setReachAddresses(const QString& addresses);
    /// The port to take connections on from the next start: empty for the usual
    /// one, with another when that is taken.
    Q_INVOKABLE QString setChosenPort(const QString& port);
    /// Hold media sent to computers not on this network to ``megabits`` a
    /// second, at once: empty for no cap.
    Q_INVOKABLE QString setUploadCap(const QString& megabits);
    /// Ask to be introduced to the others of each library, or not, at once.
    Q_INVOKABLE QString setShareAddress(bool share);
    /// Reach computer ``machine`` of the open library at ``addresses`` ("host" or
    /// "host:port" each, in turn) before those it gave, on this computer alone;
    /// none to go by its own again. For when its addresses changed and this
    /// computer did not hear, or it gave none this computer can reach.
    Q_INVOKABLE QString setComputerAddresses(const QString& machine, const QStringList& addresses);
    /// Reach out with invite ``invite`` (its id) of the open library at
    /// ``addresses``, for a computer joining that can reach no other of the
    /// library; none to wait for it to reach one. On this computer alone.
    Q_INVOKABLE QString setInviteAddresses(const QString& invite, const QStringList& addresses);
    /// ``typed`` as one more address to reach a computer at, beside ``itsOwn``
    /// (those it gave) and ``added`` (those typed for it already):
    /// ``{address}`` ("host:port"), or ``{error}`` in words.
    Q_INVOKABLE QVariantMap readAddress(const QString& typed, const QStringList& itsOwn,
                                        const QStringList& added) const;
    /// Why ``passphrase`` will not do as an admin password; empty when it will.
    Q_INVOKABLE QString passphraseProblem(const QString& passphrase) const;
    /// What an invite code is for, in words ("Join “Grace Church” as an
    /// editor"), or why it is not one: ``{text}`` or ``{error}``.
    Q_INVOKABLE QVariantMap readInvite(const QString& code) const;

    /// The window has told of ``notTold``.
    Q_INVOKABLE void told();

    // Each of these ends with ``finished`` (or returns why it cannot start).
    /// Put the open library online, ``passphrase`` its admin password;
    /// gives the ``recoveryCode``. Whatever an earlier sync left behind (one
    /// stopped, or one this build cannot read) is put aside first: it is a new
    /// synced library, under a uid of its own, which the computers that had
    /// the old one join anew.
    Q_INVOKABLE QString putOnline(const QString& passphrase);
    /// Join the library ``code`` invites to, as a new library on this
    /// computer; gives its registry ``id``. The computers the invite names
    /// are tried until one is reached (``link::Reach``). It cannot be opened
    /// before all of it is here (``arriving``), and is not opened by itself
    /// after: the operator opens it.
    Q_INVOKABLE QString joinLibrary(const QString& code);
    /// Stop syncing library ``id`` here: this computer leaves its member list
    /// (waiting a while for a computer connected now to take that), and the
    /// library stays as a plain one, under a uid of its own; ``heard`` says
    /// whether another computer took the leave, or none is to hear of one.
    Q_INVOKABLE QString stopSyncing(const QString& id);
    /// Take library ``id``, apart from the others, as they have it
    /// (``link::SyncNode::refresh``), what they never had left behind; with
    /// ``keepCopy``, a copy of it as it is here first, a library of its own
    /// named for it and the day, listed once it is whole, and the library
    /// taken only once it is. Ends with ``finished("refresh",
    /// ...)``.
    Q_INVOKABLE QString refreshLibrary(const QString& id, bool keepCopy);
    /// Sync every library now, and look for the computers not connected. Not
    /// syncing automatically, it goes on until everything has moved. While
    /// something is live it waits for that, when the operator wants it to.
    Q_INVOKABLE void syncNow();

signals:
    void settingsChanged();
    void stateChanged();
    void workingChanged();
    void finished(const QString& action, const QVariantMap& result);

private:
    struct Held;
    using NotHeld = link::SyncNode::NotHeld;
    /// A synced library not held.
    struct Unheld {
        /// Empty when nothing of it could be read to say.
        std::string uid;
        /// Why; none for a copy: another library listed here is this one, and
        /// is held or has a place in it. Which of the two is the older cannot
        /// be told, and an older copy would write numbers written before.
        std::optional<NotHeld> reason;
        /// Of one an earlier version shared: how many changes made here never
        /// synced, and whether the window has said that it is one
        /// (``notTold``), or need not (never all here, it opens nowhere).
        /// ``joined_again``: the id of the library that came of it, joined
        /// here (``joined_again_mark``).
        int unsynced = 0;
        bool told = false;
        std::string joined_again;

        [[nodiscard]] bool has_place() const noexcept
        {
            return reason && *reason != NotHeld::NoPlace && *reason != NotHeld::Earlier;
        }
        /// Whether a later look may find it otherwise.
        [[nodiscard]] bool tried_again() const noexcept { return !reason || *reason == NotHeld::Unreadable; }
    };

    /// The window lets go of this, and every library is off the link, its
    /// thread waited for.
    void end();

    [[nodiscard]] Held* held_for_id(const std::string& id) const;
    [[nodiscard]] Held* open_held() const;
    /// Tell the window what of the open library's files not here is coming.
    void follow_arrivals();
    /// Work out again how far each library joined here has come
    /// (``join_progress``), measuring what of it is here off the window's
    /// thread, a measure at a time.
    void follow_joins();
    /// Everything of ``held``'s library the connected computers have is here
    /// and taken in: joined, records in, and nothing still coming or waiting
    /// for its media (``Link::has_all_of``). A file no computer has does not
    /// hold it back.
    [[nodiscard]] bool all_here(const Held& held) const;
    /// Mark ``held`` as joined here and not all arrived, or no longer.
    void mark_arriving(Held& held, bool arriving);
    /// Mark ``held`` as its member list has this computer: only viewing it
    /// (``viewing_mark``), or not.
    void mark_viewing(Held& held);
    /// Something of ``held``'s library is under way: a sync running or due,
    /// or a file going either way over a connection.
    [[nodiscard]] bool active(const Held& held) const;
    [[nodiscard]] std::string open_id() const;
    /// Bring the libraries synced here in line with the registry, trying again
    /// those that could not be read.
    void follow_registry();
    /// Hold library ``entry``, where it is one that syncs, or keep why not.
    void hold_entry(const library::LibraryEntry& entry);
    /// Whether another library here than ``id`` is library ``uid`` and is held,
    /// or would be but for what keeps it from being (``Unheld::has_place``).
    [[nodiscard]] bool has_place_elsewhere(const std::string& uid, const std::string& id) const;
    /// Follow ``sync``, which the node holds, as registry library ``id``.
    Held& hold(const std::string& id, link::LibrarySync& sync);
    /// Stop syncing library ``id`` here; ``for_good`` (stopped, deleted, or
    /// never joined), forgetting this computer's machine id in it.
    void let_go(const std::string& id, bool for_good = false);
    /// Take the library ``id``, made here for a join that failed and not
    /// held, off the list, and delete its folder.
    void discard(const std::string& id);
    /// Whether a library held here is library ``uid``.
    [[nodiscard]] bool held_uid(const std::string& uid) const;
    /// Let go of for good, ``unheld``'s place in its library is forgotten; a
    /// copy has none of its own to forget.
    void forget(const Unheld& unheld);
    /// This computer is a viewer of library ``id``, so the library is
    /// read-only here (``SessionFacade::set_read_only_check``): by its member
    /// list, or by its mark (``viewing_mark``) when it is not held or its list
    /// cannot be read.
    [[nodiscard]] bool views_only(const std::string& id) const;
    /// Why a signage machine's invite is not joined here, in words.
    [[nodiscard]] static QString signage_invite_here();
    /// The open library changed, or its list did: read-only for a viewer,
    /// and the pause.
    void follow_open_library();
    /// Hold syncing back while something is live, and let it go on a moment
    /// after, when the operator wants that.
    void follow_live();
    void let_live_go();
    /// ``stateChanged`` soon, once, however many things changed.
    void changed();
    /// Keep ``settings``, have the node follow them (``apply``) and say so;
    /// why not, when they could not be saved.
    [[nodiscard]] QString keep_settings(link::SyncSettings settings, const std::function<void()>& apply);
    /// The log shows the open library's, with its member list as it stands.
    void follow_log();
    /// ``work`` on ``held``'s thread (``LibrarySync::run``), then ``then``
    /// here, which may let go of the library.
    void run(Held& held, std::function<nlohmann::json(sync::SyncStore&, const sync::Identity&)> work,
             std::function<void(nlohmann::json)> then);
    /// What to tell the operator about media just imported into the open
    /// library: the size limit it goes over (``MediaController::set_import_note``).
    [[nodiscard]] QString import_note(const QStringList& titles, std::int64_t bytes) const;
    /// Why library ``id`` may not be opened yet (still arriving); empty when
    /// it may (``LibraryRegistryController::set_open_check``).
    [[nodiscard]] QString why_not_open(const std::string& id) const;
    /// Stopping: wait for a computer to take this one's leave (``entries``, its last
    /// member list entries by digest, none for none), then ``finish_stop``.
    void await_leave(const std::string& id, const std::vector<std::string>& entries);
    /// Put library ``id`` aside as a plain library; ``heard``: another
    /// computer has the leave.
    void finish_stop(const std::string& id, bool heard);
    /// Library ``uid``, called ``name``, was joined here: the copy of it an
    /// earlier version shared, when one alone has that name, says so from now
    /// on, whatever either is called later.
    void note_joined_again(const std::string& uid, const std::string& name);
    /// Put aside what an earlier sync left in library ``root``, the open one,
    /// for it to start afresh; why not, when it could not be.
    [[nodiscard]] QString clear_earlier_sync(const std::filesystem::path& root);
    [[nodiscard]] QVariantMap state_of(const Held& held) const;

    SessionFacade& facade_;
    Options options_;
    /// As they are kept; the node works by them.
    link::SyncSettings settings_;
    std::unique_ptr<link::SyncNode> node_;
    /// By registry id.
    std::map<std::string, std::unique_ptr<Held>> held_;
    /// By registry id.
    std::map<std::string, Unheld> unheld_;
    /// Something was live at the last look: nothing opens by itself
    /// (``askNow``), nor until ``ask_grace_`` runs out after.
    bool live_now_ = false;
    QTimer ask_grace_;
    QTimer state_soon_;
    /// The port it asked for at its start.
    quint16 port_at_start_ = 0;
    /// Syncing is held back for what is live, or was a moment ago.
    bool live_held_ = false;
    QTimer live_grace_;
    /// The open library's files arrived since the window was last told, told
    /// together a moment after the first: they often come many at once.
    std::vector<std::string> arrived_;
    /// The open library's files on their way to another computer, last looked at.
    std::set<std::string> elsewhere_;
    QTimer arrived_soon_;
    /// Every second, while sync is on: whether what is moving has changed, or
    /// the states shown say otherwise of a library's being busy. A child of
    /// this, as "activity": a member, gone before ~QObject deletes children.
    QTimer activity_;
    /// Each library (by registry id) with something moving, as last looked
    /// at: how many media files in, and out.
    std::map<std::string, std::pair<std::size_t, std::size_t>> moving_;
    /// ``libraryStates`` and ``openLibrary``, worked out once after each
    /// change rather than at every look.
    mutable std::optional<QVariantMap> states_;
    mutable std::optional<QVariantMap> open_;
    int working_ = 0;
    SyncAdmin* admin_ = nullptr;
    SignagePairing* pairing_ = nullptr;
    CollaborationLog* log_ = nullptr;
};

}  // namespace seventhslide::app
