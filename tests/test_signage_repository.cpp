// A library's signage programs as db::SignageRepository keeps them: whole, a
// setting to a column, outputs row by row, and the schedule in order.

#include <catch2/catch_test_macros.hpp>

#include "db_test_helpers.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/model/signage_machine.hpp>
#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/signage/program.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <nlohmann/json.hpp>

#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using nlohmann::json;
using seventhslide::db::Database;
using seventhslide::db::SignageRepository;
using seventhslide::model::OutputConfig;
using seventhslide::model::SignageEntry;
using seventhslide::model::SignageProgram;
using seventhslide::test::memory_library;

namespace {

/// A program output named ``name``, with its Base themes.
OutputConfig program_output(const std::string& name)
{
    OutputConfig oc{.id = seventhslide::model::new_program_output_id(), .name = name};
    seventhslide::theme::seed_default_themes(oc);
    return oc;
}

SignageEntry entry(const std::string& type, json data, std::int64_t speed_ms = 8000)
{
    return {.item_type = type, .data = std::move(data), .speed_ms = speed_ms};
}

std::vector<std::string> titles(const std::vector<SignageEntry>& entries)
{
    std::vector<std::string> out;
    for (const auto& e : entries) {
        out.push_back(e.data.value("title", std::string()));
    }
    return out;
}

/// The row of ``program``'s output ``output_id``, which keeps it.
std::int64_t row_of(Database& db, const std::string& output_id)
{
    return db.query_int(("SELECT id FROM signage_outputs WHERE uid = '" + output_id + "'").c_str(), -1);
}

}  // namespace

TEST_CASE("A program is kept whole: its settings, outputs and schedule", "[db][signage]")
{
    Database db = memory_library();
    SignageRepository repo(db);
    auto made = seventhslide::signage::new_program("Lobby", "America/Chicago");
    made.entries = {entry("image", {{"filename", "a.png"}, {"title", "Welcome"}}, 10000),
                    entry("song", {{"title", "Amazing Grace"}, {"lyrics", "[V1]\nline"}})};
    made.entries[0].starts_at = "2026-12-01T09:00:00";
    made.entries[0].ends_at = "2026-12-24T17:00:00";
    made.mix.stacks["main"].gain_db = -6.0;
    made.theme_priority = {"global", "content", "service"};
    const auto stored = repo.create_program(made);
    CHECK(stored.id > 0);
    CHECK(stored.uid.size() == 32);
    CHECK(db.query_int("SELECT COUNT(*) FROM signage_programs WHERE created_at LIKE '____-__-__T__:__:__'") == 1);
    REQUIRE(stored.entries.size() == 2);
    CHECK(stored.entries[0].id > 0);
    CHECK(stored.entries[0].uid.size() == 32);

    const auto read = repo.get_program(stored.id);
    REQUIRE(read);
    CHECK(read->name == "Lobby");
    CHECK(read->time_zone == "America/Chicago");
    CHECK(read->stacks == made.stacks);
    CHECK(read->stack_type_defaults == made.stack_type_defaults);
    CHECK(read->stack_loops == made.stack_loops);
    CHECK(seventhslide::model::stack_loops(*read, read->stacks.front().id));
    CHECK(read->theme_priority == made.theme_priority);
    CHECK(read->mix == made.mix);
    REQUIRE(read->outputs.size() == 1);
    CHECK(read->outputs.front().id == made.outputs.front().id);
    CHECK(read->outputs.front().to_persist_dict() == made.outputs.front().to_persist_dict());
    CHECK(read->entries == stored.entries);
    CHECK(read->entries[0].starts_at == "2026-12-01T09:00:00");
    CHECK(read->entries[0].ends_at == "2026-12-24T17:00:00");
    CHECK(read->entries[0].speed_ms == 10000);
    CHECK(titles(read->entries) == std::vector<std::string>{"Welcome", "Amazing Grace"});

    // The list, and a delete that takes everything of the program's with it.
    const auto second = repo.create_program(seventhslide::signage::new_program("Foyer", "UTC"));
    const auto list = repo.list_programs();
    REQUIRE(list.size() == 2);
    CHECK(list[0].name == "Lobby");
    CHECK(list[0].entries == 2);
    CHECK(list[1].entries == 0);
    CHECK(list[1].name == "Foyer");
    CHECK(list[1].id == second.id);
    CHECK(repo.delete_program(stored.id));
    CHECK_FALSE(repo.get_program(stored.id));
    CHECK(db.query_int("SELECT COUNT(*) FROM signage_entries", -1) == 0);
    CHECK(db.query_int("SELECT COUNT(*) FROM signage_outputs", -1) == 1);
}

TEST_CASE("Each of a program's settings is written alone", "[db][signage]")
{
    Database db = memory_library();
    SignageRepository repo(db);
    const auto program = repo.create_program(seventhslide::signage::new_program("Lobby", "UTC"));
    const auto before = repo.get_program(program.id);
    REQUIRE(before);

    repo.rename_program(program.id, "Front Lobby");
    repo.set_time_zone(program.id, "Pacific/Auckland");
    auto stacks = before->stacks;
    auto added = seventhslide::model::add_stack(stacks, "Ticker", "info");
    REQUIRE(added.ok);
    auto defaults = before->stack_type_defaults;
    defaults.for_type("image") = added.id;
    repo.set_stacks(program.id, stacks, defaults);
    repo.set_stack_loops(program.id, {{added.id, true}, {stacks.front().id, false}});
    CHECK_FALSE(before->auto_send);
    CHECK(repo.auto_send_programs().empty());
    repo.set_auto_send(program.id, true);

    const auto after = repo.get_program(program.id);
    REQUIRE(after);
    CHECK(after->name == "Front Lobby");
    CHECK(after->time_zone == "Pacific/Auckland");
    CHECK(after->stacks.size() == 2);
    CHECK(after->stack_type_defaults.for_type("image") == added.id);
    CHECK(seventhslide::model::stack_loops(*after, added.id));
    CHECK_FALSE(seventhslide::model::stack_loops(*after, stacks.front().id));
    CHECK(after->auto_send);
    CHECK(repo.list_programs().front().auto_send);
    CHECK(repo.auto_send_programs() == std::set<std::string>{program.uid});
    // The rest as it was.
    CHECK(after->outputs.front().to_persist_dict() == before->outputs.front().to_persist_dict());
}

TEST_CASE("A program's outputs keep their rows however their list is edited", "[db][signage]")
{
    Database db = memory_library();
    SignageRepository repo(db);
    auto made = seventhslide::signage::new_program("Lobby", "UTC");
    made.outputs.push_back(program_output("Side"));
    const auto program = repo.create_program(made);
    auto outputs = repo.load_outputs(program.id);
    REQUIRE(outputs.size() == 2);
    const auto main_row = row_of(db, outputs[0].id);
    const auto side_row = row_of(db, outputs[1].id);

    // Reordered and one added: the rows stay, in the new order, and only what
    // changed is marked to sync: one of the two moved, and the new one.
    db.exec("DELETE FROM sync_outbox");
    std::swap(outputs[0], outputs[1]);
    outputs.push_back(program_output("Window"));
    repo.save_outputs(program.id, outputs);
    auto read = repo.load_outputs(program.id);
    REQUIRE(read.size() == 3);
    CHECK(read[0].name == "Side");
    CHECK(read[1].name == "Main");
    CHECK(read[2].name == "Window");
    CHECK(row_of(db, read[0].id) == side_row);
    CHECK(row_of(db, read[1].id) == main_row);
    CHECK(db.query_int("SELECT COUNT(*) FROM sync_outbox", -1) == 2);

    // Renamed, it alone is written; saved again unchanged, nothing is.
    db.exec("DELETE FROM sync_outbox");
    read[0].name = "Side screen";
    repo.save_outputs(program.id, read);
    CHECK(db.query_int("SELECT COUNT(*) FROM sync_outbox", -1) == 1);
    CHECK(repo.load_outputs(program.id).front().name == "Side screen");
    db.exec("DELETE FROM sync_outbox");
    repo.save_outputs(program.id, read);
    CHECK(db.query_int("SELECT COUNT(*) FROM sync_outbox", -1) == 0);

    // One left out goes.
    read.erase(read.begin() + 1);
    repo.save_outputs(program.id, read);
    CHECK(repo.load_outputs(program.id).size() == 2);
    CHECK(row_of(db, outputs[1].id) == -1);

    // An output's id is its row's uid: one of another shape, or one two
    // outputs share, is refused, and nothing is written.
    auto library_kind = read;
    library_kind.push_back(seventhslide::theme::new_output("Library-made", {}));
    CHECK_THROWS_AS(repo.save_outputs(program.id, library_kind), std::invalid_argument);
    auto twice = read;
    twice.push_back(read.front());
    CHECK_THROWS_AS(repo.save_outputs(program.id, twice), std::invalid_argument);
    // An id another program's output has is that output's alone.
    const auto other = repo.create_program(seventhslide::signage::new_program("Foyer", "UTC"));
    auto borrowed = read;
    borrowed.push_back(other.outputs.front());
    CHECK_THROWS_AS(repo.save_outputs(program.id, borrowed), std::invalid_argument);
    CHECK(repo.load_outputs(program.id).size() == 2);
}

TEST_CASE("A program's new outputs go where they are put among those it had", "[db][signage]")
{
    Database db = memory_library();
    SignageRepository repo(db);
    auto made = seventhslide::signage::new_program("Lobby", "UTC");
    made.outputs.push_back(program_output("Side"));
    const auto program = repo.create_program(made);
    const auto had = repo.load_outputs(program.id);
    REQUIRE(had.size() == 2);

    // One first and two side by side in the middle: only those are written.
    db.exec("DELETE FROM sync_outbox");
    repo.save_outputs(program.id, {program_output("Foyer"), had[0], program_output("Door"),
                                   program_output("Window"), had[1]});
    std::vector<std::string> names;
    for (const auto& output : repo.load_outputs(program.id)) {
        names.push_back(output.name);
    }
    CHECK(names == std::vector<std::string>{"Foyer", "Main", "Door", "Window", "Side"});
    CHECK(db.query_int("SELECT COUNT(*) FROM sync_outbox", -1) == 3);
}

TEST_CASE("A program's schedule is kept in the order set, and each entry edited alone",
          "[db][signage]")
{
    Database db = memory_library();
    SignageRepository repo(db);
    const auto program = repo.create_program(seventhslide::signage::new_program("Lobby", "UTC"));
    const auto a = repo.add_entry(program.id, entry("image", {{"title", "A"}}));
    const auto c = repo.add_entry(program.id, entry("image", {{"title", "C"}}));
    const auto b = repo.add_entry(program.id, entry("image", {{"title", "B"}}), 1);
    CHECK(titles(repo.list_entries(program.id)) == std::vector<std::string>{"A", "B", "C"});

    repo.reorder_entries(program.id, {c.id, a.id, b.id});
    CHECK(titles(repo.list_entries(program.id)) == std::vector<std::string>{"C", "A", "B"});

    repo.replace_entry_data(a.id, {{"title", "A2"}, {"filename", "a2.png"}});
    repo.set_entry_times(a.id, "2026-12-01T09:00:00", "");
    repo.set_entry_speed(a.id, 0);
    const auto edited = repo.get_entry(program.id, a.id);
    REQUIRE(edited);
    CHECK(edited->data == json{{"title", "A2"}, {"filename", "a2.png"}});
    CHECK(edited->starts_at == "2026-12-01T09:00:00");
    CHECK(edited->ends_at.empty());
    CHECK(edited->speed_ms == 0);
    CHECK(edited->uid == a.uid);

    CHECK(repo.remove_entry(b.id));
    CHECK_FALSE(repo.remove_entry(b.id));
    CHECK(titles(repo.list_entries(program.id)) == std::vector<std::string>{"C", "A2"});
}

TEST_CASE("A signage machine's hardware is written only when it differs, and its destinations and "
          "sources go with their program",
          "[db][signage]")
{
    auto db = memory_library();
    SignageRepository repo(db);
    const auto program = repo.create_program(seventhslide::signage::new_program("Lobby", "UTC"));
    const auto output = program.outputs.front().id;

    const seventhslide::model::SignageMachine lobby{
        .machine_id = "lobby", .name = "Lobby screen",
        .hardware = {.displays = {{"serial:A1", "Screen 1 · DELL", 1920, 1080}},
                     .sound = {{"hdmi-0", "HDMI"}}, .ndi = {"CAM (1)"}},
        .reported_at = "2026-11-30T09:00:00Z"};
    CHECK(repo.record_machine(lobby));
    CHECK(repo.machine("lobby") == lobby);
    // The same again, said later: nothing written.
    auto again = lobby;
    again.reported_at = "2026-11-30T10:00:00Z";
    CHECK_FALSE(repo.record_machine(again));
    CHECK(repo.machine("lobby")->reported_at == "2026-11-30T09:00:00Z");
    // A screen plugged in: written.
    again.hardware.displays.push_back({"serial:B2", "Screen 2", 1280, 720});
    CHECK(repo.record_machine(again));
    CHECK(repo.list_machines().size() == 1);
    CHECK(repo.list_machines().front().hardware.displays.size() == 2);

    // Destinations per machine, each driven by one output of each program
    // (its route); sources per program.
    const json screen = {{"id", "d1"},     {"type", "display"}, {"enabled", true},
                         {"key", "serial:A1"}, {"name", "Screen 1"}, {"label", "Screen 1"}};
    const json ndi = {{"id", "d2"}, {"type", "ndi"}, {"enabled", true}, {"name", "Lobby"}, {"label", "Lobby"}};
    repo.save_machine_destination("lobby", ndi);
    repo.save_machine_destination("lobby", screen);
    CHECK_THROWS_AS(repo.save_machine_destination("lobby", json{{"type", "display"}}), std::invalid_argument);
    // By label while none has a place in the list: alike on every computer.
    CHECK(repo.load_machine_destinations("lobby") == std::vector<json>{ndi, screen});
    // In their list's order once they have.
    {
        auto first = screen;
        first["order"] = 0;
        auto next = ndi;
        next["order"] = 1;
        repo.save_machine_destination("lobby", first);
        repo.save_machine_destination("lobby", next);
        CHECK(repo.load_machine_destinations("lobby") == std::vector<json>{first, next});
        repo.save_machine_destination("lobby", ndi);
        repo.save_machine_destination("lobby", screen);
    }
    CHECK(repo.load_machine_destinations("hall").empty());
    // Saved again, changed: the same one.
    auto renamed = ndi;
    renamed["name"] = "Lobby 2";
    repo.save_machine_destination("lobby", renamed);
    CHECK(repo.load_machine_destinations("lobby").size() == 2);
    CHECK(repo.load_machine_destinations("lobby").front().value("name", "") == "Lobby 2");

    // A program drives what it routes; the rest are left dark.
    CHECK(repo.load_destinations(program.id, "lobby").empty());
    repo.set_routes(program.id, "lobby", {{"d1", output}});
    CHECK(repo.load_routes(program.id, "lobby") == std::map<std::string, std::string>{{"d1", output}});
    auto routed = screen;
    routed["output"] = output;
    CHECK(repo.load_destinations(program.id, "lobby")
          == std::map<std::string, json>{{output, json::array({routed})}});
    CHECK(repo.load_destinations(program.id, "hall").empty());
    CHECK_THROWS_AS(repo.set_routes(program.id, "lobby", {{"d1", "not an output"}}), std::invalid_argument);
    CHECK(repo.load_routes(program.id, "lobby").size() == 1);
    repo.set_routes(program.id, "lobby", {});
    CHECK(repo.load_routes(program.id, "lobby").empty());
    // A destination removed takes its routes.
    repo.set_routes(program.id, "lobby", {{"d1", output}, {"d2", output}});
    repo.remove_machine_destination("lobby", "d2");
    CHECK(repo.load_machine_destinations("lobby") == std::vector<json>{screen});
    CHECK(repo.load_routes(program.id, "lobby") == std::map<std::string, std::string>{{"d1", output}});

    repo.set_source(program.id, "lobby", "ndi:CAM (1)", {{"kind", "ndi"}, {"name", "CAM (1)"}});
    CHECK(repo.load_sources(program.id, "lobby").size() == 1);
    CHECK(repo.load_sources(program.id, "lobby").at("ndi:CAM (1)") == json{{"kind", "ndi"}, {"name", "CAM (1)"}});
    // A row's key is of one length, however long the source's name.
    const std::string longest(4000, 'x');
    repo.set_source(program.id, "lobby", "ndi:" + longest, {{"kind", "ndi"}, {"name", longest}});
    CHECK(db.query_int("SELECT MAX(LENGTH(source)) FROM signage_sources", -1) == 64);
    CHECK(repo.load_sources(program.id, "lobby").contains("ndi:" + longest));
    repo.set_source(program.id, "lobby", "ndi:" + longest, nullptr);
    repo.set_source(program.id, "lobby", "ndi:CAM (1)", nullptr);
    CHECK(repo.load_sources(program.id, "lobby").empty());

    repo.set_source(program.id, "lobby", "ndi:CAM (1)", {{"kind", "ndi"}, {"name", "CAM (1)"}});
    // A machine forgotten goes with its destinations and Sends, and each is
    // enough to list it. The program's routes and sources stay.
    using Ids = std::vector<std::string>;
    REQUIRE(repo.machine("lobby").has_value());
    CHECK(repo.machines_with_rows() == Ids{"lobby"});
    repo.save_machine_destination("porch", screen);
    repo.add_send({.uid = "s1", .machine_id = "yard", .sent_at = "2026-12-01T09:00:00Z", .sender = "church",
                   .send = "{}", .edition = {}});
    CHECK(repo.machines_with_rows() == Ids{"lobby", "porch", "yard"});
    for (const auto* machine : {"lobby", "porch", "yard"}) {
        repo.forget_machine(machine);
    }
    CHECK(repo.machines_with_rows().empty());
    CHECK(repo.load_routes(program.id, "lobby").size() == 1);
    CHECK(repo.load_sources(program.id, "lobby").size() == 1);

    // A program deleted takes its routes and sources; the machine keeps its
    // destinations.
    REQUIRE(repo.record_machine(lobby));
    repo.save_machine_destination("lobby", screen);
    REQUIRE(repo.delete_program(program.id));
    CHECK(db.query_int("SELECT COUNT(*) FROM signage_routes", -1) == 0);
    CHECK(db.query_int("SELECT COUNT(*) FROM signage_sources", -1) == 0);
    CHECK(repo.load_machine_destinations("lobby").size() == 1);
    CHECK(repo.machine("lobby").has_value());
}

TEST_CASE("A machine's hardware reads back what it has, and leaves out what it is not", "[db][signage]")
{
    using seventhslide::model::MachineHardware;
    const MachineHardware hardware{.displays = {{"serial:A1", "Screen 1", 1920, 1080}},
                                   .sound = {{"hdmi-0", "HDMI"}},
                                   .capture = {{"/dev/video0", "USB Camera"}},
                                   .decklink = {{"0", "DeckLink Mini Monitor"}},
                                   .ndi = {"CAM (1)"}};
    CHECK(MachineHardware::from_json(hardware.to_json()) == hardware);

    const auto odd = json{{"displays", json::array({{{"label", "no key"}}, 7, {{"key", "k"}, {"width", -3}}})},
                          {"sound", "not a list"},
                          {"ndi", json::array({"", 4, "CAM"})},
                          {"later", "more than this one knows"}};
    const auto read = MachineHardware::from_json(odd);
    REQUIRE(read.displays.size() == 1);
    CHECK(read.displays.front().key == "k");
    CHECK(read.displays.front().width == 0);
    CHECK(read.sound.empty());
    CHECK(read.ndi == std::vector<std::string>{"CAM"});
    CHECK(MachineHardware::from_json("nothing") == MachineHardware{});
}

TEST_CASE("A machine's report keeps 64 of each thing it lists, and no text over 256 bytes", "[db][signage]")
{
    using seventhslide::model::MachineHardware;
    // What is left out does not count toward the 64.
    json devices = json::array({{{"label", "no id"}}, {{"id", ""}}, 7});
    json screens = json::array({{{"label", "no key"}}, {{"key", ""}}, 7});
    json sources = json::array({"", 4, ""});
    for (int i = 1; i <= 70; ++i) {
        const auto name = std::to_string(i);
        devices.push_back({{"id", name}});
        screens.push_back({{"key", name}});
        sources.push_back(name);
    }
    const auto many = MachineHardware::from_json({{"displays", screens}, {"sound", devices}, {"ndi", sources}});
    REQUIRE(many.displays.size() == 64);
    CHECK(many.displays.back().key == "64");
    REQUIRE(many.sound.size() == 64);
    CHECK(many.sound.back().id == "64");
    REQUIRE(many.ndi.size() == 64);
    CHECK(many.ndi.back() == "64");

    const std::string longest(256, 'x');
    const auto texts = MachineHardware::from_json(
        {{"sound", json::array({{{"id", longest + "x"}}, {{"id", longest}, {"label", longest + "x"}}})},
         {"ndi", json::array({longest + "x", longest})}});
    REQUIRE(texts.sound.size() == 1);
    CHECK(texts.sound.front().id == longest);
    CHECK(texts.sound.front().label.empty());
    CHECK(texts.ndi == std::vector<std::string>{longest});
}
