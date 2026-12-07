#pragma once

// Dates and times as people type them: a date in day, month and year fields
// in the locale's order (DateParts), and a time as the locale writes one or
// as people type one. Kept as text: ``yyyy-MM-dd`` for a date, ``HH:mm`` for
// a time. The locale is the app's (QLocale(), which is QML's Qt.locale()).
// ``DateText`` in QML.

#include <QObject>
#include <QString>
#include <QVariant>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

class DateText : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    /// The order of a date's fields in the app's locale's short date, "MDY",
    /// "DMY" or "YMD" (``order_of``), and what shows between them
    /// (``separator_of``): en_US's is MM / DD / YYYY.
    Q_PROPERTY(QString dateOrder READ dateOrder CONSTANT)
    Q_PROPERTY(QString dateSeparator READ dateSeparator CONSTANT)

public:
    using QObject::QObject;

    [[nodiscard]] static QString dateOrder();
    [[nodiscard]] static QString dateSeparator();

    /// The order of the day, month and year in date format ``format``
    /// ("M/d/yy" is "MDY"); "MDY" when it has not all three.
    [[nodiscard]] static QString order_of(const QString& format);
    /// What goes between the parts of date format ``format``: "/" in
    /// "M/d/yy", "." in "dd.MM.yy" and "d. M. yyyy"; "/" when it is a space
    /// or a word. Spaces and the marks that set a script's direction
    /// (Arabic's "d\u200f/M\u200f/y") around it are not it.
    [[nodiscard]] static QString separator_of(const QString& format);

    /// Date field ``part`` ("D", "M" or "Y") as it reads once typed: a day or
    /// month as two digits ("4" is "04"), a two-digit year as this century's
    /// ("26" is "2026"). Anything else as it is, trimmed.
    Q_INVOKABLE [[nodiscard]] static QString tidyPart(const QString& part, const QString& text);
    /// The date ``day``, ``month``, ``year`` make, as ``yyyy-MM-dd``. A
    /// two-digit year is this century's. "" when all three are empty; null
    /// when one is, when the year is not two or four digits (or is before
    /// 1000), or when they make no day (February 30, month 13).
    Q_INVOKABLE [[nodiscard]] static QVariant dateOf(const QString& day,
                                                     const QString& month,
                                                     const QString& year);
    /// ``date`` (``yyyy-MM-dd``) as its day, month and year: {D, M, Y}, each
    /// "" for none.
    Q_INVOKABLE [[nodiscard]] static QVariantMap partsOf(const QString& date);
    /// ``day``, ``month``, ``year`` as typed, tidied, in ``order``, between
    /// ``separator``s: what a refusal quotes.
    Q_INVOKABLE [[nodiscard]] static QString typedDate(const QString& day,
                                                       const QString& month,
                                                       const QString& year,
                                                       const QString& order,
                                                       const QString& separator);

    /// ``text`` as ``HH:mm``: as the locale writes a time ("오후 7:30",
    /// "19 h 30"), or as people type one: "7:30", "19:30", "7:30 pm",
    /// "730pm", "7pm", "19:30:00" (seconds dropped). "" for nothing typed;
    /// null for what is not a time.
    Q_INVOKABLE [[nodiscard]] static QVariant parseTime(const QString& text);
    /// Time ``hour``:``minute`` as the locale writes it, for a field's
    /// example.
    Q_INVOKABLE [[nodiscard]] static QString timeExample(int hour, int minute);
    /// ``HH:mm`` as the locale writes it; "" for none.
    Q_INVOKABLE [[nodiscard]] static QString timeText(const QString& time);

    // A moment the app shows (a sync entry's, a check's, a send's): ``when``
    // is an ISO 8601 time as stored ("2026-11-27T17:05:00Z"), milliseconds
    // since 1970, or a date and time (a JavaScript Date). Shown in this
    // computer's time.

    /// ``when``'s day as the locale's short date with the year in full:
    /// "11/27/2026", not "11/27/26". "" for nothing, or for what is not a
    /// time.
    Q_INVOKABLE [[nodiscard]] static QString dayText(const QVariant& when);
    /// ``dayText``, then the locale's short time: "11/27/2026, 9:05 AM".
    Q_INVOKABLE [[nodiscard]] static QString momentText(const QVariant& when);
};

}  // namespace seventhslide::app
