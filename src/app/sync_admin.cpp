#include "sync_admin.hpp"

#include "sync_controller.hpp"

#include <seventhslide/link/library_sync.hpp>
#include <seventhslide/link/sync_node.hpp>
#include <seventhslide/sync/admin_key.hpp>
#include <seventhslide/sync/member_list.hpp>

#include <QLocale>

#include <cmath>
#include <cstdint>
#include <exception>
#include <optional>

namespace seventhslide::app {
namespace {

using nlohmann::json;

/// The largest size limit, in gigabytes: a petabyte.
constexpr double k_most_gigabytes = 1e6;

/// The size limit ``gigabytes`` is, in bytes: as a number is written here
/// ("1,5" where a comma is the decimal sign), or with a point, and with nothing
/// between its thousands. None when it is no size limit.
std::optional<std::int64_t> size_limit(const QString& gigabytes)
{
    const auto text = gigabytes.trimmed();
    auto here = QLocale();
    here.setNumberOptions(QLocale::RejectGroupSeparator);
    bool ok = false;
    double value = here.toDouble(text, &ok);
    if (!ok) {
        value = text.toDouble(&ok);
    }
    if (!ok || !std::isfinite(value) || value < 0 || value > k_most_gigabytes) {
        return std::nullopt;
    }
    return std::llround(value * 1e9);
}

}  // namespace

SyncAdmin::SyncAdmin(SyncController& sync) : QObject(&sync), sync_(sync) {}

QString SyncAdmin::run(const QString& action, json request)
{
    auto* open = sync_.open_sync();
    if (open == nullptr) {
        return tr("The open library is not synced.");
    }
    sync_.began();
    open->admin(std::move(request), [this, action](json reply) { sync_.done(action, reply); });
    return {};
}

QString SyncAdmin::invite(const QString& role, int days, const QString& password)
{
    return run(QStringLiteral("invite"),
               {{"action", "invite"},
                 {"role", role.toStdString()},
                 {"days", days},
                 {"password", password.toStdString()},
                 {"name", sync_.open_name()},
                 {"from", {{"addresses", sync_.node().addresses()}}}});
}

QString SyncAdmin::withdrawInvite(const QString& invite, const QString& password)
{
    return run(QStringLiteral("withdraw"), {{"action", "withdraw"},
                                            {"invite", invite.toStdString()},
                                            {"password", password.toStdString()}});
}

QString SyncAdmin::setRole(const QString& machine, const QString& role, bool holdsAdminKey, const QString& password)
{
    return run(QStringLiteral("role"), {{"action", "role"},
                                        {"computer", machine.toStdString()},
                                        {"role", role.toStdString()},
                                        {"holds", holdsAdminKey},
                                        {"password", password.toStdString()}});
}

QString SyncAdmin::removeComputer(const QString& machine, const QString& password)
{
    return run(QStringLiteral("remove"), {{"action", "remove"},
                                          {"computer", machine.toStdString()},
                                          {"password", password.toStdString()}});
}

QString SyncAdmin::sizeLimitProblem(const QString& gigabytes) const
{
    return size_limit(gigabytes) ? QString()
                                 : tr("A size limit is a number of gigabytes, up to a million, or 0 for none.");
}

QString SyncAdmin::setSizeLimit(const QString& gigabytes, const QString& password)
{
    const auto bytes = size_limit(gigabytes);
    if (!bytes) {
        return sizeLimitProblem(gigabytes);
    }
    return run(QStringLiteral("limit"), {{"action", "limit"},
                                         {"bytes", *bytes},
                                         {"password", password.toStdString()}});
}

QString SyncAdmin::changePassword(const QString& currentOrCode, const QString& fresh, bool withRecoveryCode)
{
    if (const auto problem = sync::passphrase_problem(fresh.toStdString())) {
        return QString::fromStdString(*problem);
    }
    json request{{"action", "password"}, {"new_password", fresh.toStdString()}};
    request[withRecoveryCode ? "recovery_code" : "password"] = currentOrCode.toStdString();
    return run(QStringLiteral("password"), std::move(request));
}

QString SyncAdmin::newRecoveryCode(const QString& password)
{
    return run(QStringLiteral("recovery"), {{"action", "recovery"}, {"password", password.toStdString()}});
}

}  // namespace seventhslide::app
