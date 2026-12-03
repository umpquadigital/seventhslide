// A signage machine keeping itself at the version its editors run: what it
// hears, downloads, waits for and installs, the system service that installs
// it, and Update Now, the checks and the settings over real connections. file://
// folders and a throwaway release key stand in for GitHub and the owner, and
// a stand-in for the installer, so nothing goes online and nothing is
// installed.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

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
#include <fstream>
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
using seventhslide::update::UpdateHours;
using seventhslide::update::UpdateRequest;
using seventhslide::update::UpdateSettings;
using seventhslide::update::Version;
using State = MachineUpdater::State;
using namespace seventhslide::test::signage_machine;
using namespace seventhslide::test::signage_update;

namespace {

std::string read(const fs::path& path)
{
    return seventhslide::util::read_file(path).value_or(std::string());
}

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
};

}  // namespace

TEST_CASE("A machine installs the newest version an editor it heard runs, and keeps the one it runs beside it",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    u.releases.publish("1.5.0");
    auto& updater = u.start();
    CHECK(updater.state() == State::unknown);
    updater.heard("a", "not a version");
    CHECK(updater.state() == State::unknown);
    CHECK(updater.checked().empty());
    updater.heard("a", "1.3.0");
    CHECK(updater.state() == State::current);
    CHECK_FALSE(updater.checked().empty());
    updater.heard("a", "1.2.0");
    CHECK(updater.state() == State::ahead);
    QSignalSpy began(&updater, &MachineUpdater::install_began);
    QSignalSpy installed(&updater, &MachineUpdater::installed);
    updater.heard("b", "1.4.0");
    CHECK(updater.checking());
    // Found to be a release before it is said to be one.
    CHECK(updater.version().empty());
    REQUIRE(u.comes_to(State::downloading));
    CHECK_FALSE(updater.checking());
    CHECK(updater.version() == "1.4.0");
    REQUIRE(u.comes_to(State::installing));
    CHECK(began.count() == 1);
    REQUIRE(u.installer.asked.size() == 1);
    CHECK(u.installer.asked[0] == UpdateRequest{v("1.4.0"), v("1.3.0")});
    // Both whole, each with its signed checksums.
    for (const auto* version : {"1.3.0", "1.4.0"}) {
        const auto staged =
            seventhslide::update::check_staged(u.installer.dir.path, v(version), k_deb, u.releases.key.key());
        REQUIRE(staged.has_value());
        CHECK(read(staged->path) == Releases::package_of(version));
    }
    // Nothing more is begun while it installs, and once it did, it ends.
    updater.heard("b", "1.5.0");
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
    u.start().heard("a", "1.4.0");
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked[0] == UpdateRequest{v("1.4.0"), std::nullopt});
}

TEST_CASE("A machine leaves a version that is no published release alone, for the next newest",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    SECTION("the next newest is one")
    {
        auto& updater = u.start();
        updater.heard("a", "1.5.0-beta.1");
        REQUIRE(u.troubled());
        CHECK_THAT(updater.trouble(), ContainsSubstring("1.5.0-beta.1 is not a published release"));
        CHECK_THAT(seventhslide::machine::update_said(updater.status()), ContainsSubstring("is not a published release"));
        CHECK(updater.state() == State::unknown);
        CHECK(updater.version().empty());
        updater.heard("b", "1.4.0");
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.4.0"));
    }
    SECTION("signed with another key, it is not one")
    {
        const Releases other;
        other.publish("1.5.0");
        fs::copy(other.dir.path / "1.5.0", u.releases.dir.path / "1.5.0");
        u.start().heard("a", "1.5.0");
        REQUIRE(u.troubled());
        CHECK_FALSE(fs::exists(u.installer.dir.path / "1.5.0" / k_deb));
    }
    SECTION("published later, it is found")
    {
        u.options.retry_ms = 300;
        u.start().heard("a", "1.5.0");
        REQUIRE(u.troubled());
        u.releases.publish("1.5.0");
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.5.0"));
        CHECK(u.updater->trouble().empty());
    }
    SECTION("or once an editor says to check")
    {
        auto& updater = u.start();
        updater.heard("a", "1.5.0");
        REQUIRE(u.troubled());
        u.releases.publish("1.5.0");
        updater.check();
        CHECK(updater.checking());
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.5.0"));
    }
    SECTION("or once a day")
    {
        u.options.check_ms = 300;
        u.start().heard("a", "1.5.0");
        REQUIRE(u.troubled());
        u.releases.publish("1.5.0");
        REQUIRE(u.comes_to(State::installing));
    }
}

TEST_CASE("A download that is not what was signed is not installed, and is tried again", "[update][signage][machine]")
{
    Updating u;
    u.options.retry_ms = 500;
    u.releases.publish("1.4.0", std::string(64, 'a'));
    auto& updater = u.start();
    updater.heard("a", "1.4.0");
    REQUIRE(u.comes_to(State::failed));
    CHECK_THAT(updater.why(), ContainsSubstring("did not match"));
    CHECK_FALSE(fs::exists(u.installer.dir.path / "1.4.0" / k_deb));
    CHECK_THAT(seventhslide::machine::update_said(updater.status()), ContainsSubstring("was not installed"));
    u.releases.publish("1.4.0");
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked.size() == 1);
}

TEST_CASE("A machine installs by itself only within its update hours, and Update Now at any time",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    {
        auto& updater = u.start();
        updater.set_settings({true, UpdateHours{2 * 60, 5 * 60}});
        updater.heard("a", "1.4.0");
        REQUIRE(u.comes_to(State::waiting));
        CHECK(updater.status().value("from", std::string()) == "02:00");
        CHECK(seventhslide::machine::update_said(updater.status())
              == "SeventhSlide 1.4.0 is downloaded. It is installed at 02:00.");
        seventhslide::test::run_events_for(150);
        CHECK(u.installer.asked.empty());
    }
    // Kept, for when it starts again.
    auto& updater = u.start();
    CHECK(updater.settings() == UpdateSettings{true, UpdateHours{2 * 60, 5 * 60}});
    updater.heard("a", "1.4.0");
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
        updater.update_now("1.4.0", "1.4.0");
        CHECK(updater.state() == State::installing);
    }
    SECTION("a program arrives as they begin")
    {
        u.busy = true;
        u.now = QTime(2, 0);
        REQUIRE(seventhslide::test::wait_until([&] { return updater.why() == "A program is arriving."; }, 5000));
        CHECK(updater.state() == State::waiting);
        // Not even Update Now cuts it off.
        updater.update_now("1.4.0", "1.4.0");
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
    u.releases.publish("1.5.0");
    {
        auto& updater = u.start();
        updater.set_settings({false, UpdateHours{2 * 60, 5 * 60}});
    }
    // Kept, for when it starts again.
    auto& updater = u.start();
    CHECK_FALSE(updater.settings().automatic);
    updater.heard("a", "1.4.0");
    REQUIRE(u.comes_to(State::available));
    CHECK(updater.version() == "1.4.0");
    CHECK_THAT(seventhslide::machine::update_said(updater.status()), ContainsSubstring("1.4.0 is available"));
    // Not even fetched, its hours or none.
    u.now = QTime(3, 0);
    seventhslide::test::run_events_for(150);
    CHECK(updater.state() == State::available);
    CHECK_FALSE(fs::exists(u.installer.dir.path / "1.4.0"));
    SECTION("the newer of two is the one found")
    {
        updater.heard("b", "1.5.0");
        REQUIRE(seventhslide::test::wait_until([&] { return updater.version() == "1.5.0"; }, 10000));
        CHECK(updater.state() == State::available);
        // Said by an editor of an older version, it is that one too.
        updater.update_now("1.5.0", "1.4.0");
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.5.0"));
    }
    SECTION("an editor says now")
    {
        u.now = QTime(12, 0);
        updater.update_now("1.4.0", "1.4.0");
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.4.0"));
        // It was not: the next waits for an editor too.
        u.installer.done("The disk is full.");
        CHECK(updater.state() == State::failed);
        updater.heard("a", "1.5.0");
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
    const std::string damaged = GENERATE(as<std::string>(), "{", R"({"automatic": 1})");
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
    auto& updater = u.start();
    updater.set_settings({false, std::nullopt});
    QSignalSpy changed(&updater, &MachineUpdater::changed);
    SECTION("found before")
    {
        updater.heard("a", "1.4.0");
        REQUIRE(u.comes_to(State::available));
        away = true;
        updater.check();
        REQUIRE(u.troubled());
        CHECK_THAT(updater.trouble(), ContainsSubstring("could not reach GitHub"));
        CHECK(updater.state() == State::available);
        CHECK(updater.version() == "1.4.0");
        CHECK(updater.status().value("trouble", std::string()) == updater.trouble());
    }
    SECTION("never found")
    {
        away = true;
        updater.heard("a", "1.4.0");
        REQUIRE(u.troubled());
        CHECK(updater.state() == State::unknown);
        CHECK(updater.version().empty());
        CHECK(updater.checked().empty());
    }
    // Each change is said once: what its looks find the same is not.
    const auto said = changed.count();
    seventhslide::test::run_events_for(150);
    CHECK(changed.count() == said);
    away = false;
    updater.check();
    REQUIRE(u.comes_to(State::available));
    REQUIRE(seventhslide::test::wait_until([&] { return updater.trouble().empty(); }, 10000));
    CHECK_FALSE(updater.checked().empty());
}

TEST_CASE("Update Now takes a machine to no version but one newer than its own and no newer than its editors'",
          "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    u.releases.publish("1.2.0");
    auto& updater = u.start();
    updater.update_now("1.4.0", "1.3.0");  // newer than the editor's own
    updater.update_now("1.3.0", "1.4.0");
    updater.update_now("1.2.0", "1.4.0");
    updater.update_now("", "1.4.0");
    updater.update_now("1.4.0", "");
    CHECK(updater.state() == State::unknown);
    updater.update_now("1.4.0", "1.5.0");
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked[0].version == v("1.4.0"));
}

TEST_CASE("An install that fails is tried again a day later, or at Update Now", "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    auto& updater = u.start();
    QSignalSpy failed(&updater, &MachineUpdater::not_installed);
    updater.heard("a", "1.4.0");
    REQUIRE(u.comes_to(State::installing));
    u.installer.done("The disk is full.");
    CHECK(failed.count() == 1);
    CHECK(updater.state() == State::failed);
    CHECK(updater.why() == "The disk is full.");
    // The screens are not taken again and again.
    updater.heard("b", "1.4.0");
    seventhslide::test::run_events_for(150);
    CHECK(u.installer.asked.size() == 1);
    updater.update_now("1.4.0", "1.4.0");
    REQUIRE(u.comes_to(State::installing));
    CHECK(u.installer.asked.size() == 2);
}

TEST_CASE("A version a machine went back from is not installed again by itself", "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    u.releases.publish("1.4.1");
    u.installer.back = v("1.4.0");
    auto& updater = u.start();
    updater.heard("a", "1.4.0");
    CHECK(updater.state() == State::failed);
    CHECK(updater.version() == "1.4.0");
    CHECK_THAT(updater.why(), ContainsSubstring("1.4.0 would not run on this machine, which went back to 1.3.0"));
    SECTION("the next one is")
    {
        updater.heard("a", "1.4.1");
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.4.1"));
    }
    SECTION("or it is, when an editor says so")
    {
        updater.update_now("1.4.0", "1.4.0");
        REQUIRE(u.comes_to(State::installing));
        CHECK(u.installer.asked[0].version == v("1.4.0"));
    }
}

TEST_CASE("A machine that cannot update itself says so", "[update][signage][machine]")
{
    Updating u;
    u.releases.publish("1.4.0");
    std::string why;
    SECTION("a build with no release key")
    {
        u.options.key.reset();
        why = "This build of SeventhSlide cannot update itself";
    }
    SECTION("a build that is no package")
    {
        u.options.package_file.clear();
        why = "This build of SeventhSlide cannot update itself";
    }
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
    CHECK(updater.state() == State::unknown);
    updater.heard("a", "1.4.0");
    CHECK(updater.state() == State::cannot);
    CHECK(updater.version() == "1.4.0");
    CHECK_THAT(updater.why(), ContainsSubstring(why));
    CHECK(u.installer.asked.empty());
    // Its library left, no editor is its own.
    updater.forget_editors();
    CHECK(updater.state() == State::unknown);
    CHECK(updater.checked().empty());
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

TEST_CASE("An editor no longer of the machine's library counts no more", "[update][signage][machine]")
{
    Updating u;
    auto& updater = u.start();
    updater.heard("a", "1.3.0");
    // Released nowhere, so it is not fetched.
    updater.heard("b", "1.2.0");
    CHECK(updater.state() == State::current);
    updater.keep_editors({"b"});
    CHECK(updater.state() == State::ahead);
    updater.keep_editors({"b"});
    CHECK(updater.state() == State::ahead);
    // None left: nothing is known.
    updater.keep_editors({});
    CHECK(updater.state() == State::unknown);
}

#if defined(__linux__)

namespace {

void write(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary} << text;
}

/// A program at ``path`` that says what it was run with, in ``path``.said,
/// and ends with ``status``.
std::string stub(const fs::path& path, int status, const std::string& also = {})
{
    write(path, "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$0.said\"\n" + also + "\nexit " + std::to_string(status) + "\n");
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
    CHECK(read(dir.path / "start.said") == "--first\nseventhslide-signage-update.service\n");

    options.start = {stub(dir.path / "start", 1)};
    CHECK(install() == "The update could not be installed.");
    write(options.kept / "failed", "Not signed.\nmore\n");
    CHECK(install() == "Not signed.");
    options.start = {(dir.path / "none").string()};
    CHECK(install() == "Not signed.");

    ServiceInstaller installer(v("1.4.0"), options);
    CHECK(installer.why_not().empty());
    CHECK(fs::is_directory(options.staging));
    CHECK_FALSE(installer.on_trial());
    CHECK_FALSE(installer.went_back_from().has_value());
    write(options.kept / "trial" / "version", "1.4.0\n");
    write(options.kept / "went-back", "1.5.0\n");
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
    const Releases releases;  // laid out as an update is staged
    const seventhslide::test::TempDir dir;
    seventhslide::machine::InstallStaged options;
    options.staging = releases.dir.path;
    options.kept = dir.path / "kept";
    options.running = v("1.3.0");
    options.package_file = k_deb;
    options.key = releases.key.key();
    options.helper = stub(dir.path / "helper", 0);
    fs::create_directories(options.kept);
    const auto said = [&] { return read(dir.path / "helper.said"); };
    const auto ask = [&](const UpdateRequest& request) { write(options.staging / "update.json", request.to_text()); };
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
    write(options.kept / "went-back", "1.3.9\n");
    CHECK(install_staged(options).empty());
    CHECK(said() == (options.staging / "1.4.0" / k_deb).string() + "\n"
                        + seventhslide::crypto::sha256_hex(Releases::package_of("1.4.0")) + "\ndeb\n");
    CHECK(read(trial / "version") == "1.4.0\n");
    CHECK(read(trial / "replaced") == "1.3.0\n");
    CHECK(read(trial / "starts") == "0\n");
    CHECK(read(trial / "replaced.deb") == Releases::package_of("1.3.0"));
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

/// A connection as ``me`` by hand, speaking ``protocol``, running ``app``.
struct OtherProtocol {
    QSslSocket socket;
    seventhslide::link::FrameReader reader;

    OtherProtocol(const seventhslide::sync::Identity& me, quint16 port, int protocol, const std::string& app)
    {
        socket.setSslConfiguration(seventhslide::link::tls_configuration(me));
        QObject::connect(&socket, &QSslSocket::sslErrors, [](const QList<QSslError>&) {});
        socket.connectToHostEncrypted("127.0.0.1", port);
        REQUIRE(seventhslide::test::wait_until([&] { return socket.isEncrypted(); }, 10000));
        socket.write(seventhslide::link::encode_message(
            {{"type", "hello"}, {"version", protocol}, {"app", app}, {"machine", me.machine},
             {"libraries", json::array()}}));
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

TEST_CASE("A machine hears what an editor on its network runs, and updates to it", "[update][signage][machine]")
{
    seventhslide::test::ensure_qt_application();
    OlderMachine older;
    older.releases.publish(editors_version());
    OnNetwork net(nullptr, older.options());
    QSignalSpy updated(net.machine.get(), &seventhslide::machine::Machine::updated);
    REQUIRE(seventhslide::test::wait_until([&] { return !older.installer.asked.empty(); }, 30000));
    CHECK(older.installer.asked[0] == UpdateRequest{v(editors_version()), std::nullopt});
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
    const UpdateSettings night{false, UpdateHours{60, 120}};
    // Through the church, which the machine is not connected to.
    auto& node = net.host->node();
    CHECK_THAT(node.set_update_settings(net.uid(), "church", night), ContainsSubstring("not a signage machine"));
    CHECK_THAT(node.set_update_settings("none", net.id(), night), ContainsSubstring("not synced"));
    REQUIRE(node.set_update_settings(net.uid(), net.id(), night).empty());
    REQUIRE(seventhslide::test::wait_until([&] { return net.machine->updater().settings() == night; }, 10000));
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto found = node.found_machines(net.uid());
            return found.contains(net.id()) && found.at(net.id()).status.value("update_settings", json()) == night.to_json();
        },
        20000));
    // Published now: found, and left for an editor to install.
    older.releases.publish(editors_version());
    CHECK_THAT(node.check_machine_updates(net.uid(), "church"), ContainsSubstring("not a signage machine"));
    REQUIRE(node.check_machine_updates(net.uid(), net.id()).empty());
    REQUIRE(seventhslide::test::wait_until(
        [&] { return net.machine->updater().state() == MachineUpdater::State::available; }, 20000));
    CHECK(older.installer.asked.empty());
    REQUIRE(node.update_machine(net.uid(), net.id()).empty());
    REQUIRE(seventhslide::test::wait_until([&] { return !older.installer.asked.empty(); }, 20000));
}

TEST_CASE("A machine hears an editor that speaks another protocol, and one of its own network alone",
          "[update][signage][machine]")
{
    seventhslide::test::ensure_qt_application();
    OlderMachine older;
    older.releases.publish("9.0.0");
    OnNetwork net(nullptr, older.options());
    const auto& me = net.church.me;
    const int newer = seventhslide::link::k_protocol_version + 1;
    const auto port = net.machine->port();
    // Not heard on the network: not counted, and not listened to.
    OtherProtocol(me, port, newer, "9.0.0").update_now();
    CHECK(net.machine->updater().version() != "9.0.0");
    // Heard there, it is.
    net.machine->node().reach().heard(me.key.public_key().fingerprint(), QHostAddress::LocalHost, port);
    OtherProtocol(me, port, newer, "9.0.0").update_now();
    REQUIRE(seventhslide::test::wait_until([&] { return !older.installer.asked.empty(); }, 20000));
    CHECK(older.installer.asked[0].version == v("9.0.0"));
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
    CHECK(said.value("version", std::string()) == editors_version());
}
