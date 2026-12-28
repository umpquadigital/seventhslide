// Pairing a signage machine (see the header).

#include "seventhslide/link/pairing.hpp"

#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/link/peer.hpp"
#include "seventhslide/signage/pairing.hpp"
#include "seventhslide/util/text_encoding.hpp"
#include "seventhslide/version.hpp"

#include <QLoggingCategory>

#include <algorithm>
#include <utility>

namespace seventhslide::link {
namespace {

Q_LOGGING_CATEGORY(lc_pairing, "seventhslide.sync", QtInfoMsg)

using nlohmann::json;

/// ``key``'s text as a person is shown it: the other end is not known yet.
[[nodiscard]] std::string shown_text(const json& m, const char* key)
{
    constexpr std::size_t k_longest = 200;
    return util::printable(seventhslide::json::str_or(m, key), k_longest);
}

[[nodiscard]] json not_done(const char* why)
{
    return {{"type", "pair_done"}, {"ok", false}, {"error", why}};
}

}  // namespace

// --- the machine's side ----------------------------------------------------------------

PairingHost::PairingHost(Link& link, std::function<std::string()> name, Waits waits, Join join, PairingTimes times,
                         QObject* parent)
    : QObject(parent), link_(link), name_(std::move(name)), waits_(std::move(waits)), join_(std::move(join)),
      times_(times)
{
    shown_.setSingleShot(true);
    shown_.setInterval(k_shown_ms);
    connect(&shown_, &QTimer::timeout, this, [this] {
        if (!joining_) {
            cancel();
        }
    });
    connect(&link_, &Link::pairing_message, this, &PairingHost::message);
    connect(&link_, &Link::peer_closed, this, [this](Peer* peer, const QString&) {
        if (peer == peer_.data() && !joining_) {
            end();
        }
    });
}

void PairingHost::end()
{
    const bool shown = !code_.isEmpty();
    peer_.clear();
    nonce_.clear();
    code_.clear();
    key_.clear();
    with_name_.clear();
    proven_ = false;
    shown_.stop();
    if (shown) {
        emit changed();
    }
}

void PairingHost::cancel()
{
    if (peer_) {
        peer_->send_pairing({{"type", "pair_cancel"}});
    }
    end();
}

void PairingHost::follow_waits()
{
    if (!joining_ && !waits_()) {
        cancel();
    }
}

void PairingHost::message(Peer* peer, const json& m)
{
    // A connection let in to pair may outlast the waiting.
    if (!joining_ && !waits_()) {
        cancel();
        peer->send_pairing({{"type", "pair_cancel"}});
        return;
    }
    const auto type = seventhslide::json::str_or(m, "type");
    if (type == "pair_hello") {
        peer->send_pairing({{"type", "pair_name"}, {"name", name_()}, {"app", std::string(version_string())}});
        return;
    }
    const bool this_one = peer == peer_.data();
    if (type == "pair_begin") {
        begin(*peer, seventhslide::json::str_or(m, "nonce"));
        return;
    }
    if (type == "pair_code") {
        // Only from the computer whose code is shown, and once.
        if (!this_one || joining_) {
            peer->send_pairing(not_done("The signage machine no longer shows that code. Add it again."));
        } else if (!proven_) {
            prove(seventhslide::json::str_or(m, "code"));
        }
        return;
    }
    if (type == "pair_invite") {
        // Only from the computer that typed the code shown, and once.
        if (!this_one || !proven_ || joining_) {
            peer->send_pairing(not_done("The signage machine was not given the code it shows. Add it again."));
            if (this_one && !joining_) {
                end();
            }
            return;
        }
        join_by(seventhslide::json::str_or(m, "invite"));
        return;
    }
    if (this_one && !joining_ && type == "pair_cancel") {
        end();
    }
}

void PairingHost::begin(Peer& peer, const std::string& nonce)
{
    if (!signage::is_pairing_nonce(nonce) || !peer.key()) {
        return;
    }
    // One pairing at a time: another computer's waits, until the one under
    // way has had its time to type the code. And a computer takes it only so
    // often, the longer after wrong codes, so none is guessed in many tries.
    const bool another = !peer_.isNull() && peer_.data() != &peer;
    const bool held = another && (proven_ || held_.elapsed() < times_.held_ms);
    const auto wait = wait_after(times_.between_ms, failures_);
    const bool soon = since_.isValid() && since_.elapsed() < wait;
    // The computer under way, too, is shown a new code only so often.
    const bool again = !peer_.isNull() && !another && rolled_.elapsed() < times_.between_ms;
    if (joining_ || held || soon || again) {
        qint64 left_ms = 0;
        if (!joining_ && !held) {
            left_ms = std::max(soon ? wait - since_.elapsed() : 0, again ? times_.between_ms - rolled_.elapsed() : 0);
        }
        peer.send_pairing({{"type", "pair_busy"}, {"wait_s", (left_ms + 999) / 1000}});
        return;
    }
    const bool taken = peer_.isNull() || another;
    if (another) {
        cancel();
    } else {
        end();
    }
    // Its asking again starts neither: it would keep the others waiting.
    if (taken) {
        held_.start();
        since_.start();
    }
    rolled_.start();
    peer_ = &peer;
    nonce_ = signage::new_pairing_nonce();
    const auto computer = peer.key()->fingerprint();
    code_ = QString::fromStdString(
        signage::pairing_code(computer, link_.identity().key.public_key().fingerprint(), nonce, nonce_));
    key_ = QString::fromStdString(crypto::short_fingerprint(computer));
    shown_.start();
    peer.send_pairing({{"type", "pair_shown"}, {"nonce", nonce}, {"commit", signage::pairing_commitment(nonce_)}});
    if (taken) {
        qCInfo(lc_pairing).noquote() << "Pairing with the computer with key" << key_ << ": its code is shown";
    }
    emit changed();
}

void PairingHost::prove(const std::string& code)
{
    if (code != code_.toStdString()) {
        ++failures_;
        since_.start();
        qCInfo(lc_pairing).noquote() << "The computer with key" << key_ << "typed a wrong code";
        peer_->send_pairing(not_done("That is not the code the signage machine showed. Have it show a new one."));
        end();
        return;
    }
    proven_ = true;
    failures_ = 0;
    with_name_ = QString::fromStdString(peer_->name());
    // The time to send the invite.
    shown_.start();
    peer_->send_pairing({{"type", "pair_proven"}, {"nonce", nonce_}});
    qCInfo(lc_pairing).noquote() << "The computer with key" << key_ << "typed the code:" << with_name_;
    emit changed();
}

void PairingHost::join_by(const std::string& invite)
{
    joining_ = true;
    join_(invite, [self = QPointer(this), peer = peer_](const std::string& error) {
        if (!self) {
            return;
        }
        self->joining_ = false;
        if (peer) {
            json done{{"type", "pair_done"}, {"ok", error.empty()}};
            if (!error.empty()) {
                done["error"] = error;
            }
            peer->send_pairing(done);
        }
        self->end();
    });
}

// --- a computer's side -----------------------------------------------------------------

PairingGuest::PairingGuest(Link& link, Discovery::Pairable machine, QObject* parent)
    : QObject(parent), link_(link), machine_(std::move(machine))
{
    peer_ = link_.connect_to_pair(machine_.address.toString(), machine_.port);
    connect(&link_, &Link::pairing_ready, this, [this](Peer* peer) {
        if (peer != peer_.data()) {
            return;
        }
        // The machine announced, as TLS shows it: no other answers for it.
        if (!peer->key() || peer->key()->fingerprint() != machine_.fingerprint) {
            peer->close(QStringLiteral("It is not the signage machine that was heard"));
            return;
        }
        peer->send_pairing({{"type", "pair_hello"}});
    });
    connect(&link_, &Link::pairing_message, this, &PairingGuest::message);
    connect(&link_, &Link::peer_closed, this, [this](Peer* peer, const QString& why) {
        if (peer == peer_.data()) {
            peer_.clear();
            finish(why.isEmpty() ? QStringLiteral("The signage machine went away.") : why);
        }
    });
}

PairingGuest::~PairingGuest()
{
    cancel();
    if (peer_) {
        peer_->close(QStringLiteral("Pairing ended"), true);
    }
}

void PairingGuest::begin()
{
    if (!peer_ || finished_ || stage_ != Stage::Idle) {
        return;
    }
    stage_ = Stage::Begun;
    nonce_ = signage::new_pairing_nonce();
    peer_->send_pairing({{"type", "pair_begin"}, {"nonce", nonce_}});
}

bool PairingGuest::prove(const std::string& typed)
{
    auto digits = signage::pairing_digits(typed);
    if (!peer_ || stage_ != Stage::Shown || digits.empty()) {
        return false;
    }
    typed_ = std::move(digits);
    stage_ = Stage::Proving;
    peer_->send_pairing({{"type", "pair_code"}, {"code", typed_}});
    return true;
}

void PairingGuest::send_invite(const std::string& invite)
{
    if (peer_ && proven()) {
        peer_->send_pairing({{"type", "pair_invite"}, {"invite", invite}});
    }
}

void PairingGuest::cancel()
{
    if (peer_ && stage_ != Stage::Idle) {
        peer_->send_pairing({{"type", "pair_cancel"}});
    }
    forget();
}

void PairingGuest::forget()
{
    stage_ = Stage::Idle;
    nonce_.clear();
    commit_.clear();
    typed_.clear();
}

void PairingGuest::message(Peer* peer, const json& m)
{
    if (peer != peer_.data() || !peer->key()) {
        return;
    }
    const auto type = seventhslide::json::str_or(m, "type");
    if (type == "pair_name") {
        name_ = shown_text(m, "name");
        app_ = util::printable(seventhslide::json::str_or(m, "app"), k_longest_version);
        emit named();
    } else if (type == "pair_shown") {
        take_shown(m);
    } else if (type == "pair_proven") {
        take_proven(*peer, m);
    } else if (type == "pair_busy") {
        constexpr int k_minute_s = 60;
        const int wait_s = std::clamp(seventhslide::json::int_or(m, "wait_s", 0), 0,
                                      static_cast<int>(PairingHost::k_most_between_ms / 1000));
        refuse(wait_s >= k_minute_s
                   ? QStringLiteral("The signage machine was given a wrong code, so it shows a new one only in "
                                    "about %1 min. Try again then.")
                         .arg((wait_s + k_minute_s - 1) / k_minute_s)
                   : QStringLiteral("The signage machine showed another code just now. Try again in a moment."));
    } else if (type == "pair_done") {
        // Joined, only by the invite sent it.
        if (seventhslide::json::bool_or(m, "ok", false) && proven()) {
            finish({});
            return;
        }
        const auto why = shown_text(m, "error");
        refuse(why.empty() ? QStringLiteral("The signage machine could not be added.") : QString::fromStdString(why));
    } else if (type == "pair_cancel" && stage_ != Stage::Idle) {
        refuse(QStringLiteral("The signage machine shows its code no longer. Have it show one again."));
    }
}

void PairingGuest::take_shown(const json& m)
{
    // One asked for before this, and cancelled since.
    if (stage_ == Stage::Idle || seventhslide::json::str_or(m, "nonce") != nonce_) {
        return;
    }
    // One commitment, before the code is typed: another after it could be
    // picked for the code typed.
    if (stage_ != Stage::Begun) {
        cancel();
        finish(QStringLiteral("The signage machine did not pair as one does. Add it again."));
        return;
    }
    commit_ = seventhslide::json::str_or(m, "commit");
    stage_ = Stage::Shown;
    emit shown();
}

void PairingGuest::take_proven(Peer& peer, const json& m)
{
    const auto& key = peer.key();
    if (stage_ != Stage::Proving || !key) {
        return;
    }
    // The nonce committed to before the code was typed, making that code:
    // else another machine passed on the code typed for its own.
    const auto theirs = seventhslide::json::str_or(m, "nonce");
    if (!signage::is_pairing_nonce(theirs) || signage::pairing_commitment(theirs) != commit_
        || signage::pairing_code(link_.identity().key.public_key().fingerprint(), key->fingerprint(), nonce_, theirs)
               != typed_) {
        cancel();
        finish(QStringLiteral("It is not that signage machine whose code was typed. Add it again."));
        return;
    }
    stage_ = Stage::Proven;
    emit proved();
}

void PairingGuest::refuse(const QString& why)
{
    forget();
    emit refused(why);
}

void PairingGuest::finish(const QString& error)
{
    if (finished_) {
        return;
    }
    finished_ = true;
    forget();
    emit ended(error);
}

}  // namespace seventhslide::link
