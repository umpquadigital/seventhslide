#include "signage_time.hpp"

#include <seventhslide/signage/schedule.hpp>

#include <QDateTime>
#include <QLocale>

namespace seventhslide::app {
namespace {

[[nodiscard]] QDateTime local_date_time(std::string_view local)
{
    return signage::is_local_time(local)
               ? QDateTime::fromString(QString::fromUtf8(local) + QLatin1Char('Z'), Qt::ISODate)
               : QDateTime();
}

}  // namespace

std::optional<signage::Instant> instant_in(const QTimeZone& zone, std::string_view local)
{
    const auto wall = local_date_time(local);
    if (!wall.isValid()) {
        return std::nullopt;
    }
    const QDateTime at(wall.date(), wall.time(), zone.isValid() ? zone : QTimeZone(QTimeZone::UTC),
                       QDateTime::TransitionResolution::RelativeToBefore);
    if (at.date() == wall.date() && at.time() == wall.time()) {
        return at.toMSecsSinceEpoch();
    }
    // In a gap Qt goes past it: the first instant after it is the change
    // itself. Looked for from a second on, as macOS finds one by whole seconds.
    const auto change = zone.previousTransition(at.addSecs(1)).atUtc;
    return (change.isValid() ? change : at).toMSecsSinceEpoch();
}

QString local_time_text(std::string_view local)
{
    const auto wall = local_date_time(local);
    if (!wall.isValid()) {
        return {};
    }
    return QLocale().toString(wall, QStringLiteral("ddd d MMM yyyy, HH:mm"));
}

}  // namespace seventhslide::app
