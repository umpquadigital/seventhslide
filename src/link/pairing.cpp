// Pairing a signage machine (see the header).

#include "seventhslide/link/pairing.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/link/peer.hpp"
#include "seventhslide/signage/pairing.hpp"
#include "seventhslide/util/text_encoding.hpp"
#include "seventhslide/version.hpp"

#include <QLoggingCategory>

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

}  // namespace

// --- the machine's side ----------------------------------------------------------------

PairingHost::PairingHost(Link& link, std::function<std::string()> name, Waits waits, Join join, QObject* parent)
    : QObject(parent), link_(link), name_(std::move(name)), waits_(std::move(waits)), join_(std::move(join))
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
    commit_.clear();
    nonce_.clear();
    code_.clear();
    with_name_.clear();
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
        begin(*peer, seventhslide::json::str_or(m, "commit"));
        return;
    }
    if (type == "pair_invite") {
        // Only from the computer whose code is shown, and once.
        if (!this_one || code_.isEmpty() || joining_) {
            peer->send_pairing({{"type", "pair_done"},
                                {"ok", false},
                                {"error", "The signage machine no longer shows that code. Add it again."}});
            return;
        }
        join_by(seventhslide::json::str_or(m, "invite"));
        return;
    }
    if (!this_one || joining_) {
        return;
    }
    if (type == "pair_reveal") {
        reveal(seventhslide::json::str_or(m, "nonce"));
    } else if (type == "pair_cancel") {
        end();
    }
}

void PairingHost::begin(Peer& peer, const std::string& commit)
{
    if (commit.size() != k_commitment_size) {
        return;
    }
    // One pairing at a time: another computer's waits. And a new code only so
    // often, so none is drawn over and over until it is the one wanted.
    const bool another = !peer_.isNull() && peer_.data() != &peer;
    if (joining_ || another || (begun_.isValid() && !begun_.hasExpired(k_between_ms))) {
        peer.send_pairing({{"type", "pair_busy"}});
        return;
    }
    end();
    begun_.start();
    peer_ = &peer;
    commit_ = commit;
    nonce_ = signage::new_pairing_nonce();
    shown_.start();
    peer.send_pairing({{"type", "pair_nonce"}, {"commit", commit_}, {"nonce", nonce_}});
}

void PairingHost::reveal(const std::string& nonce)
{
    const auto& key = peer_->key();
    if (!code_.isEmpty() || !signage::is_pairing_nonce(nonce) || signage::pairing_commitment(nonce) != commit_
        || !key) {
        cancel();
        return;
    }
    code_ = QString::fromStdString(signage::pairing_code(
        key->fingerprint(), link_.identity().key.public_key().fingerprint(), nonce, nonce_));
    with_name_ = QString::fromStdString(peer_->name());
    qCInfo(lc_pairing).noquote() << "Pairing with" << with_name_ << ": its code is shown";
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
    peer_->send_pairing({{"type", "pair_begin"}, {"commit", signage::pairing_commitment(nonce_)}});
}

bool PairingGuest::code_is(const std::string& typed) const
{
    std::string digits;
    for (const char c : typed) {
        if (c >= '0' && c <= '9') {
            digits += c;
        }
    }
    return showing() && digits == code_;
}

void PairingGuest::send_invite(const std::string& invite)
{
    if (peer_ && showing()) {
        peer_->send_pairing({{"type", "pair_invite"}, {"invite", invite}});
    }
}

void PairingGuest::cancel()
{
    if (peer_ && stage_ != Stage::Idle) {
        peer_->send_pairing({{"type", "pair_cancel"}});
    }
    stage_ = Stage::Idle;
    nonce_.clear();
    code_.clear();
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
    } else if (type == "pair_nonce") {
        take_nonce(*peer, m);
    } else if (type == "pair_busy") {
        refuse(QStringLiteral("The signage machine showed another code just now. Try again in a moment."));
    } else if (type == "pair_done") {
        const auto ok = m.find("ok");
        if (ok != m.end() && ok->is_boolean() && ok->get<bool>()) {
            finish({});
            return;
        }
        const auto why = shown_text(m, "error");
        refuse(why.empty() ? QStringLiteral("The signage machine could not be added.") : QString::fromStdString(why));
    } else if (type == "pair_cancel" && stage_ != Stage::Idle) {
        refuse(QStringLiteral("The signage machine shows its code no longer. Have it show one again."));
    }
}

void PairingGuest::take_nonce(Peer& peer, const json& m)
{
    // One asked for before this, and cancelled since.
    if (stage_ == Stage::Idle || seventhslide::json::str_or(m, "commit") != signage::pairing_commitment(nonce_)) {
        return;
    }
    const auto theirs = seventhslide::json::str_or(m, "nonce");
    // One nonce, before this one's is revealed: another after it could be
    // picked for the code it makes.
    if (stage_ != Stage::Begun || !signage::is_pairing_nonce(theirs)) {
        cancel();
        finish(QStringLiteral("The signage machine did not pair as one does. Add it again."));
        return;
    }
    code_ = signage::pairing_code(link_.identity().key.public_key().fingerprint(), peer.key()->fingerprint(), nonce_,
                                  theirs);
    stage_ = Stage::Shown;
    peer.send_pairing({{"type", "pair_reveal"}, {"nonce", nonce_}});
    emit shown();
}

void PairingGuest::refuse(const QString& why)
{
    stage_ = Stage::Idle;
    nonce_.clear();
    code_.clear();
    emit refused(why);
}

void PairingGuest::finish(const QString& error)
{
    if (finished_) {
        return;
    }
    finished_ = true;
    stage_ = Stage::Idle;
    code_.clear();
    emit ended(error);
}

}  // namespace seventhslide::link
