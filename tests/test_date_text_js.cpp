// Dates and times as people type them (src/ui/js/DateText.js), run through a
// real QML engine the way the dialogs load it.

#include <catch2/catch_test_macros.hpp>

#include "test_qml.hpp"

#include <QMetaObject>
#include <QString>
#include <QUrl>
#include <QVariant>

namespace {

/// DateText.js's functions, called by name.
class DateText {
public:
    DateText()
        : probe_(scene_.create(R"(
import QtQuick
import "DateText.js" as DateText
QtObject {
    function run(name, a, b, c) {
        if (name === "parseTime")
            return DateText.parseTime(a, Qt.locale("en_US"))
        return DateText[name](a, b, c)
    }
}
)",
                               QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR)
                                                   + QStringLiteral("/js/DateTextProbe.qml"))))
    {
        REQUIRE(probe_ != nullptr);
    }

    [[nodiscard]] QVariant call(const char* name, const char* a, const char* b = "", const char* c = "") const
    {
        QVariant out;
        REQUIRE(QMetaObject::invokeMethod(probe_, "run", Q_RETURN_ARG(QVariant, out),
                                          Q_ARG(QVariant, QString::fromUtf8(name)),
                                          Q_ARG(QVariant, QString::fromUtf8(a)),
                                          Q_ARG(QVariant, QString::fromUtf8(b)),
                                          Q_ARG(QVariant, QString::fromUtf8(c))));
        return out;
    }

private:
    seventhslide::test::QmlScene scene_;
    QObject* probe_ = nullptr;
};

}  // namespace

TEST_CASE("DateText.js: times as people type them", "[ui][date-text]")
{
    const DateText text;
    CHECK(text.call("parseTime", "7:30 pm") == QStringLiteral("19:30"));
    CHECK(text.call("parseTime", "930") == QStringLiteral("09:30"));
    CHECK(text.call("parseTime", "12am") == QStringLiteral("00:00"));
    CHECK(text.call("parseTime", "19:05") == QStringLiteral("19:05"));
    CHECK(text.call("parseTime", "19:05:00") == QStringLiteral("19:05"));
    CHECK(text.call("parseTime", "").toString().isEmpty());
    CHECK(text.call("parseTime", "25:00").isNull());
    CHECK(text.call("parseTime", "13pm").isNull());
}

TEST_CASE("DateText.js: dates as typed in their three fields", "[ui][date-text]")
{
    const DateText text;
    // A two-digit year is this century's.
    CHECK(text.call("dateOf", "3", "4", "2026") == QStringLiteral("2026-04-03"));
    CHECK(text.call("dateOf", "03", "04", "26") == QStringLiteral("2026-04-03"));
    CHECK(text.call("dateOf", "29", "2", "2028") == QStringLiteral("2028-02-29"));
    CHECK(text.call("dateOf", "", "", "").toString().isEmpty());
    CHECK_FALSE(text.call("dateOf", "", "", "").isNull());
    CHECK(text.call("dateOf", "3", "4", "").isNull());
    CHECK(text.call("dateOf", "30", "2", "2026").isNull());
    CHECK(text.call("dateOf", "1", "13", "2026").isNull());
    CHECK(text.call("dateOf", "1", "1", "202").isNull());

    CHECK(text.call("tidyPart", "D", "4") == QStringLiteral("04"));
    CHECK(text.call("tidyPart", "M", "12") == QStringLiteral("12"));
    CHECK(text.call("tidyPart", "Y", "26") == QStringLiteral("2026"));
    CHECK(text.call("tidyPart", "Y", "2026") == QStringLiteral("2026"));
}

TEST_CASE("DateText.js: the fields' order and what is between them follow the locale's date", "[ui][date-text]")
{
    const DateText text;
    CHECK(text.call("orderOf", "M/d/yy") == QStringLiteral("MDY"));
    CHECK(text.call("orderOf", "dd.MM.yy") == QStringLiteral("DMY"));
    CHECK(text.call("orderOf", "yyyy-MM-dd") == QStringLiteral("YMD"));
    CHECK(text.call("separatorOf", "dd.MM.yy") == QStringLiteral("."));
    CHECK(text.call("separatorOf", "d MMM yyyy") == QStringLiteral("/"));
    CHECK(text.call("separatorOf", "d. M. yyyy") == QStringLiteral("."));
    CHECK(text.call("separatorOf", "yy. M. d.") == QStringLiteral("."));
    CHECK(text.call("separatorOf", "d\u200F/M\u200F/y") == QStringLiteral("/"));
}
