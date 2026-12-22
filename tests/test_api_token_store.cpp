#include "store_file_helpers.hpp"
#include "test_temp_dir.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/library/api_token_store.hpp>
#include <seventhslide/util/strings.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

using Catch::Matchers::ContainsSubstring;
using seventhslide::library::ApiToken;
using seventhslide::library::ApiTokenStore;
using seventhslide::test::file_bytes;
using seventhslide::test::TempDir;
using seventhslide::test::UnreadableFile;
using seventhslide::test::write_file_bytes;

namespace {

constexpr const char* k_made = "2026-12-03T09:00:00Z";

using Scopes = std::vector<std::string>;

}  // namespace

TEST_CASE("ApiTokenStore makes a token, finds it by its secret, and revokes it", "[library][api_tokens]")
{
    const TempDir tmp;
    ApiTokenStore store(tmp.path);
    CHECK(store.list().empty());  // no file yet
    CHECK_FALSE(fs::exists(store.file()));

    const auto deck = store.make("Stream Deck", {"control"}, k_made);
    REQUIRE(deck);
    // ss_ and 32 random bytes in base64url, whole.
    CHECK(deck->secret.size() == 46);
    CHECK(deck->secret.starts_with("ss_"));
    CHECK(std::ranges::all_of(deck->secret.substr(3), [](char c) {
        return seventhslide::util::is_alnum(c) || c == '-' || c == '_';
    }));
    CHECK(deck->token.id.size() == 16);
    CHECK(deck->token.name == "Stream Deck");
    CHECK(deck->token.scopes == Scopes{"read", "control"});
    CHECK(deck->token.made == k_made);
    CHECK(deck->token.last_used.empty());

    // Read is always given; the scopes are kept in one order, each once.
    const auto captions = store.make("  Captions PC ", {"rundown", "read", "control", "rundown"}, k_made);
    REQUIRE(captions);
    CHECK(captions->token.name == "Captions PC");
    CHECK(captions->token.scopes == Scopes{"read", "control", "rundown"});
    CHECK(captions->secret != deck->secret);
    CHECK(captions->token.id != deck->token.id);

    const auto found = store.find(deck->secret);
    REQUIRE(found);
    CHECK(found->id == deck->token.id);
    CHECK(store.find_id(captions->token.id)->name == "Captions PC");
    // One character off, cut short, or not a token's shape at all.
    std::string off = deck->secret;
    off.back() = off.back() == 'A' ? 'B' : 'A';
    CHECK_FALSE(store.find(off));
    CHECK_FALSE(store.find(deck->secret.substr(0, 45)));
    CHECK_FALSE(store.find(""));
    CHECK_FALSE(store.find("xx_" + deck->secret.substr(3)));

    // Another run reads them as they were made, in that order.
    {
        const ApiTokenStore again(tmp.path);
        const auto listed = again.list();
        REQUIRE(listed.size() == 2);
        CHECK(listed[0].name == "Stream Deck");
        CHECK(listed[1].name == "Captions PC");
        CHECK(again.find(captions->secret)->id == captions->token.id);
    }

    REQUIRE(store.revoke(deck->token.id));
    CHECK_FALSE(store.find(deck->secret));
    CHECK_FALSE(store.find_id(deck->token.id));
    CHECK_FALSE(store.revoke(deck->token.id));
    CHECK(store.list().size() == 1);
    CHECK_FALSE(ApiTokenStore(tmp.path).find(deck->secret));

    const auto rack = store.make("Rack", {"setup", "library"}, k_made);
    REQUIRE(rack);
    CHECK(rack->token.scopes == Scopes{"read", "library", "setup"});
}

TEST_CASE("ApiTokenStore keeps a token's digest and never its secret", "[library][api_tokens]")
{
    const TempDir tmp;
    ApiTokenStore store(tmp.path);
    const auto made = store.make("Lighting desk", {}, k_made);
    REQUIRE(made);
    CHECK(made->token.scopes == Scopes{"read"});

    const std::string bytes = file_bytes(store.file());
    CHECK(bytes.find(made->secret.substr(3)) == std::string::npos);
    const auto doc = nlohmann::json::parse(bytes);
    CHECK(doc.at("version") == 1);
    REQUIRE(doc.at("tokens").size() == 1);
    CHECK(doc.at("tokens")[0].at("digest") == seventhslide::crypto::sha256_hex(made->secret));
#if !defined(_WIN32)
    const auto perms = fs::status(store.file()).permissions();
    CHECK((perms & fs::perms::group_all) == fs::perms::none);
    CHECK((perms & fs::perms::others_all) == fs::perms::none);
#endif
}

TEST_CASE("ApiTokenStore gives a token only a name it may have", "[library][api_tokens]")
{
    const TempDir tmp;
    ApiTokenStore store(tmp.path);
    REQUIRE(store.make("Stream Deck", {"control"}, k_made));

    std::string sixty_four;
    for (int i = 0; i < 64; ++i) {
        sixty_four += "\xC3\xA9";  // é, two bytes and one character
    }
    CHECK(store.name_problem(sixty_four).empty());
    CHECK(store.name_problem("OBS").empty());

    for (const std::string& name : {std::string(), std::string("   "), sixty_four + "e",
                                    std::string("Line\nbreak"), std::string("Tab\there"),
                                    std::string("Bell\x07"), std::string("Right\xE2\x80\xAEto left"),
                                    std::string("Not UTF-8 \xFF"), std::string("stream deck"),
                                    std::string(" STREAM DECK ")}) {
        INFO(name);
        CHECK_FALSE(store.name_problem(name).empty());
        CHECK_FALSE(store.make(name, {"control"}, k_made));
    }
    // A scope there is none of.
    CHECK_FALSE(store.make("Overlay", {"admin"}, k_made));
    CHECK(store.list().size() == 1);
}

TEST_CASE("ApiTokenStore writes a token's last use only when asked", "[library][api_tokens]")
{
    const TempDir tmp;
    ApiTokenStore store(tmp.path);
    const auto made = store.make("Stream Deck", {"control"}, k_made);
    REQUIRE(made);
    const std::string bytes = file_bytes(store.file());

    store.note_used(made->token.id, "2026-12-17T10:31:00Z");
    store.note_used("0123456789abcdef", "2026-12-17T10:31:00Z");  // no such token
    CHECK(store.find_id(made->token.id)->last_used == "2026-12-17T10:31:00Z");
    CHECK(file_bytes(store.file()) == bytes);
    CHECK(ApiTokenStore(tmp.path).list().at(0).last_used.empty());

    REQUIRE(store.save_last_used());
    CHECK(ApiTokenStore(tmp.path).list().at(0).last_used == "2026-12-17T10:31:00Z");

    // Nothing new to write writes nothing.
    write_file_bytes(store.file(), "{");
    CHECK(store.save_last_used());
    CHECK(file_bytes(store.file()) == "{");
}

TEST_CASE("ApiTokenStore writes the last uses it has with a token made or revoked", "[library][api_tokens]")
{
    const TempDir tmp;
    ApiTokenStore store(tmp.path);
    const auto first = store.make("Stream Deck", {"control"}, k_made);
    REQUIRE(first);
    store.note_used(first->token.id, "2026-12-17T10:31:00Z");
    REQUIRE(store.make("Captions PC", {}, k_made));
    CHECK(ApiTokenStore(tmp.path).find(first->secret)->last_used == "2026-12-17T10:31:00Z");
}

TEST_CASE("A damaged tokens file reads as none and is never written over", "[library][api_tokens]")
{
    const TempDir tmp;
    std::string damaged;
    SECTION("not JSON") { damaged = R"({"version": 1, "tokens": [)"; }
    SECTION("a version this build does not read") { damaged = R"({"version": 2, "tokens": []})"; }
    SECTION("one token that is not one")
    {
        const std::string digest(64, 'a');
        damaged = R"({"version": 1, "tokens": [)"
                  R"({"id": "0123456789abcdef", "name": "Deck", "scopes": ["read"], "digest": ")"
                  + digest + R"(", "made": "x"}, )"
                  R"({"id": "0123456789abcdee", "name": "Deck 2", "scopes": ["read", "admin"], "digest": ")"
                  + digest + R"(", "made": "x"}]})";
    }
    ApiTokenStore store(tmp.path);
    write_file_bytes(store.file(), damaged);

    CHECK(store.list().empty());
    CHECK(store.store_file().refusing());
    CHECK_FALSE(store.make("Stream Deck", {"control"}, k_made));
    CHECK_FALSE(store.revoke("0123456789abcdef"));
    CHECK(file_bytes(store.file()) == damaged);
}

TEST_CASE("A tokens file a newer SeventhSlide wrote is refused, and not taken for damaged",
          "[library][api_tokens]")
{
    const TempDir tmp;
    ApiTokenStore store(tmp.path);
    const std::string newer = R"({"version": 2, "tokens": []})";
    write_file_bytes(store.file(), newer);

    CHECK_THAT(store.newer_refusal(), ContainsSubstring("is version 2, which this build does not read"));
    CHECK(store.list().empty());
    CHECK(store.store_file().refusing());
    CHECK_FALSE(store.make("Stream Deck", {"control"}, k_made));
    CHECK(file_bytes(store.file()) == newer);

    // One that is damaged is not a newer build's.
    write_file_bytes(store.file(), R"({"version": 1, "tokens": {}})");
    CHECK(store.newer_refusal().empty());
    CHECK(store.store_file().refusing());
}

TEST_CASE("A refused tokens file is read again, and its tokens work once it is put right or moved aside",
          "[library][api_tokens]")
{
    const TempDir tmp;
    std::optional<seventhslide::library::MadeToken> made;
    std::string kept;
    {
        ApiTokenStore store(tmp.path);
        made = store.make("Stream Deck", {"control"}, k_made);
        REQUIRE(made);
        kept = file_bytes(store.file());
    }
    ApiTokenStore store(tmp.path);

    SECTION("damaged, then put right")
    {
        write_file_bytes(store.file(), "{");
        CHECK_FALSE(store.find(made->secret));
        CHECK(store.store_file().refusing());
        write_file_bytes(store.file(), kept);
        CHECK(store.find(made->secret));
        CHECK_FALSE(store.store_file().refusing());
        CHECK(store.make("Captions PC", {}, k_made));
    }
    SECTION("damaged, then moved aside")
    {
        write_file_bytes(store.file(), "{");
        CHECK(store.list().empty());
        fs::rename(store.file(), tmp.path / "api_tokens.json.old");
        CHECK(store.make("Captions PC", {}, k_made));
        CHECK_FALSE(store.find(made->secret));
        CHECK(store.list().size() == 1);
    }
    SECTION("unreadable, then readable")
    {
        UnreadableFile locked(store.file());
        if (!locked.unreadable()) {
            SKIP("Every file can be read here (Windows, or root)");
        }
        CHECK_FALSE(store.find(made->secret));
        locked.restore();
        CHECK(store.find(made->secret));
        CHECK(store.make("Captions PC", {}, k_made));
    }
}

TEST_CASE("A tokens file that cannot be read is never written over", "[library][api_tokens]")
{
    const TempDir tmp;
    std::string kept;
    {
        ApiTokenStore store(tmp.path);
        REQUIRE(store.make("Stream Deck", {"control"}, k_made));
        kept = file_bytes(store.file());
    }
    ApiTokenStore store(tmp.path);
    UnreadableFile locked(store.file());
    if (!locked.unreadable()) {
        SKIP("Every file can be read here (Windows, or root)");
    }
    CHECK(store.list().empty());
    CHECK_FALSE(store.make("Captions PC", {}, k_made));
    locked.restore();
    CHECK(file_bytes(store.file()) == kept);
}

TEST_CASE("A tokens file held by another running copy is read and never written", "[library][api_tokens]")
{
    const TempDir tmp;
    std::optional<seventhslide::library::MadeToken> made;
    {
        ApiTokenStore store(tmp.path);
        made = store.make("Stream Deck", {"control"}, k_made);
        REQUIRE(made);
    }
    ApiTokenStore store(tmp.path);
    const std::string bytes = file_bytes(store.file());
    CHECK(store.held().empty());
    store.hold("Another copy is running.");
    CHECK(store.held() == "Another copy is running.");

    // Its tokens still work.
    CHECK(store.find(made->secret));
    CHECK_FALSE(store.make("Captions PC", {}, k_made));
    CHECK_FALSE(store.revoke(made->token.id));
    store.note_used(made->token.id, "2026-12-17T10:31:00Z");
    CHECK_FALSE(store.save_last_used());
    CHECK(file_bytes(store.file()) == bytes);
}

TEST_CASE("A held tokens file is read again once the other copy has changed it", "[library][api_tokens]")
{
    const TempDir tmp;
    ApiTokenStore other(tmp.path);
    const auto deck = other.make("Stream Deck", {"control"}, k_made);
    REQUIRE(deck);
    ApiTokenStore store(tmp.path);
    store.hold("Another copy is running.");
    REQUIRE(store.find(deck->secret));

    // A token the other copy makes works here, and one it revokes stops.
    const auto captions = other.make("Captions PC", {}, k_made);
    REQUIRE(captions);
    CHECK(store.find(captions->secret));
    REQUIRE(other.revoke(deck->token.id));
    CHECK_FALSE(store.find(deck->secret));
    REQUIRE(store.list().size() == 1);
    CHECK(store.list().front().name == "Captions PC");
}
