#pragma once

// Pairing a signage machine with a computer of a library on its network,
// over a pairing connection (``Link::connect_to_pair``, ``Peer::set_pairing``),
// so the computer hands it an invite without anyone typing it there. The
// numbers are core's (``signage/pairing.hpp``); the messages:
//
//   computer -> machine   pair_hello                 who it is
//   machine  -> computer  pair_name {name, app}
//   computer -> machine   pair_begin {nonce}         the computer's nonce
//   machine  -> computer  pair_shown {nonce, commit} that nonce again, and the
//                                                    commitment to the
//                                                    machine's own: the code
//                                                    is on its screen. Or
//                                                    pair_busy {wait_s}: it
//                                                    shows another computer's
//                                                    code, or shows a new one
//                                                    only in ``wait_s``
//   computer -> machine   pair_code {code}           the code typed there
//   machine  -> computer  pair_proven {nonce}        the machine's nonce, the
//                                                    code being the one shown;
//                                                    else pair_done, and that
//                                                    code is shown no more
//   computer -> machine   pair_invite {invite}       once that nonce is the
//                                                    one committed to and
//                                                    makes the code typed
//   machine  -> computer  pair_done {ok, error}
//   either                pair_cancel
//
// The machine joins only by a computer that typed its code: a computer that
// cannot see the screen guesses it, once for each code shown, and after each
// wrong guess the machine waits twice as long to show a new one. The computer
// sends its invite only to the machine whose code was typed. One computer at a
// time is shown a code; one that has not typed it within ``held_ms`` gives way
// to another that asks, however often it asks again.
//
// What the code cannot do: a device that says it is the machine, picked in its
// place, is sent the code typed and can pass it on to the machine, which then
// joins that device's library. Only the person pairing can tell: the machine
// names the computer it shows its code for by its key
// (``crypto::short_fingerprint``), and the computer shows its own. Nor can it
// stop a device on the network that keeps asking, or keeps guessing, from
// blocking pairing over the network; an invite is then given the machine over
// SSH (``seventhslide --signage join``).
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

#include <algorithm>
#include <functional>
#include <string>

namespace seventhslide::link {

/// How a signage machine spaces its pairings (``PairingHost``).
struct PairingTimes {
    static constexpr int k_held_ms = 60 * 1000;
    static constexpr qint64 k_between_ms = 3000;

    /// How long a computer that has not typed the code shown keeps the
    /// machine from another that asks.
    int held_ms = k_held_ms;
    /// How long after a computer took the pairing another may, no wrong code
    /// typed since the last right one; and how often the one that took it is
    /// shown a new code.
    qint64 between_ms = k_between_ms;
};

/// A signage machine's side: it answers pairing connections while it waits
/// to be paired, shows one computer's code at a time, and joins by the invite
/// that computer sends once it has typed the code.
class PairingHost final : public QObject {
    Q_OBJECT
public:
    /// How long a code is shown, at most, and then how long the computer that
    /// typed it has to send its invite.
    static constexpr int k_shown_ms = 2 * 60 * 1000;
    /// The longest wait for a new code, however many wrong ones were typed.
    static constexpr qint64 k_most_between_ms = 10 * 60 * 1000;
    /// Whether the machine waits to be paired.
    using Waits = std::function<bool()>;
    /// Join by ``invite``; ``done`` gets why not, or nothing.
    using Join = std::function<void(const std::string& invite, std::function<void(std::string)> done)>;

    /// Over ``link``; ``name`` is what the machine is called now.
    PairingHost(Link& link, std::function<std::string()> name, Waits waits, Join join, PairingTimes times = {},
                QObject* parent = nullptr);

    /// How long after a pairing began another may, ``failures`` wrong codes
    /// typed since the last right one: ``between_ms`` doubled for each, up to
    /// ``k_most_between_ms``.
    [[nodiscard]] static constexpr qint64 wait_after(qint64 between_ms, int failures) noexcept
    {
        qint64 wait = between_ms;
        for (int i = 0; i < failures && wait < k_most_between_ms; ++i) {
            wait *= 2;
        }
        return std::min(wait, k_most_between_ms);
    }

    /// The code shown; empty when none is.
    [[nodiscard]] const QString& code() const noexcept { return code_; }
    /// The key of the computer the code is shown for, as people compare it
    /// (``crypto::short_fingerprint``); empty when none is.
    [[nodiscard]] const QString& key() const noexcept { return key_; }
    /// The name that computer gives, once it has typed the code; empty until
    /// then.
    [[nodiscard]] const QString& with() const noexcept { return with_name_; }
    /// That computer typed the code.
    [[nodiscard]] bool proven() const noexcept { return proven_; }
    /// Whether it waits may have changed, by another way than this one: a code
    /// shown goes once it waits no more.
    void follow_waits();

signals:
    /// A code is shown, or no longer, or was typed.
    void changed();

private:
    void message(Peer* peer, const nlohmann::json& m);
    /// ``peer`` asks for a code, with its nonce.
    void begin(Peer& peer, const std::string& nonce);
    /// The computer typed ``code``.
    void prove(const std::string& code);
    void join_by(const std::string& invite);
    /// Show no code, and forget the pairing under way.
    void end();
    /// As ``end``, the computer told.
    void cancel();

    Link& link_;
    std::function<std::string()> name_;
    Waits waits_;
    Join join_;
    PairingTimes times_;
    /// The pairing under way: its connection, the nonce kept for it, the code
    /// shown, the computer's key and, once it typed the code, its name.
    QPointer<Peer> peer_;
    std::string nonce_;
    QString code_;
    QString key_;
    QString with_name_;
    bool proven_ = false;
    bool joining_ = false;
    /// Wrong codes typed since the last right one.
    int failures_ = 0;
    QTimer shown_;
    /// Since the computer of the pairing under way took it from none or
    /// another; its asking again starts it not.
    QElapsedTimer held_;
    /// Since a computer last took the pairing, or a wrong code was typed.
    QElapsedTimer since_;
    /// Since the code shown was drawn.
    QElapsedTimer rolled_;
};

/// A computer's side, for one signage machine heard waiting to be paired
/// (``Discovery::pairable``): it connects at once and asks its name; then,
/// asked, has the machine show a code, sends the code typed here, and once the
/// machine shows it was its code, sends the invite.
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
    /// The code is on the machine's screen now (typed or not).
    [[nodiscard]] bool showing() const noexcept { return stage_ >= Stage::Shown; }
    /// The code typed was the machine's: the invite may be sent.
    [[nodiscard]] bool proven() const noexcept { return stage_ == Stage::Proven; }

    /// Have the machine show a code; nothing while it is asked already.
    void begin();
    /// Send the machine ``typed``, the code it shows (spaces left out):
    /// ``proved`` or ``refused`` tells how it went. False, and nothing sent,
    /// when no code is shown, one was sent already, or ``typed`` is not one.
    [[nodiscard]] bool prove(const std::string& typed);
    /// Send the machine ``invite``, once ``proven``.
    void send_invite(const std::string& invite);
    /// Have the machine show its code no more.
    void cancel();

signals:
    /// The machine said what it is called.
    void named();
    /// The code is on the machine's screen.
    void shown();
    /// The code typed was the one the machine showed (``proven``).
    void proved();
    /// The machine shows no code, the code typed was not its, or it did not
    /// join by the invite: ``why``, in words for the operator. It may be asked
    /// again.
    void refused(const QString& why);
    /// It ended: the machine joined by the invite (``error`` empty), or the
    /// connection went, or the machine is not the one whose code was typed:
    /// why, in words for the operator.
    void ended(const QString& error);

private:
    /// Asked nothing; asked for a code, with its nonce; the code shown, with
    /// the machine's commitment; the code typed sent; and the machine's nonce
    /// come, the one committed to, making the code typed.
    enum class Stage { Idle, Begun, Shown, Proving, Proven };

    void message(Peer* peer, const nlohmann::json& m);
    /// The code is shown: the machine's commitment.
    void take_shown(const nlohmann::json& m);
    /// The machine's nonce, the code typed being its.
    void take_proven(Peer& peer, const nlohmann::json& m);
    void refuse(const QString& why);
    void finish(const QString& error);
    /// Forget the pairing under way.
    void forget();

    Link& link_;
    Discovery::Pairable machine_;
    QPointer<Peer> peer_;
    std::string name_;
    std::string app_;
    Stage stage_ = Stage::Idle;
    std::string nonce_;
    std::string commit_;
    std::string typed_;
    bool finished_ = false;
};

}  // namespace seventhslide::link
