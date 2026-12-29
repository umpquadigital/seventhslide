// Files and feeds read for text boxes linked to them (linked_texts.hpp). A
// folder and servers on this computer stand in for a church's.

#include <catch2/catch_test_macros.hpp>

#include "file_test_helpers.hpp"
#include "http_stub.hpp"
#include "linked_texts.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/canvas/text_link.hpp>

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QTimer>

#include <chrono>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <system_error>
#include <vector>

using namespace std::chrono_literals;
using seventhslide::app::LinkedTexts;
using seventhslide::canvas::LinkKey;
using seventhslide::canvas::Links;
using seventhslide::canvas::LinkSource;
using seventhslide::test::HttpStub;
using seventhslide::test::wait_until;
using seventhslide::test::write_file;
using Titles = std::vector<std::string>;

namespace {

/// What ``texts`` has read of ``link``; a "(none)" when it has not.
[[nodiscard]] Titles titles(const LinkedTexts& texts, const LinkKey& link)
{
    const auto words = texts.words();
    const auto it = words->find(link);
    if (it == words->end()) {
        return {"(none)"};
    }
    Titles out;
    for (const auto& item : it->second) {
        out.push_back(item.title);
    }
    return out;
}

[[nodiscard]] LinkKey file_link(const std::filesystem::path& path)
{
    return {LinkSource::File, path.string()};
}

[[nodiscard]] LinkKey feed_link(const HttpStub& server)
{
    return {LinkSource::Feed, server.url().toString().toStdString()};
}

[[nodiscard]] QByteArray answer(const QByteArray& body)
{
    return "HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
}

constexpr LinkedTexts::Pace k_quick{.file = 20ms, .second = 20ms, .retry = 20ms};
const QByteArray k_feed = "<rss><channel><item><title>Soup</title></item></channel></rss>";

}  // namespace

TEST_CASE("A linked file is read, and again as it changes", "[app][linked-texts]")
{
    seventhslide::test::TempDir tmp;
    const auto link = file_link(tmp.path / "news.txt");
    QObject show;
    LinkedTexts texts(k_quick);
    texts.follow(&show, {{link, 5}});
    CHECK_FALSE(wait_until([&] { return !texts.words()->empty(); }, 100));

    write_file(tmp.path / "news.txt", "One\nTwo\n");
    REQUIRE(wait_until([&] { return titles(texts, link) == Titles{"One", "Two"}; }));

    write_file(tmp.path / "news.txt", "Three");
    const auto before = texts.words();
    REQUIRE(wait_until([&] { return titles(texts, link) == Titles{"Three"}; }));
    // What was handed out stays as it was.
    CHECK(before->at(link).size() == 2);

    // Gone: the last words stay.
    REQUIRE(wait_until([&] {
        std::error_code busy;  // Windows, as it is being read
        std::filesystem::remove(tmp.path / "news.txt", busy);
        return !std::filesystem::exists(tmp.path / "news.txt", busy);
    }));
    CHECK_FALSE(wait_until([&] { return titles(texts, link) != Titles{"Three"}; }, 100));
}

TEST_CASE("A linked file that changes at each reading is followed", "[app][linked-texts]")
{
    // A countdown, say, written more often than it is read.
    seventhslide::test::TempDir tmp;
    write_file(tmp.path / "clock.txt", "0");
    const auto link = file_link(tmp.path / "clock.txt");
    QObject show;
    LinkedTexts texts({.file = 300ms});
    texts.follow(&show, {{link, 5}});
    REQUIRE(wait_until([&] { return titles(texts, link) == Titles{"0"}; }));
    std::set<std::string> shown;
    int count = 0;
    QTimer clock;
    QObject::connect(&clock, &QTimer::timeout, &clock,
                     [&] { write_file(tmp.path / "clock.txt", std::to_string(++count)); });
    clock.start(250ms);
    REQUIRE(wait_until([&] {
        const auto now = titles(texts, link);
        shown.insert(now.begin(), now.end());
        return shown.size() >= 3;
    }));
}

TEST_CASE("Only a small text file is read", "[app][linked-texts]")
{
    seventhslide::test::TempDir tmp;
    write_file(tmp.path / "notes.ini", "secret");
    write_file(tmp.path / "long.txt", std::string(64 * 1024 + 1, 'x'));
    std::filesystem::create_directories(tmp.path / "folder.txt");
    QObject show;
    LinkedTexts texts(k_quick);
    write_file(tmp.path / "good.txt", "Soup");
    const auto good = file_link(tmp.path / "good.txt");
    const Links links{{good, 5},
                      {file_link(tmp.path / "notes.ini"), 5},
                      {file_link(tmp.path / "long.txt"), 5},
                      {file_link(tmp.path / "folder.txt"), 5},
                      {file_link("news.txt"), 5}};
    texts.follow(&show, links);
    REQUIRE(wait_until([&] { return titles(texts, good) == Titles{"Soup"}; }));
    CHECK_FALSE(wait_until([&] { return texts.words()->size() > 1; }, 200));
}

TEST_CASE("A linked feed is asked for again and again", "[app][linked-texts]")
{
    HttpStub server(answer(k_feed));
    const auto link = feed_link(server);
    QObject show;
    LinkedTexts texts(k_quick);
    texts.follow(&show, {{link, 5}});
    REQUIRE(wait_until([&] { return titles(texts, link) == Titles{"Soup"}; }));
    const auto read = texts.words();
    REQUIRE(wait_until([&] { return server.connections() >= 3; }));
    // The same words are the same object: nothing to show again.
    CHECK(texts.words() == read);
}

TEST_CASE("A feed is asked for as often as whoever wants it most", "[app][linked-texts]")
{
    HttpStub server(answer(k_feed));
    const auto link = feed_link(server);
    QObject show;
    QObject other;
    LinkedTexts texts({.second = 100ms});
    texts.follow(&show, {{link, 1000}});
    REQUIRE(wait_until([&] { return titles(texts, link) == Titles{"Soup"}; }));
    CHECK_FALSE(wait_until([&] { return server.connections() >= 2; }, 300));

    // Overdue by the new seconds, it is asked for now, and by them from then on.
    texts.follow(&other, {{link, 1}});
    CHECK(wait_until([&] { return server.connections() >= 4; }));
    texts.follow(&other, {});
    const auto asked = server.connections();
    CHECK_FALSE(wait_until([&] { return server.connections() > asked + 1; }, 500));

    // Seconds that keep changing do not put it off.
    int turn = 0;
    QTimer change;
    QObject::connect(&change, &QTimer::timeout, &change,
                     [&] { texts.follow(&other, {{link, 2 + ++turn % 2}}); });
    change.start(20ms);
    CHECK(wait_until([&] { return server.connections() > asked + 4; }));
}

TEST_CASE("A feed slower than it is asked for still arrives", "[app][linked-texts]")
{
    HttpStub server(answer(k_feed));
    server.delay = 400ms;
    const auto link = feed_link(server);
    QObject show;
    LinkedTexts texts({.second = 50ms});
    // The seconds change as it is on its way, too.
    int turn = 0;
    QTimer change;
    QObject::connect(&change, &QTimer::timeout, &change,
                     [&] { texts.follow(&show, {{link, 1 + ++turn % 2}}); });
    change.start(20ms);
    CHECK(wait_until([&] { return titles(texts, link) == Titles{"Soup"}; }));
}

TEST_CASE("A feed that cannot be read is tried again soon", "[app][linked-texts]")
{
    QObject show;
    LinkedTexts texts({.file = 1h, .second = 1h, .retry = 100ms});
    for (const auto& answered : {answer("<html>Sign in</html>"), QByteArray("HTTP/1.1 404 Gone\r\n\r\n")}) {
        CAPTURE(answered.toStdString());
        HttpStub server(answered);
        const auto link = feed_link(server);
        texts.follow(&show, {{link, 5}});
        CHECK(wait_until([&] { return server.connections() >= 2; }));
        // Other seconds do not put it off.
        int turn = 0;
        QTimer change;
        QObject::connect(&change, &QTimer::timeout, &change,
                         [&] { texts.follow(&show, {{link, 5 + ++turn % 2}}); });
        change.start(10ms);
        const auto asked = server.connections();
        CHECK(wait_until([&] { return server.connections() >= asked + 3; }));
        CHECK(texts.words()->empty());
    }
}

TEST_CASE("A feed's address needs no https://, and is a web address", "[app][linked-texts]")
{
    HttpStub server;
    QObject show;
    LinkedTexts texts(k_quick);
    const auto host = "127.0.0.1:" + std::to_string(server.url().port());
    texts.follow(&show, {{{LinkSource::Feed, "ftp://" + host + "/feed"}, 5}, {{LinkSource::Feed, ""}, 5}});
    CHECK_FALSE(wait_until([&] { return server.connections() > 0; }, 200));
    texts.follow(&show, {{{LinkSource::Feed, host + "/feed?of=http://example.org"}, 5}});
    // How TLS sets off.
    CHECK(wait_until([&] { return server.request.startsWith('\x16'); }));
}

TEST_CASE("Only so many links are read at once", "[app][linked-texts]")
{
    seventhslide::test::TempDir tmp;
    write_file(tmp.path / "z.txt", "Last");
    const auto last = file_link(tmp.path / "z.txt");
    QObject imported;
    QObject show;
    LinkedTexts texts(k_quick);
    Links many;
    for (std::size_t i = 0; i < LinkedTexts::k_most_links; ++i) {
        many.emplace(file_link(tmp.path / (std::to_string(i) + ".txt")), 5);
    }
    texts.follow(&imported, many);
    texts.follow(&show, {{last, 5}});
    CHECK_FALSE(wait_until([&] { return !texts.words()->empty(); }, 200));
    // Its turn comes as others go.
    texts.follow(&imported, {});
    CHECK(wait_until([&] { return titles(texts, last) == Titles{"Last"}; }));
}

TEST_CASE("A link is read for as long as anyone follows it", "[app][linked-texts]")
{
    HttpStub server(answer(k_feed));
    const auto link = feed_link(server);
    LinkedTexts texts(k_quick);
    QObject other;
    auto show = std::make_unique<QObject>();
    texts.follow(&other, {{link, 5}});
    texts.follow(show.get(), {{link, 5}});
    REQUIRE(wait_until([&] { return titles(texts, link) == Titles{"Soup"}; }));
    texts.follow(&other, {});
    CHECK(titles(texts, link) == Titles{"Soup"});
    show.reset();
    CHECK(texts.words()->empty());
}
