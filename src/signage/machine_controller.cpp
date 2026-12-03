#include "machine_controller.hpp"

#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/version.hpp>

#include <QCoreApplication>

#include <algorithm>
#include <utility>

namespace seventhslide::machine {

MachineController::MachineController(Machine& machine, QObject* parent) : QObject(parent), machine_(machine)
{
    connect(&machine_, &Machine::changed, this, &MachineController::changed);
    relock_.setSingleShot(true);
    relock_.setInterval(k_relock_ms);
    connect(&relock_, &QTimer::timeout, this, &MachineController::lock);
}

QVariantMap MachineController::playing() const
{
    const auto& p = machine_.playing();
    if (!p) {
        return {};
    }
    return {{QStringLiteral("name"), QString::fromStdString(p->name)},
            {QStringLiteral("fromName"), QString::fromStdString(p->from_name)},
            {QStringLiteral("receivedAt"), QString::fromStdString(p->received_at)}};
}

QString MachineController::problem() const
{
    return QString::fromStdString(machine_.problem());
}

QString MachineController::app() const
{
    return QString::fromUtf8(version_string());
}

QString MachineController::update() const
{
    return QString::fromStdString(update_said(machine_.updater().status()));
}

QString MachineController::installing() const
{
    return machine_.updater().state() == MachineUpdater::State::installing
               ? QString::fromStdString(machine_.updater().version())
               : QString();
}

void MachineController::set_unlocked(bool unlocked)
{
    if (unlocked) {
        relock_.start();
    } else {
        relock_.stop();
    }
    if (std::exchange(unlocked_, unlocked) != unlocked) {
        emit lockChanged();
    }
}

QString MachineController::name() const
{
    return QString::fromStdString(machine_.identity().computer);
}

QStringList MachineController::hosts() const
{
    QStringList v4;
    QStringList v6;
    for (const auto& a : machine_.addresses()) {
        const auto parsed = sync::parse_address(a);
        if (!parsed) {
            continue;
        }
        const auto host = QString::fromStdString(parsed->host);
        auto& into = host.contains(QLatin1Char(':')) ? v6 : v4;
        if (!into.contains(host)) {
            into << host;
        }
    }
    return v4.isEmpty() ? v6 : v4;
}

bool MachineController::joined() const
{
    return machine_.library().has_value();
}

QVariantMap MachineController::library() const
{
    const auto lib = machine_.status().value("library", nlohmann::json());
    if (!lib.is_object()) {
        return {};
    }
    QStringList connected;
    for (const auto& who : lib.value("connected", nlohmann::json::array())) {
        connected << QString::fromStdString(who.get<std::string>());
    }
    return {{QStringLiteral("uid"), QString::fromStdString(lib.value("uid", std::string()))},
            {QStringLiteral("name"), QString::fromStdString(lib.value("name", std::string()))},
            {QStringLiteral("removed"), lib.value("removed", false)},
            {QStringLiteral("connected"), connected}};
}

bool MachineController::hasPin() const
{
    return machine_.has_pin();
}

QString MachineController::locked_why()
{
    if (!unlocked_) {
        return tr("Give the machine's PIN first.");
    }
    relock_.start();  // in use: unlocked a while longer
    return {};
}

QString MachineController::unlock(const QString& pin)
{
    if (!machine_.has_pin()) {
        return tr("Set a PIN first.");
    }
    // Tried too often: held back a while, so a PIN cannot be found by trying.
    if (wrong_ >= k_tries && last_wrong_.isValid() && last_wrong_.elapsed() < k_hold_ms) {
        const auto wait = (k_hold_ms - last_wrong_.elapsed() + 999) / 1000;
        return tr("Too many tries. Try again in %n second(s).", nullptr, static_cast<int>(wait));
    }
    if (!machine_.check_pin(pin.toStdString())) {
        ++wrong_;
        last_wrong_.restart();
        return tr("That is not the PIN.");
    }
    wrong_ = 0;
    set_unlocked(true);
    return {};
}

void MachineController::lock()
{
    set_unlocked(false);
}

QString MachineController::setPin(const QString& next)
{
    if (machine_.has_pin() && !unlocked_) {
        return locked_why();
    }
    // Unlocked, or none set: the one set is not asked again.
    const auto why = machine_.set_pin(next.toStdString());
    if (!why.empty()) {
        return QString::fromStdString(why);
    }
    set_unlocked(true);
    return {};
}

QString MachineController::rename(const QString& name)
{
    if (const auto why = locked_why(); !why.isEmpty()) {
        return why;
    }
    return QString::fromStdString(machine_.rename(name.toStdString()));
}

QString MachineController::leave()
{
    if (const auto why = locked_why(); !why.isEmpty()) {
        return why;
    }
    const auto reply = machine_.leave();
    return reply.value("ok", false) ? QString() : QString::fromStdString(reply.value("error", std::string()));
}

QString MachineController::restart()
{
    if (const auto why = locked_why(); !why.isEmpty()) {
        return why;
    }
    restart_asked_ = true;
    QCoreApplication::quit();
    return {};
}

}  // namespace seventhslide::machine
