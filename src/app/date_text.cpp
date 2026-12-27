#include "date_text.hpp"

#include <QDate>
#include <QDateTime>
#include <QLocale>
#include <QRegularExpression>
#include <QStringList>
#include <QTime>

#include <algorithm>
#include <array>
#include <utility>

namespace seventhslide::app {
namespace {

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
    const QDate date(y.toInt(), m.toInt(), d.toInt());
    if (!date.isValid() || date.year() < 1000) {
        return null_value();
    }
    return date.toString(Qt::ISODate);
}

QVariantMap DateText::partsOf(const QString& date)
{
    static const QRegularExpression k_day(QStringLiteral(R"(^(\d{4})-(\d{2})-(\d{2})$)"));
    const auto m = k_day.match(date);
    return {{QStringLiteral("D"), m.captured(3)},
            {QStringLiteral("M"), m.captured(2)},
            {QStringLiteral("Y"), m.captured(1)}};
}

QString DateText::typedDate(const QString& day, const QString& month, const QString& year)
{
    const QString order = dateOrder();
    QStringList parts;
    for (const QChar c : order) {
        const QString part(c);
        parts << tidyPart(part, c == QLatin1Char('D')   ? day
                                : c == QLatin1Char('M') ? month
                                                        : year);
    }
    return parts.join(dateSeparator());
}

QVariant DateText::parseTime(const QString& text)
{
    const QString typed = text.trimmed();
    if (typed.isEmpty()) {
        return QString();
    }
    const QTime local = QLocale().toTime(typed, QLocale::ShortFormat);
    if (local.isValid()) {
        return local.toString(QStringLiteral("HH:mm"));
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
    const QTime time(hour, minute);
    if (!time.isValid()) {
        return null_value();
    }
    return time.toString(QStringLiteral("HH:mm"));
}

QString DateText::timeExample(int hour, int minute)
{
    return QLocale().toString(QTime(hour, minute), QLocale::ShortFormat);
}

QString DateText::dayText(const QVariant& when)
{
    const QDateTime at = when.toDateTime().toLocalTime();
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
    const QDateTime at = when.toDateTime().toLocalTime();
    if (!at.isValid()) {
        return {};
    }
    return tr("%1, %2", "a date, then a time")
        .arg(dayText(at), QLocale().toString(at.time(), QLocale::ShortFormat));
}

QString DateText::timeText(const QString& time)
{
    return QLocale().toString(QTime::fromString(time, QStringLiteral("HH:mm")), QLocale::ShortFormat);
}

}  // namespace seventhslide::app
