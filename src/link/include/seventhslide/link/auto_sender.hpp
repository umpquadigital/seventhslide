#pragma once

// Automatic sending: every computer that edits a library keeps the signage
// machines sent a program that has it on (``SignageProgram::auto_send``) up to
// date with that program, wherever they are, whether or not the library is
// open.
//
// It looks again once the library has changed here and settled: ``Waits::settle_ms``
// after an edit made here (``LibrarySync::edited``), and ``Waits::stand_in_ms``
// after a change from anywhere else (a sync turn that applied what came from
// another computer, a media file come, the newest Sends changing). So the
// computer a change is made on sends it, and the others, which get it by sync
// with its Send close behind, stand in only for one that went off before it
// sent. It waits while a sync turn is under way.
//
// For each machine whose newest Send (``SyncNode::newest_send``) is of such a
// program, it makes the edition this computer would send it
// (``LibrarySync::make_edition``) and sends it when its hash is not that
// Send's. It waits while a file the program uses has not come here yet: two
// computers, one with the file and one without, would send two editions. It
// never sends a machine another program than the one it was sent, or a Stop:
// what a machine plays is chosen by hand.
//
// It sends nothing until this computer has caught up with the library: a
// sync turn has ended with nothing more of it on its way from the computers
// that hold it (``Link::has_all_of``), or none but this one holds it. It is
// caught up no longer once no computer that holds the library is connected,
// and catches up again before it sends again. So a computer switched off, or
// away, for a week does not push its old copy before it has the others'
// changes.
//
// It sends an edition once, or not at all when it found it sent already: a
// machine sent another since (by hand, or by another computer) is not sent it
// again until the program changes here. So a computer that can never have
// what another sent (a record too large to sync) does not send over it.
// Two computers that each made an edit the other has not got send their own
// once each; once sync has brought both edits to both, each makes the same
// edition, and it is sent once more unless the newest Send is it already.
//
// Seam: Qt Core (timers).

#include "seventhslide/link/library_sync.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <map>
#include <memory>
#include <string>
#include <utility>

namespace seventhslide::link {

class SyncNode;

class AutoSender final : public QObject {
    Q_OBJECT
public:
    /// How long a library is quiet before it looks again.
    struct Waits {
        /// After an edit made here.
        int settle_ms = 3000;
        /// After a change from anywhere else: past what its Send takes to
        /// come from the computer that made it.
        int stand_in_ms = 15000;
        /// And the longest it waits for that, as change follows change.
        int longest_ms = 120000;
    };

    /// For the libraries ``node`` holds. ``node`` outlives it.
    AutoSender(SyncNode& node, Waits waits);
    ~AutoSender() override;
    AutoSender(const AutoSender&) = delete;
    AutoSender& operator=(const AutoSender&) = delete;

    /// Whether this computer has caught up with library ``uid``.
    [[nodiscard]] bool caught_up(const std::string& uid) const;

    /// Library ``lib`` is held now: follow what changes in it.
    void follow(LibrarySync& lib);
    /// Library ``uid`` is let go of.
    void forget(const std::string& uid);
    /// Something of ``uid`` changed, not by an edit here (its newest Sends, a
    /// media file come): look again once it settles.
    void changed(const std::string& uid);
    /// A connection closed: each library no computer that holds it is
    /// connected for any more is caught up no longer.
    void connections_changed();

signals:
    /// It sent edition ``hash`` of ``uid`` to ``machine``.
    void sent(const std::string& uid, const std::string& machine, const std::string& hash);
    /// It looked at what ``machine`` plays of ``uid``, and sent what it
    /// would, if anything.
    void looked(const std::string& uid, const std::string& machine);

private:
    struct Library {
        /// This computer has caught up with the library: since it started,
        /// or since a computer that holds it was last connected.
        bool caught_up = false;
        /// Edited here since it last looked.
        bool edited = false;
        /// Fires once the library has been quiet a while.
        std::unique_ptr<QTimer> settle;
        /// Since it began to wait for that.
        QElapsedTimer unsettled;
    };
    /// An edit was made to ``uid`` here: look again once it settles.
    void edited(const std::string& uid);
    /// Look at each machine of ``uid`` sent a program it is on for, and send
    /// what it lacks.
    void look(const std::string& uid);
    /// ``edition`` is that of ``program`` this computer would send
    /// ``machine``: sent, if the machine lacks it.
    void made(const std::string& uid, const std::string& machine, const std::string& program,
              const LibrarySync::MadeEdition& edition);
    /// Whether this computer sends for ``uid``: it edits it.
    [[nodiscard]] bool sends_for(const std::string& uid) const;
    /// Whether no member of ``uid`` but this computer holds it.
    [[nodiscard]] bool alone_in(const std::string& uid) const;

    SyncNode& node_;
    Waits waits_;
    std::map<std::string, Library> libraries_;
    /// The hash of the edition last sent each machine, or found sent, by
    /// library and machine.
    std::map<std::pair<std::string, std::string>, std::string> last_;
};

}  // namespace seventhslide::link
