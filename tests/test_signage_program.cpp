// Signage programs as they are made (signage/program.hpp): a new one, and a
// duplicate, which is a program of its own.

#include <catch2/catch_test_macros.hpp>

#include "test_temp_dir.hpp"

#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/geom/canvas.hpp>
#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/signage/program.hpp>
#include <seventhslide/theme/theme_kind.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <set>
#include <string>

using nlohmann::json;
using seventhslide::model::SignageProgram;
using seventhslide::theme::ThemeKind;

namespace {

/// Every theme id of ``program``'s outputs.
std::set<std::string> theme_ids(const SignageProgram& program)
{
    std::set<std::string> out;
    for (const auto& oc : program.outputs) {
        for (const auto kind : seventhslide::theme::k_theme_kinds) {
            for (const auto& each : seventhslide::theme::theme_list(oc, kind)) {
                out.insert(each.id);
            }
        }
    }
    return out;
}

}  // namespace

TEST_CASE("A new program has one output, one stack that loops, and nothing scheduled",
          "[signage][program]")
{
    const auto program = seventhslide::signage::new_program("Lobby", "Europe/Berlin");
    CHECK(program.name == "Lobby");
    CHECK(program.time_zone == "Europe/Berlin");
    REQUIRE(program.outputs.size() == 1);
    const auto& output = program.outputs.front();
    CHECK(seventhslide::model::is_program_output_id(output.id));
    CHECK(output.canvas_width == seventhslide::geom::k_reference_canvas.width);
    CHECK(output.canvas_height == seventhslide::geom::k_reference_canvas.height);
    for (const auto kind : seventhslide::theme::k_theme_kinds) {
        CHECK(seventhslide::theme::theme_list(output, kind).size() == 1);
    }
    REQUIRE(program.stacks.size() == 1);
    CHECK(seventhslide::model::stack_loops(program, program.stacks.front().id));
    CHECK(program.entries.empty());
    // Each new program's output is its own.
    CHECK(seventhslide::signage::new_program("Foyer", "UTC").outputs.front().id != output.id);
}

TEST_CASE("A duplicate has outputs and themes of its own, and what named them names its own",
          "[signage][program]")
{
    const seventhslide::test::TempDir media;
    auto from = seventhslide::signage::new_program("Lobby", "UTC");
    from.id = 4;
    from.uid = std::string(32, 'a');
    auto& output = from.outputs.front();
    const auto old_output = output.id;

    // A background theme with a picture of its own, on disk.
    auto& bg = seventhslide::theme::theme_list(output, ThemeKind::Bg).front();
    const auto picture = seventhslide::theme::new_owned_asset_name(bg.id, "bg", ".png");
    std::filesystem::create_directories(seventhslide::theme::theme_assets_dir(media.path));
    std::ofstream(seventhslide::theme::theme_assets_dir(media.path) / picture) << "png";
    REQUIRE(seventhslide::theme::set_owned_theme_asset(bg, "bg", picture).ok);
    const auto old_url = seventhslide::theme::theme_asset_url(bg, "bg");

    // An entry whose slides and theme picks are the output's, and a strip.
    auto doc = seventhslide::freeform::make_document("Notices", {old_output});
    seventhslide::model::SignageEntry entry;
    entry.id = 7;
    entry.uid = std::string(32, 'b');
    entry.item_type = "freeform";
    entry.data = {{"name", "Notices"},
                  {"document", doc.to_json()},
                  {"theme_map", {{old_output, {{"bg", bg.id}}}}}};
    from.entries.push_back(entry);
    // A song whose theme chip picks the output's background.
    seventhslide::model::SignageEntry song;
    song.id = 8;
    song.uid = std::string(32, 'c');
    song.item_type = "song";
    song.data = {{"title", "Hymn"},
                 {"verse_order", "TH1 V1"},
                 {"theme_map",
                  {{"active", "a1"},
                   {"arrangements",
                    nlohmann::json::array({{{"id", "a1"},
                                            {"order", "TH1 V1"},
                                            {"chips", {{"TH1", {{old_output, {{"song", {{"bg", bg.id}}}}}}}}}}})}}}};
    from.entries.push_back(song);
    from.mix.outputs[old_output].gain_db = -3.0;

    const auto nothing_coming = [](const std::string&) { return false; };
    const auto duplicated =
        seventhslide::signage::duplicate_program(from, "Lobby copy", media.path, nothing_coming);
    INFO(duplicated.refusal);
    REQUIRE(duplicated.program);
    const auto& copy = *duplicated.program;
    CHECK(copy.name == "Lobby copy");
    CHECK(copy.id == 0);
    CHECK(copy.uid.empty());
    REQUIRE(copy.outputs.size() == 1);
    const auto& new_output = copy.outputs.front().id;
    CHECK(seventhslide::model::is_program_output_id(new_output));
    CHECK(new_output != old_output);
    CHECK(copy.outputs.front().name == output.name);

    // No theme id is the original's.
    const auto old_themes = theme_ids(from);
    for (const auto& id : theme_ids(copy)) {
        CHECK_FALSE(old_themes.contains(id));
    }
    CHECK(theme_ids(copy).size() == old_themes.size());
    // What picks a theme per category picks the copy's own.
    const auto defaults = copy.outputs.front().category_defaults.dump();
    for (const auto& id : old_themes) {
        CHECK(defaults.find(id) == std::string::npos);
    }

    // The copy's background is a file of its own; the original keeps its.
    const auto& new_bg = seventhslide::theme::theme_list(copy.outputs.front(), ThemeKind::Bg).front();
    const auto new_url = seventhslide::theme::theme_asset_url(new_bg, "bg");
    CHECK(new_url != old_url);
    CHECK(duplicated.copies.empty());
    const std::string prefix = "/static/theme_backgrounds/";
    REQUIRE(new_url.starts_with(prefix));
    CHECK(std::filesystem::exists(seventhslide::theme::theme_assets_dir(media.path)
                                  / new_url.substr(prefix.size())));
    CHECK(std::filesystem::exists(seventhslide::theme::theme_assets_dir(media.path) / picture));

    // The entries are new, their slides and picks on the new output.
    REQUIRE(copy.entries.size() == 2);
    CHECK(copy.entries.front().id == 0);
    CHECK(copy.entries.front().uid.empty());
    const auto read = seventhslide::freeform::load_document(copy.entries.front().data.at("document"),
                                                            "Notices");
    REQUIRE(read);
    REQUIRE(read->decks.size() == 1);
    CHECK(read->decks.front().output_id == new_output);
    const auto& picks = copy.entries.front().data.at("theme_map");
    CHECK(picks.contains(new_output));
    CHECK(picks.at(new_output).at("bg") == new_bg.id);
    CHECK(copy.entries.back().id == 0);
    CHECK(copy.entries.back().data.at("theme_map").at("arrangements").at(0).at("chips").at("TH1")
          == nlohmann::json{{new_output, {{"song", {{"bg", new_bg.id}}}}}});
    CHECK(copy.mix.output(new_output).gain_db == -3.0);
    CHECK_FALSE(copy.mix.outputs.contains(old_output));

    // Not stored after all, its files go, and the original's stay.
    seventhslide::signage::delete_theme_files(copy, media.path);
    CHECK_FALSE(std::filesystem::exists(seventhslide::theme::theme_assets_dir(media.path)
                                        / new_url.substr(prefix.size())));
    CHECK(std::filesystem::exists(seventhslide::theme::theme_assets_dir(media.path) / picture));
}

TEST_CASE("A program whose background is still on its way is not duplicated yet",
          "[signage][program]")
{
    const seventhslide::test::TempDir media;
    auto from = seventhslide::signage::new_program("Lobby", "UTC");
    auto& bg = seventhslide::theme::theme_list(from.outputs.front(), ThemeKind::Bg).front();
    // Named, and not here: another computer's, coming by sync.
    const auto picture = seventhslide::theme::new_owned_asset_name(bg.id, "bg", ".png");
    REQUIRE(seventhslide::theme::set_owned_theme_asset(bg, "bg", picture).ok);
    const auto coming = "theme_backgrounds/" + picture;

    const auto refused = seventhslide::signage::duplicate_program(
        from, "Lobby copy", media.path, [&](const std::string& path) { return path == coming; });
    CHECK_FALSE(refused.program);
    CHECK(refused.refusal.find("on its way") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(seventhslide::theme::theme_assets_dir(media.path)));

    // A file that will never come does not hold it up: there is nothing to
    // share.
    const auto made = seventhslide::signage::duplicate_program(
        from, "Lobby copy", media.path, [](const std::string&) { return false; });
    CHECK(made.program);
}
