#include "signage_pairing.hpp"

#include "sync_controller.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/link/library_sync.hpp>
#include <seventhslide/link/sync_node.hpp>

#include <QPointer>
#include <QVariantMap>

#include <nlohmann/json.hpp>

#include <set>
#include <utility>

namespace seventhslide::app {

SignagePairing::SignagePairing(SyncController& sync) : QObject(&sync), sync_(sync) {}

SignagePairing::~SignagePairing() = default;

QVariantList SignagePairing::machines() const
{
    QVariantList out;
    for (const auto& [fingerprint, guest] : guests_) {
        if (guest->name().empty()) {
            continue;
        }
        out.push_back(QVariantMap{{QStringLiteral("machine"), QString::fromStdString(fingerprint)},
                                  {QStringLiteral("name"), QString::fromStdString(guest->name())},
                                  {QStringLiteral("address"), guest->address().toString()},
                                  {QStringLiteral("version"), QString::fromStdString(guest->app())},
                                  {QStringLiteral("showing"), guest->showing()}});
    }
    return out;
}

QString SignagePairing::key() const
{
    return QString::fromStdString(crypto::short_fingerprint(sync_.node().identity().key.public_key().fingerprint()));
}

void SignagePairing::look()
{
    auto* discovery = sync_.node().discovery();
    if (looking_ || discovery == nullptr) {
        return;
    }
    looking_ = true;
    connect(discovery, &link::Discovery::pairable_changed, this, &SignagePairing::follow);
    follow();
}

void SignagePairing::stop()
{
    looking_ = false;
    if (auto* discovery = sync_.node().discovery()) {
        disconnect(discovery, nullptr, this, nullptr);
    }
    // One being added finishes first.
    std::erase_if(guests_, [&](const auto& entry) { return entry.first != adding_; });
    emit changed();
}

void SignagePairing::follow()
{
    auto* discovery = sync_.node().discovery();
    if (!looking_ || discovery == nullptr) {
        return;
    }
    std::set<std::string> heard;
    for (const auto& machine : discovery->pairable()) {
        heard.insert(machine.fingerprint);
        if (guests_.contains(machine.fingerprint)) {
            continue;
        }
        auto guest = std::make_unique<link::PairingGuest>(sync_.node().link(), machine);
        connect(guest.get(), &link::PairingGuest::named, this, &SignagePairing::changed);
        connect(guest.get(), &link::PairingGuest::shown, this, &SignagePairing::changed);
        connect(guest.get(), &link::PairingGuest::proved, this, [this, fingerprint = machine.fingerprint] {
            if (adding_ == fingerprint) {
                invite();
            }
            emit changed();
        });
        connect(guest.get(), &link::PairingGuest::refused, this,
                [this, fingerprint = machine.fingerprint](const QString& why) {
                    if (adding_ == fingerprint) {
                        failed(why);
                    } else {
                        emit refused(QString::fromStdString(fingerprint), why);
                        emit changed();
                    }
                });
        connect(guest.get(), &link::PairingGuest::ended, this,
                [this, fingerprint = machine.fingerprint](const QString& error) {
                    const auto name = name_of(fingerprint);
                    let_go(fingerprint);
                    if (adding_ == fingerprint) {
                        adding_.clear();
                        password_.clear();
                        library_.clear();
                        emit ended(name, error);
                    }
                    emit changed();
                });
        guests_.emplace(machine.fingerprint, std::move(guest));
    }
    // Heard waiting no more, and not being added: let go of.
    std::erase_if(guests_, [&](const auto& entry) { return !heard.contains(entry.first) && entry.first != adding_; });
    emit changed();
}

QString SignagePairing::name_of(const std::string& fingerprint) const
{
    const auto it = guests_.find(fingerprint);
    return it != guests_.end() ? QString::fromStdString(it->second->name()) : QString();
}

void SignagePairing::let_go(const std::string& fingerprint)
{
    if (const auto it = guests_.find(fingerprint); it != guests_.end()) {
        // Once what it just said is done with.
        it->second.release()->deleteLater();
        guests_.erase(it);
    }
}

void SignagePairing::failed(const QString& why)
{
    const auto fingerprint = std::exchange(adding_, {});
    password_.clear();
    library_.clear();
    const auto name = name_of(fingerprint);
    // Nobody is there to add it again.
    if (!looking_) {
        let_go(fingerprint);
    }
    emit ended(name, why);
    emit changed();
}

QString SignagePairing::show(const QString& machine)
{
    if (!adding_.empty()) {
        return tr("A signage machine is being added already.");
    }
    const auto it = guests_.find(machine.toStdString());
    if (it == guests_.end()) {
        return tr("That signage machine is not waiting to be added now.");
    }
    // One at a time: another shows its code no more.
    for (const auto& [fingerprint, guest] : guests_) {
        if (fingerprint != it->first) {
            guest->cancel();
        }
    }
    it->second->begin();
    emit changed();
    return {};
}

QString SignagePairing::add(const QString& machine, const QString& code, const QString& password)
{
    const auto fingerprint = machine.toStdString();
    const auto it = guests_.find(fingerprint);
    if (it == guests_.end() || !it->second->showing()) {
        return tr("Pick the signage machine first, and have it show its code.");
    }
    const auto* open = sync_.open_sync();
    if (open == nullptr) {
        return tr("The open library is not synced.");
    }
    if (!adding_.empty()) {
        return tr("A signage machine is being added already.");
    }
    // The machine checks the code, once for each code it shows; the invite
    // is made once it has (it stays checked when the password was wrong).
    auto& guest = *it->second;
    if (!guest.proven() && !guest.prove(code.toStdString())) {
        return tr("A code has six digits.");
    }
    adding_ = fingerprint;
    library_ = open->uid();
    password_ = password;
    if (guest.proven()) {
        invite();
    }
    emit changed();
    return {};
}

void SignagePairing::invite()
{
    auto* open = sync_.open_sync();
    if (open == nullptr || open->uid() != library_) {
        failed(tr("Another library was opened meanwhile."));
        return;
    }
    // An invite for it, made as any is, with the admin password; a day is
    // more than it needs.
    open->admin({{"action", "invite"},
                 {"role", "signage"},
                 {"days", 1},
                 {"password", std::exchange(password_, {}).toStdString()},
                 {"name", sync_.open_name()},
                 {"from", {{"addresses", sync_.node().addresses()}}}},
                [self = QPointer(this), fingerprint = adding_, attempt = ++attempt_](const nlohmann::json& reply) {
                    // It ended meanwhile, and another may be being added.
                    if (!self || self->adding_ != fingerprint || self->attempt_ != attempt) {
                        return;
                    }
                    if (!json::bool_or(reply, "ok", false)) {
                        const auto why = QString::fromStdString(json::str_or(reply, "error"));
                        self->failed(why.isEmpty() ? tr("The invite could not be made.") : why);
                        return;
                    }
                    self->guests_.at(fingerprint)->send_invite(json::str_or(reply, "code"));
                });
}

}  // namespace seventhslide::app
