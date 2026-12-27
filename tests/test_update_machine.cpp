// A signage machine's updates, short of the machine: how they are set, its
// update hours, and an update staged for the root service, which takes
// nothing staged at its word.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "file_test_helpers.hpp"
#include "signed_release.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/update/releases.hpp>
#include <seventhslide/update/staged_update.hpp>
#include <seventhslide/update/update_settings.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using nlohmann::json;
using seventhslide::test::v;
using seventhslide::test::write_file;
using namespace seventhslide::update;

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
    // Its channel, once set; none until then.
    CHECK_FALSE(UpdateSettings{}.channel.has_value());
    CHECK(UpdateSettings{}.to_json() == json{{"automatic", true}, {"hours", nullptr}});
    for (const auto channel : {Channel::stable, Channel::beta}) {
        const UpdateSettings set{true, std::nullopt, channel};
        CHECK(set.to_json().value("channel", std::string()) == channel_name(channel));
        CHECK(UpdateSettings::from_json(set.to_json()) == set);
    }
    for (const auto& bad : std::vector<json>{nullptr, true, json::object(), {{"automatic", true}}, {{"hours", nullptr}},
                                             {{"automatic", 1}, {"hours", nullptr}},
                                             {{"automatic", true}, {"hours", "02:00"}},
                                             {{"automatic", true}, {"hours", {{"from", "02:00"}}}},
                                             {{"automatic", true}, {"hours", nullptr}, {"channel", "nightly"}},
                                             {{"automatic", true}, {"hours", nullptr}, {"channel", 1}},
                                             {{"automatic", true}, {"hours", nullptr}, {"channel", nullptr}}}) {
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
    write_file(dir.path / "update.json", both.to_text());
    CHECK(staged_request(dir.path) == both);
    write_file(dir.path / "update.json", both.to_text() + std::string(128 * 1024, ' '));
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
        write_file(release / "SHA2-256SUMS", std::string(64, 'b') + "  " + deb + "\n");
        CHECK_FALSE(check_staged(dir.path, v("1.4.0"), deb, key.key()).has_value());
    }
    SECTION("unsigned")
    {
        fs::remove(release / "SHA2-256SUMS.sig");
        CHECK_FALSE(check_staged(dir.path, v("1.4.0"), deb, key.key()).has_value());
    }
}

#if !defined(_WIN32)
TEST_CASE("A staged request, checksums or signature that is a link is refused", "[update][signage]")
{
    const std::string deb = "seventhslide-ubuntu-24.04-amd64.deb";
    const seventhslide::test::TempDir dir;
    const seventhslide::test::TestReleaseKey key;
    write_file(dir.path / "update.json", UpdateRequest{v("1.4.0"), std::nullopt}.to_text());
    key.publish_sums(dir.path / "1.4.0", "1.4.0", {{deb, std::string(64, 'a')}});
    REQUIRE(staged_request(dir.path).has_value());
    REQUIRE(check_staged(dir.path, v("1.4.0"), deb, key.key()).has_value());

    const auto replace_by_link = [&dir](const fs::path& file) {
        fs::rename(file, dir.path / "elsewhere");
        fs::create_symlink(dir.path / "elsewhere", file);
    };
    SECTION("the request")
    {
        replace_by_link(dir.path / "update.json");
        CHECK_FALSE(staged_request(dir.path).has_value());
    }
    SECTION("the checksums or their signature")
    {
        replace_by_link(dir.path / "1.4.0" / GENERATE("SHA2-256SUMS", "SHA2-256SUMS.sig"));
        CHECK_FALSE(check_staged(dir.path, v("1.4.0"), deb, key.key()).has_value());
    }
}
#endif
