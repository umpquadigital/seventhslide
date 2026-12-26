#include <catch2/catch_test_macros.hpp>

#include <seventhslide/model/stack.hpp>
#include <seventhslide/util/text_encoding.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using seventhslide::model::StackDef;
using seventhslide::model::StackTypeDefaults;
using seventhslide::model::add_stack;
using seventhslide::model::k_default_stack_id;
using seventhslide::model::normalize_stacks;
using seventhslide::model::normalize_type_defaults;
using seventhslide::model::output_enables_stack;
using seventhslide::model::output_enables_type;
using seventhslide::model::remove_stack;
using seventhslide::model::reorder_stacks;
using seventhslide::model::resolve_stack_id;
using seventhslide::model::k_default_stack_icon;
using seventhslide::model::k_stack_icons;
using seventhslide::model::rename_stack;
using seventhslide::model::set_stack_icon;
using seventhslide::model::fallback_stack_id;
using seventhslide::model::release_type_default;

TEST_CASE("normalize_stacks seeds Main when empty", "[model][stacks]")
{
    const auto stacks = normalize_stacks({});
    REQUIRE(stacks.size() == 1);
    REQUIRE(stacks[0].id == k_default_stack_id);
    REQUIRE(stacks[0].name == "Main");
    REQUIRE(stacks[0].icon == "display");
}

TEST_CASE("cannot delete the last stack", "[model][stacks]")
{
    auto stacks = normalize_stacks({});
    StackTypeDefaults defaults;
    REQUIRE(remove_stack(stacks, k_default_stack_id, defaults) == "Cannot delete the last stack");
    REQUIRE(stacks.size() == 1);
}

TEST_CASE("add/reorder/remove stacks remaps type defaults", "[model][stacks]")
{
    auto stacks = normalize_stacks({});
    auto added = add_stack(stacks, "Announcements", "info");
    REQUIRE(added.ok);
    REQUIRE(stacks.size() == 2);

    StackTypeDefaults defaults;
    defaults.for_type("freeform") = added.id;
    defaults = normalize_type_defaults(defaults, stacks);
    REQUIRE(defaults.for_type("freeform") == added.id);

    REQUIRE(reorder_stacks(stacks, {added.id, std::string(k_default_stack_id)}).empty());
    REQUIRE(stacks[0].id == added.id);
    REQUIRE(stacks.back().id == k_default_stack_id);

    REQUIRE(remove_stack(stacks, added.id, defaults).empty());
    REQUIRE(stacks.size() == 1);
    REQUIRE(defaults.for_type("freeform") == k_default_stack_id);
}

TEST_CASE("resolve_stack_id uses armed then item then type default", "[model][stacks]")
{
    auto stacks = normalize_stacks({});
    auto extra = add_stack(stacks, "Lobby", "info");
    StackTypeDefaults defaults;
    defaults.for_type("image") = extra.id;

    REQUIRE(resolve_stack_id(stacks, defaults, extra.id, "", "song") == extra.id);
    REQUIRE(resolve_stack_id(stacks, defaults, "", extra.id, "song") == extra.id);
    REQUIRE(resolve_stack_id(stacks, defaults, "", "", "image") == extra.id);
    REQUIRE(resolve_stack_id(stacks, defaults, "", "", "song") == k_default_stack_id);
    REQUIRE(resolve_stack_id(stacks, defaults, "missing", "also-missing", "video")
            == k_default_stack_id);
}

TEST_CASE("output_enables_type leaves out the types that are listed",
          "[model][stacks]")
{
    REQUIRE(output_enables_type({}, "video"));
    REQUIRE(output_enables_type({"song"}, "video"));
    REQUIRE_FALSE(output_enables_type({"video"}, "video"));
    // Nothing is left out for having no content.
    REQUIRE(output_enables_type({"song"}, "empty"));
    REQUIRE(output_enables_type({"song"}, ""));
}

TEST_CASE("output_enables_stack treats empty list as all-on", "[model][stacks]")
{
    REQUIRE(output_enables_stack({}, "main"));
    REQUIRE(output_enables_stack({"main"}, "main"));
    REQUIRE_FALSE(output_enables_stack({"main"}, "announcements"));
}

TEST_CASE("StackDef json round-trip", "[model][stacks]")
{
    StackDef s{.id = "abc", .name = "Lobby", .icon = "info"};
    REQUIRE(nlohmann::json(s).get<StackDef>() == s);
}

// --- naming, icons, and ids ------------------------------------------------
//
// normalize_stacks and resolve_stack_id are covered above. These are the
// calls the settings UI makes when the operator adds or edits a stack.

namespace {

/// The name a stack added to ``stacks`` as ``name`` gets.
std::string added_name(std::vector<StackDef> stacks, std::string_view name)
{
    const auto r = add_stack(stacks, name);
    REQUIRE(r.ok);
    return stacks.back().name;
}

/// The icon the Main stack has once set to ``icon``.
std::string set_icon(std::string_view icon)
{
    auto stacks = normalize_stacks({});
    set_stack_icon(stacks[0], icon);
    return stacks[0].icon;
}

}  // namespace

TEST_CASE("a stack's icon is one of the built-in set, or the default", "[model][stacks]")
{
    for (const auto icon : k_stack_icons) {
        INFO("icon " << icon);
        REQUIRE(set_icon(icon) == std::string(icon));
        std::vector<StackDef> stacks;
        REQUIRE(add_stack(stacks, "Lobby", icon).ok);
        REQUIRE(stacks[0].icon == std::string(icon));
    }
    // A stack rendered with an unknown icon id would draw nothing at all in the
    // tab strip, so anything unrecognised becomes the default. Ids are stable
    // and case-sensitive; a mis-cased value is not a match.
    for (const auto* icon : {"", "not-an-icon", "garbage", "Display", "slides"}) {
        INFO("icon " << icon);
        REQUIRE(set_icon(icon) == std::string(k_default_stack_icon));
        std::vector<StackDef> stacks;
        REQUIRE(add_stack(stacks, "Lobby", icon).ok);
        REQUIRE(stacks[0].icon == std::string(k_default_stack_icon));
        REQUIRE(nlohmann::json{{"icon", icon}}.get<StackDef>().icon
                == std::string(k_default_stack_icon));
    }
}

TEST_CASE("an added stack gets a distinct 16-hex-digit id", "[model][stacks]")
{
    std::set<std::string> seen;
    for (int i = 0; i < 200; ++i) {
        std::vector<StackDef> stacks;
        const std::string id = add_stack(stacks).id;
        INFO("id " << id);
        REQUIRE(id.size() == 16);
        REQUIRE(std::all_of(id.begin(), id.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        }));
        // A collision would silently merge two stacks' content.
        REQUIRE(seen.insert(id).second);
    }
}

TEST_CASE("a stack's name is de-duplicated case-insensitively", "[model][stacks]")
{
    auto stacks = normalize_stacks({});  // "Main"

    // A free name is kept as typed.
    REQUIRE(added_name(stacks, "Lyrics") == "Lyrics");

    // A taken name gains a numeric suffix, and the comparison ignores case -
    // "main" and "Main" would be indistinguishable to the operator.
    REQUIRE(added_name(stacks, "Main") == "Main 2");
    REQUIRE(added_name(stacks, "main") == "main 2");
    REQUIRE(added_name(stacks, "MAIN") == "MAIN 2");

    // The suffix keeps counting past an existing "Main 2".
    REQUIRE(add_stack(stacks, "Main 2").ok);
    REQUIRE(added_name(stacks, "Main") == "Main 3");
}

TEST_CASE("a stack's name is trimmed, capped, and never empty", "[model][stacks]")
{
    const auto stacks = normalize_stacks({});

    REQUIRE(added_name(stacks, "  Padded  ") == "Padded");

    // A blank name would render as an unclickable tab.
    REQUIRE(added_name(stacks, "") == "Stack");
    REQUIRE(added_name(stacks, "   ") == "Stack");
    REQUIRE(added_name(stacks, "\t\n ") == "Stack");

    // Long names are capped so the tab strip cannot be blown out.
    REQUIRE(added_name(stacks, std::string(80, 'x')).size() == 40);

    // Trailing whitespace exposed by the cap is trimmed too.
    REQUIRE(added_name(stacks, std::string(39, 'y') + "    tail") == std::string(39, 'y'));
}

TEST_CASE("a stack's name and id are cut between characters, never inside one", "[model][stacks]")
{
    // Each character is three bytes: 14 make 42.
    std::string wide;
    for (int i = 0; i < 14; ++i) {
        wide += "語";
    }
    const std::string kept = wide.substr(0, 39);

    const auto name = added_name(normalize_stacks({}), wide);
    CHECK(name == kept);
    CHECK(seventhslide::util::is_valid_utf8(name));

    StackDef stored{.id = wide, .name = wide};
    const auto stacks = normalize_stacks({stored});
    const auto it = std::find_if(stacks.begin(), stacks.end(),
                                 [&](const StackDef& s) { return s.id == kept; });
    REQUIRE(it != stacks.end());
    CHECK(it->name == kept);
}

TEST_CASE("rename_stack renames in place", "[model][stacks]")
{
    auto stacks = normalize_stacks({});
    StackDef second{.id = "s2", .name = "Lower Third", .icon = "text"};
    stacks.push_back(second);

    rename_stack(stacks, stacks[1], "Captions");
    REQUIRE(stacks[1].id == "s2");
    REQUIRE(stacks[1].name == "Captions");

    // Renaming onto a taken name is de-duplicated rather than refused.
    rename_stack(stacks, stacks[1], "Main");
    REQUIRE(stacks[1].name == "Main 2");
    REQUIRE(stacks[0].name == "Main");

    // A stack's own name does not count as taken, or it would be numbered
    // again every time the operator opened and closed the rename field.
    rename_stack(stacks, stacks[0], "Main");
    REQUIRE(stacks[0].name == "Main");
    rename_stack(stacks, stacks[1], "Main 2");
    REQUIRE(stacks[1].name == "Main 2");
    REQUIRE(stacks.size() == 2);
}

TEST_CASE("StackTypeDefaults::for_type reaches every slot", "[model][stacks]")
{
    StackTypeDefaults d;
    d.ids() = {"a", "b", "c", "d", "e", "f", "g", "h"};

    const StackTypeDefaults& c = d;
    REQUIRE(c.for_type("song") == "a");
    REQUIRE(c.for_type("bible") == "b");
    REQUIRE(c.for_type("freeform") == "c");
    REQUIRE(c.for_type("image") == "d");
    REQUIRE(c.for_type("video") == "e");
    REQUIRE(c.for_type("audio") == "f");
    REQUIRE(c.for_type("web") == "g");
    REQUIRE(c.for_type("live") == "h");

    // Anything unrecognised lands on the song slot rather than dangling.
    REQUIRE(c.for_type("") == "a");
    REQUIRE(c.for_type("divider") == "a");

    // The non-const overload is a real reference into the struct.
    d.for_type("bible") = "changed";
    REQUIRE(d.ids()[1] == "changed");
    REQUIRE(d.to_json() == nlohmann::json{{"song", "a"},
                                          {"bible", "changed"},
                                          {"freeform", "c"},
                                          {"image", "d"},
                                          {"video", "e"},
                                          {"audio", "f"},
                                          {"web", "g"},
                                          {"live", "h"}});
    REQUIRE(StackTypeDefaults::from_json(d.to_json()) == d);

    // A type missing from the stored defaults plays on the main stack.
    auto partial = d.to_json();
    partial.erase("audio");
    partial.erase("web");
    partial.erase("live");
    const auto read = StackTypeDefaults::from_json(partial);
    REQUIRE(read.for_type("video") == "e");
    for (const auto* type : {"audio", "web", "live"}) {
        REQUIRE(read.for_type(type) == seventhslide::model::k_default_stack_id);
    }
}

TEST_CASE("a rejected stack reorder leaves the list untouched", "[model][stacks]")
{
    auto stacks = normalize_stacks({});
    const auto lobby = add_stack(stacks, "Lobby", "info");
    const auto lower = add_stack(stacks, "Lower thirds", "textBox");
    const auto before = stacks;
    const std::string main_id(k_default_stack_id);

    SECTION("an unknown id after a known one")
    {
        REQUIRE(reorder_stacks(stacks, {lobby.id, "nope", main_id}) == "Unknown stack");
    }
    SECTION("a repeated id")
    {
        REQUIRE(reorder_stacks(stacks, {lobby.id, lobby.id, main_id}) == "Duplicate stack id");
    }
    SECTION("too few ids")
    {
        REQUIRE(reorder_stacks(stacks, {lower.id, main_id}) == "Id list must include every stack");
    }

    REQUIRE(stacks == before);
}

TEST_CASE("fallback_stack_id is Main while it exists, else the front-most stack", "[model][stacks]")
{
    auto stacks = normalize_stacks({});
    auto added = add_stack(stacks, "Lower Thirds", "text");
    REQUIRE(added.ok);
    // Main sits behind the new stack, but is still the fallback.
    REQUIRE(stacks.back().id == added.id);
    REQUIRE(fallback_stack_id(stacks) == k_default_stack_id);

    StackTypeDefaults defaults;
    REQUIRE(remove_stack(stacks, k_default_stack_id, defaults).empty());
    REQUIRE(fallback_stack_id(stacks) == added.id);
    // Every type that was on Main went to the new fallback.
    REQUIRE(defaults.for_type("song") == added.id);
}

TEST_CASE("release_type_default sends a type back to the fallback stack", "[model][stacks]")
{
    auto stacks = normalize_stacks({});
    auto added = add_stack(stacks, "Lower Thirds", "text");
    REQUIRE(added.ok);
    StackTypeDefaults defaults;
    defaults.for_type("bible") = added.id;

    REQUIRE(release_type_default(defaults, stacks, "bible", added.id).empty());
    REQUIRE(defaults.for_type("bible") == k_default_stack_id);

    // Main has nowhere to send it, and a type not on the stack is refused.
    REQUIRE(release_type_default(defaults, stacks, "bible", k_default_stack_id)
            == "Everything not sent to another stack plays here");
    REQUIRE(release_type_default(defaults, stacks, "song", added.id)
            == "That content type does not play on this stack");
    REQUIRE(release_type_default(defaults, stacks, "bogus", added.id) == "Unknown content type");
    REQUIRE(defaults.for_type("song") == k_default_stack_id);
}

TEST_CASE("A stored list of more stacks than a library has keeps the first of them", "[model][stacks]")
{
    // Another computer's setting, or a damaged one: one name, many times.
    std::vector<StackDef> many(100'000);
    for (auto& s : many) {
        s.name = "Stack";
    }
    many[1].name = "Lobby";
    const auto stacks = normalize_stacks(std::move(many));
    REQUIRE(stacks.size() == seventhslide::model::k_max_stacks);
    CHECK(stacks[1].name == "Lobby");
    std::set<std::string> names;
    for (const auto& s : stacks) {
        names.insert(s.name);
    }
    CHECK(names.size() == stacks.size());
}

TEST_CASE("A stored stack with an id an earlier one has gets its own", "[model][stacks]")
{
    const auto stacks = normalize_stacks({{.id = "lobby", .name = "Lobby"},
                                          {.id = " lobby ", .name = "Stage"},
                                          {.id = "side", .name = "Side"}});
    REQUIRE(stacks.size() == 3);
    CHECK(stacks[0].id == "lobby");
    CHECK_FALSE(stacks[1].id.empty());
    CHECK(stacks[1].id != "lobby");
    CHECK(stacks[1].name == "Stage");
    CHECK(stacks[2].id == "side");
}

TEST_CASE("A stack past the most a library has is refused", "[model][stacks]")
{
    std::vector<StackDef> stacks = normalize_stacks({});
    while (stacks.size() < seventhslide::model::k_max_stacks) {
        REQUIRE(add_stack(stacks).ok);
    }
    const auto refused = add_stack(stacks);
    CHECK_FALSE(refused.ok);
    CHECK(refused.message == "A library may have at most 64 stacks.");
    CHECK(stacks.size() == seventhslide::model::k_max_stacks);
}
