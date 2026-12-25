// A signage machine updating itself from GitHub's releases on its own
// channel: what it lists, downloads, waits for and installs, the system
// service that installs it, and Update Now, the checks and the settings over
// real connections. file:// folders and a throwaway release key stand in for
// GitHub and the owner, and a stand-in for the installer, so nothing goes
// online and nothing is installed.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "file_test_helpers.hpp"
#include "http_stub.hpp"
#include "signage_machine_test_helpers.hpp"
#include "signage_update_test_helpers.hpp"
#include "store_file_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/link/frames.hpp>
#include <seventhslide/link/tls.hpp>
#include <seventhslide/machine/updater.hpp>
#include <seventhslide/update/signed_release.hpp>
#include <seventhslide/update/staged_update.hpp>
#include <seventhslide/util/read_file.hpp>
#include <seventhslide/version.hpp>

#if defined(__linux__)
#include <seventhslide/machine/unattended_install.hpp>
#endif

#include <QHostAddress>
#include <QSignalSpy>
#include <QSslError>
#include <QSslSocket>
#include <QTime>
#include <QUrl>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;
using nlohmann::json;
using seventhslide::machine::MachineUpdater;
using seventhslide::machine::update_said;
using seventhslide::update::Channel;
using seventhslide::update::UpdateHours;
using seventhslide::update::UpdateRequest;
using seventhslide::update::UpdateSettings;
using seventhslide::update::Version;
using State = MachineUpdater::State;
using seventhslide::test::file_bytes;
using seventhslide::test::v;
using seventhslide::test::write_file;
using namespace seventhslide::test::signage_machine;
using namespace seventhslide::test::signage_update;

namespace {

/// A machine's updater running 1.3.0, its retries and looks quick.
struct Updating {
    seventhslide::test::QtBootstrap qt;
    Releases releases;
    FakeInstaller installer;
    seventhslide::test::TempDir dir;
    bool busy = false;
    QTime now{12, 0};
    MachineUpdater::Options options;
    std::unique_ptr<MachineUpdater> updater;

    Updating()
    {
        releases.publish("1.3.0");
        options.running = v("1.3.0");
        options.package_file = k_deb;
        options.key = releases.key.key();
        options.installer = &installer;
        options.releases_url = releases.list_url();
        options.repository = seventhslide::app::AppUpdater::repository();
        options.file_url = releases.url();
        options.kept = dir.path / "updates.json";
        options.busy = [this] { return busy; };
        options.clock = [this] { return now; };
        options.look_ms = 50;
        options.retry_ms = 60000;
        options.install_again_ms = 60000;
        options.trial_ms = 50;
    }
    MachineUpdater& start()
    {
        updater = std::make_unique<MachineUpdater>(options);
        return *updater;
    }
    /// Wait for a check that comes to nothing; whether one did.
    bool troubled()
    {
        return seventhslide::test::wait_until([&] { return !updater->checking() && !updater->trouble().empty(); }, 10000);
    }
    /// Wait for ``state``; whether it came to it.
    bool comes_to(State state, int ms = 10000)
    {
        return seventhslide::test::wait_until([&] { return updater->state() == state; }, ms);
    }
    /// Wait for a list of releases to be read; whether one was.
    bool listed()
    {
        return seventhslide::test::wait_until([&] { return !updater->checked().empty() && !updater->checking(); }, 10000);
    }
};

/// The files of a release that lists no package.
const std::vector<std::string> k_sums_only = {std::string(seventhslide::update::k_sums_file),
                                              std::string(seventhslide::update::k_sums_signature_file)};

}  // namespace

TEST_CASE("A machine installs the newest release on its channel, and keeps the one it runs beside it",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    u.releases.publish("1.5.0");
    u.releases.publish("1.6.0-beta.1");
    auto& updater = u.start();
    CHECK(updater.state() == State::unknown);
    CHECK(updater.checked().empty());
    CHECK(update_said(updater.status()) == "This machine has not checked for updates yet.");
    CHECK(updater.status().value("channel", std::string()) == "stable");
    QSignalSpy began(&updater, &MachineUpdater::install_began);
    QSignalSpy installed(&updater, &MachineUpdater::installed);
    REQUIRE(u.comes_to(State::downloading));
    CHECK_FALSE(updater.checked().empty());
    CHECK(updater.version() == "1.5.0");
    REQUIRE(u.comes_to(State::installing));
    CHECK(began.count() == 1);
    REQUIRE(u.installer.asked.size() == 1);
    CHECK(u.installer.asked[0] == UpdateRequest{v("1.5.0"), v("1.3.0")});
    // Both whole, each with its signed checksums.
    for (const auto* version : {"1.3.0", "1.5.0"}) {
        const auto staged =
            seventhslide::update::check_staged(u.installer.dir.path, v(version), k_deb, u.releases.key.key());
        REQUIRE(staged.has_value());
        CHECK(file_bytes(staged->path) == Releases::package_of(version));
    }
    // Nothing more is begun while it installs, and once it did, it ends.
    u.releases.publish("1.6.0");
    updater.check();
    seventhslide::test::run_events_for(150);
    CHECK(u.installer.asked.size() == 1);
    CHECK(installed.isEmpty());
    u.installer.done({});
    CHECK(installed.count() == 1);
}

TEST_CASE("A machine's version never released is replaced without being kept", "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    u.options.running = v("1.3.5");
    u.start();
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked[0] == UpdateRequest{v("1.4.0"), std::nullopt});
}

TEST_CASE("A machine takes final releases only, unless an editor sets it to take betas too",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    u.releases.publish("1.5.0-beta.1");
    SECTION("final releases, unless set")
    {
        auto& updater = u.start();
        CHECK(updater.channel() == Channel::stable);
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.4.0"));
    }
    SECTION("betas, once set, and that is kept")
    {
        u.start().set_settings({true, std::nullopt, Channel::beta});
        auto& updater = u.start();
        CHECK(updater.settings().channel == Channel::beta);
        CHECK(updater.status().value("channel", std::string()) == "beta");
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.5.0-beta.1"));
    }
    SECTION("a beta found is left as final releases only are set")
    {
        auto& updater = u.start();
        updater.set_settings({false, std::nullopt, Channel::beta});
        REQUIRE(u.comes_to(State::available));
        CHECK(updater.version() == "1.5.0-beta.1");
        updater.set_settings({false, std::nullopt, Channel::stable});
        REQUIRE(seventhslide::test::wait_until([&] { return updater.version() == "1.4.0"; }, 10000));
        CHECK(updater.state() == State::available);
    }
}

TEST_CASE("A machine on a beta set to take final releases keeps it until a final release passes it",
          "[update][signage][machine]")
{
    Updating u;
    u.options.running = v("1.5.0-beta.1");
    u.releases.publish("1.4.2");
    auto& updater = u.start();
    REQUIRE(u.listed());
    CHECK(updater.state() == State::current);
    CHECK(update_said(updater.status()) == "SeventhSlide is up to date.");
    u.releases.publish("1.5.0");
    updater.check();
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked[0] == UpdateRequest{v("1.5.0"), std::nullopt});
}

TEST_CASE("Another channel is taken at once, even while a failure holds the machine", "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.5.0-beta.1", std::string(64, 'a'));
    u.releases.publish("1.4.0");
    auto& updater = u.start();
    updater.set_settings({true, std::nullopt, Channel::beta});
    REQUIRE(u.comes_to(State::failed));
    CHECK(updater.version() == "1.5.0-beta.1");
    updater.set_settings({true, std::nullopt, Channel::stable});
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked[0].version == v("1.4.0"));
}

TEST_CASE("A machine leaves a release without its package or signed checksums alone, for the next newest",
          "[update][signage][machine]")
{
    Updating u;
    SECTION("one without this machine's package")
    {
        u.releases.publish("1.5.0", {}, k_sums_only);
        auto& updater = u.start();
        REQUIRE(u.troubled());
        CHECK(updater.trouble() == "SeventhSlide 1.5.0 has no package for this machine.");
        CHECK(update_said(updater.status()) == updater.trouble());
        CHECK(updater.state() == State::unknown);
        CHECK(updater.version().empty());
        u.releases.publish("1.4.0");
        updater.check();
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.4.0"));
    }
    SECTION("one without signed checksums")
    {
        u.releases.publish("1.5.0", {}, {k_deb});
        u.releases.publish("1.4.0");
        u.start();
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.4.0"));
    }
    SECTION("one signed with another key")
    {
        Releases other;
        other.publish("1.5.0");
        fs::copy(other.dir.path / "1.5.0", u.releases.dir.path / "1.5.0");
        u.releases.list("1.5.0");
        auto& updater = u.start();
        REQUIRE(u.troubled());
        CHECK(updater.trouble() == "SeventhSlide 1.5.0 is not signed with SeventhSlide's release key.");
        CHECK_FALSE(fs::exists(u.installer.dir.path / "1.5.0" / k_deb));
    }
    SECTION("published whole later, it is found at the next check")
    {
        u.releases.publish("1.5.0", {}, {k_deb});
        auto& updater = u.start();
        REQUIRE(u.troubled());
        u.releases.publish("1.5.0");
        updater.check();
        CHECK(updater.checking());
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.5.0"));
        CHECK(updater.trouble().empty());
    }
    SECTION("or once a day")
    {
        u.options.check_ms = 300;
        u.releases.publish("1.5.0", {}, {k_deb});
        u.start();
        REQUIRE(u.troubled());
        u.releases.publish("1.5.0");
        REQUIRE(u.comes_to(State::installing));
    }
}

TEST_CASE("A download that is not what was signed is not installed, and is fetched again without a new list",
          "[update][signage][machine]")
{
    Updating u;
    u.options.retry_ms = 500;
    u.releases.publish("1.4.0", std::string(64, 'a'));
    // GitHub's list, served so that each time it is asked for counts.
    const auto list = QByteArray::fromStdString(file_bytes(u.releases.dir.path / "list.json"));
    const seventhslide::test::HttpStub github("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: "
                                              + QByteArray::number(list.size()) + "\r\nConnection: close\r\n\r\n"
                                              + list);
    u.options.releases_url = github.url();
    auto& updater = u.start();
    REQUIRE(u.comes_to(State::failed));
    CHECK_THAT(updater.why(), ContainsSubstring("did not match"));
    CHECK_FALSE(fs::exists(u.installer.dir.path / "1.4.0" / k_deb));
    CHECK_THAT(update_said(updater.status()), ContainsSubstring("was not installed"));
    // Its checksums are read again from the release's files, and GitHub's
    // list is not asked for again.
    u.releases.publish("1.4.0");
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked.size() == 1);
    CHECK(updater.trouble().empty());
    CHECK(github.connections() == 1);
}

TEST_CASE("A machine installs by itself only within its update hours, and Update Now at any time",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    {
        auto& updater = u.start();
        updater.set_settings({true, UpdateHours{2 * 60, 5 * 60}});
        REQUIRE(u.comes_to(State::waiting));
        CHECK(updater.status().value("from", std::string()) == "02:00");
        CHECK(update_said(updater.status()) == "SeventhSlide 1.4.0 is downloaded. It is installed at 02:00.");
        seventhslide::test::run_events_for(150);
        CHECK(u.installer.asked.empty());
    }
    // Kept, for when it starts again.
    auto& updater = u.start();
    CHECK(updater.settings() == UpdateSettings{true, UpdateHours{2 * 60, 5 * 60}});
    REQUIRE(u.comes_to(State::waiting));
    SECTION("they begin")
    {
        u.now = QTime(2, 0);
        REQUIRE(u.comes_to(State::installing));
    }
    SECTION("they are taken away")
    {
        updater.set_settings({true, std::nullopt});
        CHECK(updater.state() == State::installing);
    }
    SECTION("an editor says now")
    {
        updater.update_now("1.4.0");
        CHECK(updater.state() == State::installing);
    }
    SECTION("a program arrives as they begin")
    {
        u.busy = true;
        u.now = QTime(2, 0);
        REQUIRE(seventhslide::test::wait_until([&] { return updater.why() == "A program is arriving."; }, 5000));
        CHECK(updater.state() == State::waiting);
        // Not even Update Now cuts it off.
        updater.update_now("1.4.0");
        CHECK(updater.state() == State::waiting);
        u.busy = false;
        REQUIRE(u.comes_to(State::installing));
    }
    CHECK(u.installer.asked.size() == 1);
}

TEST_CASE("A machine not to update automatically finds an update, and installs it when an editor says so",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    {
        auto& updater = u.start();
        updater.set_settings({false, UpdateHours{2 * 60, 5 * 60}});
    }
    // Kept, for when it starts again.
    auto& updater = u.start();
    CHECK_FALSE(updater.settings().automatic);
    REQUIRE(u.comes_to(State::available));
    CHECK(updater.version() == "1.4.0");
    CHECK_THAT(update_said(updater.status()), ContainsSubstring("1.4.0 is available"));
    // Not even fetched, its hours or none.
    u.now = QTime(3, 0);
    seventhslide::test::run_events_for(150);
    CHECK(updater.state() == State::available);
    CHECK_FALSE(fs::exists(u.installer.dir.path / "1.4.0"));
    SECTION("the newer of two is the one found")
    {
        u.releases.publish("1.5.0");
        updater.check();
        REQUIRE(seventhslide::test::wait_until([&] { return updater.version() == "1.5.0"; }, 10000));
        CHECK(updater.state() == State::available);
        updater.update_now("1.5.0");
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.5.0"));
    }
    SECTION("an editor says now")
    {
        u.now = QTime(12, 0);
        updater.update_now("1.4.0");
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.4.0"));
        // It was not: the next waits for an editor too.
        u.installer.done("The disk is full.");
        CHECK(updater.state() == State::failed);
        u.releases.publish("1.5.0");
        updater.check();
        REQUIRE(u.comes_to(State::available));
        CHECK(updater.version() == "1.5.0");
    }
    SECTION("it is to again")
    {
        updater.set_settings({});
        REQUIRE(u.comes_to(State::installing));
    }
}

TEST_CASE("Update settings a machine cannot read install nothing by themselves, and are left as they are",
          "[update][signage][machine]")
{
    Updating u;
    const std::string damaged = GENERATE(as<std::string>(), "{", R"({"automatic": 1})",
                                         R"({"automatic": true, "hours": null, "channel": "Beta"})");
    seventhslide::test::write_file_bytes(u.options.kept, damaged);
    auto& updater = u.start();
    CHECK_FALSE(updater.settings().automatic);
    // Set, it lasts the run.
    updater.set_settings({});
    CHECK(updater.settings().automatic);
    CHECK(seventhslide::util::read_file(u.options.kept) == damaged);
}

TEST_CASE("A check that cannot reach GitHub says so, and leaves what was found as it was", "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    bool away = false;
    u.options.file_url = [&away, url = u.releases.url()](const Version& version, std::string_view name) {
        // Nothing listens there.
        return away ? QUrl(QStringLiteral("http://127.0.0.1:1/")) : url(version, name);
    };
    const auto list = u.releases.dir.path / "list.json";
    MachineUpdater* updater = nullptr;
    const auto start = [&] {
        updater = &u.start();
        updater->set_settings({false, std::nullopt});
    };
    SECTION("its list, read before")
    {
        start();
        REQUIRE(u.comes_to(State::available));
        const auto checked = updater->checked();
        fs::remove(list);
        updater->check();
        REQUIRE(u.troubled());
        CHECK_THAT(updater->trouble(), ContainsSubstring("could not reach GitHub"));
        CHECK(updater->state() == State::available);
        CHECK(updater->version() == "1.4.0");
        CHECK(updater->checked() == checked);
        CHECK(updater->status().value("trouble", std::string()) == updater->trouble());
    }
    SECTION("its list, read again: the release it names is not looked for again")
    {
        start();
        REQUIRE(u.comes_to(State::available));
        away = true;
        updater->check();
        CHECK(updater->checking());
        REQUIRE(seventhslide::test::wait_until([&] { return !updater->checking(); }, 10000));
        CHECK(updater->trouble().empty());
        CHECK(updater->state() == State::available);
        CHECK(updater->version() == "1.4.0");
    }
    SECTION("its list, never read")
    {
        fs::remove(list);
        start();
        REQUIRE(u.troubled());
        CHECK_THAT(updater->trouble(), ContainsSubstring("could not reach GitHub"));
        CHECK(updater->state() == State::unknown);
        CHECK(updater->version().empty());
        CHECK(updater->checked().empty());
    }
    SECTION("a release's checksums")
    {
        away = true;
        start();
        REQUIRE(u.troubled());
        CHECK_THAT(updater->trouble(), ContainsSubstring("could not reach GitHub"));
        CHECK(updater->state() == State::unknown);
        CHECK(updater->version().empty());
    }
    SECTION("a list it cannot read")
    {
        write_file(list, "<html>");
        start();
        REQUIRE(u.troubled());
        CHECK(updater->trouble() == "GitHub's list of releases could not be read.");
        CHECK(updater->state() == State::unknown);
    }
    // Each change is said once: what its looks find the same is not.
    QSignalSpy changed(updater, &MachineUpdater::changed);
    seventhslide::test::run_events_for(150);
    CHECK(changed.isEmpty());
    away = false;
    u.releases.list_all();
    updater->check();
    REQUIRE(u.comes_to(State::available));
    REQUIRE(seventhslide::test::wait_until([&] { return updater->trouble().empty(); }, 10000));
    CHECK_FALSE(updater->checked().empty());
}

TEST_CASE("A first list that fails is read again after a while", "[update][signage][machine]")
{
    Updating u;
    u.options.retry_ms = 300;
    u.releases.publish("1.4.0");
    const auto list = u.releases.dir.path / "list.json";
    fs::rename(list, u.releases.dir.path / "later.json");
    auto& updater = u.start();
    REQUIRE(u.troubled());
    CHECK(updater.state() == State::unknown);
    fs::rename(u.releases.dir.path / "later.json", list);
    REQUIRE(u.comes_to(State::installing));
    CHECK(updater.trouble().empty());
}

TEST_CASE("Update Now does not wait for a first list, nor stops when it fails", "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    fs::remove(u.releases.dir.path / "list.json");
    auto& updater = u.start();
    updater.check();
    REQUIRE(updater.checking());
    updater.update_now("1.4.0");
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked[0].version == v("1.4.0"));
    // The list's failure is still said: the checksums read are not a list.
    CHECK_THAT(updater.trouble(), ContainsSubstring("could not reach GitHub"));
    CHECK(updater.checked().empty());
}

TEST_CASE("A list that fails leaves the one read before, and what was downloaded installs in its hours",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    auto& updater = u.start();
    updater.set_settings({true, UpdateHours{2 * 60, 5 * 60}});
    REQUIRE(u.comes_to(State::waiting));
    fs::remove(u.releases.dir.path / "list.json");
    updater.check();
    REQUIRE(u.troubled());
    CHECK(updater.state() == State::waiting);
    u.now = QTime(2, 0);
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked[0].version == v("1.4.0"));
}

TEST_CASE("A list slow to come is waited for, and asked for once", "[update][signage][machine]")
{
    Updating u;
    // A network that takes the request and never answers.
    seventhslide::test::HttpStub github;
    u.options.releases_url = github.url();
    auto& updater = u.start();
    REQUIRE(seventhslide::test::wait_until([&] { return updater.checking(); }, 5000));
    CHECK(updater.status().value("checking", false));
    // Looks, and a check asked for meanwhile, are that one.
    updater.check();
    seventhslide::test::run_events_for(150);
    CHECK(updater.checking());
    CHECK(github.connections() == 1);
}

TEST_CASE("A machine GitHub will not answer says so, and asks again only at the next check",
          "[update][signage][machine]")
{
    Updating u;
    seventhslide::test::HttpStub github(QByteArray("HTTP/1.1 403 Forbidden\r\nContent-Type: application/json\r\n"
                                                   "Content-Length: 2\r\nConnection: close\r\n\r\n{}"));
    u.options.releases_url = github.url();
    // Were it held for a while, it would ask again at once.
    u.options.retry_ms = 50;
    auto& updater = u.start();
    REQUIRE(u.troubled());
    CHECK(updater.trouble()
          == "GitHub is not answering checks from this network for now. This machine will try again tomorrow.");
    CHECK(update_said(updater.status()) == updater.trouble());
    CHECK(updater.state() == State::unknown);
    CHECK(updater.checked().empty());
    CHECK(QString::fromLatin1(github.request)
              .contains(QStringLiteral("Accept: application/vnd.github+json"), Qt::CaseInsensitive));
    seventhslide::test::run_events_for(150);
    CHECK(github.connections() == 1);
    updater.check();
    REQUIRE(seventhslide::test::wait_until([&] { return github.connections() == 2 && !updater.checking(); }, 10000));
    CHECK(updater.trouble()
          == "GitHub is not answering checks from this network for now. This machine will try again tomorrow.");
    CHECK(updater.state() == State::unknown);
}

TEST_CASE("Update Now takes a machine to any signed release newer than its own, whatever its channel",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0-beta.1");
    u.releases.publish("1.2.0");
    auto& updater = u.start();
    REQUIRE(u.listed());
    CHECK(updater.state() == State::current);
    updater.update_now("1.3.0");
    updater.update_now("1.2.0");
    updater.update_now("");
    updater.update_now("not a version");
    CHECK(updater.state() == State::current);
    updater.update_now("1.4.0-beta.1");
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked[0].version == v("1.4.0-beta.1"));
}

TEST_CASE("An install that fails is tried again a day later, or at Update Now", "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    auto& updater = u.start();
    QSignalSpy failed(&updater, &MachineUpdater::not_installed);
    REQUIRE(u.comes_to(State::installing));
    u.installer.done("The disk is full.");
    CHECK(failed.count() == 1);
    CHECK(updater.state() == State::failed);
    CHECK(updater.why() == "The disk is full.");
    // The screens are not taken again and again.
    updater.check();
    seventhslide::test::run_events_for(150);
    CHECK(u.installer.asked.size() == 1);
    updater.update_now("1.4.0");
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked.size() == 2);
}

TEST_CASE("A version a machine went back from is not installed again by itself", "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    u.installer.back = v("1.4.0");
    auto& updater = u.start();
    REQUIRE(u.comes_to(State::failed));
    CHECK(updater.version() == "1.4.0");
    CHECK_THAT(updater.why(), ContainsSubstring("1.4.0 would not run on this machine, which went back to 1.3.0"));
    SECTION("the next one is")
    {
        u.releases.publish("1.4.1");
        updater.check();
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.4.1"));
    }
    SECTION("or it is, when an editor says so")
    {
        updater.update_now("1.4.0");
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.4.0"));
    }
}

TEST_CASE("A build that cannot update itself says so, and asks GitHub nothing", "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    // Were it asked, the list would not be there.
    u.options.releases_url = QUrl::fromLocalFile(QString::fromStdString((u.dir.path / "none.json").string()));
    const bool keyless = GENERATE(true, false);
    if (keyless) {
        u.options.key.reset();
    } else {
        u.options.package_file.clear();
    }
    auto& updater = u.start();
    bool checked = false;
    QObject::connect(&updater, &MachineUpdater::changed, &updater,
                     [&] { checked = checked || updater.checking(); });
    REQUIRE(u.comes_to(State::cannot));
    CHECK(updater.version().empty());
    CHECK(updater.why() == "This build of SeventhSlide cannot update itself. Update it by hand.");
    CHECK(update_said(updater.status()) == updater.why());
    // A list would be asked for at once.
    updater.check();
    CHECK_FALSE(checked);
    CHECK(updater.trouble().empty());
    CHECK(updater.checked().empty());
}

TEST_CASE("A machine on a system that cannot update it says so, with the release to install by hand",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    std::string why;
    SECTION("a system without an unattended install")
    {
        u.options.installer = nullptr;
        why = "A machine on this system cannot update itself yet";
    }
    SECTION("a computer not set up for it")
    {
        u.installer.cannot = "Not set up.";
        why = "Not set up.";
    }
    auto& updater = u.start();
    REQUIRE(u.comes_to(State::cannot));
    CHECK(updater.version() == "1.4.0");
    CHECK_THAT(updater.why(), ContainsSubstring(why));
    CHECK_THAT(update_said(updater.status()), ContainsSubstring("SeventhSlide 1.4.0 was not installed: " + why));
    // Nor can Update Now, and checks go on without it.
    updater.update_now("1.4.0");
    CHECK(updater.state() == State::cannot);
    u.releases.publish("1.5.0");
    updater.check();
    CHECK(updater.checking());
    REQUIRE(seventhslide::test::wait_until([&] { return updater.version() == "1.5.0"; }, 10000));
    CHECK(updater.state() == State::cannot);
    CHECK(u.installer.asked.empty());
}

TEST_CASE("A version just installed is kept once it has run a while", "[update][signage][machine]")
{
    Updating u;
    u.start();
    seventhslide::test::run_events_for(150);
    CHECK(u.installer.kept == 0);
    u.installer.trial = true;
    u.start();
    REQUIRE(seventhslide::test::wait_until([&] { return u.installer.kept == 1; }, 5000));
    seventhslide::test::run_events_for(150);
    CHECK(u.installer.kept == 1);
}

TEST_CASE("A trial that could not be ended is ended later", "[update][signage][machine]")
{
    Updating u;
    u.installer.trial = true;
    u.installer.can_end_trial = false;
    u.start();
    REQUIRE(seventhslide::test::wait_until([&] { return u.installer.kept >= 2; }, 5000));
    u.installer.can_end_trial = true;
    const auto tried = u.installer.kept;
    REQUIRE(seventhslide::test::wait_until([&] { return u.installer.kept == tried + 1; }, 5000));
    seventhslide::test::run_events_for(150);
    CHECK(u.installer.kept == tried + 1);
}

#if defined(__linux__)

namespace {

/// A program at ``path`` that says what it was run with, in ``path``.said,
/// and ends with ``status``.
std::string stub(const fs::path& path, int status, const std::string& also = {})
{
    write_file(path, "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$0.said\"\n" + also + "\nexit " + std::to_string(status) + "\n");
    fs::permissions(path, fs::perms::owner_all);
    return path.string();
}

}  // namespace

TEST_CASE("A machine's service installs what it staged, through the system's", "[update][signage][machine]")
{
    using seventhslide::machine::ServiceInstaller;
    const seventhslide::test::QtBootstrap qt;
    const seventhslide::test::TempDir dir;
    ServiceInstaller::Options options;
    options.staging = dir.path / "update";
    options.kept = dir.path / "kept";
    options.start = {stub(dir.path / "start", 0), "--first"};
    options.set_up = true;

    const auto install = [&] {
        ServiceInstaller installer(v("1.3.0"), options);
        std::optional<std::string> said;
        installer.install([&](std::string why) { said = std::move(why); });
        REQUIRE(seventhslide::test::wait_until([&] { return said.has_value(); }, 10000));
        return *said;
    };
    CHECK(install().empty());
    CHECK(file_bytes(dir.path / "start.said") == "--first\nseventhslide-signage-update.service\n");

    options.start = {stub(dir.path / "start", 1)};
    CHECK(install() == "The update could not be installed.");
    write_file(options.kept / "failed", "Not signed.\nmore\n");
    CHECK(install() == "Not signed.");
    options.start = {(dir.path / "none").string()};
    CHECK(install() == "Not signed.");

    ServiceInstaller installer(v("1.4.0"), options);
    CHECK(installer.why_not().empty());
    CHECK(fs::is_directory(options.staging));
    CHECK_FALSE(installer.on_trial());
    CHECK_FALSE(installer.went_back_from().has_value());
    write_file(options.kept / "trial" / "version", "1.4.0\n");
    write_file(options.kept / "went-back", "1.5.0\n");
    CHECK(installer.on_trial());
    CHECK(installer.went_back_from() == v("1.5.0"));
    CHECK_FALSE(ServiceInstaller(v("1.3.0"), options).on_trial());
    // Where no service keeps it running, nothing would start it again.
    options.set_up = false;
    CHECK_THAT(ServiceInstaller(v("1.4.0"), options).why_not(), ContainsSubstring("not set up"));
}

TEST_CASE("Root installs only a newer release, signed, and keeps the one it replaces", "[update][signage][machine]")
{
    using seventhslide::machine::install_staged;
    const seventhslide::test::QtBootstrap qt;
    Releases releases;  // laid out as an update is staged
    const seventhslide::test::TempDir dir;
    seventhslide::machine::InstallStaged options;
    options.staging = releases.dir.path;
    options.kept = dir.path / "kept";
    options.running = v("1.3.0");
    options.package_file = k_deb;
    options.key = releases.key.key();
    options.helper = stub(dir.path / "helper", 0);
    fs::create_directories(options.kept);
    const auto said = [&] { return file_bytes(dir.path / "helper.said"); };
    const auto ask = [&](const UpdateRequest& request) { write_file(options.staging / "update.json", request.to_text()); };
    const auto trial = options.kept / "trial";

    CHECK_THAT(install_staged(options), ContainsSubstring("No update is staged"));
    ask({v("1.4.0"), v("1.3.0")});
    CHECK_THAT(install_staged(options), ContainsSubstring("was not signed"));
    releases.publish("1.4.0");
    // Not without the one it replaces, when that is said to be there.
    CHECK_THAT(install_staged(options), ContainsSubstring("to go back to could not be kept"));
    releases.publish("1.3.0", std::string(64, 'a'));
    CHECK_THAT(install_staged(options), ContainsSubstring("to go back to could not be kept"));
    CHECK_FALSE(fs::exists(trial));
    CHECK(said().empty());

    releases.publish("1.3.0");
    write_file(options.kept / "went-back", "1.3.9\n");
    CHECK(install_staged(options).empty());
    CHECK(said() == (options.staging / "1.4.0" / k_deb).string() + "\n"
                        + seventhslide::crypto::sha256_hex(Releases::package_of("1.4.0")) + "\ndeb\n");
    CHECK(file_bytes(trial / "version") == "1.4.0\n");
    CHECK(file_bytes(trial / "replaced") == "1.3.0\n");
    CHECK(file_bytes(trial / "starts") == "0\n");
    CHECK(file_bytes(trial / "replaced.deb") == Releases::package_of("1.3.0"));
    CHECK_FALSE(fs::exists(options.kept / "went-back"));
    CHECK_FALSE(fs::exists(options.kept / "trial.new"));

    SECTION("an older release, however well signed, is not installed")
    {
        fs::remove(dir.path / "helper.said");
        releases.publish("1.2.0");
        ask({v("1.2.0"), std::nullopt});
        CHECK_THAT(install_staged(options), ContainsSubstring("is not newer"));
        CHECK(said().empty());
    }
    SECTION("the one running, installed by hand meanwhile, is not installed again")
    {
        fs::remove(dir.path / "helper.said");
        ask({v("1.3.0"), std::nullopt});
        CHECK(install_staged(options).empty());
        CHECK(said().empty());
    }
    SECTION("one whose install fails is not on trial")
    {
        options.helper = stub(dir.path / "helper", 1);
        CHECK_THAT(install_staged(options), ContainsSubstring("could not be installed"));
        CHECK_FALSE(fs::exists(trial));
    }
    SECTION("with none to go back to, nothing kept before counts as it")
    {
        ask({v("1.4.0"), std::nullopt});
        CHECK(install_staged(options).empty());
        CHECK_FALSE(fs::exists(trial));
    }
    SECTION("the one to go back to is the one running, and a file")
    {
        releases.publish("1.2.0");
        ask({v("1.4.0"), v("1.2.0")});
        CHECK_THAT(install_staged(options), ContainsSubstring("could not be kept"));
        const auto package = options.staging / "1.3.0" / k_deb;
        fs::rename(package, dir.path / "elsewhere");
        fs::create_symlink(dir.path / "elsewhere", package);
        ask({v("1.4.0"), v("1.3.0")});
        CHECK_THAT(install_staged(options), ContainsSubstring("could not be kept"));
    }
    SECTION("a build with no release key installs nothing")
    {
        options.key.reset();
        CHECK_THAT(install_staged(options), ContainsSubstring("cannot update itself"));
    }
}

#endif

namespace {

/// A connection as ``me`` by hand, speaking ``protocol``, running ``app``,
/// and saying in its opening to update to ``asks``, unless that is empty.
struct OtherProtocol {
    QSslSocket socket;
    seventhslide::link::FrameReader reader;

    OtherProtocol(const seventhslide::sync::Identity& me, quint16 port, int protocol, const std::string& app,
                  const std::string& asks = {})
    {
        socket.setSslConfiguration(seventhslide::link::tls_configuration(me));
        QObject::connect(&socket, &QSslSocket::sslErrors, [](const QList<QSslError>&) {});
        socket.connectToHostEncrypted("127.0.0.1", port);
        REQUIRE(seventhslide::test::wait_until([&] { return socket.isEncrypted(); }, 10000));
        socket.write(seventhslide::link::encode_message(
            {{"type", "hello"}, {"version", protocol}, {"app", app}, {"machine", me.machine},
             {"libraries", json::array()}}));
        if (!asks.empty()) {
            socket.write(seventhslide::link::encode_message({{"type", "update_now"}, {"version", asks}}));
        }
    }
    /// The ``update_now`` it is sent before the connection closes; null for none.
    json update_now()
    {
        json out;
        (void)seventhslide::test::wait_until(
            [&] {
                reader.feed(socket.readAll());
                while (auto frame = reader.next()) {
                    if (!frame->bytes) {
                        const auto message = json::parse(frame->payload.toStdString());
                        if (message.value("type", std::string()) == "update_now") {
                            out = message;
                        }
                    }
                }
                return !out.is_null() || socket.state() == QAbstractSocket::UnconnectedState;
            },
            10000);
        return out;
    }
};

}  // namespace

TEST_CASE("A machine updates itself, whatever its editors run, and they are told", "[update][signage][machine]")
{
    seventhslide::test::ensure_qt_application();
    OlderMachine older;
    older.releases.publish(OlderMachine::k_newer);
    OnNetwork net(nullptr, older.options());
    QSignalSpy updated(net.machine.get(), &seventhslide::machine::Machine::updated);
    REQUIRE(seventhslide::test::wait_until([&] { return !older.installer.asked.empty(); }, 30000));
    CHECK(older.installer.asked[0] == UpdateRequest{v(OlderMachine::k_newer), std::nullopt});
    // Its editors are told.
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto found = net.host->node().found_machines(net.uid());
            return found.contains(net.id())
                   && found.at(net.id()).status.value("update", json::object()).value("state", std::string())
                          == "installing";
        },
        20000));
    CHECK(updated.isEmpty());
    older.installer.done({});
    CHECK(updated.count() == 1);
}

TEST_CASE("An editor says how a machine's updates are set, to check for one, and to update now", "[update][signage][machine]")
{
    seventhslide::test::ensure_qt_application();
    OlderMachine older;
    auto options = older.options();
    options.clock = [] { return QTime(12, 0); };
    OnNetwork net(nullptr, std::move(options));
    const UpdateSettings night{false, UpdateHours{60, 120}, Channel::beta};
    // Through the church, which the machine is not connected to.
    auto& node = net.host->node();
    CHECK_THAT(node.set_update_settings(net.uid(), "church", night), ContainsSubstring("not a signage machine"));
    CHECK_THAT(node.set_update_settings("none", net.id(), night), ContainsSubstring("not synced"));
    REQUIRE(node.set_update_settings(net.uid(), net.id(), night).empty());
    REQUIRE(seventhslide::test::wait_until([&] { return net.machine->updater().settings() == night; }, 10000));
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto found = node.found_machines(net.uid());
            if (!found.contains(net.id())) {
                return false;
            }
            const auto& status = found.at(net.id()).status;
            return status.value("update_settings", json()) == night.to_json()
                   && status.value("update", json::object()).value("channel", std::string()) == "beta";
        },
        20000));
    // Published now, a beta or not: found, and left for an editor to install.
    older.releases.publish(std::string(seventhslide::version_string()));
    CHECK_THAT(node.check_machine_updates(net.uid(), "church"), ContainsSubstring("not a signage machine"));
    REQUIRE(node.check_machine_updates(net.uid(), net.id()).empty());
    REQUIRE(seventhslide::test::wait_until(
        [&] { return net.machine->updater().state() == MachineUpdater::State::available; }, 20000));
    CHECK(older.installer.asked.empty());
    REQUIRE(node.update_machine(net.uid(), net.id()).empty());
    REQUIRE(seventhslide::test::wait_until([&] { return !older.installer.asked.empty(); }, 20000));
}

TEST_CASE("A machine takes Update Now from an editor that speaks another protocol, of its own network alone",
          "[update][signage][machine]")
{
    seventhslide::test::ensure_qt_application();
    OlderMachine older;
    // Signed, but their packages not listed yet: not taken by themselves.
    older.releases.publish("9.0.0", {}, {});
    older.releases.publish("9.1.0", {}, {});
    OnNetwork net(nullptr, older.options());
    const auto& me = net.church.me;
    const int newer = seventhslide::link::k_protocol_version + 1;
    const auto port = net.machine->port();
    // Not heard on the network: not listened to.
    OtherProtocol(me, port, newer, "9.1.0", "9.0.0").update_now();
    // Heard there, it is.
    net.machine->node().reach().heard(me.key.public_key().fingerprint(), QHostAddress::LocalHost, port);
    OtherProtocol(me, port, newer, "9.1.0", "9.1.0").update_now();
    REQUIRE(seventhslide::test::wait_until([&] { return !older.installer.asked.empty(); }, 20000));
    CHECK(older.installer.asked.size() == 1);
    CHECK(older.installer.asked[0].version == v("9.1.0"));
}

TEST_CASE("An editor hears a machine that speaks another protocol, and says to update as it next connects",
          "[update][signage][machine]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    const auto id = net.id();
    const auto me = net.machine->node().identity(net.uid());
    net.machine.reset();
    auto& node = net.host->node();
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto found = node.found_machines(net.uid());
            return !found.contains(id) || !found.at(id).connected;
        },
        20000));
    CHECK_THAT(node.update_machine(net.uid(), id), ContainsSubstring("not connected"));

    const int earlier = seventhslide::link::k_protocol_version - 1;
    CHECK(OtherProtocol(me, net.host->port(), earlier, "0.9.0").update_now().is_null());
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto found = node.found_machines(net.uid());
            return found.contains(id) && found.at(id).other_protocol;
        },
        10000));
    CHECK(node.found_machines(net.uid()).at(id).status.value("app", std::string()) == "0.9.0");
    CHECK(node.update_machine(net.uid(), id).empty());
    const auto said = OtherProtocol(me, net.host->port(), earlier, "0.9.0").update_now();
    REQUIRE(said.is_object());
    CHECK(said.value("version", std::string()) == seventhslide::version_string());
}
