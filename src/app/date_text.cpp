#include "date_text.hpp"

#include <QDate>
#include <QDateTime>
#include <QTimeZone>
#include <QLocale>
#include <QRegularExpression>
#include <QStringList>
#include <QTime>

#include <algorithm>
#include <array>
#include <utility>

namespace seventhslide::app {
namespace {

/// ``n`` as two digits.
[[nodiscard]] QString two_digits(int n)
{
    return QStringLiteral("%1").arg(n, 2, 10, QLatin1Char('0'));
}

[[nodiscard]] QString hhmm(int hour, int minute)
{
    return two_digits(hour) + QLatin1Char(':') + two_digits(minute);
}

/// Whether ``text`` is ``min`` to ``max`` ASCII digits.
[[nodiscard]] bool is_digits(const QString& text, qsizetype min, qsizetype max)
{
    return text.size() >= min && text.size() <= max
           && std::all_of(text.begin(), text.end(),
                          [](QChar c) { return c >= QLatin1Char('0') && c <= QLatin1Char('9'); });
}

[[nodiscard]] QVariant null_value()
{
    return QVariant::fromValue(nullptr);
}

}  // namespace

QString DateText::dateOrder()
{
    return order_of(QLocale().dateFormat(QLocale::ShortFormat));
}

QString DateText::dateSeparator()
{
    return separator_of(QLocale().dateFormat(QLocale::ShortFormat));
}

QString DateText::order_of(const QString& format)
{
    std::array<std::pair<qsizetype, QChar>, 3> at{{
        {format.indexOf(QLatin1Char('M')), QLatin1Char('M')},
        {format.indexOf(QLatin1Char('d')), QLatin1Char('D')},
        {format.indexOf(QLatin1Char('y')), QLatin1Char('Y')},
    }};
    if (std::any_of(at.begin(), at.end(), [](const auto& part) { return part.first < 0; })) {
        return QStringLiteral("MDY");
    }
    std::sort(at.begin(), at.end());
    QString out;
    for (const auto& part : at) {
        out += part.second;
    }
    return out;
}

QString DateText::separator_of(const QString& format)
{
    static const QRegularExpression k_separator(
        QStringLiteral(R"([dMy]+[\s\x{200e}\x{200f}\x{061c}]*([^dMy\s'\x{200e}\x{200f}\x{061c}]))"),
        QRegularExpression::UseUnicodePropertiesOption);
    const auto m = k_separator.match(format);
    return m.hasMatch() ? m.captured(1) : QStringLiteral("/");
}

QString DateText::tidyPart(const QString& part, const QString& text)
{
    const QString t = text.trimmed();
    if (part == QLatin1String("Y")) {
        return is_digits(t, 2, 2) ? QStringLiteral("20") + t : t;
    }
    return t.size() == 1 && t.front() >= QLatin1Char('1') && t.front() <= QLatin1Char('9')
               ? QStringLiteral("0") + t
               : t;
}

QVariant DateText::dateOf(const QString& day, const QString& month, const QString& year)
{
    const QString d = day.trimmed();
    const QString m = month.trimmed();
    const QString y = tidyPart(QStringLiteral("Y"), year);
    if (d.isEmpty() && m.isEmpty() && y.isEmpty()) {
        return QString();
    }
    if (!is_digits(d, 1, 2) || !is_digits(m, 1, 2) || !is_digits(y, 4, 4)) {
        return null_value();
    }
    const int yn = y.toInt();
    const int mn = m.toInt();
    const int dn = d.toInt();
    if (yn < 1000 || !QDate::isValid(yn, mn, dn)) {
        return null_value();
    }
    return QString::number(yn) + QLatin1Char('-') + two_digits(mn) + QLatin1Char('-')
           + two_digits(dn);
}

QVariantMap DateText::partsOf(const QString& date)
{
    static const QRegularExpression k_day(QStringLiteral(R"(^(\d{4})-(\d{2})-(\d{2})$)"));
    const auto m = k_day.match(date);
    return {{QStringLiteral("D"), m.hasMatch() ? m.captured(3) : QString()},
            {QStringLiteral("M"), m.hasMatch() ? m.captured(2) : QString()},
            {QStringLiteral("Y"), m.hasMatch() ? m.captured(1) : QString()}};
}

QString DateText::typedDate(const QString& day,
                            const QString& month,
                            const QString& year,
                            const QString& order,
                            const QString& separator)
{
    QStringList parts;
    for (const QChar c : order) {
        const QString part(c);
        parts << tidyPart(part, c == QLatin1Char('D')   ? day
                                : c == QLatin1Char('M') ? month
                                : c == QLatin1Char('Y') ? year
                                                        : QString());
    }
    return parts.join(separator);
}

QVariant DateText::parseTime(const QString& text)
{
    const QString typed = text.trimmed();
    if (typed.isEmpty()) {
        return QString();
    }
    const QTime local = QLocale().toTime(typed, QLocale::ShortFormat);
    if (local.isValid()) {
        return hhmm(local.hour(), local.minute());
    }
    QString t;
    for (const QChar c : typed.toLower()) {
        if (!c.isSpace() && c != QLatin1Char('.')) {
            t += c;
        }
    }
    static const QRegularExpression k_typed(
        QStringLiteral(R"(^(\d{1,2})(?::?(\d{2})(?::\d{2})?)?(am|pm|a|p)?$)"));
    const auto m = k_typed.match(t);
    if (!m.hasMatch()) {
        return null_value();
    }
    int hour = m.captured(1).toInt();
    const int minute = m.hasCaptured(2) ? m.captured(2).toInt() : 0;
    const QString half = m.captured(3);
    if (!half.isEmpty()) {
        if (hour < 1 || hour > 12) {
            return null_value();
        }
        if (half.front() == QLatin1Char('p') && hour < 12) {
            hour += 12;
        }
        if (half.front() == QLatin1Char('a') && hour == 12) {
            hour = 0;
        }
    }
    if (hour > 23 || minute > 59) {
        return null_value();
    }
    return hhmm(hour, minute);
}

QString DateText::timeExample(int hour, int minute)
{
    return QLocale().toString(QTime(hour, minute), QLocale::ShortFormat);
}

namespace {

/// ``when`` (see DateText) in this computer's time; invalid for what is not
/// a time.
[[nodiscard]] QDateTime moment_of(const QVariant& when)
{
    QDateTime at;
    switch (when.typeId()) {
    case QMetaType::QDateTime:
        at = when.toDateTime();
        break;
    case QMetaType::QString:
        at = when.toString().isEmpty()
                 ? QDateTime()
                 : QDateTime::fromString(when.toString().trimmed(), Qt::ISODateWithMs);
        break;
    case QMetaType::Double:
    case QMetaType::Int:
    case QMetaType::LongLong:
    case QMetaType::UInt:
    case QMetaType::ULongLong:
        at = QDateTime::fromMSecsSinceEpoch(when.toLongLong(), QTimeZone::UTC);
        break;
    default:
        break;
    }
    return at.isValid() ? at.toLocalTime() : QDateTime();
}

}  // namespace

QString DateText::dayText(const QVariant& when)
{
    const QDateTime at = moment_of(when);
    if (!at.isValid()) {
        return {};
    }
    static const QRegularExpression k_year(QStringLiteral("y+"));
    QString format = QLocale().dateFormat(QLocale::ShortFormat);
    format.replace(k_year, QStringLiteral("yyyy"));
    return QLocale().toString(at.date(), format);
}

QString DateText::momentText(const QVariant& when)
{
    const QDateTime at = moment_of(when);
    if (!at.isValid()) {
        return {};
    }
    return tr("%1, %2", "a date, then a time")
        .arg(dayText(at), QLocale().toString(at.time(), QLocale::ShortFormat));
}

QString DateText::timeText(const QString& time)
{
    static const QRegularExpression k_time(QStringLiteral(R"(^(\d{2}):(\d{2}))"));
    const auto m = k_time.match(time);
    return m.hasMatch() ? timeExample(m.captured(1).toInt(), m.captured(2).toInt()) : QString();
}

}  // namespace seventhslide::app
