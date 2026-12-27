// Download from the internet, end to end in a library: a link looked up,
// downloaded into a staging folder, and its files taken in. A script stands
// in for yt-dlp, so nothing here goes online.

#include <catch2/catch_test_macros.hpp>

#include "download_controller.hpp"
#include "facade_helpers.hpp"
#include "media_import_helpers.hpp"
#include "fake_tool.hpp"
#include "http_stub.hpp"
#include "row_values.hpp"
#include "test_temp_dir.hpp"
#include "tool_jobs.hpp"
#include "tools_controller.hpp"
#include "ytdlp_updater.hpp"

#include <seventhslide/platform/tools.hpp>

#include <QSignalSpy>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace MediaKindQml = seventhslide::app::MediaKindQml;
namespace fs = std::filesystem;
using seventhslide::app::DownloadController;
using seventhslide::db::MediaKind;
using seventhslide::test::any_staging;
using seventhslide::test::k_tool_wait_ms;
using seventhslide::test::values_of;
using seventhslide::test::wait_for_reply;

namespace {

/// A yt-dlp that answers --version, describes a video for -J, and otherwise
/// writes a file into the folder -o names and says so. ``body`` replaces the
/// download part.
std::string fake_ytdlp(const std::string& body = {})
{
    return std::string(
               "case \" $* \" in *\" --version \"*) echo 2026.10.01; exit 0;; esac\n"
               "for a; do [ \"$a\" = -J ] && { cat <<'JSON'\n"
               R"({"id": "abc", "title": "Sunday Highlights", "uploader": "Grace Church",)"
               R"( "duration": 245, "formats": [{"vcodec": "avc1", "height": 1080},)"
               R"( {"vcodec": "avc1", "height": 720}, {"vcodec": "none"}]})"
               "\nJSON\nexit 0; }; done\n"
               "prev=; out=; ext=mp4\n"
               "for a; do [ \"$prev\" = -o ] && out=$a; [ \"$a\" = -x ] && ext=m4a; prev=$a; done\n"
               "dir=$(dirname \"$out\")\n")
           + (body.empty() ? "printf media > \"$dir/abc.$ext\"\n"
                             "echo 'SSPROG 50 100 NA NA NA NA'\n"
                             "printf 'SSFILE\\tSunday Highlights\\t%s\\n' \"$dir/abc.$ext\"\n"
                           : body);
}

struct Library {
    seventhslide::test::TempDir dir;
    seventhslide::test::DiskFacade facade{dir.path};

    /// yt-dlp installed as the system's (or, with ``managed``, as the app's
    /// own copy, its releases a folder that is not there, so no test goes
    /// online).
    explicit Library(const std::string& script = fake_ytdlp(), bool managed = false)
    {
        const fs::path where = managed ? dir.path / "tools" : dir.path / "bin";
        seventhslide::test::need_fake_tool(where, "yt-dlp", script);
        facade.tools()->set_search({.tools_dir = dir.path / "tools",
                                    .path_env = (dir.path / "bin").string(),
                                    .platform_id = seventhslide::test::tool_platform()});
        auto& updater = *facade.tools()->ytdlp();
        updater.set_release_base(QUrl::fromLocalFile(
            QString::fromStdString((dir.path / "no-release").string()) + QStringLiteral("/")));
    }

    QVariantMap lookup(const QString& url)
    {
        auto& download = *facade.download();
        return wait_for_reply<QVariantMap>(download, &DownloadController::lookupFinished,
                                           download.lookupUrl(url), k_tool_wait_ms);
    }

    QVariantMap download(const QVariantMap& options, qint64 video_folder = -1,
                         qint64 audio_folder = -1)
    {
        auto& download = *facade.download();
        const qint64 id =
            download.downloadUrl(QStringLiteral("https://v.example/abc"), options,
                                 QStringLiteral("Sunday"), video_folder, audio_folder);
        return wait_for_reply<QVariantMap>(download, &DownloadController::downloadFinished, id,
                                           k_tool_wait_ms);
    }
};

} // namespace

TEST_CASE("The dialog offers the containers and sound formats a download takes",
          "[app][download]")
{
    CHECK(values_of(DownloadController::containers(), "value")
          == QStringList{QStringLiteral("mp4"), QStringLiteral("webm"), QStringLiteral("mkv")});
    CHECK(values_of(DownloadController::audioFormats(), "value")
          == QStringList{QStringLiteral("m4a"), QStringLiteral("mp3"), QStringLiteral("opus"),
                         QStringLiteral("flac"), QStringLiteral("wav")});
    CHECK(DownloadController::containers().at(1).toMap().value(QStringLiteral("label")).toString()
          == QStringLiteral("WebM"));
    CHECK(DownloadController::audioFormats().at(2).toMap().value(QStringLiteral("label")).toString()
          == QStringLiteral("Opus"));
}

TEST_CASE("A link is looked up for its title and the heights it comes in", "[app][download]")
{
    Library lib;
    const auto info = lib.lookup(QStringLiteral("  https://v.example/abc  "));
    CHECK(info.value(QStringLiteral("ok")).toBool());
    CHECK(info.value(QStringLiteral("title")).toString() == QStringLiteral("Sunday Highlights"));
    CHECK(info.value(QStringLiteral("uploader")).toString() == QStringLiteral("Grace Church"));
    CHECK(info.value(QStringLiteral("duration")).toDouble() == 245.0);
    CHECK(info.value(QStringLiteral("heights")).toList() == QVariantList{1080, 720});
    CHECK_FALSE(info.value(QStringLiteral("playlist")).toBool());
}

TEST_CASE("A playlist is looked up for how many items it has", "[app][download]")
{
    Library lib("echo '{\"_type\": \"playlist\", \"title\": \"Easter\", \"entries\": [{}, {}]}'\n");
    const auto info = lib.lookup(QStringLiteral("https://v.example/list"));
    CHECK(info.value(QStringLiteral("ok")).toBool());
    CHECK(info.value(QStringLiteral("playlist")).toBool());
    CHECK(info.value(QStringLiteral("items")).toInt() == 2);
    CHECK(info.value(QStringLiteral("heights")).toList().isEmpty());
}

TEST_CASE("A video lands in Videos, in the folder showing, titled as the site titles it",
          "[app][download]")
{
    Library lib;
    auto& media = *lib.facade.media();
    const qint64 folder = media.library(MediaKindQml::Video)->createFolder(QStringLiteral("Clips"));
    REQUIRE(folder > 0);
    const auto result = lib.download({{QStringLiteral("maxHeight"), 720}}, folder);
    INFO(result.value(QStringLiteral("errors")).toStringList().join(" | ").toStdString());
    REQUIRE(result.value(QStringLiteral("ok")).toBool());
    const auto names = result.value(QStringLiteral("filenames")).toStringList();
    REQUIRE(names.size() == 1);
    const std::string made = names.front().toStdString();
    CHECK(made.ends_with(".mp4"));
    const auto file = media.media_repo()->get_file(MediaKind::Video, made);
    REQUIRE(file.has_value());
    CHECK(file->title() == "Sunday Highlights.mp4");
    const auto items = media.media_repo()->list_folder_filenames(MediaKind::Video, folder);
    REQUIRE(items.size() == 1);
    CHECK(items[0] == made);
    CHECK_FALSE(any_staging(lib.facade, MediaKind::Video));
    CHECK(lib.facade.download()->jobs().isEmpty());
}

TEST_CASE("Sound alone lands in Audio", "[app][download]")
{
    Library lib;
    const auto result = lib.download({{QStringLiteral("audioOnly"), true}});
    REQUIRE(result.value(QStringLiteral("ok")).toBool());
    const std::string made =
        result.value(QStringLiteral("filenames")).toStringList().front().toStdString();
    CHECK(made.ends_with(".m4a"));
    auto& repo = *lib.facade.media()->media_repo();
    REQUIRE(repo.get_file(MediaKind::Audio, made).has_value());
    CHECK(repo.get_file(MediaKind::Audio, made)->title() == "Sunday Highlights.m4a");
    CHECK(repo.list_files(MediaKind::Video).empty());
    CHECK_FALSE(any_staging(lib.facade, MediaKind::Audio));
}

TEST_CASE("Only files in the download's own folder are taken in", "[app][download]")
{
    const seventhslide::test::TempDir elsewhere;
    const fs::path outside = elsewhere.path / "secret.mp4";
    std::ofstream{outside} << "not yours";
    Library lib(fake_ytdlp("printf 'SSFILE\\tSneaky\\t%s\\n' '" + outside.string() + "'\n"));
    const auto result = lib.download({});
    CHECK_FALSE(result.value(QStringLiteral("ok")).toBool());
    CHECK(result.value(QStringLiteral("errors")).toStringList()
          == QStringList{QStringLiteral("yt-dlp finished without a file")});
    CHECK(lib.facade.media()->media_repo()->list_files(MediaKind::Video).empty());
    // Left where it was.
    CHECK(fs::exists(outside));
}

TEST_CASE("A failure says what yt-dlp said", "[app][download]")
{
    Library lib(fake_ytdlp("echo 'WARNING: something minor' >&2\n"
                           "echo 'ERROR: [youtube] abc: Unable to extract uploader id' >&2\nexit 1\n"));
    const auto result = lib.download({});
    CHECK_FALSE(result.value(QStringLiteral("ok")).toBool());
    CHECK(result.value(QStringLiteral("errors")).toStringList()
          == QStringList{QStringLiteral("[youtube] abc: Unable to extract uploader id")});
    CHECK_FALSE(any_staging(lib.facade, MediaKind::Video));
}

TEST_CASE("Only the look-up asked for last runs", "[app][download]")
{
    // One for a link with "slow" in it never ends by itself.
    Library lib("case \"$*\" in *slow*) while :; do sleep 0.1; done;; esac\n" + fake_ytdlp());
    auto& download = *lib.facade.download();
    const auto& jobs = lib.facade.tools()->jobs();
    const std::string ytdlp(seventhslide::platform::k_tool_ytdlp);
    const auto running = [&jobs, &ytdlp] { return jobs.running(ytdlp); };
    // Each answer's request, and why it found nothing.
    std::vector<std::pair<qint64, QString>> answers;
    QObject::connect(&download, &DownloadController::lookupFinished, &download,
                     [&answers](qint64 id, const QVariantMap& result) {
                         answers.emplace_back(id, result.value(QStringLiteral("error")).toString());
                     });
    const auto answered = [&answers](std::size_t count) {
        return QTest::qWaitFor([&] { return answers.size() == count; },
                               seventhslide::app::ToolJobs::k_grace_ms + k_tool_wait_ms);
    };
    const QString stopped = QStringLiteral("Stopped");

    const qint64 slow = download.lookupUrl(QStringLiteral("https://v.example/slow"));
    REQUIRE(QTest::qWaitFor(running, k_tool_wait_ms));
    SECTION("another look-up stops it, and is answered")
    {
        const qint64 next = download.lookupUrl(QStringLiteral("https://v.example/abc"));
        REQUIRE(answered(2));
        CHECK(answers == std::vector<std::pair<qint64, QString>>{{slow, stopped}, {next, {}}});
    }
    SECTION("it can be stopped, and so can one that has not started")
    {
        download.stopLookup();
        const qint64 waiting = download.lookupUrl(QStringLiteral("https://v.example/slow"));
        download.stopLookup();
        REQUIRE(answered(2));
        CHECK(std::ranges::count(answers, std::pair{slow, stopped}) == 1);
        CHECK(std::ranges::count(answers, std::pair{waiting, stopped}) == 1);
        CHECK_FALSE(jobs.has_jobs(ytdlp));
    }
}

TEST_CASE("Without yt-dlp, a lookup says so", "[app][download]")
{
    Library lib;
    seventhslide::platform::ToolSearch nowhere;
    nowhere.platform_id = "linux";
    lib.facade.tools()->set_search(nowhere);
    const auto info = lib.lookup(QStringLiteral("https://v.example/abc"));
    CHECK_FALSE(info.value(QStringLiteral("ok")).toBool());
    CHECK(info.value(QStringLiteral("error")).toString().contains(QStringLiteral("Settings › Updates & Tools")));
}

TEST_CASE("A download can be stopped, and leaves nothing behind", "[app][download]")
{
    Library lib(fake_ytdlp("printf part > \"$dir/abc.mp4.part\"\n"
                           "echo 'SSPROG 25 100 NA NA NA NA'\nsleep 30\n"));
    auto& download = *lib.facade.download();
    QSignalSpy spy(&download, &DownloadController::downloadFinished);
    download.downloadUrl(QStringLiteral("https://v.example/abc"), {}, QStringLiteral("Sunday"),
                         -1, -1);
    REQUIRE(QTest::qWaitFor([&download] { return download.progress() > 0.0; }, seventhslide::test::k_tool_wait_ms));
    const auto job = download.jobs()[0].toMap();
    CHECK(job.value(QStringLiteral("title")).toString() == QStringLiteral("Sunday"));
    CHECK(job.value(QStringLiteral("running")).toBool());
    CHECK(job.value(QStringLiteral("progress")).toDouble() == 0.25);
    REQUIRE(any_staging(lib.facade, MediaKind::Video));

    download.cancelDownload(job.value(QStringLiteral("id")).toLongLong());
    REQUIRE(spy.wait(seventhslide::test::k_tool_wait_ms));
    CHECK(spy[0][1].toMap().value(QStringLiteral("errors")).toStringList()
          == QStringList{QStringLiteral("Stopped")});
    CHECK_FALSE(any_staging(lib.facade, MediaKind::Video));
    CHECK(download.jobs().isEmpty());
}

TEST_CASE("A download waiting for yt-dlp's update stops at once when stopped", "[app][download]")
{
    Library lib(fake_ytdlp(), true);
    // The app's own copy is being updated, and the update gets no answer.
    seventhslide::test::HttpStub github;
    lib.facade.tools()->ytdlp()->set_release_base(github.url());
    lib.facade.tools()->ytdlp()->update();
    auto& download = *lib.facade.download();
    QSignalSpy spy(&download, &DownloadController::downloadFinished);
    const qint64 id = download.downloadUrl(QStringLiteral("https://v.example/abc"), {},
                                           QStringLiteral("Sunday"), -1, -1);
    REQUIRE(QTest::qWaitFor([&github] { return github.connections() > 0; }, 5000));
    REQUIRE_FALSE(download.jobs().isEmpty());
    CHECK_FALSE(download.jobs()[0].toMap().value(QStringLiteral("running")).toBool());

    download.cancelDownload(id);
    // Told from the event loop, as every outcome is, not from within the call.
    CHECK(spy.isEmpty());
    REQUIRE(spy.wait(2000));
    CHECK(spy[0][0].toLongLong() == id);
    CHECK(spy[0][1].toMap().value(QStringLiteral("errors")).toStringList()
          == QStringList{QStringLiteral("Stopped")});
    CHECK(download.jobs().isEmpty());

    // The update ends, and nothing starts.
    emit lib.facade.tools()->ytdlp()->finished();
    CHECK_FALSE(lib.facade.tools()->jobs().has_jobs(seventhslide::platform::k_tool_ytdlp));
    CHECK_FALSE(any_staging(lib.facade, MediaKind::Video));
}

TEST_CASE("A download waiting for yt-dlp's update does not start once its library has closed", "[app][download]")
{
    Library lib(fake_ytdlp(), true);
    // The app's own copy is being updated, and the update gets no answer.
    seventhslide::test::HttpStub github;
    lib.facade.tools()->ytdlp()->set_release_base(github.url());
    lib.facade.tools()->ytdlp()->update();
    auto& download = *lib.facade.download();
    QSignalSpy spy(&download, &DownloadController::downloadFinished);
    download.downloadUrl(QStringLiteral("https://v.example/abc"), {}, QStringLiteral("Sunday"), -1, -1);
    const fs::path videos = lib.facade.media_root() / seventhslide::db::media_subdir(MediaKind::Video);
    static_cast<seventhslide::app::ILibrarySwitcher&>(lib.facade).close_library();

    emit lib.facade.tools()->ytdlp()->finished();
    CHECK_FALSE(lib.facade.tools()->jobs().has_jobs(seventhslide::platform::k_tool_ytdlp));
    CHECK_FALSE(fs::exists(videos));
    REQUIRE(spy.size() == 1);
    CHECK_FALSE(spy[0][1].toMap().value(QStringLiteral("ok")).toBool());
    CHECK(download.jobs().isEmpty());
}
