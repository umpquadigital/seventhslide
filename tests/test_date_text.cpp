// Dates and times as people type them (DateText), the rules the service,
// entry and machine-update windows read their fields by.

#include <catch2/catch_test_macros.hpp>

#include "date_text.hpp"

#include <QLocale>
#include <QMetaType>
#include <QString>
#include <QVariant>

using seventhslide::app::DateText;

namespace {

/// Whether ``v`` is the null a refused date or time is, as QML's ``null``.
bool is_null(const QVariant& v)
{
    return v.metaType().id() == QMetaType::Nullptr;
}

/// The app's locale is ``locale`` while it lives.
class AppLocale {
public:
    explicit AppLocale(const QLocale& locale) { QLocale::setDefault(locale); }
    ~AppLocale() { QLocale::setDefault(saved_); }
    AppLocale(const AppLocale&) = delete;
    AppLocale& operator=(const AppLocale&) = delete;

private:
    QLocale saved_;
};

}  // namespace

TEST_CASE("DateText: times as people type them", "[app][date-text]")
{
    const AppLocale us(QLocale(QLocale::English, QLocale::UnitedStates));
    CHECK(DateText::parseTime(QStringLiteral("7:30 pm")) == QStringLiteral("19:30"));
    CHECK(DateText::parseTime(QStringLiteral("7:30 PM")) == QStringLiteral("19:30"));
    CHECK(DateText::parseTime(QStringLiteral("930")) == QStringLiteral("09:30"));
    CHECK(DateText::parseTime(QStringLiteral("730pm")) == QStringLiteral("19:30"));
    CHECK(DateText::parseTime(QStringLiteral("7pm")) == QStringLiteral("19:00"));
    CHECK(DateText::parseTime(QStringLiteral("7 p.m.")) == QStringLiteral("19:00"));
    CHECK(DateText::parseTime(QStringLiteral("12am")) == QStringLiteral("00:00"));
    CHECK(DateText::parseTime(QStringLiteral("12pm")) == QStringLiteral("12:00"));
    CHECK(DateText::parseTime(QStringLiteral("19:05")) == QStringLiteral("19:05"));
    CHECK(DateText::parseTime(QStringLiteral("19:05:00")) == QStringLiteral("19:05"));
    CHECK(DateText::parseTime(QStringLiteral("  ")).toString().isEmpty());
    CHECK_FALSE(is_null(DateText::parseTime(QStringLiteral(""))));
    CHECK(is_null(DateText::parseTime(QStringLiteral("25:00"))));
    CHECK(is_null(DateText::parseTime(QStringLiteral("13pm"))));
    CHECK(is_null(DateText::parseTime(QStringLiteral("0am"))));
    CHECK(is_null(DateText::parseTime(QStringLiteral("7:60"))));
    CHECK(is_null(DateText::parseTime(QStringLiteral("noon"))));
}

TEST_CASE("DateText: a time as the locale writes it is read, and written", "[app][date-text]")
{
    const AppLocale korean(QLocale(QLocale::Korean, QLocale::SouthKorea));
    const QString evening = DateText::timeExample(19, 30);
    CHECK(DateText::parseTime(evening) == QStringLiteral("19:30"));
    CHECK(DateText::timeText(QStringLiteral("19:30")) == evening);
    CHECK(DateText::timeText(QStringLiteral("")).isEmpty());
    CHECK(DateText::timeText(QStringLiteral("7pm")).isEmpty());
}

TEST_CASE("DateText: dates as typed in their three fields", "[app][date-text]")
{
    // A two-digit year is this century's.
    CHECK(DateText::dateOf(QStringLiteral("3"), QStringLiteral("4"), QStringLiteral("2026"))
          == QStringLiteral("2026-04-03"));
    CHECK(DateText::dateOf(QStringLiteral("03"), QStringLiteral("04"), QStringLiteral("26"))
          == QStringLiteral("2026-04-03"));
    CHECK(DateText::dateOf(QStringLiteral(" 29 "), QStringLiteral("2"), QStringLiteral("2028"))
          == QStringLiteral("2028-02-29"));
    const QVariant none = DateText::dateOf(QString(), QString(), QString());
    CHECK(none.toString().isEmpty());
    CHECK_FALSE(is_null(none));
    CHECK(is_null(DateText::dateOf(QStringLiteral("3"), QStringLiteral("4"), QString())));
    CHECK(is_null(DateText::dateOf(QStringLiteral("30"), QStringLiteral("2"), QStringLiteral("2026"))));
    CHECK(is_null(DateText::dateOf(QStringLiteral("1"), QStringLiteral("13"), QStringLiteral("2026"))));
    CHECK(is_null(DateText::dateOf(QStringLiteral("1"), QStringLiteral("1"), QStringLiteral("202"))));
    CHECK(is_null(DateText::dateOf(QStringLiteral("1"), QStringLiteral("1"), QStringLiteral("0999"))));
    CHECK(is_null(DateText::dateOf(QStringLiteral("1"), QStringLiteral("x"), QStringLiteral("2026"))));

    CHECK(DateText::tidyPart(QStringLiteral("D"), QStringLiteral("4")) == QStringLiteral("04"));
    CHECK(DateText::tidyPart(QStringLiteral("M"), QStringLiteral("12")) == QStringLiteral("12"));
    CHECK(DateText::tidyPart(QStringLiteral("M"), QStringLiteral("0")) == QStringLiteral("0"));
    CHECK(DateText::tidyPart(QStringLiteral("Y"), QStringLiteral("26")) == QStringLiteral("2026"));
    CHECK(DateText::tidyPart(QStringLiteral("Y"), QStringLiteral("2026")) == QStringLiteral("2026"));

    const auto parts = DateText::partsOf(QStringLiteral("2026-04-03"));
    CHECK(parts.value(QStringLiteral("D")) == QStringLiteral("03"));
    CHECK(parts.value(QStringLiteral("M")) == QStringLiteral("04"));
    CHECK(parts.value(QStringLiteral("Y")) == QStringLiteral("2026"));
    CHECK(DateText::partsOf(QStringLiteral("2026-4-3")).value(QStringLiteral("Y")).toString().isEmpty());

    CHECK(DateText::typedDate(QStringLiteral("30"), QStringLiteral("2"), QStringLiteral("26"),
                              QStringLiteral("MDY"), QStringLiteral("/"))
          == QStringLiteral("02/30/2026"));
    CHECK(DateText::typedDate(QStringLiteral("30"), QStringLiteral("2"), QStringLiteral("26"),
                              QStringLiteral("DMY"), QStringLiteral("."))
          == QStringLiteral("30.02.2026"));
}

TEST_CASE("DateText: the fields' order and what is between them follow the locale's date",
          "[app][date-text]")
{
    CHECK(DateText::order_of(QStringLiteral("M/d/yy")) == QStringLiteral("MDY"));
    CHECK(DateText::order_of(QStringLiteral("dd.MM.yy")) == QStringLiteral("DMY"));
    CHECK(DateText::order_of(QStringLiteral("yyyy-MM-dd")) == QStringLiteral("YMD"));
    CHECK(DateText::order_of(QStringLiteral("MMMM yyyy")) == QStringLiteral("MDY"));
    CHECK(DateText::separator_of(QStringLiteral("dd.MM.yy")) == QStringLiteral("."));
    CHECK(DateText::separator_of(QStringLiteral("d MMM yyyy")) == QStringLiteral("/"));
    CHECK(DateText::separator_of(QStringLiteral("d. M. yyyy")) == QStringLiteral("."));
    CHECK(DateText::separator_of(QStringLiteral("yy. M. d.")) == QStringLiteral("."));
    CHECK(DateText::separator_of(QStringLiteral("d\u200F/M\u200F/y")) == QStringLiteral("/"));

    const AppLocale us(QLocale(QLocale::English, QLocale::UnitedStates));
    CHECK(DateText::dateOrder() == QStringLiteral("MDY"));
    CHECK(DateText::dateSeparator() == QStringLiteral("/"));
}
