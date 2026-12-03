// A schedule's times (see the header).

#include "signage_time.hpp"

#include <seventhslide/signage/schedule.hpp>

#include <QDateTime>
#include <QLocale>

#include <algorithm>
#include <array>
#include <set>

namespace seventhslide::app {
namespace {

constexpr qint64 k_day_ms = 24LL * 60 * 60 * 1000;

[[nodiscard]] QDateTime local_date_time(std::string_view local)
{
    if (!signage::is_local_time(local)) {
        return {};
    }
    const auto text = QString::fromUtf8(local);
    return QDateTime(QDate::fromString(text.left(10), QStringLiteral("yyyy-MM-dd")),
                     QTime::fromString(text.mid(11), QStringLiteral("HH:mm:ss")),
                     QTimeZone(QTimeZone::UTC));
}

/// ``zone``'s offset from UTC at ``utc_ms``, in milliseconds.
[[nodiscard]] qint64 offset_at(const QTimeZone& zone, qint64 utc_ms)
{
    return 1000LL * zone.offsetFromUtc(QDateTime::fromMSecsSinceEpoch(utc_ms, QTimeZone::UTC));
}

}  // namespace

std::optional<signage::Instant> instant_in(const QTimeZone& zone, std::string_view local)
{
    const auto wall = local_date_time(local);
    if (!wall.isValid()) {
        return std::nullopt;
    }
    // The wall time read as if it were UTC; each offset the zone has near it
    // gives an instant, which is the time when the zone has that offset then.
    const qint64 as_utc = wall.toMSecsSinceEpoch();
    if (!zone.isValid()) {
        return as_utc;
    }
    std::set<qint64> offsets;
    for (const auto near : std::array{as_utc - 2 * k_day_ms, as_utc, as_utc + 2 * k_day_ms}) {
        offsets.insert(offset_at(zone, near));
    }
    std::optional<qint64> first;
    for (const auto offset : offsets) {
        const auto at = as_utc - offset;
        if (offset_at(zone, at) == offset && (!first || at < *first)) {
            first = at;
        }
    }
    if (first) {
        return first;
    }
    // In a gap: the clocks went forward past it. The first instant after it
    // is the change itself.
    const auto before_gap = as_utc - *offsets.rbegin();
    const auto change =
        zone.nextTransition(QDateTime::fromMSecsSinceEpoch(before_gap - 1, QTimeZone::UTC));
    if (change.atUtc.isValid()) {
        return change.atUtc.toMSecsSinceEpoch();
    }
    return as_utc - *offsets.begin();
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
