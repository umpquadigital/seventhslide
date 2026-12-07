// SeventhSlide's own updates: the check against GitHub's list of releases,
// the signature a release must carry to be offered, the channels, and the
// download of this build's file, kept only when it matches the digest its
// release's signed checksums give it and checked again before it is
// installed. A saved reply (fixtures/updates/releases.json), a file://
// folder, a throwaway release key and small HTTP servers on this computer
// stand in for GitHub and the owner, so nothing here goes online, and
// nothing is installed.

#include <catch2/catch_test_macros.hpp>

#include "app_updater.hpp"
#include "signed_release.hpp"
#include "silent_server.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/update/release_key.hpp>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QHostAddress>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using seventhslide::app::AppUpdater;
using seventhslide::update::parse_version;

namespace {

const std::string k_deb = "seventhslide-ubuntu-24.04-amd64.deb";

/// The packages of each release in fixtures/updates/releases.json.
const std::vector<std::string> k_packages = {
    k_deb, "seventhslide-ubuntu-26.04-amd64.deb", "seventhslide-fedora-x86_64.rpm",
    "SeventhSlide-macOS-arm64.dmg", "SeventhSlide-Windows-x64-Setup.exe"};

std::string sha256(const std::string& bytes)
{
    return QCryptographicHash::hash(QByteArray::fromStdString(bytes), QCryptographicHash::Sha256)
        .toHex()
        .toStdString();
}

std::string read(const fs::path& path)
{
    std::ifstream in{path, std::ios::binary};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

QUrl folder_url(const fs::path& dir)
{
    return QUrl::fromLocalFile(QString::fromStdString(dir.string()) + QStringLiteral("/"));
}

struct Fixture {
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir tmp;
    seventhslide::test::TestReleaseKey release_key;
    AppUpdater updater;

    explicit Fixture(std::string_view running = "1.3.0", std::string package = k_deb)
    {
        for (const char* key : {"updates/autoCheck", "updates/channel", "updates/checked"}) {
            QSettings().remove(QString::fromLatin1(key));
        }
        updater.set_build(*parse_version(running), std::move(package));
        updater.set_release_key(release_key.key());
        updater.set_releases_url(QUrl::fromLocalFile(
            QString::fromStdString((fs::path(SEVENTHSLIDE_FIXTURES_DIR) / "updates"
                                    / "releases.json")
                                       .string())));
        updater.set_download_base(folder_url(tmp.path / "release"));
        updater.set_download_dir(tmp.path / "updates");
        // The releases a check could offer, signed as the owner signs them.
        sign("v1.3.1", "1.3.1");
        sign("v1.4.0-beta.1", "1.4.0-beta.1");
    }

    /// Release ``tag``'s checksums, signed for ``version``: each package's
    /// digest that of its tag and name, run together.
    void sign(const std::string& tag, std::string_view version,
              const std::vector<std::string>& packages = k_packages)
    {
        std::vector<std::pair<std::string, std::string>> digests;
        for (const auto& name : packages) {
            digests.emplace_back(name, sha256(tag + name));
        }
        release_key.publish_sums(tmp.path / "release" / tag, version, digests);
    }

    /// ``checkNow`` and wait for its outcome.
    std::pair<bool, QString> check()
    {
        QSignalSpy checked(&updater, &AppUpdater::checked);
        updater.checkNow();
        REQUIRE(checked.wait(10000));
        return {checked[0][0].toBool(), checked[0][1].toString()};
    }

    /// ``download`` and wait for its outcome.
    std::pair<bool, QString> download()
    {
        QSignalSpy finished(&updater, &AppUpdater::downloadFinished);
        updater.download();
        REQUIRE(finished.wait(10000));
        return {finished[0][0].toBool(), finished[0][1].toString()};
    }

    /// Release ``tag``'s folder serves ``content`` as ``name``.
    void publish(const std::string& tag, const std::string& name, const std::string& content)
    {
        fs::create_directories(tmp.path / "release" / tag);
        std::ofstream{tmp.path / "release" / tag / name, std::ios::binary} << content;
    }

    /// Read the releases from ``json``, written to a file.
    void list(const std::string& json)
    {
        {
            std::ofstream{tmp.path / "list.json"} << json;
        }
        updater.set_releases_url(
            QUrl::fromLocalFile(QString::fromStdString((tmp.path / "list.json").string())));
    }
};

/// A list of releases holding one, v9.0.0, with a deb ``size`` bytes long
/// and, unless ``signed_sums`` is false, its checksums and their signature.
std::string one_release(long long size, bool signed_sums = true)
{
    const std::string base = "https://github.com/umpquadigital/seventhslide/releases";
    const auto asset = [&base](const std::string& name, long long bytes) {
        return R"({"name": ")" + name + R"(", "size": )" + std::to_string(bytes)
               + R"(, "browser_download_url": ")" + base + "/download/v9.0.0/" + name + R"("})";
    };
    std::string assets = asset(k_deb, size);
    if (signed_sums) {
        assets += ", " + asset("SHA2-256SUMS", 100) + ", " + asset("SHA2-256SUMS.sig", 300);
    }
    return R"([{"tag_name": "v9.0.0", "html_url": ")" + base + R"(/tag/v9.0.0", "assets": [)"
           + assets + "]}]";
}

/// An HTTP server on this computer that answers every request with
/// ``response``, and keeps the last request it read.
class HttpStub {
public:
    explicit HttpStub(QByteArray response)
        : response_(std::move(response))
    {
        REQUIRE(server_.listen(QHostAddress::LocalHost));
        QObject::connect(&server_, &QTcpServer::newConnection, &server_, [this] {
            QTcpSocket* socket = server_.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                request += socket->readAll();
                if (request.contains("\r\n\r\n")) {
                    socket->write(response_);
                    socket->disconnectFromHost();
                }
            });
        });
    }

    [[nodiscard]] QUrl url() const
    {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/repos/releases").arg(server_.serverPort()));
    }

    QByteArray request;

private:
    QTcpServer server_;
    QByteArray response_;
};

} // namespace

TEST_CASE("A check finds the newer release, its notes and its page", "[app-updater]")
{
    Fixture f;
    CHECK_FALSE(f.updater.available());
    CHECK_FALSE(f.updater.lastChecked().isValid());

    const auto [ok, message] = f.check();
    CHECK(ok);
    CHECK(message == QStringLiteral("SeventhSlide 1.3.1 is available."));
    CHECK(f.updater.status() == message);
    CHECK_FALSE(f.updater.failed());
    CHECK_FALSE(f.updater.busy());
    CHECK(f.updater.lastChecked().isValid());

    CHECK(f.updater.available());
    CHECK(f.updater.version() == QStringLiteral("1.3.0"));
    CHECK(f.updater.latestVersion() == QStringLiteral("1.3.1"));
    CHECK(f.updater.releaseUrl()
          == QStringLiteral("https://github.com/umpquadigital/seventhslide/releases/tag/v1.3.1"));
    const QVariantList notes = f.updater.notes();
    REQUIRE(notes.size() == 5);
    const QVariantMap first = notes[0].toMap();
    CHECK(first.value(QStringLiteral("kind")).toString() == QStringLiteral("heading"));
    CHECK(first.value(QStringLiteral("text")).toString() == QStringLiteral("What's Changed"));
    const QVariantMap fix = notes[2].toMap();
    CHECK(fix.value(QStringLiteral("kind")).toString() == QStringLiteral("item"));
    CHECK(fix.value(QStringLiteral("marker")).toString() == QStringLiteral("\u2022"));
    CHECK(fix.value(QStringLiteral("depth")).toInt() == 0);
    CHECK(fix.value(QStringLiteral("text")).toString().endsWith(QStringLiteral("in #41")));
    CHECK(notes[4].toMap().value(QStringLiteral("kind")).toString() == QStringLiteral("paragraph"));
    CHECK(f.updater.canDownload());
    CHECK_FALSE(f.updater.downloaded());
}

TEST_CASE("The newest version is up to date, and betas come only on the beta channel",
          "[app-updater]")
{
    Fixture f("1.3.1");
    CHECK(f.updater.channel() == QStringLiteral("stable"));
    auto [ok, message] = f.check();
    CHECK(ok);
    CHECK(message == QStringLiteral("SeventhSlide is up to date."));
    CHECK_FALSE(f.updater.available());

    // Changing the channel looks again at the releases already read.
    f.updater.setChannel(QStringLiteral("beta"));
    CHECK(f.updater.channel() == QStringLiteral("beta"));
    CHECK(f.updater.available());
    CHECK(f.updater.latestVersion() == QStringLiteral("1.4.0-beta.1"));
    f.updater.setChannel(QStringLiteral("nightly"));
    CHECK(f.updater.channel() == QStringLiteral("beta"));
    f.updater.setChannel(QStringLiteral("stable"));
    CHECK_FALSE(f.updater.available());
}

TEST_CASE("A beta follows the beta channel until another is chosen", "[app-updater]")
{
    Fixture f("1.4.0-beta.1");
    CHECK(f.updater.channel() == QStringLiteral("beta"));
    REQUIRE(f.check().first);
    CHECK_FALSE(f.updater.available());

    f.updater.setChannel(QStringLiteral("stable"));
    CHECK(QSettings().value(QStringLiteral("updates/channel")).toString()
          == QStringLiteral("stable"));
    CHECK_FALSE(f.updater.available());
}

TEST_CASE("A check that fails says so and keeps what was known", "[app-updater]")
{
    Fixture f;
    REQUIRE(f.check().first);

    f.updater.set_releases_url(QUrl::fromLocalFile(
        QString::fromStdString((f.tmp.path / "missing.json").string())));
    auto [ok, message] = f.check();
    CHECK_FALSE(ok);
    CHECK(message.startsWith(QStringLiteral("Could not reach GitHub")));
    CHECK(f.updater.failed());
    CHECK(f.updater.available());

    {
        std::ofstream{f.tmp.path / "limit.json"} << R"({"message": "API rate limit exceeded"})";
    }
    f.updater.set_releases_url(QUrl::fromLocalFile(
        QString::fromStdString((f.tmp.path / "limit.json").string())));
    std::tie(ok, message) = f.check();
    CHECK_FALSE(ok);
    CHECK(message.contains(QStringLiteral("could not be read")));

    f.updater.clearStatus();
    CHECK(f.updater.status().isEmpty());
    CHECK_FALSE(f.updater.failed());
}

TEST_CASE("A build that does not check never asks", "[app-updater]")
{
    Fixture f;
    f.updater.set_build(*parse_version("1.3.0"), k_deb, false);
    CHECK_FALSE(f.updater.checks());
    QSignalSpy checked(&f.updater, &AppUpdater::checked);
    f.updater.checkNow();
    f.updater.start(std::chrono::milliseconds(0));
    CHECK_FALSE(f.updater.busy());
    CHECK(f.updater.status().isEmpty());
    seventhslide::test::flush_deferred_deletes();
    QCoreApplication::processEvents();
    CHECK(checked.isEmpty());
}

TEST_CASE("Starting checks soon after, whenever the last check was", "[app-updater]")
{
    Fixture f;
    QSettings().setValue(QStringLiteral("updates/checked"), QDateTime::currentDateTimeUtc());
    QSignalSpy checked(&f.updater, &AppUpdater::checked);
    f.updater.start(std::chrono::milliseconds(0));
    REQUIRE(checked.wait(10000));
    CHECK(checked[0][0].toBool());
    CHECK(f.updater.available());
}

TEST_CASE("This build's file is downloaded and kept once it matches its digest", "[app-updater]")
{
    Fixture f;
    REQUIRE(f.check().first);
    f.publish("v1.3.1", k_deb, "v1.3.1" + k_deb);

    const auto [ok, message] = f.download();
    CHECK(ok);
    CHECK(message == QStringLiteral("SeventhSlide 1.3.1 is downloaded and ready to install."));
    REQUIRE(f.updater.downloaded());
    CHECK(f.updater.progress() == 1.0);
    CHECK(f.updater.downloaded_path() == f.tmp.path / "updates" / k_deb);
    CHECK(read(f.updater.downloaded_path()) == "v1.3.1" + k_deb);
    CHECK_FALSE(fs::exists(f.tmp.path / "updates" / (k_deb + ".part")));

    // A release on another channel is another download.
    f.updater.setChannel(QStringLiteral("beta"));
    CHECK_FALSE(f.updater.downloaded());
    f.updater.setChannel(QStringLiteral("stable"));
    CHECK(f.updater.downloaded());
}

TEST_CASE("A download that does not match its digest is not kept", "[app-updater]")
{
    Fixture f;
    REQUIRE(f.check().first);
    // An earlier download's leftovers go as the next one starts.
    fs::create_directories(f.tmp.path / "updates");
    std::ofstream{f.tmp.path / "updates" / "old.deb"} << "old";

    f.publish("v1.3.1", k_deb, "something else");
    const auto [ok, message] = f.download();
    CHECK_FALSE(ok);
    CHECK(message.contains(QStringLiteral("checksum")));
    CHECK(f.updater.failed());
    CHECK_FALSE(f.updater.downloaded());
    CHECK(fs::is_empty(f.tmp.path / "updates"));
}

TEST_CASE("A download that cannot be fetched says so", "[app-updater]")
{
    Fixture f;
    REQUIRE(f.check().first);
    const auto [ok, message] = f.download();
    CHECK_FALSE(ok);
    CHECK(message.startsWith(QStringLiteral("The download stopped")));
    CHECK(fs::is_empty(f.tmp.path / "updates"));
}

TEST_CASE("Installing says what happens when it closes the app, and only then",
          "[app-updater]")
{
    {
        Fixture f("1.3.0", "SeventhSlide-1.3.0-macos.dmg");
        CHECK(f.updater.installCloses());
        CHECK(f.updater.installNote().contains(QStringLiteral("disk image")));
    }
    {
        Fixture f("1.3.0", "SeventhSlide-1.3.0-windows-setup.exe");
        CHECK(f.updater.installCloses());
        CHECK(f.updater.installNote().contains(QStringLiteral("installer opens")));
    }
    Fixture f;
    CHECK_FALSE(f.updater.installCloses());
    CHECK(f.updater.installNote().isEmpty());
}

TEST_CASE("A build that was not packaged offers the release page, not a download",
          "[app-updater]")
{
    Fixture f("1.3.0", "");
    REQUIRE(f.check().first);
    CHECK(f.updater.available());
    CHECK_FALSE(f.updater.canDownload());
    QSignalSpy finished(&f.updater, &AppUpdater::downloadFinished);
    f.updater.download();
    CHECK_FALSE(f.updater.busy());
    CHECK(finished.isEmpty());

    // Nor does a package the release does not have.
    f.updater.set_build(*parse_version("1.3.0"), "seventhslide-linux-arm64.deb");
    CHECK_FALSE(f.updater.canDownload());
}

TEST_CASE("A check names SeventhSlide to GitHub, and says when GitHub holds it back",
          "[app-updater]")
{
    Fixture f;
    for (const char* status : {"403 Forbidden", "429 Too Many Requests"}) {
        INFO(status);
        HttpStub github(QByteArray("HTTP/1.1 ") + status
                        + "\r\nContent-Type: application/json\r\nContent-Length: 2\r\n"
                          "Connection: close\r\n\r\n{}");
        f.updater.set_releases_url(github.url());
        const auto [ok, message] = f.check();
        CHECK_FALSE(ok);
        CHECK(message.contains(QStringLiteral("try again later")));
        const QString request = QString::fromLatin1(github.request);
        CHECK(request.contains(QStringLiteral("User-Agent: SeventhSlide/"), Qt::CaseInsensitive));
        CHECK(request.contains(QStringLiteral("Accept: application/vnd.github+json"),
                               Qt::CaseInsensitive));
    }
}

TEST_CASE("The first check waits while a download runs, and the download finishes",
          "[app-updater]")
{
    Fixture f;
    REQUIRE(f.check().first);
    f.publish("v1.3.1", k_deb, "v1.3.1" + k_deb);
    QSignalSpy finished(&f.updater, &AppUpdater::downloadFinished);
    f.updater.download();
    REQUIRE(f.updater.downloading());
    // The first check comes due while the download runs: it is not started
    // over it.
    f.updater.start(std::chrono::milliseconds(0));
    REQUIRE(finished.wait(10000));
    CHECK(finished[0][0].toBool());
    CHECK(f.updater.downloaded());
}

TEST_CASE("The channel holds while a download runs", "[app-updater]")
{
    Fixture f;
    REQUIRE(f.check().first);
    f.publish("v1.3.1", k_deb, "v1.3.1" + k_deb);
    QSignalSpy finished(&f.updater, &AppUpdater::downloadFinished);
    f.updater.download();
    REQUIRE(f.updater.busy());
    f.updater.setChannel(QStringLiteral("beta"));
    CHECK(f.updater.channel() == QStringLiteral("stable"));
    REQUIRE(finished.wait(10000));
    CHECK(finished[0][0].toBool());
    CHECK(f.updater.latestVersion() == QStringLiteral("1.3.1"));
    CHECK(f.updater.downloaded());
}

TEST_CASE("A download's progress leaves the release and its notes alone", "[app-updater]")
{
    Fixture f;
    REQUIRE(f.check().first);
    f.publish("v1.3.1", k_deb, "v1.3.1" + k_deb);
    QSignalSpy changed(&f.updater, &AppUpdater::changed);
    QSignalSpy state(&f.updater, &AppUpdater::stateChanged);
    REQUIRE(f.download().first);
    CHECK(changed.isEmpty());
    CHECK_FALSE(state.isEmpty());
}

TEST_CASE("A cancelled download keeps nothing", "[app-updater]")
{
    Fixture f;
    REQUIRE(f.check().first);
    f.publish("v1.3.1", k_deb, "v1.3.1" + k_deb);
    QSignalSpy finished(&f.updater, &AppUpdater::downloadFinished);
    f.updater.download();
    f.updater.cancelDownload();
    REQUIRE((!finished.isEmpty() || finished.wait(10000)));
    CHECK_FALSE(finished[0][0].toBool());
    CHECK(finished[0][1].toString() == QStringLiteral("The download was cancelled."));
    CHECK_FALSE(f.updater.downloaded());
    CHECK_FALSE(f.updater.busy());
    CHECK(fs::is_empty(f.tmp.path / "updates"));
}

TEST_CASE("A download longer than GitHub says the file is, is not kept", "[app-updater]")
{
    Fixture f("8.0.0");
    const std::string content = "the real file";
    f.list(one_release(5));
    f.release_key.publish_sums(f.tmp.path / "release" / "v9.0.0", "9.0.0",
                               {{k_deb, sha256(content)}});
    REQUIRE(f.check().first);
    REQUIRE(f.updater.canDownload());
    f.publish("v9.0.0", k_deb, content);
    const auto [ok, message] = f.download();
    CHECK_FALSE(ok);
    CHECK(message.contains(QStringLiteral("checksum")));
    CHECK(fs::is_empty(f.tmp.path / "updates"));
}

TEST_CASE("A downloaded file is checked again before it is installed", "[app-updater]")
{
    Fixture f;
    REQUIRE(f.check().first);
    f.publish("v1.3.1", k_deb, "v1.3.1" + k_deb);
    REQUIRE(f.download().first);
    // Changed where it waits.
    {
        std::ofstream{f.updater.downloaded_path(), std::ios::binary} << "something else";
    }
    QSignalSpy finished(&f.updater, &AppUpdater::installFinished);
    f.updater.install();
    REQUIRE(finished.size() == 1);
    CHECK_FALSE(finished[0][0].toBool());
    CHECK(finished[0][1].toString().contains(QStringLiteral("changed since it was checked")));
    CHECK_FALSE(f.updater.downloaded());
    CHECK_FALSE(f.updater.busy());
    CHECK(fs::is_empty(f.tmp.path / "updates"));
}

TEST_CASE("Starting removes what an earlier run downloaded", "[app-updater]")
{
    Fixture f;
    QSettings().setValue(QStringLiteral("updates/autoCheck"), false);
    fs::create_directories(f.tmp.path / "updates");
    {
        std::ofstream{f.tmp.path / "updates" / k_deb} << "old";
        std::ofstream{f.tmp.path / "updates" / (k_deb + ".part")} << "half";
    }
    f.updater.start(std::chrono::hours(1));
    CHECK(fs::is_empty(f.tmp.path / "updates"));
}

TEST_CASE("A release whose checksums are not signed with the release key is not offered",
          "[app-updater]")
{
    Fixture f;
    // Signed, but by another key: as by whoever took over the repository.
    const seventhslide::test::TestReleaseKey other;
    std::vector<std::pair<std::string, std::string>> digests;
    for (const auto& name : k_packages) {
        digests.emplace_back(name, sha256("v1.3.1" + name));
    }
    other.publish_sums(f.tmp.path / "release" / "v1.3.1", "1.3.1", digests);

    const auto [ok, message] = f.check();
    CHECK_FALSE(ok);
    CHECK(message
          == QStringLiteral("SeventhSlide 1.3.1 is on GitHub, but it is not signed with "
                            "SeventhSlide’s release key, so it is not offered."));
    CHECK(f.updater.failed());
    CHECK_FALSE(f.updater.available());
    CHECK_FALSE(f.updater.canDownload());
    CHECK(f.updater.lastChecked().isValid());

    // The beta, signed with the release key, is offered on its channel.
    f.updater.setChannel(QStringLiteral("beta"));
    CHECK(f.updater.available());
    CHECK(f.updater.latestVersion() == QStringLiteral("1.4.0-beta.1"));
}

TEST_CASE("A release with no signature, or one for another version, is not offered",
          "[app-updater]")
{
    Fixture f("8.0.0");
    f.list(one_release(10, false));
    auto [ok, message] = f.check();
    CHECK_FALSE(ok);
    CHECK(message.contains(QStringLiteral("not signed")));
    CHECK_FALSE(f.updater.available());

    // An earlier release's checksums, signed for it, published again as 9.0.0.
    f.list(one_release(10));
    f.release_key.publish_sums(f.tmp.path / "release" / "v9.0.0", "8.0.0", {{k_deb, sha256("x")}});
    std::tie(ok, message) = f.check();
    CHECK_FALSE(ok);
    CHECK(message.contains(QStringLiteral("not signed")));
    CHECK_FALSE(f.updater.available());

    // One byte of the checksums changed after they were signed.
    f.release_key.publish_sums(f.tmp.path / "release" / "v9.0.0", "9.0.0", {{k_deb, sha256("x")}});
    {
        std::ofstream{f.tmp.path / "release" / "v9.0.0" / "SHA2-256SUMS", std::ios::app} << " ";
    }
    std::tie(ok, message) = f.check();
    CHECK_FALSE(ok);
    CHECK_FALSE(f.updater.available());

    f.release_key.publish_sums(f.tmp.path / "release" / "v9.0.0", "9.0.0", {{k_deb, sha256("x")}});
    std::tie(ok, message) = f.check();
    CHECK(ok);
    CHECK(f.updater.available());
    CHECK(f.updater.canDownload());
}

TEST_CASE("A package that its signed checksums do not list cannot be downloaded", "[app-updater]")
{
    Fixture f;
    f.sign("v1.3.1", "1.3.1", {"SeventhSlide-macOS-arm64.dmg"});
    REQUIRE(f.check().first);
    CHECK(f.updater.available());
    CHECK_FALSE(f.updater.canDownload());
}

TEST_CASE("A build without the release key does not check", "[app-updater]")
{
    seventhslide::test::QtBootstrap qt;
    AppUpdater updater;
    if (seventhslide::update::k_release_key.empty()) {
        CHECK_FALSE(updater.checks());
    }
    // Made to check all the same, it finds nothing it may offer.
    Fixture f;
    f.updater.set_release_key(std::nullopt);
    const auto [ok, message] = f.check();
    CHECK_FALSE(ok);
    CHECK(message.contains(QStringLiteral("not signed")));
    CHECK_FALSE(f.updater.available());
}

TEST_CASE("A check that gets no answer gives up", "[app-updater]")
{
    Fixture f;
    seventhslide::test::SilentServer github;
    f.updater.set_releases_url(github.url());
    f.updater.set_transfer_timeout(std::chrono::milliseconds(300));
    const auto [ok, message] = f.check();
    CHECK_FALSE(ok);
    CHECK(message.startsWith(QStringLiteral("Could not reach GitHub")));
    CHECK_FALSE(f.updater.busy());

    // Nor do its checksums.
    f.updater.set_releases_url(QUrl::fromLocalFile(QString::fromStdString(
        (fs::path(SEVENTHSLIDE_FIXTURES_DIR) / "updates" / "releases.json").string())));
    f.updater.set_download_base(github.url());
    const auto [ok2, message2] = f.check();
    CHECK_FALSE(ok2);
    CHECK(message2.startsWith(QStringLiteral("Could not reach GitHub")));
    CHECK_FALSE(f.updater.busy());
}
