#include <catch2/catch_test_macros.hpp>

#include <seventhslide/remote/remote_access.hpp>
#include <seventhslide/remote/remote_protocol.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace seventhslide::remote;

namespace {

/// Records what the protocol layer asked for, and answers whatever the test
/// wants. No sockets, no facade, no Qt Quick.
class FakeBridge final : public IRemoteBridge {
public:
    struct Call {
        std::string name;
        nlohmann::json args;
    };

    std::vector<Call> calls;
    bool succeed = true;
    bool throws = false;

    /// The view the tests' commands run for.
    View view;

    void settle(View&) const override {}
    [[nodiscard]] nlohmann::json section(Section s, const View&) const override
    {
        return {{"name", std::string(section_name(s))}};
    }

    [[nodiscard]] CommandResult invoke(seventhslide::remote::Command command,
                                       const nlohmann::json& args,
                                       View&) override
    {
        const auto& spec = protocol::command_table().at(static_cast<std::size_t>(command));
        calls.push_back({std::string(spec.name), args});
        if (throws) {
            throw std::runtime_error("database is locked");
        }
        return succeed ? CommandResult::good() : CommandResult::fail("refused");
    }

    [[nodiscard]] std::optional<nlohmann::json> library_page(const LibraryQuery&) const override
    {
        return std::nullopt;
    }
    [[nodiscard]] std::string glyph_sprite() const override { return {}; }
    [[nodiscard]] PendingThumb thumb(const ThumbRequest&) const override { return {}; }
};

bool table_has(std::string_view name)
{
    return protocol::find_command(name) != nullptr;
}

} // namespace

TEST_CASE("Protocol: the table has one entry per command, in order", "[remote]")
{
    const auto& table = protocol::command_table();
    REQUIRE(table.size() == k_command_count);
    for (std::size_t i = 0; i < table.size(); ++i) {
        INFO("entry " << i << " " << table[i].name);
        REQUIRE(static_cast<std::size_t>(table[i].command) == i);
        REQUIRE(protocol::find_command(table[i].name) == &table[i]);
    }
}

namespace {

/// Each of ``args``, and of what an entry of one holds, is described and
/// named once.
void check_args(const std::vector<protocol::ArgSpec>& args)
{
    std::set<std::string_view> keys;
    for (const auto& arg : args) {
        INFO(arg.key);
        CHECK(keys.insert(arg.key).second);
        CHECK_FALSE(arg.description.empty());
        // Only a string may be one of a few, and only an object holds more.
        CHECK((arg.values.empty() || arg.type == protocol::ArgType::String));
        CHECK(arg.fields.empty() == (arg.type != protocol::ArgType::ObjectArray));
        check_args(arg.fields);
    }
}

}  // namespace

TEST_CASE("Protocol: a command is a noun and a verb, and no argument has two names", "[remote]")
{
    // Docs, the reference and a client's editor all list commands by what
    // they act on, which is the part before the dot.
    for (const auto& command : protocol::command_table()) {
        INFO(command.name);
        CHECK(std::ranges::count(command.name, '.') == 1);
        CHECK_FALSE(command.description.empty());
        check_args(command.args);
    }
    // One stack, or one output, is named by whoever clears, blanks or takes
    // it: nothing happens to another because an argument was forgotten.
    for (const auto& command : protocol::command_table()) {
        for (const std::string_view noun : {"stack", "output"}) {
            if (command.name.starts_with(std::string(noun) + ".")) {
                INFO(command.name);
                REQUIRE_FALSE(command.args.empty());
                CHECK(command.args.front().key == noun);
                CHECK(command.args.front().required);
            }
        }
    }
}

TEST_CASE("Protocol: editing and configuration are unreachable", "[remote]")
{
    // The scope boundary is the security boundary. These all exist on
    // SessionFacade; none may be reachable from a phone on the LAN, by that
    // name or by one made as this API's are.
    for (const char* forbidden : {
             "output.create", "output.delete", "output.update", "stack.create", "stack.delete",
             "theme.update", "freeform.save", "webPage.goTo", "settings.update",
             "deleteLibrarySong", "updateLibrarySong", "createLibrarySong",
             "updateAppSettings", "createOutput", "deleteOutput",
             "updateOutputSettings", "createTheme", "updateTheme", "deleteTheme",
             "beginFreeformEdit", "saveFreeformEdit", "deleteItem",
             "switchLibrary", "removeLibrary", "importSongs", "importBible",
             "readSongFiles", "importReadSongs",
             "createService", "setServiceTags", "renameServiceGroup", "deleteServiceGroup",
             "deleteMediaFolder", "renameMediaFolder", "sendOutput",
             "destination.create", "destination.delete", "destination.update",
             // Every library tab's folder calls (FolderLibrary).
             "createFolder", "renameFolder", "deleteFolder", "moveFolder", "moveItems",
             "reorderItems", "reorderFolders", "deleteItem", "deleteItems", "duplicateItem",
             "deleteSongs",
             // The Browser and Live tabs are played, not edited; an address
             // is typed on the console.
             "savePage", "saveStream", "deleteStream", "addSourceToService", "webGoTo",
         }) {
        INFO("must not be whitelisted: " << forbidden);
        REQUIRE_FALSE(table_has(forbidden));
    }
}

TEST_CASE("Protocol: unknown commands are rejected before the bridge", "[remote]")
{
    FakeBridge bridge;
    const auto out = protocol::dispatch(bridge, "deleteEverything", {}, bridge.view);
    REQUIRE_FALSE(out.result.ok);
    CHECK(out.result.code == ErrorCode::UnknownCommand);
    REQUIRE(out.dirty.empty());
    // Crucially, the bridge was never consulted.
    REQUIRE(bridge.calls.empty());
}

TEST_CASE("Protocol: arguments are validated before the bridge", "[remote]")
{
    FakeBridge bridge;

    /// What ``name`` is refused for, before the bridge hears of it.
    const auto refused = [&bridge](const char* name, const nlohmann::json& args) {
        const auto out = protocol::dispatch(bridge, name, args, bridge.view);
        CHECK_FALSE(out.result.ok);
        CHECK(out.result.code == ErrorCode::InvalidArgs);
        CHECK(out.dirty.empty());
        CHECK(bridge.calls.empty());
        return out.result.error;
    };

    SECTION("missing required argument")
    {
        CHECK(refused("slide.goTo", nlohmann::json::object())
              == "missing required argument 'line'");
        // A null is an argument not sent.
        CHECK(refused("slide.goTo", {{"line", nullptr}}) == "missing required argument 'line'");
    }

    SECTION("wrong type")
    {
        CHECK(refused("slide.goTo", {{"line", "seven"}})
              == "argument 'line' must be an integer");
        CHECK(refused("slide.goTo", {{"line", 1.5}}) == "argument 'line' must be an integer");
        CHECK(refused("show.blank", {{"on", 1}}) == "argument 'on' must be a boolean");
    }

    SECTION("unknown argument fails loudly rather than being ignored")
    {
        CHECK(refused("slide.next", {{"stackId", "main"}}) == "unknown argument 'stackId'");
    }

    SECTION("arguments that are not an object")
    {
        CHECK(refused("slide.next", nlohmann::json::array()) == "arguments must be an object");
    }

    SECTION("a string that is not one it may be")
    {
        CHECK(refused("slide.next", {{"side", "either"}})
              == "argument 'side' must be one of 'program', 'preview'");
        CHECK(refused("stack.clear", {{"stack", "main"}, {"side", "both"}})
              == "argument 'side' must be one of 'program', 'preview', 'either'");
        REQUIRE(protocol::dispatch(bridge, "stack.clear", {{"stack", "main"}, {"side", "either"}},
                                   bridge.view)
                    .result.ok);
        CHECK(bridge.calls.size() == 1);
    }

    SECTION("a list of objects is checked to its innermost, and says where it is wrong")
    {
        const auto song = [](nlohmann::json authors) {
            return nlohmann::json{{"title", "Doxology"},
                                  {"lyrics", "Praise God"},
                                  {"verseOrder", "V1"},
                                  {"authors", std::move(authors)}};
        };
        const nlohmann::json ken{{"name", "Thomas Ken"}};
        CHECK(refused("song.create", song("Thomas Ken"))
              == "argument 'authors' must be an array of objects");
        CHECK(refused("song.create", song(nlohmann::json::array({ken, "Thomas Ken"})))
              == "argument 'authors' must be an array of objects");
        CHECK(refused("song.create", song(nlohmann::json::array({ken, {{"name", 7}}})))
              == "argument 'authors[1].name' must be a string");
        CHECK(refused("song.create", song(nlohmann::json::array({nlohmann::json::object()})))
              == "missing required argument 'authors[0].name'");
        CHECK(refused("song.create", song(nlohmann::json::array({{{"name", "Ken"}, {"role", "words"}}})))
              == "unknown argument 'authors[0].role'");
        const auto role = [&](const char* type) {
            return song(nlohmann::json::array(
                {{{"name", "Thomas Ken"},
                  {"roles", nlohmann::json::array({{{"type", type}, {"lang", nullptr}}})}}}));
        };
        CHECK(refused("song.create", role("lyrics"))
              == "argument 'authors[0].roles[0].type' must be one of 'words', 'music', "
                 "'translation', 'arrangement', 'other'");
        CHECK(protocol::dispatch(bridge, "song.create", role("words"), bridge.view).result.ok);
    }

    SECTION("optional argument may be omitted")
    {
        const auto out = protocol::dispatch(bridge, "rundown.addSong",
                                            {{"song", "6f1c0a2e9b3d4c5e8f7a6b5c4d3e2f1a"}},
                                            bridge.view);
        REQUIRE(out.result.ok);
        REQUIRE(bridge.calls.size() == 1);
        REQUIRE(bridge.calls[0].name == "rundown.addSong");
    }

    SECTION("a typed reference is read against the Bible named, so the remote "
            "does not depend on the operator's browse selection")
    {
        CHECK(refused("bible.resolve", {{"reference", "John 3:16"}})
              == "missing required argument 'bible'");
        const auto out = protocol::dispatch(
            bridge, "bible.resolve", {{"reference", "John 3:16"}, {"bible", "0b1e"}}, bridge.view);
        REQUIRE(out.result.ok);
        REQUIRE(bridge.calls.size() == 1);
        REQUIRE(bridge.calls[0].args.at("bible") == "0b1e");
    }

    SECTION("bible.suggestBooks is a read-only lookup")
    {
        const auto out = protocol::dispatch(
            bridge, "bible.suggestBooks", {{"reference", "Reve 3"}, {"bible", "0b1e"}},
            bridge.view);
        REQUIRE(out.result.ok);
        REQUIRE(bridge.calls.size() == 1);
        REQUIRE(bridge.calls[0].name == "bible.suggestBooks");
        REQUIRE(out.dirty.empty());
    }

    SECTION("service.rename requires both the service and its name")
    {
        CHECK(refused("service.rename", {{"service", "5e7a"}})
              == "missing required argument 'name'");
        const auto ok = protocol::dispatch(
            bridge, "service.rename", {{"service", "5e7a"}, {"name", "Sunday"}}, bridge.view);
        REQUIRE(ok.result.ok);
        REQUIRE(bridge.calls.size() == 1);
        REQUIRE(bridge.calls[0].name == "service.rename");
    }
}

TEST_CASE("Protocol: an integer argument is refused when it does not fit its type", "[remote]")
{
    // An index fits an int. A JSON number with no sign is held unsigned, so
    // its largest values are tried as well as negatives.
    constexpr std::uint64_t k_largest = UINT64_MAX;
    constexpr std::int64_t k_past_32_bits = (std::int64_t{1} << 32) + 1;

    struct Case {
        const char* command;
        nlohmann::json args;
        bool ok;
    };
    std::vector<Case> cases{
        {"slide.goTo", {{"line", 5}}, true},
        {"slide.goTo", {{"line", INT32_MAX}}, true},
        {"slide.goTo", {{"line", INT32_MIN}}, true},
        {"slide.goTo", {{"line", k_past_32_bits}}, false},
        {"slide.goTo", {{"line", std::int64_t{INT32_MIN} - 1}}, false},
        {"slide.goTo", {{"line", k_largest}}, false},
    };
    // As they arrive from a phone, parsed from the text.
    struct Sent {
        const char* command;
        const char* args;
        bool ok;
    };
    const std::vector<Sent> sent{
        {"slide.goTo", R"({"line": 4294967297})", false},
        {"slide.goTo", R"({"line": 2147483648})", false},
        {"slide.goTo", R"({"line": 2147483647})", true},
        {"slide.goTo", R"({"line": 3})", true},
        {"slide.goTo", R"({"line": 3.0})", false},
    };
    for (const Sent& c : sent) {
        cases.push_back({c.command, nlohmann::json::parse(c.args), c.ok});
    }
    for (const Case& c : cases) {
        INFO(c.command << " " << c.args.dump());
        FakeBridge bridge;
        const auto out = protocol::dispatch(bridge, c.command, c.args, bridge.view);
        CHECK(out.result.ok == c.ok);
        CHECK(bridge.calls.size() == (c.ok ? 1U : 0U));
        if (!c.ok) {
            CHECK(out.result.error.find("must be an") != std::string::npos);
        }
    }
}

TEST_CASE("Protocol: a valid command reaches the bridge and marks sections", "[remote]")
{
    FakeBridge bridge;
    const auto out = protocol::dispatch(bridge, "slide.goTo", {{"line", 4}}, bridge.view);

    REQUIRE(out.result.ok);
    REQUIRE(bridge.calls.size() == 1);
    REQUIRE(bridge.calls[0].name == "slide.goTo");
    REQUIRE(bridge.calls[0].args.at("line") == 4);
    REQUIRE_FALSE(out.dirty.empty());
    REQUIRE(std::find(out.dirty.begin(), out.dirty.end(), Section::Program)
            != out.dirty.end());
}

TEST_CASE("Protocol: a refused command marks nothing dirty", "[remote]")
{
    FakeBridge bridge;
    bridge.succeed = false;
    const auto out = protocol::dispatch(bridge, "slide.next", {}, bridge.view);

    REQUIRE_FALSE(out.result.ok);
    REQUIRE(out.result.error == "refused");
    CHECK(out.result.code == ErrorCode::Refused);
    REQUIRE(bridge.calls.size() == 1);
    // Nothing changed, so nothing should be broadcast.
    REQUIRE(out.dirty.empty());
}

TEST_CASE("Protocol: string arrays are type-checked element by element", "[remote]")
{
    FakeBridge bridge;

    const auto bad = protocol::dispatch(bridge, "rundown.reorder",
                                        {{"items", {"a1", 2, "c3"}}}, bridge.view);
    REQUIRE_FALSE(bad.result.ok);
    CHECK(bad.result.error == "argument 'items' must be an array of strings");
    REQUIRE(bridge.calls.empty());

    const auto not_array =
        protocol::dispatch(bridge, "rundown.reorder", {{"items", "a1"}}, bridge.view);
    REQUIRE_FALSE(not_array.result.ok);
    REQUIRE(bridge.calls.empty());

    // A record is named by its uid, a string, never by a number.
    const auto by_number = protocol::dispatch(bridge, "song.play", {{"song", 12}}, bridge.view);
    REQUIRE_FALSE(by_number.result.ok);
    REQUIRE(bridge.calls.empty());

    const auto good = protocol::dispatch(bridge, "rundown.reorder",
                                         {{"items", {"c3", "a1", "b2"}}}, bridge.view);
    REQUIRE(good.result.ok);
    REQUIRE(bridge.calls.size() == 1);
}

TEST_CASE("Protocol: frames carry the shapes the client expects", "[remote]")
{
    FakeBridge bridge;

    const auto hello = protocol::hello_frame("1a2b", std::chrono::seconds(10));
    REQUIRE(hello.at("type") == "hello");
    REQUIRE(hello.at("version") == 1);
    REQUIRE(hello.at("boot") == "1a2b");
    REQUIRE(hello.at("tickSec") == 10);
    REQUIRE(hello.at("caps") == nlohmann::json::array());
    REQUIRE(protocol::tick_frame() == nlohmann::json{{"type", "tick"}});

    const auto snapshot = protocol::snapshot_frame(bridge, bridge.view, all_sections(), 42);
    REQUIRE(snapshot.at("type") == "snapshot");
    REQUIRE(snapshot.at("rev") == 42);
    // Every section asked for is there, so a fresh client is complete.
    for (const Section s : all_sections()) {
        REQUIRE(snapshot.at("sections").contains(std::string(section_name(s))));
    }

    const auto ok = protocol::ack_frame("c-1", CommandResult::good());
    REQUIRE(ok == nlohmann::json{{"type", "ack"}, {"id", "c-1"}, {"ok", true}});
    const auto answered =
        protocol::ack_frame("c-2", CommandResult::good(nlohmann::json{{"found", true}}));
    REQUIRE(answered.at("data") == nlohmann::json{{"found", true}});

    const auto bad = protocol::ack_frame("c-3", CommandResult::fail("nope"));
    REQUIRE(bad
            == nlohmann::json{{"type", "ack"},
                              {"id", "c-3"},
                              {"ok", false},
                              {"error", "nope"},
                              {"code", "refused"}});
}

TEST_CASE("Protocol: the library is not pushed in snapshots", "[remote]")
{
    FakeBridge bridge;
    const auto snapshot = protocol::snapshot_frame(bridge, bridge.view, all_sections(), 1);
    // The library is paged over REST; a snapshot carrying it would grow with
    // every song in it.
    REQUIRE_FALSE(snapshot.at("sections").contains("library"));
    REQUIRE_FALSE(snapshot.at("sections").contains("songs"));
}

TEST_CASE("Protocol: a command that throws fails instead of escaping", "[remote]")
{
    FakeBridge bridge;
    bridge.throws = true;
    const auto out = protocol::dispatch(bridge, "slide.next", {}, bridge.view);

    REQUIRE_FALSE(out.result.ok);
    REQUIRE(out.result.error.find("database is locked") != std::string::npos);
    CHECK(out.result.code == ErrorCode::Failed);
    REQUIRE(out.dirty.empty());
}

TEST_CASE("Protocol: client frames decode tolerantly", "[remote]")
{
    SECTION("a well-formed command")
    {
        const auto d = protocol::decode_client_message(
            R"({"type":"cmd","id":"c1","name":"slide.goTo","args":{"line":2}})");
        REQUIRE(d.message);
        REQUIRE(d.message->type == "cmd");
        REQUIRE(d.message->id == "c1");
        REQUIRE(d.message->name == "slide.goTo");
        REQUIRE(d.message->args.at("line") == 2);
    }
    SECTION("not JSON")
    {
        const auto d = protocol::decode_client_message("{nope");
        REQUIRE_FALSE(d.message);
        REQUIRE(d.error == "malformed message");
    }
    SECTION("JSON that is not an object")
    {
        for (const char* text : {"[]", "5", "\"cmd\"", "null"}) {
            const auto d = protocol::decode_client_message(text);
            REQUIRE_FALSE(d.message);
            REQUIRE(d.error == "message must be an object");
        }
    }
    SECTION("fields of the wrong type read as absent")
    {
        const auto d = protocol::decode_client_message(
            R"({"type":7,"id":5,"name":["slide.next"],"args":null})");
        REQUIRE(d.message);
        REQUIRE(d.message->type.empty());
        REQUIRE(d.message->id.empty());
        REQUIRE(d.message->name.empty());
        REQUIRE(d.message->args == nlohmann::json::object());
    }
    SECTION("nested deeper than any message needs")
    {
        // As deep as a message the server takes can be: 64 KiB of brackets,
        // closed, in a command's arguments. Copying a value that deep
        // recurses once for each level.
        const std::string deep = std::string(32 * 1024 - 64, '[') + std::string(32 * 1024 - 64, ']');
        const auto d = protocol::decode_client_message(
            R"({"type":"cmd","id":"c1","name":"slide.next","args":{"a":)" + deep + "}}");
        REQUIRE_FALSE(d.message);
        REQUIRE(d.error == "malformed message");
        // A message as deep as any command's arguments go is read.
        const auto ok = protocol::decode_client_message(
            R"({"type":"cmd","name":"rundown.reorder","args":{"items":[[1]]}})");
        REQUIRE(ok.message);
    }
    SECTION("a subscription's events are kept as sent, for read_subscription to read")
    {
        const auto d = protocol::decode_client_message(
            R"({"type":"subscribe","id":"s1","events":["item.live",3]})");
        REQUIRE(d.message);
        CHECK(d.message->type == "subscribe");
        CHECK(d.message->id == "s1");
        CHECK(d.message->events == nlohmann::json::parse(R"(["item.live",3])"));
        const auto none = protocol::decode_client_message(R"({"type":"subscribe"})");
        REQUIRE(none.message);
        CHECK(none.message->events.is_null());
    }
    SECTION("non-object args are kept for validate_args to refuse")
    {
        const auto d =
            protocol::decode_client_message(R"({"type":"cmd","name":"slide.next","args":3})");
        REQUIRE(d.message);
        FakeBridge bridge;
        const auto out = protocol::dispatch(bridge, d.message->name, d.message->args, bridge.view);
        REQUIRE_FALSE(out.result.ok);
        REQUIRE(bridge.calls.empty());
    }
}

namespace {

/// ``built`` is what fixtures/remote/``name`` holds, checked in. Rewritten
/// from the tables when SEVENTHSLIDE_UPDATE_REMOTE_SCHEMA is set: for a change
/// made on purpose, whose diff is then reviewed with it.
void check_golden(const char* name, const nlohmann::json& built)
{
    const auto file = std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR} / "remote" / name;
    const std::string text = built.dump(2) + "\n";
    const char* update = std::getenv("SEVENTHSLIDE_UPDATE_REMOTE_SCHEMA");
    if (update != nullptr && update[0] != '\0' && std::string(update) != "0") {
        std::ofstream out(file, std::ios::binary);
        out << text;
        REQUIRE(out);
        return;
    }
    std::ifstream in(file, std::ios::binary);
    REQUIRE(in);
    std::stringstream golden;
    golden << in.rdbuf();
    if (golden.str() != text) {
        // Where they part, as a JSON patch, rather than both whole.
        const auto was = nlohmann::json::parse(golden.str(), nullptr, false);
        INFO("A change made on purpose: run with SEVENTHSLIDE_UPDATE_REMOTE_SCHEMA=1 and review "
             "the diff.\n"
             << nlohmann::json::diff(was, built).dump(2));
        FAIL(std::string("fixtures/remote/") + name + " is not what the code makes");
    }
}

/// What the web remote may do, as fixtures/remote/pin_access.json holds it
/// (and tests/remote_web/commands.mjs reads it): each command by name, with
/// its arguments, the sections it is sent, and the routes it may GET.
nlohmann::json pin_access_json()
{
    nlohmann::json commands = nlohmann::json::object();
    for (const auto& [command, args] : pin_access().commands) {
        nlohmann::json names = nlohmann::json::array();
        for (const std::string_view arg : args) {
            names.push_back(std::string(arg));
        }
        commands[std::string(protocol::command_spec(command).name)] = std::move(names);
    }
    nlohmann::json sections = nlohmann::json::array();
    for (const Section section : pin_access().sections) {
        sections.push_back(std::string(section_name(section)));
    }
    nlohmann::json reads = nlohmann::json::array();
    for (const std::string_view route : pin_access().reads) {
        reads.push_back(std::string(route));
    }
    return {{"commands", std::move(commands)},
            {"sections", std::move(sections)},
            {"reads", std::move(reads)}};
}

}  // namespace

TEST_CASE("Protocol: the API's schema is the one in fixtures/remote", "[remote][schema]")
{
    // Everything a client may rely on by name. A name that changed or went is
    // a change that needs the API's next version; only adding one does not.
    check_golden("schema.json", protocol::schema());
}

TEST_CASE("Protocol: what the web remote may do is the list in fixtures/remote", "[remote][schema]")
{
    // A change to what the PIN grants shows in review.
    check_golden("pin_access.json", pin_access_json());
}

TEST_CASE("Protocol: the web remote's list names only commands and arguments there are",
          "[remote]")
{
    REQUIRE_FALSE(pin_access().commands.empty());
    REQUIRE_FALSE(pin_access().reads.empty());
    for (const auto& [command, args] : pin_access().commands) {
        const protocol::CommandSpec& spec = protocol::command_spec(command);
        INFO(spec.name);
        // It plays, and changes no service and nothing in the library.
        CHECK((spec.scope == protocol::Scope::Read || spec.scope == protocol::Scope::Control));
        const std::set<std::string_view> once(args.begin(), args.end());
        CHECK(once.size() == args.size());
        for (const std::string_view arg : args) {
            INFO(arg);
            CHECK(std::ranges::any_of(spec.args, [arg](const protocol::ArgSpec& a) { return a.key == arg; }));
        }
        // What it must be sent with, it is let send.
        for (const protocol::ArgSpec& a : spec.args) {
            if (a.required) {
                CHECK(once.contains(a.key));
            }
        }
    }
}

TEST_CASE("Protocol: a scope is named as the schema and a token name it", "[remote]")
{
    for (const protocol::Scope scope :
         {protocol::Scope::Read, protocol::Scope::Control, protocol::Scope::Rundown,
          protocol::Scope::Library, protocol::Scope::Setup}) {
        CHECK(protocol::scope_named(protocol::scope_name(scope)) == scope);
    }
    CHECK(protocol::scope_name(protocol::Scope::Control) == "control");
    CHECK_FALSE(protocol::scope_named("admin"));
    CHECK_FALSE(protocol::scope_named("Read"));
    CHECK_FALSE(protocol::scope_named(""));
}

TEST_CASE("Access: nobody may do anything, and a token only what its scopes grant", "[remote]")
{
    const auto& take = protocol::command_spec(Command::StackTake);
    const nlohmann::json args{{"stack", "main"}};
    CHECK_FALSE(command_refusal(Access{}, take, args).empty());
    CHECK_FALSE(route_refusal(Access{}, "library/songs").empty());
    CHECK(sections_of(Access{}).empty());

    const auto token = [](std::vector<protocol::Scope> scopes) {
        return Access{Access::Kind::Token, TokenGrant{"id", "Deck", std::move(scopes)}};
    };
    CHECK(command_refusal(token({protocol::Scope::Read, protocol::Scope::Control}), take, args).empty());
    CHECK(command_refusal(token({protocol::Scope::Read, protocol::Scope::Rundown}), take, args)
          == "This needs a token with the control scope.");
    CHECK(route_refusal(token({protocol::Scope::Read}), "schema").empty());
    CHECK(route_refusal(token({protocol::Scope::Read}), "state/<arg>").empty());
    // A grant without read is none the app makes, and reads nothing.
    CHECK_FALSE(route_refusal(token({protocol::Scope::Control}), "schema").empty());

    const Access remote{Access::Kind::Remote, std::nullopt};
    CHECK(command_refusal(remote, take, args).empty());
    CHECK(route_refusal(remote, "library/songs").empty());
    CHECK_FALSE(route_refusal(remote, "library/bible-verses").empty());
    CHECK_FALSE(route_refusal(remote, "schema").empty());
    CHECK_FALSE(route_refusal(remote, "state").empty());
    CHECK_FALSE(route_refusal(remote, "commands/<arg>").empty());

    // An argument sent as null is one not sent, so it need not be on the
    // web remote's list.
    const auto& next = protocol::command_spec(Command::SlideNext);
    CHECK(command_refusal(remote, next, nlohmann::json{{"stack", nullptr}}).empty());
    CHECK(command_refusal(remote, next, nlohmann::json{{"stack", "main"}})
          == "The web remote may not send slide.next with 'stack': this needs a token.");
}

TEST_CASE("Protocol: every section has its fields described, in snapshot order", "[remote][schema]")
{
    const auto& table = protocol::section_table();
    REQUIRE(table.size() == all_sections().size());
    for (std::size_t i = 0; i < table.size(); ++i) {
        INFO(section_name(all_sections()[i]));
        CHECK(table[i].section == all_sections()[i]);
        CHECK_FALSE(table[i].fields.empty());
    }
}

TEST_CASE("Protocol: every event is in the table once, in Event order, named noun.pastTense",
          "[remote][schema]")
{
    const auto& table = protocol::event_table();
    REQUIRE(all_events().size() == k_event_count);
    REQUIRE(table.size() == k_event_count);
    const std::regex noun_verb(R"(^[a-z]+\.[a-z][A-Za-z]*$)");
    std::set<std::string_view> seen;
    for (std::size_t i = 0; i < table.size(); ++i) {
        const std::string_view name = event_name(all_events()[i]);
        INFO(name);
        CHECK(static_cast<std::size_t>(all_events()[i]) == i);
        CHECK(table[i].event == all_events()[i]);
        CHECK(std::regex_match(std::string(name), noun_verb));
        CHECK(seen.insert(name).second);
        CHECK_FALSE(table[i].description.empty());
        CHECK_FALSE(table[i].fields.empty());
        // Every event so far tells what any reader may see in the state.
        CHECK(table[i].scope == protocol::Scope::Read);
    }
    // No event shares a name with a command: a client's log tells them
    // apart.
    for (const std::string_view name : seen) {
        CHECK_FALSE(table_has(name));
    }
}

TEST_CASE("Protocol: a subscription names events there are, or says which it does not know",
          "[remote]")
{
    const auto read = [](const char* text) {
        return protocol::read_subscription(nlohmann::json::parse(text));
    };
    const protocol::Subscription two = read(R"(["slide.changed", "item.live", "slide.changed"])");
    CHECK(two.error.empty());
    CHECK(two.events == std::vector<Event>{Event::SlideChanged, Event::ItemLive});

    const protocol::Subscription none = read("[]");
    CHECK(none.error.empty());
    CHECK(none.events.empty());

    std::vector<std::string> every;
    for (const Event event : all_events()) {
        every.emplace_back(event_name(event));
    }
    CHECK(protocol::read_subscription(every).events == all_events());

    for (const char* text : {R"("item.live")", R"({"item.live": true})", "null", "3",
                             R"(["item.live", 3])", R"([["item.live"]])", R"([null])"}) {
        INFO(text);
        const protocol::Subscription refused = read(text);
        CHECK(refused.error == "events must be a list of event names");
        CHECK(refused.events.empty());
    }
    // A name is one there is, as it is spelled: a typing mistake does not go
    // unseen. The first that is not is named.
    const protocol::Subscription unknown = read(R"(["item.live", "item.lived", "Slide.Changed"])");
    CHECK(unknown.error == R"(No event is named "item.lived".)");
    CHECK(unknown.events.empty());
    CHECK(read(R"(["*"])").error == R"(No event is named "*".)");
}

TEST_CASE("Protocol: an event frame carries its name and data", "[remote]")
{
    const nlohmann::json data{{"stack", "main"}, {"line", 2}, {"step", 0}, {"label", nullptr}};
    CHECK(protocol::event_frame(Event::SlideChanged, data)
          == nlohmann::json{{"type", "event"}, {"name", "slide.changed"}, {"data", data}});
    CHECK(protocol::event_frame(Event::ServiceOpened, {{"service", nullptr}, {"name", nullptr}})
              .at("name")
          == "service.opened");
}

TEST_CASE("Protocol: a token may hear every event, the web remote none, not even an empty list",
          "[remote]")
{
    const Access token{Access::Kind::Token,
                       TokenGrant{"id", "Captions PC", {protocol::Scope::Read}}};
    CHECK(event_refusal(token, all_events()).empty());
    CHECK(event_refusal(token, {}).empty());

    const Access remote{Access::Kind::Remote, std::nullopt};
    for (const std::vector<Event>& events : {all_events(), std::vector<Event>{}}) {
        CHECK(event_refusal(remote, events) == "The web remote is not sent events.");
    }
    CHECK_FALSE(event_refusal(Access{}, {Event::ItemLive}).empty());
    // A grant without read is none the app makes, and hears nothing.
    const Access control{Access::Kind::Token,
                         TokenGrant{"id", "Deck", {protocol::Scope::Control}}};
    CHECK(event_refusal(control, {Event::ItemLive})
          == "This needs a token with the read scope.");
}
