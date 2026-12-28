#pragma once

// A signage machine (``Machine``) as its own screen shows it
// (SignageWindow.qml): nothing here changes it.
//
// Call on the GUI thread.

#include "seventhslide/machine/machine.hpp"

#include <QObject>
#include <QString>
#include <QStringList>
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
    /// It is linked to a library (``Machine::linked``), so waits for no
    /// pairing.
    Q_PROPERTY(bool joined READ joined NOTIFY changed)
    /// It has a program to play.
    Q_PROPERTY(bool playing READ playing NOTIFY changed)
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
    explicit MachineController(Machine& machine);

    [[nodiscard]] QString name() const;
    [[nodiscard]] QStringList hosts() const;
    [[nodiscard]] bool joined() const;
    [[nodiscard]] bool playing() const;
    [[nodiscard]] QString installing() const;
    [[nodiscard]] QString pairingCode() const { return machine_.pairing().code(); }
    [[nodiscard]] QString pairingKey() const { return machine_.pairing().key(); }
    [[nodiscard]] QString pairingWith() const { return machine_.pairing().with(); }

signals:
    void changed();

private:
    Machine& machine_;
};

}  // namespace seventhslide::machine
