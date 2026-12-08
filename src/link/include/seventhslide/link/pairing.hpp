#pragma once

// Pairing a signage machine with a computer of a library on its network,
// over a pairing connection (``Link::connect_to_pair``, ``Peer::set_pairing``),
// so the computer hands it an invite without anyone typing it there. The
// numbers are core's (``signage/pairing.hpp``); the messages:
//
//   computer -> machine   pair_hello                 who it is
//   machine  -> computer  pair_name {name, app}
//   computer -> machine   pair_begin {commit}        the SHA-256 of its nonce
//   machine  -> computer  pair_nonce {commit, nonce} for that commitment, or
//                                                    pair_busy: it shows
//                                                    another computer's code,
//                                                    or showed one just now
//   computer -> machine   pair_reveal {nonce}        the machine checks it
//                                                    against the commitment,
//                                                    works out the code and
//                                                    shows it
//   computer -> machine   pair_invite {invite}       once the code typed there
//                                                    is the one it worked out
//   machine  -> computer  pair_done {ok, error}
//   either                pair_cancel
//
// Each end works the code out from both keys as TLS showed them and both
// nonces. The computer commits to its nonce before it hears the machine's,
// and takes one nonce for it, so nothing between them can choose the code;
// and the machine shows a new one only so often (``k_between_ms``), so none
// is drawn until it is the one wanted.
//
// Seam: Qt Core, the link.

#include "seventhslide/link/discovery.hpp"
#include "seventhslide/link/link.hpp"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <nlohmann/json.hpp>

#include <functional>
#include <string>

namespace seventhslide::link {

/// A signage machine's side: it answers pairing connections while it waits
/// to be paired, shows one computer's code at a time, and joins by the invite
/// that computer then sends.
class PairingHost final : public QObject {
    Q_OBJECT
public:
    /// How long a code is shown, at most.
    static constexpr int k_shown_ms = 2 * 60 * 1000;
    /// How long after one pairing began another may.
    static constexpr qint64 k_between_ms = 3000;
    /// A commitment: a SHA-256, as hex.
    static constexpr std::size_t k_commitment_size = 64;
    /// Whether the machine waits to be paired.
    using Waits = std::function<bool()>;
    /// Join by ``invite``; ``done`` gets why not, or nothing.
    using Join = std::function<void(const std::string& invite, std::function<void(std::string)> done)>;

    /// Over ``link``; ``name`` is what the machine is called now.
    PairingHost(Link& link, std::function<std::string()> name, Waits waits, Join join, QObject* parent = nullptr);

    /// The code shown, and the name of the computer it is for; empty when
    /// none is.
    [[nodiscard]] const QString& code() const noexcept { return code_; }
    [[nodiscard]] const QString& with() const noexcept { return with_name_; }

signals:
    /// A code is shown, or no longer.
    void changed();

private:
    void message(Peer* peer, const nlohmann::json& m);
    /// ``peer`` asks for a code, having committed to its nonce.
    void begin(Peer& peer, const std::string& commit);
    /// The computer's nonce, committed to: the code is worked out and shown.
    void reveal(const std::string& nonce);
    void join_by(const std::string& invite);
    /// Show no code, and forget the pairing under way.
    void end();
    /// As ``end``, the computer told.
    void cancel();

    Link& link_;
    std::function<std::string()> name_;
    Waits waits_;
    Join join_;
    /// The pairing under way: its connection, the computer's commitment, the
    /// nonce sent it, the code worked out.
    QPointer<Peer> peer_;
    std::string commit_;
    std::string nonce_;
    QString code_;
    QString with_name_;
    bool joining_ = false;
    QTimer shown_;
    /// Since the last pairing began.
    QElapsedTimer begun_;
};

/// A computer's side, for one signage machine heard waiting to be paired
/// (``Discovery::pairable``): it connects at once and asks its name; then,
/// asked, has the machine show a code, and sends the invite once the code
/// typed here is the one it worked out.
class PairingGuest final : public QObject {
    Q_OBJECT
public:
    PairingGuest(Link& link, Discovery::Pairable machine, QObject* parent = nullptr);
    ~PairingGuest() override;
    PairingGuest(const PairingGuest&) = delete;
    PairingGuest& operator=(const PairingGuest&) = delete;

    [[nodiscard]] const std::string& fingerprint() const noexcept { return machine_.fingerprint; }
    /// What the machine says it is called; empty until it says.
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    /// The SeventhSlide it runs, as it says with its name; empty until then.
    [[nodiscard]] const std::string& app() const noexcept { return app_; }
    /// Where it was heard from.
    [[nodiscard]] const QHostAddress& address() const noexcept { return machine_.address; }
    /// The code is on the machine's screen now.
    [[nodiscard]] bool showing() const noexcept { return stage_ == Stage::Shown; }

    /// Have the machine show a code; nothing while it is asked already.
    void begin();
    /// Whether ``typed`` is the code the machine shows, as worked out here.
    [[nodiscard]] bool code_is(const std::string& typed) const;
    /// Send the machine ``invite``, the code typed being the one it shows.
    void send_invite(const std::string& invite);
    /// Have the machine show its code no more.
    void cancel();

signals:
    /// The machine said what it is called.
    void named();
    /// The code is on the machine's screen.
    void shown();
    /// The machine shows no code, or did not join by the invite: ``why``, in
    /// words for the operator. It may be asked again.
    void refused(const QString& why);
    /// It ended: the machine joined by the invite (``error`` empty), or the
    /// connection went: why, in words for the operator.
    void ended(const QString& error);

private:
    /// Asked nothing; asked for a code, its own nonce committed to; or the
    /// nonce revealed, and the code worked out.
    enum class Stage { Idle, Begun, Shown };

    void message(Peer* peer, const nlohmann::json& m);
    /// The machine's nonce, for the code.
    void take_nonce(Peer& peer, const nlohmann::json& m);
    void refuse(const QString& why);
    void finish(const QString& error);

    Link& link_;
    Discovery::Pairable machine_;
    QPointer<Peer> peer_;
    std::string name_;
    std::string app_;
    Stage stage_ = Stage::Idle;
    std::string nonce_;
    std::string code_;
    bool finished_ = false;
};

}  // namespace seventhslide::link
