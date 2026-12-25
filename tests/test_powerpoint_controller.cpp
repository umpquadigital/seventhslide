// A PowerPoint presentation brought in as an image folder, end to end in a
// library. A script stands in for PowerPoint, writing the slides' pictures
// where PowerPoint would; what PowerPoint itself is asked is not run here.

#include <catch2/catch_test_macros.hpp>

#include "facade_helpers.hpp"
#include "fake_tool.hpp"
#include "media_controller.hpp"
#include "media_import_helpers.hpp"
#include "powerpoint_controller.hpp"
#include "powerpoint_export.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/db/media_repository.hpp>

#include <QColor>
#include <QImage>
#include <QSignalSpy>
#include <QString>
#include <QTest>
#include <QVariantMap>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace MediaKindQml = seventhslide::app::MediaKindQml;
namespace fs = std::filesystem;
namespace powerpoint = seventhslide::app::powerpoint;
using seventhslide::app::PowerPointController;
using seventhslide::db::MediaKind;
using seventhslide::test::any_staging;

namespace {

/// A picture as PowerPoint would leave one: ``<n>.png``.
void write_slide(const fs::path& dir, const std::string& name)
{
    fs::create_directories(dir);
    QImage picture(16, 9, QImage::Format_RGB32);
    picture.fill(QColor(20, 40, 60));
    REQUIRE(picture.save(QString::fromStdString((dir / name).string()), "PNG"));
}

struct Library {
    seventhslide::test::TempDir dir;
    seventhslide::test::DiskFacade facade{dir.path};
    fs::path presentation;

    /// PowerPoint's stand-in runs ``body`` (sh) with the presentation and the
    /// folder to write into as $1 and $2.
    explicit Library(const std::string& body)
    {
        presentation = dir.path / "Easter Sunday.pptx";
        std::ofstream{presentation} << "a presentation";
        const fs::path program = seventhslide::test::need_fake_tool(dir.path / "bin", "powerpoint", body);
        facade.powerPoint()->set_export_job_for_tests(
            [program](const fs::path& source, const fs::path& out_dir) {
                return seventhslide::app::ToolJobSpec{.tool = std::string(powerpoint::k_tool),
                                                      .program = program,
                                                      .args = {source.string(), out_dir.string()}};
            });
    }

    /// The stand-in copies the pictures in ``made`` (left there by
    /// ``write_slide``) to where it is told.
    [[nodiscard]] static std::string copying(const fs::path& made)
    {
        return "cp \"" + made.generic_string() + "\"/*.png \"$2\"\necho 'SSSLIDE 1 1'\n";
    }

    QVariantMap import_into(qint64 folder)
    {
        auto& powerPoint = *facade.powerPoint();
        const qint64 id = powerPoint.importSlides(
            QString::fromStdString(presentation.string()), folder);
        return seventhslide::test::wait_for_reply<QVariantMap>(
            powerPoint, &PowerPointController::importFinished, id,
            seventhslide::test::k_tool_wait_ms);
    }
};

}  // namespace

TEST_CASE("A slide's progress line says how far PowerPoint is", "[app][powerpoint]")
{
    CHECK(powerpoint::progress_of("SSSLIDE 3 12") == 0.25);
    CHECK(powerpoint::progress_of("  SSSLIDE 12 12\r") == 1.0);
    CHECK_FALSE(powerpoint::progress_of("SSSLIDE 3 0"));
    CHECK_FALSE(powerpoint::progress_of("SSSLIDE -5 10"));
    CHECK_FALSE(powerpoint::progress_of("SSSLIDE three 12"));
    CHECK_FALSE(powerpoint::progress_of("SSSLIDE 3"));
    CHECK_FALSE(powerpoint::progress_of("Slide 3 of 12"));
}

TEST_CASE("The slides' pictures are taken in slide order, and nothing else", "[app][powerpoint]")
{
    const seventhslide::test::TempDir dir;
    for (const char* name : {"10.png", "2.png", "1.png", "0.png", "notes.png", "3.jpg"}) {
        std::ofstream{dir.path / name} << "x";
    }
    std::vector<int> numbers;
    for (const auto& picture : powerpoint::slide_pictures(dir.path)) {
        numbers.push_back(picture.number);
        CHECK(picture.path.parent_path() == dir.path);
    }
    CHECK(numbers == std::vector<int>{1, 2, 10});
}

TEST_CASE("What PowerPoint printed on failing is put in words for the operator",
          "[app][powerpoint]")
{
    CHECK(powerpoint::failure_text("SSOPEN\n").contains(QStringLiteral("open in PowerPoint")));
    CHECK(powerpoint::failure_text("Exception from HRESULT: 0x80004005")
          == QStringLiteral("PowerPoint could not make pictures of the slides."));
}

TEST_CASE("A presentation comes in as an image folder named for it, its slides in order",
          "[app][powerpoint]")
{
    const seventhslide::test::TempDir made;
    for (const char* name : {"1.png", "2.png", "10.png"}) {
        write_slide(made.path, name);
    }
    Library lib(Library::copying(made.path));
    auto& media = *lib.facade.media();
    const qint64 guests = media.library(MediaKindQml::Image)->createFolder(QStringLiteral("Guests"));
    REQUIRE(guests > 0);

    const auto result = lib.import_into(guests);
    INFO(result.value(QStringLiteral("error")).toString().toStdString());
    REQUIRE(result.value(QStringLiteral("ok")).toBool());
    CHECK(result.value(QStringLiteral("parentId")).toLongLong() == guests);
    const qint64 folder = result.value(QStringLiteral("folderId")).toLongLong();
    auto& repo = *media.media_repo();
    const auto made_folder = repo.folders(MediaKind::Image).get(folder);
    REQUIRE(made_folder.has_value());
    CHECK(made_folder->name == "Easter Sunday");
    CHECK(made_folder->parent_id == guests);

    std::vector<std::string> titles;
    for (const auto& filename : repo.list_folder_filenames(MediaKind::Image, folder)) {
        const auto file = repo.get_file(MediaKind::Image, filename);
        REQUIRE(file.has_value());
        titles.push_back(file->title());
    }
    CHECK(titles == std::vector<std::string>{"Slide 1.png", "Slide 2.png", "Slide 10.png"});
    CHECK_FALSE(any_staging(lib.facade, MediaKind::Image));
    CHECK(lib.facade.powerPoint()->jobs().isEmpty());

    // The same presentation again: a folder of its own beside the first.
    const auto again = lib.import_into(guests);
    REQUIRE(again.value(QStringLiteral("ok")).toBool());
    const auto second = repo.folders(MediaKind::Image).get(again.value(QStringLiteral("folderId")).toLongLong());
    REQUIRE(second.has_value());
    CHECK(second->name == "Easter Sunday 2");
}

TEST_CASE("A presentation open in PowerPoint is refused, and nothing is left", "[app][powerpoint]")
{
    Library lib("echo 'SSOPEN' >&2\nexit 1\n");
    const auto result = lib.import_into(-1);
    CHECK_FALSE(result.value(QStringLiteral("ok")).toBool());
    CHECK(result.value(QStringLiteral("error")).toString()
          == QStringLiteral("This presentation is open in PowerPoint. Close it there, then try again."));
    CHECK(lib.facade.media()->media_repo()->folders(MediaKind::Image).children(std::nullopt).empty());
    CHECK_FALSE(any_staging(lib.facade, MediaKind::Image));
}

TEST_CASE("A presentation that makes no pictures makes no folder", "[app][powerpoint]")
{
    Library lib("echo 'SSSLIDE 1 1'\n");
    const auto result = lib.import_into(-1);
    CHECK_FALSE(result.value(QStringLiteral("ok")).toBool());
    CHECK(result.value(QStringLiteral("error")).toString()
          == QStringLiteral("PowerPoint made no pictures of the slides."));
    CHECK(lib.facade.media()->media_repo()->folders(MediaKind::Image).children(std::nullopt).empty());
    CHECK_FALSE(any_staging(lib.facade, MediaKind::Image));
}

TEST_CASE("A presentation whose slides the library refuses leaves none of them", "[app][powerpoint]")
{
    const seventhslide::test::TempDir made;
    for (const char* name : {"1.png", "2.png", "3.png"}) {
        write_slide(made.path, name);
    }
    Library lib(Library::copying(made.path));
    // The first two slides are in when the third is refused.
    auto& db = *lib.facade.open_library().database();
    db.exec("CREATE TEMP TRIGGER refuse BEFORE INSERT ON image_files "
            "WHEN NEW.display_name = 'Slide 3.png' "
            "BEGIN SELECT RAISE(ABORT, 'the disk is full'); END");
    CHECK_FALSE(lib.import_into(-1).value(QStringLiteral("ok")).toBool());
    auto& repo = *lib.facade.media()->media_repo();
    CHECK(repo.folders(MediaKind::Image).children(std::nullopt).empty());
    CHECK(repo.list_files(MediaKind::Image, false).empty());
    CHECK(fs::is_empty(lib.facade.media_root() / "images"));

    // The same presentation, let in.
    db.exec("DROP TRIGGER refuse");
    CHECK(lib.import_into(-1).value(QStringLiteral("ok")).toBool());
    CHECK(repo.list_files(MediaKind::Image, false).size() == 3);
}

TEST_CASE("A presentation that is not there is refused", "[app][powerpoint]")
{
    Library lib("exit 0\n");
    lib.presentation = lib.dir.path / "Gone.pptx";
    const auto result = lib.import_into(-1);
    CHECK_FALSE(result.value(QStringLiteral("ok")).toBool());
    CHECK(result.value(QStringLiteral("error")).toString()
          == QStringLiteral("That presentation is not there any more."));
    CHECK(lib.facade.powerPoint()->jobs().isEmpty());
}

TEST_CASE("An import can be stopped, and leaves nothing behind", "[app][powerpoint]")
{
    Library lib("printf x > \"$2/1.png\"\necho 'SSSLIDE 1 4'\nsleep 30\n");
    auto& powerPoint = *lib.facade.powerPoint();
    QSignalSpy spy(&powerPoint, &PowerPointController::importFinished);
    powerPoint.importSlides(QString::fromStdString(lib.presentation.string()), -1);
    REQUIRE(QTest::qWaitFor([&powerPoint] { return powerPoint.progress() > 0.0; },
                            seventhslide::test::k_tool_wait_ms));
    const auto job = powerPoint.jobs()[0].toMap();
    CHECK(job.value(QStringLiteral("title")).toString() == QStringLiteral("Easter Sunday.pptx"));
    CHECK(job.value(QStringLiteral("progress")).toDouble() == 0.25);
    REQUIRE(any_staging(lib.facade, MediaKind::Image));

    powerPoint.cancelImport(job.value(QStringLiteral("id")).toLongLong());
    REQUIRE(spy.wait(seventhslide::test::k_tool_wait_ms));
    CHECK(spy[0][1].toMap().value(QStringLiteral("error")).toString() == QStringLiteral("Stopped"));
    CHECK(lib.facade.media()->media_repo()->folders(MediaKind::Image).children(std::nullopt).empty());
    CHECK_FALSE(any_staging(lib.facade, MediaKind::Image));
    CHECK(powerPoint.jobs().isEmpty());
}
