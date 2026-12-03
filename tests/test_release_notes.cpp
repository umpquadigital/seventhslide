// One release's notes, by its version. A folder stands in for GitHub, so
// nothing goes online.

#include <catch2/catch_test_macros.hpp>

#include "release_notes.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QString>
#include <QUrl>
#include <QVariantMap>

#include <filesystem>
#include <fstream>
#include <string>

using seventhslide::app::ReleaseNotes;

namespace {

struct Folder {
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    ReleaseNotes notes;

    Folder() { notes.set_base(QUrl::fromLocalFile(QString::fromStdString(dir.path.string()) + QStringLiteral("/"))); }
    /// GitHub's reply for ``tag``: the release ``version``.
    void reply(const std::string& tag, const std::string& version) const
    {
        std::ofstream{dir.path / tag}
            << R"({"tag_name": "v)" << version << R"(", "body": "## New\n\n- A **thing**\n", "html_url": )"
            << R"("https://github.com/umpquadigital/seventhslide/releases/tag/v)" << version << "\"}";
    }
    bool come()
    {
        return seventhslide::test::wait_until([&] { return !notes.notes().isEmpty(); }, 5000);
    }
};

}  // namespace

TEST_CASE("A release's notes are read by its version, and kept", "[app][update]")
{
    Folder f;
    f.reply("v1.4.0", "1.4.0");
    CHECK(f.notes.pageUrl().isEmpty());
    f.notes.setVersion(QStringLiteral("1.4.0"));
    CHECK(f.notes.pageUrl() == QStringLiteral("https://github.com/umpquadigital/seventhslide/releases/tag/v1.4.0"));
    CHECK(f.notes.notes().isEmpty());
    REQUIRE(f.come());
    REQUIRE(f.notes.notes().size() == 2);
    CHECK(f.notes.notes()[0].toMap().value(QStringLiteral("kind")) == QStringLiteral("heading"));
    CHECK(f.notes.notes()[1].toMap().value(QStringLiteral("text")) == QStringLiteral("A thing"));
    // Of another version, none of them; of this one again, at once.
    f.notes.setVersion({});
    CHECK(f.notes.notes().isEmpty());
    CHECK(f.notes.pageUrl().isEmpty());
    std::filesystem::remove(f.dir.path / "v1.4.0");
    f.notes.setVersion(QStringLiteral("1.4.0"));
    CHECK(f.notes.notes().size() == 2);
}

TEST_CASE("Notes that could not be read are asked for again as the version is set again", "[app][update]")
{
    Folder f;
    SECTION("nothing is published there") {}
    SECTION("the reply is another release")
    {
        f.reply("v1.4.0", "1.5.0");
    }
    f.notes.setVersion(QStringLiteral("1.4.0"));
    seventhslide::test::run_events_for(150);
    CHECK(f.notes.notes().isEmpty());
    f.reply("v1.4.0", "1.4.0");
    f.notes.setVersion({});
    f.notes.setVersion(QStringLiteral("1.4.0"));
    CHECK(f.come());
}

TEST_CASE("What is no version is not looked for", "[app][update]")
{
    Folder f;
    f.reply("v1.4.0", "1.4.0");
    f.notes.setVersion(QStringLiteral("../v1.4.0"));
    seventhslide::test::run_events_for(150);
    CHECK(f.notes.notes().isEmpty());
    CHECK(f.notes.pageUrl().isEmpty());
}
