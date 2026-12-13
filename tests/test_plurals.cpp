// The English forms of the strings that count (plurals.hpp), which the tests'
// application has as the program's does: one of a thing, and many.

#include <catch2/catch_test_macros.hpp>

#include "plurals.hpp"
#include "test_qt_app.hpp"

#include <QCoreApplication>
#include <QString>

namespace {

QString counted(const char* context, const char* source, int n)
{
    return QCoreApplication::translate(context, source, nullptr, n);
}

}  // namespace

TEST_CASE("A count reads as English says it: one file, three files", "[plurals]")
{
    seventhslide::test::ensure_qt_application();
    // A C++ string, by its class.
    const char* const output = "seventhslide::app::OutputSettingsController";
    CHECK(counted(output, "%n theme(s)", 1) == QStringLiteral("1 theme"));
    CHECK(counted(output, "%n theme(s)", 3) == QStringLiteral("3 themes"));
    // A QML string, by its file's name; none is many.
    CHECK(counted("TableNameCell", "%n item(s)", 1) == QStringLiteral("1 item"));
    CHECK(counted("TableNameCell", "%n item(s)", 0) == QStringLiteral("0 items"));
    // A form whose verb follows the count.
    CHECK(counted("FreeformImportDialog", "%n font(s) are being added.", 1)
          == QStringLiteral("1 font is being added."));
    // One whose one's form says no number.
    CHECK(counted("seventhslide::app::FontController", "It replaced %n style(s) the library had.", 1)
          == QStringLiteral("It replaced a style the library had."));
    // A string marked for later, counted where it is translated.
    CHECK(counted("CollaborationLog", "%Ln song(s)", 1) == QStringLiteral("1 song"));
    CHECK(counted("CollaborationLog", "%Ln song(s)", 2) == QStringLiteral("2 songs"));
    // The sync words its own counts: its strings are not in the file.
    CHECK(counted("seventhslide::app::SyncController", "Downloading %n file(s)", 1)
          == QStringLiteral("Downloading 1 file(s)"));
}

TEST_CASE("The plural forms are in the program", "[plurals]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::app::EnglishPlurals plurals;
    CHECK(plurals.installed());
}
