#pragma once

// Adding a signage machine to the open library from this computer, on the
// machine's network (Settings › Sync › Add a Signage Machine…, Main.qml's
// ``sync.pairing``): the machines heard waiting to be paired
// (``link::Discovery::pairable``), each asked its name over a pairing
// connection of its own (``link::PairingGuest``) while the window looks
// (``look``). Picked, a machine shows a code (``show``); typed here, the
// machine checks it (once for each code it shows), and then, with the
// library's admin password, an invite for a signage machine is made and sent
// it, and it joins (``add``).
//
// Seam: the link (the node's discovery and link, the open library's admin).

#include <seventhslide/link/pairing.hpp>

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <map>
#include <memory>
#include <string>

namespace seventhslide::app {

class SyncController;

class SignagePairing final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("the sync controller makes its pairing")

    /// ``[{machine, name, address, version, showing}]``: the signage machines
    /// on this network waiting to be paired, once each said its name;
    /// ``address`` where it was heard from, ``version`` the SeventhSlide it
    /// runs; ``showing``, it shows its code now.
    Q_PROPERTY(QVariantList machines READ machines NOTIFY changed)
    /// A machine is being added (``add``, until ``ended``).
    Q_PROPERTY(bool adding READ adding NOTIFY changed)
    /// This computer's key, as the machine it pairs with shows it
    /// (``crypto::short_fingerprint``), for the operator to compare.
    Q_PROPERTY(QString key READ key CONSTANT)

public:
    explicit SignagePairing(SyncController& sync);
    ~SignagePairing() override;

    [[nodiscard]] QVariantList machines() const;
    [[nodiscard]] bool adding() const noexcept { return !adding_.empty(); }
    [[nodiscard]] QString key() const;

    /// Look for machines waiting to be paired, from now until ``stop``.
    Q_INVOKABLE void look();
    Q_INVOKABLE void stop();
    /// Have ``machine`` show its code. Empty when asked; else why not.
    Q_INVOKABLE QString show(const QString& machine);
    /// Add ``machine`` to the open library: ``code`` is what it shows,
    /// ``password`` the library's admin password. Empty when under way
    /// (``ended`` tells how it went: a wrong code is shown no more, and the
    /// machine, asked again with ``show``, shows a new one); else why not.
    Q_INVOKABLE QString add(const QString& machine, const QString& code, const QString& password);

signals:
    void changed();
    /// Adding ``name`` ended: it joined (``error`` empty), or why not. It may
    /// be tried again while it is still among ``machines``.
    void ended(const QString& name, const QString& error);
    /// ``machine`` shows no code: ``why``. It may be asked again.
    void refused(const QString& machine, const QString& why);

private:
    /// A guest for each machine heard waiting, none for those no longer.
    void follow();
    /// What machine ``fingerprint`` says it is called; empty for none here.
    [[nodiscard]] QString name_of(const std::string& fingerprint) const;
    /// Drop the guest of machine ``fingerprint``.
    void let_go(const std::string& fingerprint);
    /// The machine being added could not be: ``why``.
    void failed(const QString& why);
    /// The machine being added checked the code typed: make the invite, and
    /// send it.
    void invite();

    SyncController& sync_;
    bool looking_ = false;
    std::map<std::string, std::unique_ptr<link::PairingGuest>> guests_;
    /// The machine being added; empty for none.
    std::string adding_;
    /// The library open as it was asked for, and the admin password, until
    /// the invite is made.
    std::string library_;
    QString password_;
    /// Which ``add`` it is.
    int attempt_ = 0;
};

}  // namespace seventhslide::app
