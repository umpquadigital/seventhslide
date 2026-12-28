// Sends to a signage machine (signage/send.hpp): sealed, ordered, kept in the
// library one row each, the newest read alike everywhere and naming nothing
// a sync brings back; and the numbers pairing works out (signage/pairing.hpp).

#include <catch2/catch_test_macros.hpp>

#include "db_test_helpers.hpp"
#include "record_writes.hpp"
#include "sync_test_helpers.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/signage/edition.hpp>
#include <seventhslide/signage/pairing.hpp>
#include <seventhslide/signage/program.hpp>
#include <seventhslide/signage/send.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using seventhslide::crypto::SigningKey;
using seventhslide::signage::Send;

namespace {

constexpr auto k_library = "0123456789abcdef0123456789abcdef";
constexpr auto k_machine = "fedcba9876543210fedcba9876543210";
constexpr auto k_church = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

Send stop_at(std::string sent_at, std::string sender = k_church)
{
    return {.uid = seventhslide::signage::new_send_uid(),
            .library = k_library,
            .machine = k_machine,
            .sent_at = std::move(sent_at),
            .sender = std::move(sender)};
}

}  // namespace

TEST_CASE("A Send is sealed by its sender, and read back only whole", "[signage][send]")
{
    using seventhslide::signage::seal_send;
    using seventhslide::signage::unseal_send;
    const auto key = SigningKey::generate();
    auto send = stop_at(seventhslide::signage::send_time_now());
    send.program = "11111111111111111111111111111111";
    send.edition = std::string(64, 'e');
    const auto sealed = unseal_send(seal_send(send, key));
    CHECK(sealed.send == send);
    CHECK(sealed.key == key.public_key());

    // Changed after it was sealed: not one.
    auto text = seal_send(send, key);
    text.replace(text.find(k_machine), 4, "0000");
    CHECK_THROWS(unseal_send(text));

    // Of its form only.
    auto j = seventhslide::signage::send_to_json(send);
    j["sent_at"] = "yesterday";
    CHECK_THROWS_AS(seventhslide::signage::send_from_json(j), std::runtime_error);
    j = seventhslide::signage::send_to_json(send);
    j["edition"] = "";  // a program with no edition
    CHECK_THROWS_AS(seventhslide::signage::send_from_json(j), std::runtime_error);
    j = seventhslide::signage::send_to_json(send);
    j["machine"] = "../elsewhere";
    CHECK_THROWS_AS(seventhslide::signage::send_from_json(j), std::runtime_error);
}

TEST_CASE("The newest Send is by its time, then its sender, then its uid", "[signage][send]")
{
    using seventhslide::signage::newer;
    const auto a = stop_at("2026-12-01T10:00:00.000Z");
    const auto b = stop_at("2026-12-01T10:00:00.001Z");
    CHECK(newer(b, a));
    CHECK_FALSE(newer(a, b));
    auto c = stop_at("2026-12-01T10:00:00.000Z", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
    CHECK(newer(c, a));
    CHECK_FALSE(newer(a, a));
    auto low = a;
    low.uid = std::string(32, '0');
    CHECK(newer(a, low));

    CHECK(seventhslide::signage::is_send_time(seventhslide::signage::send_time_now()));
    CHECK_FALSE(seventhslide::signage::is_send_time("2026-12-01T10:00:00Z"));
    CHECK_FALSE(seventhslide::signage::is_send_time(""));

    // A new Send's time is after the newest one's, even one dated ahead.
    using seventhslide::signage::next_send_time;
    CHECK(seventhslide::signage::is_send_time(next_send_time({})));
    CHECK(next_send_time("2026-12-01T10:00:00.000Z") > "2026-12-01T10:00:00.000Z");
    CHECK(next_send_time("2999-01-01T00:00:00.000Z") == "2999-01-01T00:00:00.001Z");
    CHECK(next_send_time("2999-12-01T10:00:00.999Z") == "2999-12-01T10:00:01.000Z");
    CHECK_THROWS_AS(next_send_time("yesterday"), std::invalid_argument);
}

TEST_CASE("The library keeps the newest Send to each machine, with its edition, naming nothing", "[signage][send][db]")
{
    auto db = seventhslide::test::memory_library();
    seventhslide::db::SignageRepository repo(db);
    const auto key = SigningKey::generate();

    // An edition of a program, kept with its Send.
    seventhslide::signage::EditionContent content;
    content.program = seventhslide::signage::new_program("Lobby", "UTC");
    content.program.uid = "22222222222222222222222222222222";
    const auto edition = seventhslide::signage::make_edition(content, k_library, k_machine, [](const std::string&) {
        return std::optional<seventhslide::db::MediaDigest>();
    });
    auto first = stop_at("2026-12-01T10:00:00.000Z");
    first.program = content.program.uid;
    first.edition = edition.hash;
    repo.add_send(seventhslide::signage::send_row(first, key, &edition));
    const auto row = repo.newest_send(k_machine);
    REQUIRE(row.has_value());
    CHECK(seventhslide::signage::unseal_send(row->send).send == first);
    const auto read = seventhslide::signage::edition_from_json(nlohmann::json::parse(row->edition));
    CHECK(read.hash == edition.hash);
    CHECK(read.parts == edition.parts);
    // Read without its edition.
    CHECK(repo.newest_send(k_machine, false)->edition.empty());

    // What it holds is a copy: the program's and its entries' uids in it
    // name nothing, so none deleted comes back with it.
    nlohmann::json document{{"machine_id", k_machine}, {"send", row->send}, {"edition", row->edition}};
    CHECK(seventhslide::db::names_in("signage_sends", first.uid, document).empty());

    // A newer one lets go of the older; an older one written after stays
    // behind it.
    const auto second = stop_at("2026-12-01T10:05:00.000Z");
    repo.add_send(seventhslide::signage::send_row(second, key, nullptr));
    CHECK(repo.newest_send(k_machine)->uid == second.uid);
    CHECK(db.query_int("SELECT COUNT(*) FROM signage_sends", 0) == 1);
    const auto late = stop_at("2026-12-01T09:00:00.000Z");
    repo.add_send(seventhslide::signage::send_row(late, key, nullptr));
    CHECK(repo.newest_send(k_machine)->uid == second.uid);
    const auto all = repo.newest_sends();
    REQUIRE(all.size() == 1);
    CHECK(all.at(k_machine).uid == second.uid);
}

TEST_CASE("An edition carries its program's stacks", "[signage][send]")
{
    seventhslide::signage::EditionContent content;
    content.program = seventhslide::signage::new_program("Lobby", "UTC");
    content.program.uid = "22222222222222222222222222222222";
    content.program.stacks.push_back({.id = "ticker", .name = "Ticker", .icon = "info"});
    content.program.stack_loops["ticker"] = false;
    const auto edition = seventhslide::signage::make_edition(content, k_library, k_machine, [](const std::string&) {
        return std::optional<seventhslide::db::MediaDigest>();
    });
    const auto read = seventhslide::signage::read_edition(
        edition.index, [&edition](const std::string& sha256) { return edition.parts.at(sha256); });
    CHECK(read.program.stacks == content.program.stacks);
    CHECK(read.program.stack_loops == content.program.stack_loops);
}

TEST_CASE("An edition carries the library's license number and organization name", "[signage][send]")
{
    auto db = seventhslide::test::memory_library();
    seventhslide::db::ConfigRepository config(db);
    config.set_setting("ccli_licence_number", "998877");
    const auto program =
        seventhslide::db::SignageRepository(db).create_program(seventhslide::signage::new_program("Lobby", "UTC"));
    const auto edition_now = [&] {
        const auto content = seventhslide::signage::read_edition_content(db, program.id, k_machine);
        REQUIRE(content.has_value());
        return seventhslide::signage::make_edition(*content, k_library, k_machine, [](const std::string&) {
            return std::optional<seventhslide::db::MediaDigest>();
        });
    };
    const auto writes_name = [](const seventhslide::signage::Edition& edition) {
        return std::ranges::any_of(edition.parts, [](const auto& part) {
            return part.second.find("organization_name") != std::string::npos;
        });
    };
    CHECK_FALSE(writes_name(edition_now()));

    config.set_setting("organization_name", "Grace");
    const auto edition = edition_now();
    CHECK(writes_name(edition));
    const auto read = seventhslide::signage::read_edition(
        edition.index, [&edition](const std::string& sha256) { return edition.parts.at(sha256); });
    CHECK(read.ccli_licence == "998877");
    CHECK(read.organization_name == "Grace");
}

TEST_CASE("An edition carries what draws each font of its content, and its file", "[signage][send]")
{
    using seventhslide::db::LibraryFont;
    seventhslide::signage::EditionContent content;
    content.program = seventhslide::signage::new_program("Lobby", "UTC");
    content.program.uid = "22222222222222222222222222222222";
    const LibraryFont face{.filename = "sans-bold.ttf", .family = "Lobby Sans", .bold = true, .variable = true};
    const LibraryFont slanted{.filename = "sans-italic.ttf", .family = "Lobby Sans", .italic = true};
    content.fonts = {face, slanted};
    const auto made = [&content] {
        return seventhslide::signage::make_edition(content, k_library, k_machine, [](const std::string&) {
            return std::optional<seventhslide::db::MediaDigest>();
        });
    };
    const auto edition = made();
    CHECK(edition.missing == std::vector<std::string>{"fonts/sans-bold.ttf", "fonts/sans-italic.ttf"});
    const auto read = seventhslide::signage::read_edition(
        edition.index, [&edition](const std::string& sha256) { return edition.parts.at(sha256); });
    CHECK(read.fonts == content.fonts);

    // What the library also keeps of a face makes no other edition.
    content.fonts.front().display_name = "Lobby Sans Bold";
    content.fonts.front().style = "Bold";
    content.fonts.front().added_at = 1'700'000'000'000;
    CHECK(made().hash == edition.hash);
}

TEST_CASE("Two computers make one edition of a program from the same records, each for one machine", "[signage][send]")
{
    using seventhslide::signage::read_edition;
    namespace db = seventhslide::db;
    auto church = seventhslide::test::memory_library();
    seventhslide::test::fill_library(church);
    const auto program = db::SignageRepository(church).list_programs().front();
    // A schedule long enough to be in several parts.
    for (int i = 0; i < 12; ++i) {
        seventhslide::model::SignageEntry entry;
        entry.item_type = "image";
        entry.data = {{"filename", "ab12.png"}, {"title", "Lilies " + std::to_string(i)}};
        entry.speed_ms = 8000;
        (void)db::SignageRepository(church).add_entry(program.id, entry);
    }
    // The laptop's own program first: the records have other row ids there.
    auto laptop = seventhslide::test::memory_library();
    const auto own = db::SignageRepository(laptop).create_program(seventhslide::signage::new_program("Its own", "UTC"));
    (void)db::SignageRepository(laptop).add_entry(own.id, {});
    for (const auto table : db::record_tables_in_order()) {
        for (const auto& key : db::record_keys(church, table)) {
            if (!db::is_the_librarys_uid(table, key)) {
                const auto record = *db::read_record(church, table, key);
                REQUIRE(seventhslide::test::write_record(laptop, table, key, record).written);
            }
        }
    }
    REQUIRE(db::record_id(laptop, "signage_programs", program.uid) != program.id);

    const auto content_of = [&](db::Database& library, const std::string& machine) {
        auto content = seventhslide::signage::read_edition_content(
            library, db::record_id(library, "signage_programs", program.uid).value(), machine);
        REQUIRE(content.has_value());
        return *std::move(content);
    };
    const auto edition_of = [&](db::Database& library, const std::string& machine) {
        return seventhslide::signage::make_edition(
            content_of(library, machine), k_library, machine,
            [](const std::string& path) { return db::MediaDigest{path, 6, std::string(64, 'a'), {}}; }, 64);
    };
    const auto read = [](const seventhslide::signage::Edition& edition) {
        return read_edition(edition.index, [&](const std::string& sha256) { return edition.parts.at(sha256); });
    };
    const auto here = edition_of(church, "lobby");
    CHECK(here.index.parts.size() > 3);
    CHECK(edition_of(laptop, "lobby").hash == here.hash);
    CHECK(edition_of(laptop, "lobby").parts == here.parts);
    REQUIRE(here.index.files.size() == 1);
    CHECK(here.index.files.front().path == "images/ab12.png");

    // Read back as it was made, its entries known by their uids.
    const auto made = content_of(church, "lobby");
    const auto back = read(here);
    CHECK(back.program.name == made.program.name);
    REQUIRE(back.program.entries.size() == made.program.entries.size());
    for (std::size_t i = 0; i < made.program.entries.size(); ++i) {
        CHECK(back.program.entries[i].uid == made.program.entries[i].uid);
        CHECK(back.program.entries[i].data == made.program.entries[i].data);
        CHECK(back.program.entries[i].id == seventhslide::signage::entry_id_of(made.program.entries[i].uid));
    }
    REQUIRE(back.program.outputs.size() == 1);
    CHECK(back.program.outputs.front().to_persist_dict() == made.program.outputs.front().to_persist_dict());
    CHECK(back.destinations == made.destinations);
    CHECK(back.sources == made.sources);
    CHECK(back.destinations.size() == 1);

    // Another machine is sent none of the lobby's.
    const auto hall = edition_of(church, "hall");
    CHECK(hall.hash != here.hash);
    CHECK(read(hall).destinations.empty());
    CHECK(read(hall).sources.empty());

    // An edit changes the part it is in, and few others.
    db::SignageRepository(church).set_entry_speed(made.program.entries.at(6).id, 9000);
    const auto edited = edition_of(church, "lobby");
    CHECK(edited.hash != here.hash);
    const auto shared = std::ranges::count_if(
        edited.index.parts, [&](const auto& part) { return here.parts.contains(part.sha256); });
    CHECK(static_cast<std::size_t>(shared) + 2 >= edited.index.parts.size());
    CHECK(read(edited).program.entries.at(6).speed_ms == 9000);

    // A part that is not what the index names is no edition, nor is one of
    // another schema.
    CHECK_THROWS_AS(read_edition(here.index, [](const std::string&) { return std::string("{}"); }),
                    std::runtime_error);
    auto newer = seventhslide::signage::edition_index_to_json(here.index);
    CHECK(seventhslide::signage::edition_index_from_json(newer) == here.index);
    newer["schema"] = db::k_schema_version + 1;
    CHECK_THROWS_AS(seventhslide::signage::edition_index_from_json(newer), std::runtime_error);
}

TEST_CASE("A pairing code is six digits from both keys and both nonces, a commitment holds its nonce, and a code "
          "typed is its six digits",
          "[signage][pairing]")
{
    using seventhslide::signage::pairing_code;
    const auto computer = std::string(64, 'a');
    const auto machine = std::string(64, 'b');
    const auto made = seventhslide::signage::new_pairing_nonce();
    CHECK(seventhslide::signage::is_pairing_nonce(made));
    CHECK_FALSE(seventhslide::signage::is_pairing_nonce("abc"));
    CHECK(made != seventhslide::signage::new_pairing_nonce());
    const std::string mine(64, '1');
    const std::string theirs(64, '2');
    const std::string other(64, '3');

    // Two versions of the program work out the same code.
    const auto code = pairing_code(computer, machine, mine, theirs);
    CHECK(code == "297065");
    // Any of the four changed, it is another code. One in a million is the
    // same by chance, so everything tried here is fixed.
    std::set<std::string> codes{code, pairing_code(std::string(64, 'c'), machine, mine, theirs),
                                pairing_code(computer, std::string(64, 'c'), mine, theirs),
                                pairing_code(computer, machine, other, theirs),
                                pairing_code(computer, machine, mine, other)};
    CHECK(codes.size() == 5);

    CHECK(seventhslide::signage::pairing_commitment(mine)
          == "b97f48c18c91e2b18bfef8110645b98733123fbcb55d15fafcdcaa63f722cf0d");
    CHECK(seventhslide::signage::pairing_commitment(mine) != seventhslide::signage::pairing_commitment(theirs));

    // What is typed: its digits, when there are as many as a code has.
    using seventhslide::signage::pairing_digits;
    CHECK(pairing_digits("123456") == "123456");
    CHECK(pairing_digits(" 123 456 ") == "123456");
    CHECK(pairing_digits("12345").empty());
    CHECK(pairing_digits("1234567").empty());
    CHECK(pairing_digits("").empty());

    // A key as people compare it.
    CHECK(seventhslide::crypto::short_fingerprint("0123456789abcdef0123456789abcdef") == "0123 4567 89ab cdef");
}
