#pragma once

// A signage machine (``Machine``) as its own screens show it
// (SignageWindow.qml): what it is called and where it is, the code it shows
// while a computer pairs with it, and the status screen: what it plays and who
// sent it, what went wrong, and how its updates stand, for anyone to see, and
// controls (renaming it, leaving its library, restarting) that wait for its
// PIN (``unlock``). With no PIN set, the first thing the status screen asks
// is one. A wrong PIN given ``k_tries`` times running holds the next try
// back a while; the controls lock again once left alone a while.
//
// Seam: Qt Core + Qt Qml. Call on the GUI thread.

#include "seventhslide/machine/machine.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QStringList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace seventhslide::machine {

class MachineController final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The signage machine is made by the program")

    Q_PROPERTY(QString name READ name NOTIFY changed)
    /// Where it is on its networks, for a person to find it by (over SSH, to
    /// join it to a library with an invite): its IPv4 addresses, without the
    /// port it syncs on; its IPv6 ones only when it has none.
    Q_PROPERTY(QStringList hosts READ hosts NOTIFY changed)
    /// It belongs to a library: it plays, rather than wait to be paired.
    Q_PROPERTY(bool joined READ joined NOTIFY changed)
    /// ``{uid, name, removed, connected}``: its library, whether that has
    /// removed this machine from its list, and the names of its computers
    /// connected now; empty before it is linked to one.
    Q_PROPERTY(QVariantMap library READ library NOTIFY changed)
    Q_PROPERTY(bool hasPin READ hasPin NOTIFY lockChanged)
    /// The PIN was given: the controls work until ``lock``.
    Q_PROPERTY(bool unlocked READ unlocked NOTIFY lockChanged)
    /// What it plays: ``{name, fromName, receivedAt}``; empty for nothing.
    Q_PROPERTY(QVariantMap playing READ playing NOTIFY changed)
    /// What went wrong with what was sent it last, in words; empty for nothing.
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
    /// The SeventhSlide it runs, and how its updates stand, in words.
    Q_PROPERTY(QString app READ app CONSTANT)
    Q_PROPERTY(QString update READ update NOTIFY changed)
    /// The version being installed now: it plays nothing meanwhile, and starts
    /// again as that one. Empty for none.
    Q_PROPERTY(QString installing READ installing NOTIFY changed)
    /// The code it shows while a computer pairs with it, and that computer's
    /// key (``link::PairingHost::key``); empty when none does. Its name once
    /// it typed the code; empty until then.
    Q_PROPERTY(QString pairingCode READ pairingCode NOTIFY changed)
    Q_PROPERTY(QString pairingKey READ pairingKey NOTIFY changed)
    Q_PROPERTY(QString pairingWith READ pairingWith NOTIFY changed)

public:
    /// Wrong PINs in a row before the next try waits ``k_hold_ms``.
    static constexpr int k_tries = 5;
    static constexpr int k_hold_ms = 30 * 1000;
    /// How long unlocked controls stay unlocked with nothing done.
    static constexpr int k_relock_ms = 5 * 60 * 1000;

    explicit MachineController(Machine& machine, QObject* parent = nullptr);

    [[nodiscard]] QString name() const;
    [[nodiscard]] QStringList hosts() const;
    [[nodiscard]] bool joined() const;
    [[nodiscard]] QVariantMap library() const;
    [[nodiscard]] bool hasPin() const;
    [[nodiscard]] bool unlocked() const noexcept { return unlocked_; }
    [[nodiscard]] QVariantMap playing() const;
    [[nodiscard]] QString problem() const;
    [[nodiscard]] QString app() const;
    [[nodiscard]] QString update() const;
    [[nodiscard]] QString installing() const;
    [[nodiscard]] QString pairingCode() const { return machine_.pairing().code(); }
    [[nodiscard]] QString pairingKey() const { return machine_.pairing().key(); }
    [[nodiscard]] QString pairingWith() const { return machine_.pairing().with(); }
    /// Restart was asked for: the program starts again once it has ended
    /// (``run``), and with it let go of its data folder.
    [[nodiscard]] bool restart_asked() const noexcept { return restart_asked_; }

    /// Unlock the controls with ``pin``: empty when it is the machine's;
    /// else why not.
    Q_INVOKABLE QString unlock(const QString& pin);
    Q_INVOKABLE void lock();
    /// Make ``next`` the PIN (unlocked, or while none is set). Empty when
    /// kept; else why not.
    Q_INVOKABLE QString setPin(const QString& next);
    /// Unlocked: empty when done; else why not.
    Q_INVOKABLE QString rename(const QString& name);
    Q_INVOKABLE QString leave();
    /// Start the program again, as it was started: it ends now, and starts
    /// again once it has (``restart_asked``).
    Q_INVOKABLE QString restart();

signals:
    void changed();
    void lockChanged();

private:
    /// Why the controls wait; empty when they do not. Asked by each control,
    /// it keeps them unlocked a while longer.
    [[nodiscard]] QString locked_why();
    void set_unlocked(bool unlocked);

    Machine& machine_;
    bool unlocked_ = false;
    bool restart_asked_ = false;
    /// Wrong PINs in a row, and since the last of them.
    int wrong_ = 0;
    QElapsedTimer last_wrong_;
    QTimer relock_;
};

}  // namespace seventhslide::machine
