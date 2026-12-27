// A download kept only when it is the file expected (verified_download.hpp):
// each way it can end. A file:// folder and servers on this computer stand
// in for the network, so nothing here goes online.

#include <catch2/catch_test_macros.hpp>

#include "file_test_helpers.hpp"
#include "http_stub.hpp"
#include "test_temp_dir.hpp"
#include "verified_download.hpp"

#include <seventhslide/crypto/sha256.hpp>

#include <QCoreApplication>
#include <QNetworkAccessManager>
#include <QSignalSpy>
#include <QTest>
#include <QUrl>

#include <chrono>
#include <filesystem>
#include <string>
#include <utility>

namespace fs = std::filesystem;
using seventhslide::app::VerifiedDownload;
using Outcome = VerifiedDownload::Outcome;
using seventhslide::test::read_file;
using seventhslide::test::write_file;

namespace {

struct Fixture {
    seventhslide::test::TempDir tmp;
    QNetworkAccessManager network;

    Fixture()
    {
        fs::create_directories(tmp.path / "kept");
    }

    void serve(const std::string& name, const std::string& content)
    {
        write_file(tmp.path / "served" / name, content);
    }

    /// A download of ``name`` into ``kept/`` that expects ``digest``.
    VerifiedDownload::Spec spec(const std::string& name, const std::string& digest)
    {
        return {.request = QNetworkRequest(QUrl::fromLocalFile(
                    QString::fromStdString((tmp.path / "served" / name).string()))),
                .part = tmp.path / "kept" / (name + ".part"),
                .target = tmp.path / "kept" / name,
                .sha256 = digest};
    }

    /// Run ``download`` to its end.
    std::pair<Outcome, QString> run(VerifiedDownload& download)
    {
        QSignalSpy finished(&download, &VerifiedDownload::finished);
        QSignalSpy progress(&download, &VerifiedDownload::progress);
        QObject::connect(&download, &VerifiedDownload::finished, &network, [&] { progress.clear(); });
        download.start();
        if (finished.isEmpty()) {
            REQUIRE(finished.wait(10000));
        }
        // Said once: nothing more comes.
        QCoreApplication::processEvents();
        REQUIRE(finished.size() == 1);
        CHECK(progress.isEmpty());
        return {finished[0][0].value<Outcome>(), finished[0][1].toString()};
    }
};

} // namespace

TEST_CASE("A download that matches its digest replaces the file", "[app][verified-download]")
{
    Fixture f;
    f.serve("tool", "new build");
    write_file(f.tmp.path / "kept" / "tool", "old build");
    VerifiedDownload download(f.network, f.spec("tool", seventhslide::crypto::sha256_hex("new build")));
    CHECK(f.run(download).first == Outcome::saved);
    CHECK(read_file(f.tmp.path / "kept" / "tool") == "new build");
    CHECK_FALSE(fs::exists(f.tmp.path / "kept" / "tool.part"));
}

TEST_CASE("A download with another digest, or longer than allowed, is not kept",
          "[app][verified-download]")
{
    Fixture f;
    f.serve("tool", "not the build");
    write_file(f.tmp.path / "kept" / "tool", "old build");
    VerifiedDownload other(f.network, f.spec("tool", seventhslide::crypto::sha256_hex("the build")));
    CHECK(f.run(other).first == Outcome::mismatch);

    auto spec = f.spec("tool", seventhslide::crypto::sha256_hex("not the build"));
    spec.max_bytes = 4;
    VerifiedDownload longer(f.network, std::move(spec));
    CHECK(f.run(longer).first == Outcome::mismatch);

    CHECK(read_file(f.tmp.path / "kept" / "tool") == "old build");
    CHECK_FALSE(fs::exists(f.tmp.path / "kept" / "tool.part"));
}

TEST_CASE("A download over HTTP is stopped as soon as it is longer than allowed",
          "[app][verified-download]")
{
    Fixture f;
    write_file(f.tmp.path / "kept" / "tool", "old build");
    // The rest never comes: only stopping it ends it in time.
    seventhslide::test::HttpStub server(
        "HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\nnot the build");
    server.keep_open = true;
    // Qt tells of progress only 100 ms after the request.
    server.delay = std::chrono::milliseconds(150);
    auto spec = f.spec("tool", seventhslide::crypto::sha256_hex("not the build"));
    spec.request = QNetworkRequest(server.url());
    spec.max_bytes = 4;
    VerifiedDownload longer(f.network, std::move(spec));
    CHECK(f.run(longer).first == Outcome::mismatch);
    CHECK(read_file(f.tmp.path / "kept" / "tool") == "old build");
    CHECK_FALSE(fs::exists(f.tmp.path / "kept" / "tool.part"));
}

TEST_CASE("A download destroyed while it runs leaves nothing behind", "[app][verified-download]")
{
    Fixture f;
    seventhslide::test::HttpStub server(
        "HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\nnew build");
    server.keep_open = true;
    auto spec = f.spec("tool", std::string(64, '0'));
    spec.request = QNetworkRequest(server.url());
    const fs::path part = spec.part;
    int said = 0;
    {
        VerifiedDownload download(f.network, std::move(spec));
        QObject::connect(&download, &VerifiedDownload::finished, &f.network, [&said] { ++said; });
        download.start();
        REQUIRE(QTest::qWaitFor([&part] { return fs::file_size(part) > 0; }, 5000));
    }
    QCoreApplication::processEvents();
    CHECK(said == 0);
    CHECK(fs::is_empty(f.tmp.path / "kept"));
}

TEST_CASE("A download that is not there, or that cannot be written, says which",
          "[app][verified-download]")
{
    Fixture f;
    VerifiedDownload missing(f.network, f.spec("tool", std::string(64, '0')));
    CHECK(f.run(missing).first == Outcome::stopped);

    // A folder that is not there: told from the event loop.
    auto spec = f.spec("tool", std::string(64, '0'));
    spec.part = f.tmp.path / "no-such-folder" / "tool.part";
    VerifiedDownload nowhere(f.network, std::move(spec));
    QSignalSpy finished(&nowhere, &VerifiedDownload::finished);
    nowhere.start();
    CHECK(finished.isEmpty());
    REQUIRE(finished.wait(10000));
    CHECK(finished[0][0].value<Outcome>() == Outcome::not_saved);
    CHECK_FALSE(finished[0][1].toString().isEmpty());
}

#if defined(__linux__)
TEST_CASE("A disk that will not take the download says so, not that the digest was wrong",
          "[app][verified-download]")
{
    Fixture f;
    // More than one piece of a buffered write, so a write the disk refuses
    // could not hide until the file is closed.
    const std::string build(64 * 1024, 'x');
    f.serve("tool", build);
    auto spec = f.spec("tool", seventhslide::crypto::sha256_hex(build));
    // A full disk: every write to /dev/full fails with ENOSPC.
    fs::create_symlink("/dev/full", spec.part);
    VerifiedDownload download(f.network, std::move(spec));
    const auto [outcome, detail] = f.run(download);
    CHECK(outcome == Outcome::not_saved);
    CHECK_FALSE(detail.isEmpty());
    CHECK_FALSE(fs::exists(f.tmp.path / "kept" / "tool"));
    CHECK_FALSE(fs::is_symlink(f.tmp.path / "kept" / "tool.part"));
}
#endif

TEST_CASE("A download that gets no answer gives up; one cancelled keeps nothing",
          "[app][verified-download]")
{
    Fixture f;
    // A network that takes the request and never answers.
    seventhslide::test::HttpStub server;
    auto spec = f.spec("tool", std::string(64, '0'));
    spec.request = QNetworkRequest(server.url());
    spec.timeout = std::chrono::milliseconds(300);
    VerifiedDownload quiet(f.network, spec);
    CHECK(f.run(quiet).first == Outcome::timed_out);

    spec.timeout = std::chrono::seconds(60);
    VerifiedDownload cancelled(f.network, spec);
    QSignalSpy finished(&cancelled, &VerifiedDownload::finished);
    cancelled.start();
    REQUIRE(QTest::qWaitFor([&server] { return server.connections() >= 2; }, 5000));
    cancelled.cancel();
    REQUIRE((!finished.isEmpty() || finished.wait(10000)));
    QCoreApplication::processEvents();
    CHECK(finished.size() == 1);
    CHECK(finished[0][0].value<Outcome>() == Outcome::cancelled);
    CHECK_FALSE(fs::exists(f.tmp.path / "kept" / "tool.part"));
    CHECK_FALSE(fs::exists(f.tmp.path / "kept" / "tool"));
}
