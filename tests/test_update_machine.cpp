// A signage machine's updates, short of the machine: which version it should
// run, its update hours, and an update staged for the root service, which
// takes nothing staged at its word.

#include <catch2/catch_test_macros.hpp>

#include "signed_release.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/update/releases.hpp>
#include <seventhslide/update/signed_release.hpp>
#include <seventhslide/update/staged_update.hpp>
#include <seventhslide/update/update_settings.hpp>
#include <seventhslide/update/update_target.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace fs = std::filesystem;
using nlohmann::json;
using namespace seventhslide::update;

namespace {

Version v(const char* text)
{
    const auto version = parse_version(text);
    REQUIRE(version.has_value());
    return *version;  // NOLINT(bugprone-unchecked-optional-access): just required
}

void write(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary} << text;
}

}  // namespace

TEST_CASE("A machine should run the newest version of an editor it heard, and no older one", "[update][signage]")
{
    CHECK(standing(v("1.3.0"), {}) == Standing{std::nullopt, false});
    CHECK(standing(v("1.3.0"), {v("1.3.0")}) == Standing{std::nullopt, false});
    CHECK(standing(v("1.3.0"), {v("1.2.0"), v("1.4.1"), v("1.4.0")}) == Standing{v("1.4.1"), false});
    // A beta is older than its release.
    CHECK(standing(v("1.4.0-beta.2"), {v("1.4.0")}) == Standing{v("1.4.0"), false});
    CHECK(standing(v("1.4.0"), {v("1.4.0-beta.2")}) == Standing{std::nullopt, true});
    // Ahead of every one of them, or not at all.
    CHECK(standing(v("1.4.0"), {v("1.3.0"), v("1.2.0")}) == Standing{std::nullopt, true});
    CHECK(standing(v("1.4.0"), {v("1.3.0"), v("1.4.0")}) == Standing{std::nullopt, false});
}

TEST_CASE("Update hours", "[update][signage]")
{
    const UpdateHours night{22 * 60, 5 * 60 + 30};
    CHECK(night.contain(22 * 60));
    CHECK(night.contain(0));
    CHECK(night.contain(5 * 60 + 29));
    CHECK_FALSE(night.contain(5 * 60 + 30));
    CHECK_FALSE(night.contain(12 * 60));
    const UpdateHours day{60, 120};
    CHECK(day.contain(60));
    CHECK_FALSE(day.contain(120));
    CHECK_FALSE(day.contain(0));

    CHECK(night.to_json() == json{{"from", "22:00"}, {"to", "05:30"}});
    CHECK(UpdateHours::from_json(night.to_json()) == night);
    for (const auto& bad : std::vector<json>{nullptr, "02:00", json::object(), {{"from", "02:00"}},
                                             {{"from", "02:00"}, {"to", "02:00"}}, {{"from", "02:00"}, {"to", 5}},
                                             {{"from", "24:00"}, {"to", "05:00"}}, {{"from", "02:60"}, {"to", "05:00"}},
                                             {{"from", "2:00"}, {"to", "05:00"}}, {{"from", "-2:00"}, {"to", "05:00"}}}) {
        INFO(bad.dump());
        CHECK_FALSE(UpdateHours::from_json(bad).has_value());
    }
}

TEST_CASE("How a machine's updates are set", "[update][signage]")
{
    const UpdateSettings settings{false, UpdateHours{60, 120}};
    CHECK(settings.to_json() == json{{"automatic", false}, {"hours", {{"from", "01:00"}, {"to", "02:00"}}}});
    CHECK(UpdateSettings::from_json(settings.to_json()) == settings);
    CHECK(UpdateSettings{}.automatic);
    CHECK(UpdateSettings::from_json(UpdateSettings{}.to_json()) == UpdateSettings{});
    for (const auto& bad : std::vector<json>{nullptr, true, json::object(), {{"automatic", true}}, {{"hours", nullptr}},
                                             {{"automatic", 1}, {"hours", nullptr}},
                                             {{"automatic", true}, {"hours", "02:00"}},
                                             {{"automatic", true}, {"hours", {{"from", "02:00"}}}}}) {
        INFO(bad.dump());
        CHECK_FALSE(UpdateSettings::from_json(bad).has_value());
    }
}

TEST_CASE("What a staged update asks for", "[update][signage]")
{
    const UpdateRequest both{v("1.4.0"), v("1.3.0")};
    CHECK(UpdateRequest::from_text(both.to_text()) == both);
    const UpdateRequest one{v("1.4.0"), std::nullopt};
    CHECK(UpdateRequest::from_text(one.to_text()) == one);
    for (const auto* bad : {"", "[]", "{}", R"({"version": 4})", R"({"version": "../../etc"})",
                            R"({"version": "1.4.0", "replaces": null})", R"({"version": "1.4.0", "replaces": "x"})"}) {
        INFO(bad);
        CHECK_FALSE(UpdateRequest::from_text(bad).has_value());
    }
    const seventhslide::test::TempDir dir;
    CHECK_FALSE(staged_request(dir.path).has_value());
    write(dir.path / "update.json", both.to_text());
    CHECK(staged_request(dir.path) == both);
    write(dir.path / "update.json", both.to_text() + std::string(128 * 1024, ' '));
    CHECK_FALSE(staged_request(dir.path).has_value());
}

TEST_CASE("A staged package counts only with the digest its signed checksums give it", "[update][signage]")
{
    const std::string deb = "seventhslide-ubuntu-24.04-amd64.deb";
    const std::string digest(64, 'a');
    const seventhslide::test::TempDir dir;
    const seventhslide::test::TestReleaseKey key;
    const auto release = dir.path / "1.4.0";
    key.publish_sums(release, "1.4.0", {{deb, digest}});

    const auto staged = check_staged(dir.path, v("1.4.0"), deb, key.key());
    REQUIRE(staged.has_value());
    CHECK(staged->path == release / deb);
    CHECK(staged->sha256 == digest);

    // Another build's package; another release's checksums; another key's
    // signature; none.
    CHECK_FALSE(check_staged(dir.path, v("1.4.0"), "seventhslide-fedora-x86_64.rpm", key.key()).has_value());
    CHECK_FALSE(check_staged(dir.path, v("1.4.0"), "", key.key()).has_value());
    CHECK_FALSE(check_staged(dir.path, v("1.5.0"), deb, key.key()).has_value());
    key.publish_sums(dir.path / "1.5.0", "1.4.0", {{deb, digest}});
    CHECK_FALSE(check_staged(dir.path, v("1.5.0"), deb, key.key()).has_value());
    const seventhslide::test::TestReleaseKey other;
    CHECK_FALSE(check_staged(dir.path, v("1.4.0"), deb, other.key()).has_value());

    SECTION("changed after it was signed")
    {
        write(release / "SHA2-256SUMS", std::string(64, 'b') + "  " + deb + "\n");
        CHECK_FALSE(check_staged(dir.path, v("1.4.0"), deb, key.key()).has_value());
    }
    SECTION("unsigned")
    {
        fs::remove(release / "SHA2-256SUMS.sig");
        CHECK_FALSE(check_staged(dir.path, v("1.4.0"), deb, key.key()).has_value());
    }
}

#if !defined(_WIN32)
TEST_CASE("Only a plain file is read from a folder a user may change", "[update][signage]")
{
    const seventhslide::test::TempDir dir;
    write(dir.path / "file", "here");
    CHECK(read_plain_file(dir.path / "file", 4) == "here");
    CHECK_FALSE(read_plain_file(dir.path / "file", 3).has_value());
    CHECK_FALSE(read_plain_file(dir.path / "none", 4).has_value());
    CHECK_FALSE(read_plain_file(dir.path, 4).has_value());
    fs::create_symlink(dir.path / "file", dir.path / "link");
    CHECK_FALSE(read_plain_file(dir.path / "link", 4).has_value());
    // Nothing waits for who would write to it.
    REQUIRE(::mkfifo((dir.path / "pipe").c_str(), 0600) == 0);
    CHECK_FALSE(read_plain_file(dir.path / "pipe", 4).has_value());
}
#endif
