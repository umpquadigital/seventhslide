// The app's own yt-dlp: installed, checked and updated from a release, and
// only ever replaced by a build whose checksum matches, when asked. A file://
// folder (or a server on this computer) stands in for yt-dlp's release page,
// so nothing here goes online.

#include <catch2/catch_test_macros.hpp>

#include "fake_tool.hpp"
#include "file_test_helpers.hpp"
#include "http_stub.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "tools_controller.hpp"
#include "ytdlp_updater.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QNetworkReply>
#include <QSettings>
#include <QSignalSpy>
#include <QSysInfo>
#include <QTest>
#include <QUrl>

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/media/ytdlp.hpp>
#include <seventhslide/platform/tools.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <tuple>

namespace fs = std::filesystem;
using seventhslide::app::ToolsController;
using seventhslide::app::YtdlpUpdater;
using seventhslide::crypto::sha256_hex;
using seventhslide::platform::ToolSource;
using seventhslide::test::read_file;
using seventhslide::test::tool_platform;

namespace {

/// The release's build for this computer: yt-dlp_linux, yt-dlp.exe, ...
std::string release_asset()
{
    return seventhslide::media::ytdlp_release_asset(
        tool_platform(), QSysInfo::currentCpuArchitecture().toStdString());
}

/// A release folder holding ``build`` as this computer's asset
/// (release_asset()), and a SHA2-256SUMS that lists ``listed`` for it (the
/// build's own digest by default) beside another build's.
void publish(const fs::path& release, const std::string& build, std::string listed = {})
{
    fs::create_directories(release);
    std::ofstream{release / release_asset(), std::ios::binary} << build;
    if (listed.empty()) {
        listed = sha256_hex(build);
    }
    std::ofstream{release / "SHA2-256SUMS"} << sha256_hex("other") << "  yt-dlp_other\n"
                                            << listed << "  " << release_asset() << "\n";
}

struct Fixture {
    seventhslide::test::TempDir tmp;
    ToolsController tools;
    YtdlpUpdater& updater;

    Fixture()
        : tools([this] {
            seventhslide::test::ensure_qt_application();
            seventhslide::platform::ToolSearch search;
            search.platform_id = tool_platform();
            search.tools_dir = tmp.path / "tools";
            return search;
        }())
        , updater(*tools.ytdlp())
    {
        updater.set_release_base(QUrl::fromLocalFile(
            QString::fromStdString((tmp.path / "release").string()) + QStringLiteral("/")));
        for (const char* key : {"tools/ytdlpChecked", "tools/ytdlpAutoCheck", "tools/ytdlpNewer",
                                "tools/ytdlpNewerVersion"}) {
            QSettings().remove(QString::fromLatin1(key));
        }
    }

    /// ``check`` and wait for its outcome.
    std::pair<bool, QString> check()
    {
        QSignalSpy finished(&updater, &YtdlpUpdater::finished);
        updater.check();
        REQUIRE(finished.wait(10000));
        return {finished[0][0].toBool(), finished[0][1].toString()};
    }

    /// ``update`` and wait for its outcome.
    std::pair<bool, QString> update()
    {
        QSignalSpy finished(&updater, &YtdlpUpdater::finished);
        updater.update();
        REQUIRE(finished.wait(10000));
        return {finished[0][0].toBool(), finished[0][1].toString()};
    }

    /// Publish ``build``, and install it or update to it.
    void install(const std::string& build)
    {
        publish(tmp.path / "release", build);
        REQUIRE(update().first);
    }

    /// Wait for the versions an install reads (it finds the tools again)
    /// to be read: until then, uninstall refuses.
    void settle()
    {
        REQUIRE(QTest::qWaitFor([this] { return !tools.jobs().busy(); }, 10000));
    }
};

const std::string k_build_a = "#!/bin/sh\necho 2026.10.01\n";
const std::string k_build_b = "#!/bin/sh\necho 2026.10.22\n";

} // namespace

TEST_CASE("yt-dlp is installed from its release, then found as the app's own", "[ytdlp][updater]")
{
    Fixture f;
    publish(f.tmp.path / "release", k_build_a);
    CHECK_FALSE(f.updater.installed());

    const auto [ok, message] = f.update();
    CHECK(ok);
    CHECK(message == QStringLiteral("Installed"));
    REQUIRE(f.updater.installed());
    CHECK(read_file(f.updater.managed_path()) == k_build_a);
    CHECK_FALSE(fs::exists(f.tmp.path / "tools" / ".yt-dlp.download"));
    // Found first, ahead of any other copy.
    const auto found = f.tools.location("yt-dlp");
    REQUIRE(found.has_value());
    CHECK(found->source == ToolSource::Managed);
    CHECK_FALSE(f.updater.busy());
}

TEST_CASE("A copy that matches the release is up to date; a newer release replaces it",
          "[ytdlp][updater]")
{
    Fixture f;
    f.install(k_build_a);

    auto [ok, message] = f.update();
    CHECK(ok);
    CHECK(message == QStringLiteral("Up to date"));
    CHECK_FALSE(f.updater.available());

    publish(f.tmp.path / "release", k_build_b);
    std::tie(ok, message) = f.update();
    CHECK(ok);
    CHECK(message == QStringLiteral("Updated"));
    CHECK(read_file(f.updater.managed_path()) == k_build_b);
}

TEST_CASE("A download that does not match the published checksum is never used",
          "[ytdlp][updater]")
{
    Fixture f;
    f.install(k_build_a);

    // The release says one thing, and serves another.
    publish(f.tmp.path / "release", k_build_b, sha256_hex("something else"));
    const auto [ok, message] = f.update();
    CHECK_FALSE(ok);
    CHECK(message.contains(QStringLiteral("checksum")));
    CHECK(read_file(f.updater.managed_path()) == k_build_a);
    CHECK_FALSE(fs::exists(f.tmp.path / "tools" / ".yt-dlp.download"));
}

TEST_CASE("A check that gets no answer gives up, and says so", "[ytdlp][updater]")
{
    Fixture f;
    f.install(k_build_a);

    // A network that takes the request and never answers.
    seventhslide::test::HttpStub github;
    f.updater.set_release_base(github.url());
    f.updater.set_transfer_timeout(std::chrono::milliseconds(300));
    const auto [ok, message] = f.check();
    CHECK_FALSE(ok);
    CHECK(message.contains(QStringLiteral("did not answer")));
    CHECK(f.updater.action() == QStringLiteral("check"));
    CHECK(f.updater.status() == message);
    CHECK(f.updater.failed());
    CHECK_FALSE(f.updater.busy());
    CHECK(read_file(f.updater.managed_path()) == k_build_a);
}

#if defined(__linux__)
TEST_CASE("A disk that cannot take the download says so, not that the checksum was wrong",
          "[ytdlp][updater]")
{
    Fixture f;
    // More than a buffered write holds, so a refused write shows at once.
    const std::string build = "#!/bin/sh\n#" + std::string(64 * 1024, 'x') + "\n";
    publish(f.tmp.path / "release", build);
    fs::create_directories(f.tmp.path / "tools");
    // A full disk: every write to /dev/full fails with ENOSPC.
    fs::create_symlink("/dev/full", f.tmp.path / "tools" / ".yt-dlp.download");
    const auto [ok, message] = f.update();
    CHECK_FALSE(ok);
    CHECK(message.startsWith(QStringLiteral("Could not save yt-dlp")));
    CHECK_FALSE(message.contains(QStringLiteral("checksum")));
    CHECK_FALSE(f.updater.installed());
    CHECK_FALSE(fs::is_symlink(f.tmp.path / "tools" / ".yt-dlp.download"));
}
#endif

TEST_CASE("A release with no build for this computer, or none at all, says so",
          "[ytdlp][updater]")
{
    Fixture f;
    auto [ok, message] = f.update();
    CHECK_FALSE(ok);
    CHECK(message.contains(QStringLiteral("Could not reach")));

    fs::create_directories(f.tmp.path / "release");
    std::ofstream{f.tmp.path / "release" / "SHA2-256SUMS"} << sha256_hex("x") << "  yt-dlp_other\n";
    std::tie(ok, message) = f.update();
    CHECK_FALSE(ok);
    CHECK(message.contains(QString::fromStdString(release_asset())));

    auto elsewhere = f.tools.search();
    elsewhere.platform_id = "plan9";
    f.tools.set_search(elsewhere);
    std::tie(ok, message) = f.update();
    CHECK_FALSE(ok);
    CHECK(message.contains(QStringLiteral("no build of its own")));
    CHECK_FALSE(f.updater.installed());
}

TEST_CASE("A check only asks: a newer build is installed by update alone", "[ytdlp][updater]")
{
    Fixture f;
    f.install(k_build_a);
    CHECK(f.updater.lastChecked().isValid());

    auto [ok, message] = f.check();
    CHECK(ok);
    CHECK(message == QStringLiteral("Up to date"));
    CHECK_FALSE(f.updater.available());
    // What the page says of it is when it was checked, not the status.
    CHECK(f.updater.status().isEmpty());

    publish(f.tmp.path / "release", k_build_b);
    std::tie(ok, message) = f.check();
    CHECK(ok);
    // A folder of files names no release: no version to give.
    CHECK(message == QStringLiteral("A newer yt-dlp is available"));
    CHECK(f.updater.available());
    CHECK(f.updater.latestVersion().isEmpty());
    CHECK_FALSE(f.updater.failed());
    // Nothing downloaded or replaced.
    CHECK(read_file(f.updater.managed_path()) == k_build_a);
    CHECK_FALSE(fs::exists(f.tmp.path / "tools" / ".yt-dlp.download"));

    // Kept for the next run, as the settings are.
    {
        YtdlpUpdater again(f.tools);
        CHECK(again.available());
    }

    std::tie(ok, message) = f.update();
    CHECK(ok);
    CHECK(message == QStringLiteral("Updated"));
    CHECK(read_file(f.updater.managed_path()) == k_build_b);
    CHECK_FALSE(f.updater.available());
}

TEST_CASE("A check reads the newer build's version from where the release's address leads",
          "[ytdlp][updater]")
{
    Fixture f;
    f.install(k_build_a);

    // GitHub's latest/download/ answers with the release's own folder.
    const std::string sums = sha256_hex(k_build_b) + "  " + release_asset() + "\n";
    seventhslide::test::HttpStub folder(
        QByteArray("HTTP/1.1 200 OK\r\nContent-Length: ") + QByteArray::number(sums.size())
        + "\r\nConnection: close\r\n\r\n" + QByteArray::fromStdString(sums));
    const QUrl at = folder.url().resolved(
        QUrl(QStringLiteral("/yt-dlp/yt-dlp/releases/download/2026.10.22/SHA2-256SUMS")));
    seventhslide::test::HttpStub latest(
        QByteArray("HTTP/1.1 302 Found\r\nLocation: ") + at.toEncoded()
        + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    f.updater.set_release_base(latest.url().resolved(QUrl(QStringLiteral("/latest/download/"))));

    const auto [ok, message] = f.check();
    CHECK(ok);
    CHECK(message == QStringLiteral("yt-dlp 2026.10.22 is available"));
    CHECK(f.updater.available());
    CHECK(f.updater.latestVersion() == QStringLiteral("2026.10.22"));
    CHECK(read_file(f.updater.managed_path()) == k_build_a);
}

TEST_CASE("A download waits for an install or update, never for a check", "[ytdlp][updater]")
{
    Fixture f;
    f.install(k_build_a);
    // A network that takes the request and never answers.
    seventhslide::test::HttpStub github;
    f.updater.set_release_base(github.url());
    f.updater.set_transfer_timeout(std::chrono::milliseconds(500));

    // A check under way: the download goes ahead.
    QSignalSpy finished(&f.updater, &YtdlpUpdater::finished);
    f.updater.check();
    REQUIRE(f.updater.busy());
    bool ran = false;
    bool ran_without_context = false;
    // ``context`` is gone before its turn comes, and its callback with it.
    const auto wait_without_context = [&] {
        QObject context;
        f.updater.when_ready(&context, [&ran_without_context] { ran_without_context = true; });
    };
    wait_without_context();
    f.updater.when_ready(&f.updater, [&ran] { ran = true; });
    CHECK_FALSE(ran);
    REQUIRE(QTest::qWaitFor([&ran] { return ran; }, 200));
    REQUIRE(finished.wait(5000));

    // An update under way: it waits for the update to be over, not for the
    // event loop.
    f.updater.update();
    REQUIRE(f.updater.busy());
    ran = false;
    wait_without_context();
    f.updater.when_ready(&f.updater, [&ran] { ran = true; });
    QCoreApplication::processEvents();
    CHECK_FALSE(ran);
    REQUIRE(QTest::qWaitFor([&ran] { return ran; }, 5000));
    CHECK_FALSE(f.updater.busy());
    CHECK_FALSE(ran_without_context);
}

TEST_CASE("The updater is busy until the app's own copy has been read",
          "[ytdlp][updater]")
{
    Fixture f;
    f.install(k_build_a);
    f.settle();
    seventhslide::test::flush_deferred_deletes();

    // Run ``then`` as the checksums are in, after the updater has had them:
    // the event loop, which brings what the copy came to, has not turned.
    bool sums_in = false;
    const auto once_sums_are_in = [&](auto then) {
        const auto replies = f.updater.findChildren<QNetworkReply*>();
        REQUIRE(replies.size() == 1);
        QObject::connect(replies.front(), &QNetworkReply::finished, &f.updater, [&sums_in, then] {
            sums_in = true;
            then();
        });
    };
    QSignalSpy finished(&f.updater, &YtdlpUpdater::finished);

    SECTION("a check")
    {
        f.updater.check();
        once_sums_are_in([&] {
            CHECK(finished.isEmpty());
            CHECK(f.updater.busy());
            const QString status = f.updater.status();
            CHECK(f.updater.uninstall().contains(QStringLiteral("being checked")));
            CHECK(f.updater.status() == status);
        });
        REQUIRE(finished.wait(10000));
        CHECK(finished[0][1].toString() == QStringLiteral("Up to date"));
    }
    SECTION("an update, which a download waits for")
    {
        publish(f.tmp.path / "release", k_build_b);
        bool downloading = false;
        f.updater.update();
        once_sums_are_in([&] {
            CHECK(f.updater.busy());
            CHECK(f.updater.status().startsWith(QStringLiteral("Checking")));
            f.updater.when_ready(&f.updater, [&] {
                downloading = true;
                CHECK(finished.count() == 1);
            });
        });
        REQUIRE(QTest::qWaitFor([&downloading] { return downloading; }, 10000));
        CHECK(read_file(f.updater.managed_path()) == k_build_b);
    }
    CHECK(sums_in);
    CHECK_FALSE(f.updater.busy());
}

TEST_CASE("Checks on their own come at most once a day, with a copy installed and asked for",
          "[ytdlp][updater]")
{
    Fixture f;
    publish(f.tmp.path / "release", k_build_a);
    QSignalSpy finished(&f.updater, &YtdlpUpdater::finished);
    // Started with no wait: its first look is made once the event loop
    // turns, and a check it starts says so (``changed``) as it starts.
    const auto checks = [&f] {
        QSignalSpy changed(&f.updater, &YtdlpUpdater::changed);
        f.updater.start(std::chrono::milliseconds(0));
        QCoreApplication::processEvents();
        return !changed.isEmpty();
    };

    // With no copy of its own, nothing is checked.
    CHECK_FALSE(checks());
    CHECK_FALSE(f.updater.installed());

    REQUIRE(f.update().first);
    publish(f.tmp.path / "release", k_build_b);
    finished.clear();

    // Checked just now (the install was a check): not again.
    CHECK_FALSE(checks());

    // A day on, it checks, and only checks.
    QSettings().setValue(QStringLiteral("tools/ytdlpChecked"),
                         QDateTime::currentDateTimeUtc().addDays(-2));
    CHECK(checks());
    REQUIRE(QTest::qWaitFor([&finished] { return !finished.isEmpty(); }, 5000));
    CHECK(f.updater.available());
    CHECK(read_file(f.updater.managed_path()) == k_build_a);

    // Turned off, it never checks.
    f.updater.setAutoCheck(false);
    CHECK_FALSE(f.updater.autoCheck());
    QSettings().setValue(QStringLiteral("tools/ytdlpChecked"),
                         QDateTime::currentDateTimeUtc().addDays(-2));
    CHECK_FALSE(checks());
    f.updater.setAutoCheck(true);
}

TEST_CASE("The app's own copy can be uninstalled, and installed again", "[ytdlp][updater]")
{
    Fixture f;
    // Nothing to remove is no refusal.
    CHECK(f.updater.uninstall().isEmpty());

    f.install(k_build_a);
    REQUIRE(f.updater.installed());
    f.settle();

    QSignalSpy changed(&f.updater, &YtdlpUpdater::changed);
    CHECK(f.updater.uninstall().isEmpty());
    CHECK_FALSE(f.updater.installed());
    CHECK_FALSE(fs::exists(f.updater.managed_path()));
    CHECK(f.updater.status().isEmpty());
    CHECK_FALSE(f.updater.failed());
    CHECK(changed.count() >= 1);
    CHECK_FALSE(QSettings().contains(QStringLiteral("tools/ytdlpChecked")));
    CHECK_FALSE(f.updater.available());
    // No longer found as the app's own.
    const auto found = f.tools.location("yt-dlp");
    CHECK((!found || found->source != ToolSource::Managed));

    const auto [ok, message] = f.update();
    CHECK(ok);
    CHECK(message == QStringLiteral("Installed"));
    CHECK(f.updater.installed());
}

TEST_CASE("The app's own copy is not uninstalled while anything runs it", "[ytdlp][updater]")
{
    Fixture f;
    f.install(k_build_a);

    SECTION("a check")
    {
        QSignalSpy finished(&f.updater, &YtdlpUpdater::finished);
        f.updater.update();
        REQUIRE(f.updater.busy());
        const QString status = f.updater.status();
        CHECK_FALSE(f.updater.uninstall().isEmpty());
        // The check's progress stays what the page shows.
        CHECK(f.updater.status() == status);
        REQUIRE(finished.wait(10000));
    }
    // A job is listed until it reports, from the event loop: it is there
    // when uninstall asks, whether or not its program ran.
    SECTION("a download or a look-up")
    {
        bool reported = false;
        seventhslide::app::ToolJobSpec spec;
        spec.tool = std::string{seventhslide::platform::k_tool_ytdlp};
        spec.program = f.updater.managed_path();
        f.tools.jobs().start(std::move(spec), &f.updater, [&reported](const auto&) { reported = true; });
        const QString why = f.updater.uninstall();
        CHECK(why.contains(QStringLiteral("downloading")));
        CHECK(f.updater.status() == why);
        CHECK(f.updater.failed());
        REQUIRE(QTest::qWaitFor([&reported] { return reported; }, 10000));
    }
    SECTION("reading its version")
    {
        bool reported = false;
        seventhslide::app::ToolJobSpec spec;
        spec.tool = ToolsController::version_lane(seventhslide::platform::k_tool_ytdlp);
        spec.program = f.updater.managed_path();
        f.tools.jobs().start(std::move(spec), &f.updater, [&reported](const auto&) { reported = true; });
        const QString why = f.updater.uninstall();
        CHECK(why.contains(QStringLiteral("version")));
        CHECK(f.updater.failed());
        REQUIRE(QTest::qWaitFor([&reported] { return reported; }, 10000));
    }
    CHECK(f.updater.installed());

    // Once nothing runs it, it goes, and the refusal is forgotten.
    f.settle();
    CHECK(f.updater.uninstall().isEmpty());
    CHECK_FALSE(f.updater.installed());
    CHECK_FALSE(f.updater.failed());
    CHECK(f.updater.status().isEmpty());
}

TEST_CASE("The status says what is news beside whether yt-dlp is installed",
          "[ytdlp][updater]")
{
    Fixture f;
    publish(f.tmp.path / "release", k_build_a);

    // Installed: the page says so by itself.
    REQUIRE(f.update().first);
    CHECK(f.updater.status().isEmpty());
    CHECK_FALSE(f.updater.failed());

    // Up to date: whether it is available says so.
    REQUIRE(f.update().first);
    CHECK(f.updater.status().isEmpty());
    CHECK_FALSE(f.updater.failed());

    // Updated: news the page shows under the version.
    f.install(k_build_b);
    CHECK(f.updater.status() == QStringLiteral("Updated"));
    CHECK(f.updater.action() == QStringLiteral("update"));

    fs::remove_all(f.tmp.path / "release");
    CHECK_FALSE(f.update().first);
    CHECK(f.updater.status().contains(QStringLiteral("Could not reach")));
    CHECK(f.updater.failed());

    // Forgotten as the page opens again.
    QSignalSpy changed(&f.updater, &YtdlpUpdater::changed);
    f.updater.clearStatus();
    CHECK(f.updater.status().isEmpty());
    CHECK_FALSE(f.updater.failed());
    CHECK(changed.count() == 1);
    f.updater.clearStatus();
    CHECK(changed.count() == 1);
}
