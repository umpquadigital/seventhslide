// SessionRemoteBridge - the seam where src/remote's contract meets the session.
//
// test_remote_protocol and test_remote_server both drive a *fake* bridge, so
// everything they prove stops at the interface. This file drives the real one
// over a live SessionFacade, and asserts the two things a fake can never check:
// that each section actually carries the fields the protocol says it has, and
// that the deliberate omissions (per-row cursor flags, output configuration, a
// picture revision on still content) really are omitted.

#include "scene_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "theme_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include "facade_all.hpp"
#include "memory_rundown_rows.hpp"
#include "memory_show_setup.hpp"
#include "output_host_test_helpers.hpp"
#include "fake_live_receiver.hpp"
#include "fake_web_renderer.hpp"
#include "freeform_thumb_cache.hpp"
#include "glyphs.hpp"
#include "live_library_controller.hpp"
#include "rundown_adds.hpp"
#include "rundown_controller.hpp"
#include "media_thumb_cache.hpp"
#include "refusals.hpp"
#include "sample_library.hpp"
#include "line_map_model.hpp"
#include "session_remote_bridge.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "web_library_controller.hpp"

#include <seventhslide/db/record_uids.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/remote/remote_bridge.hpp>
#include <seventhslide/remote/remote_protocol.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/stream/encoder_catalog.hpp>
#include <seventhslide/stream/stream_settings.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <nlohmann/json.hpp>

#include <QImage>
#include <QSignalSpy>
#include <QString>
#include <QTemporaryDir>
#include <QTest>
#include <QVariantMap>

#include <algorithm>
#include <cstdint>
#include <future>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace seventhslide::test::rundown_adds;

using seventhslide::app::SessionFacade;
using seventhslide::app::ShowConsole;
using seventhslide::app::SessionRemoteBridge;
using seventhslide::model::OutputConfig;
using seventhslide::remote::Command;
using seventhslide::remote::Section;
using seventhslide::model::Song;
using seventhslide::test::record_uid;

namespace {

OutputConfig make_output(std::string name)
{
    OutputConfig oc;
    oc.id = "out-" + name;
    oc.name = std::move(name);
    oc.canvas_width = 1920;
    oc.canvas_height = 1080;
    return oc;
}

/// A uid that no record has: 32 lower-case hex digits, as a uid is.
constexpr const char* k_unknown_uid = "0123456789abcdef0123456789abcdef";

Song demo_song()
{
    Song song;
    song.title = "Test Song";
    song.lyrics =
        "---[Verse:1]---\nPraise to the Lord\nThe Almighty\n\n"
        "---[Verse:2]---\nO my soul praise Him\nFor He is thy health";
    song.verse_order = "v1 v2";
    return song;
}

/// One remote device as the server serves it: the bridge, and the view the
/// server keeps for the device, settled before each use as the server does.
class Remote {
public:
    explicit Remote(SessionFacade& facade) : bridge_(facade) {}

    [[nodiscard]] nlohmann::json section(Section s)
    {
        bridge_.settle(view_);
        return bridge_.section(s, view_);
    }
    [[nodiscard]] seventhslide::remote::CommandResult invoke(Command command,
                                                           const nlohmann::json& args)
    {
        bridge_.settle(view_);
        return bridge_.invoke(command, args, view_);
    }
    [[nodiscard]] seventhslide::remote::PendingThumb thumb(
        const seventhslide::remote::ThumbRequest& r) const
    {
        return bridge_.thumb(r);
    }
    /// A page of a list there is.
    [[nodiscard]] nlohmann::json library_page(const seventhslide::remote::LibraryQuery& q) const
    {
        const auto page = bridge_.library_page(q);
        REQUIRE(page);
        return *page;
    }

    /// ``section`` as a script asks for a stack by name: that stack, whatever
    /// it holds.
    [[nodiscard]] nlohmann::json section_of(const std::string& stack, Section s) const
    {
        seventhslide::remote::View view{stack, true};
        bridge_.settle(view);
        return bridge_.section(s, view);
    }

    /// What is live on its tab, and what is cued.
    [[nodiscard]] nlohmann::json program() { return section(Section::Program); }
    [[nodiscard]] nlohmann::json preview() { return section(Section::Preview); }
    /// The stack its tab shows.
    [[nodiscard]] std::string tab() { return program()["stack"].get<std::string>(); }
    /// What the stacks section says of stack ``id``.
    [[nodiscard]] nlohmann::json stack(const std::string& id)
    {
        const auto stacks = section(Section::Stacks);
        for (const auto& row : stacks["list"]) {
            if (row["id"] == id) {
                return row;
            }
        }
        FAIL("no stack " << id);
        return {};
    }

private:
    SessionRemoteBridge bridge_;
    seventhslide::remote::View view_;
};

/// Runs before any member below it, so SessionFacade is never constructed
/// without the QGuiApplication its text measurer needs.
/// A facade with one output and a live song - the state most sections describe.
struct LiveFixture {
    seventhslide::test::QtBootstrap qt_;
    SessionFacade facade;
    Remote bridge{facade};

    LiveFixture()
    {
        facade.set_outputs({make_output("Main")});
        facade.library_show().live()->play_song(demo_song());
    }
};

/// The keys of ``obj``.
std::set<std::string> keys_of(const nlohmann::json& obj)
{
    std::set<std::string> keys;
    for (const auto& [key, value] : obj.items()) {
        keys.insert(key);
    }
    return keys;
}

} // namespace

TEST_CASE("Bridge: every section is an object the client can patch", "[app][remote][bridge]")
{
    // The protocol layer merges each section into a keyed state tree, so a
    // section that came back null or as a bare array would corrupt the patch
    // rather than fail loudly.
    LiveFixture fx;

    for (const Section s : seventhslide::remote::all_sections()) {
        INFO("section " << seventhslide::remote::section_name(s));
        const nlohmann::json body = fx.bridge.section(s);
        REQUIRE(body.is_object());
    }
}

TEST_CASE("Bridge: the program section mirrors what is live and where it is", "[app][remote][bridge]")
{
    LiveFixture fx;

    const nlohmann::json body = fx.bridge.program();

    REQUIRE(body["stack"] == fx.facade.library_show().session().focused_stack_id());
    REQUIRE(body["content"] == "song");
    REQUIRE(body["title"] == "Test Song");
    REQUIRE(body["item"] == nullptr);  // from the library, not the rundown
    REQUIRE(body["gallery"] == false);
    REQUIRE(body["line"] == 0);
    REQUIRE(body["lineCount"].get<int>() > 1);
    REQUIRE(body["step"] == 0);
    REQUIRE(body["stepCount"] == 1);

    // The other kinds of content each have a field of their own; a stale one
    // would make the remote show the wrong transport controls.
    for (const char* other : {"filename", "playback", "web", "liveSource", "pictureRevision"}) {
        INFO(other);
        REQUIRE(body[other] == nullptr);
    }

    // The slide each output on shows, by its id.
    REQUIRE(body["slides"] == nlohmann::json{{"out-Main", 0}});

    // Cleared, nothing is there: not a song at no line.
    REQUIRE(fx.bridge.invoke(Command::ShowClear, nlohmann::json::object()).ok);
    const nlohmann::json cleared = fx.bridge.program();
    for (const char* key : {"content", "title", "item", "line", "slideText", "nextSlideText"}) {
        INFO(key);
        CHECK(cleared[key] == nullptr);
    }
    CHECK(cleared["lineCount"] == 0);
}

TEST_CASE("Bridge: the program section follows next/previous", "[app][remote][bridge]")
{
    LiveFixture fx;

    REQUIRE(fx.bridge.program()["line"] == 0);

    const auto result = fx.bridge.invoke(Command::SlideNext, nlohmann::json::object());
    REQUIRE(result.ok);

    REQUIRE(fx.bridge.program()["line"].get<int>() > 0);
    REQUIRE(fx.bridge.program()["slides"]["out-Main"] == 1);
}

TEST_CASE("Bridge: the lines section carries where next and previous go from every line",
          "[app][remote][bridge]")
{
    // The client predicts a quick second tap from these, so they must be the
    // session's own answers.
    LiveFixture fx;
    const nlohmann::json body = fx.bridge.section(Section::ProgramLines);
    const auto& next = body["next"];
    const auto& prev = body["previous"];
    const auto total = fx.bridge.program()["lineCount"].get<std::size_t>();
    REQUIRE(next.size() == total);
    REQUIRE(prev.size() == total);
    REQUIRE(prev.front() == nullptr);     // nothing before the first line
    REQUIRE(next.back() == nullptr);      // nor after the last
    REQUIRE(next[0].get<int>() > 1);      // the first slide holds more than one line

    // From every line, next and previous land where the table says: a slide
    // holds several lines here, so this is more than "the line before / after".
    for (int line = 0; line < static_cast<int>(total); ++line) {
        INFO("line " << line);
        const auto at = static_cast<std::size_t>(line);
        nlohmann::json jump{{"line", line}};
        REQUIRE(fx.bridge.invoke(Command::SlideGoTo, jump).ok);
        REQUIRE(fx.bridge.invoke(Command::SlideNext, nlohmann::json::object()).ok);
        const int after_next = fx.bridge.program()["line"];
        REQUIRE(after_next == (next[at].is_null() ? line : next[at].get<int>()));

        REQUIRE(fx.bridge.invoke(Command::SlideGoTo, jump).ok);
        REQUIRE(fx.bridge.invoke(Command::SlidePrevious, nlohmann::json::object()).ok);
        const int after_prev = fx.bridge.program()["line"];
        REQUIRE(after_prev == (prev[at].is_null() ? line : prev[at].get<int>()));
    }
}

TEST_CASE("Bridge: audio has the transport, and no picture to fetch again",
          "[app][remote][bridge][audio]")
{
    // A picture revision on still content, or on none, would change this
    // section on every clock tick and make the remote fetch thumbnails that
    // did not change.
    LiveFixture fx;
    REQUIRE(fx.facade.library_show().live()->playAudio(QStringLiteral("hymn.mp3")));

    const nlohmann::json body = fx.bridge.program();
    REQUIRE(body["content"] == "audio");
    REQUIRE(body["playback"]["playing"].is_boolean());
    REQUIRE(body["pictureRevision"] == nullptr);

    REQUIRE(fx.facade.library_show().live()->playVideo(QStringLiteral("clip.mp4")));
    REQUIRE(fx.bridge.program()["content"] == "video");
    REQUIRE(fx.bridge.program()["pictureRevision"].is_number_integer());
}

TEST_CASE("Bridge: an image row names its file, not its title", "[app][remote][bridge]")
{
    // An imported image is stored under a name of its own and shown under
    // its title: the remote asks for its thumbnail by the file.
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    Remote bridge{facade};
    seventhslide::model::ServiceItem image;
    image.item_id = 1;
    image.item_type = "image";
    image.data = {{"filename", "3f2a9c.png"}, {"title", "Sunrise"}};
    seventhslide::model::ServiceItem song;
    song.item_id = 2;
    song.item_type = "song";
    song.data = {{"title", "Hymn"}, {"lyrics", "[V1]\nOne"}, {"verse_order", "v1"}};
    facade.library_show().rundown()->open_rundown(1, seventhslide::test::memory_rows({image, song}));

    const nlohmann::json items = bridge.section(Section::Rundown)["items"];
    REQUIRE(items.size() == 2);
    CHECK(items[0]["title"] == "Sunrise");
    CHECK(items[0]["filename"] == "3f2a9c.png");
    CHECK(items[1]["filename"] == nullptr);
}

TEST_CASE("Bridge: a rundown row sends exactly its wire fields", "[app][remote][bridge]")
{
    // The fields are the remote's list, not the model's roles: a role added
    // for QML must not reach the phone, and none may silently go missing.
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    Remote bridge{facade};
    Song song = demo_song();
    const auto song_id = facade.song_repo()->insert(song);
    const auto service = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service > 0);
    REQUIRE(add_song(*facade.library_show().rundown(), song_id));
    REQUIRE(facade.library_show().rundown()->addDivider(QStringLiteral("Sermon")));

    const nlohmann::json rundown = bridge.section(Section::Rundown);
    CHECK(rundown["service"]
          == nlohmann::json{{"id", record_uid(facade, "services", service)}, {"name", "Sunday"}});
    const auto& items = rundown["items"];
    const auto& rows = facade.library_show().session().service_items();
    REQUIRE(items.size() == 2);
    REQUIRE(rows.size() == 2);
    REQUIRE(rows.front().item_id);
    CHECK(items[0]
          == nlohmann::json{{"id", record_uid(facade, "service_items", *rows.front().item_id)},
                            {"title", "Test Song"},
                            {"type", "song"},
                            {"number", 1},
                            {"live", false},
                            {"cued", false},
                            {"stack", nullptr},
                            {"alsoPlay", nlohmann::json::array()},
                            {"filename", nullptr},
                            {"section", nullptr}});
    // A divider is not counted, and has its section.
    CHECK(items[1]["type"] == "divider");
    CHECK(items[1]["number"] == nullptr);
    CHECK(items[1]["section"]
          == nlohmann::json{{"playing", false}, {"intervalSec", 8}, {"loop", false}});
}

TEST_CASE("Bridge: the lines section leaves out per-row cursor flags", "[app][remote][bridge]")
{
    // LineMapModel really does expose isCurrent / isNext / isVisible, for QML.
    // The wire leaves them out on purpose: the client derives them from the
    // cursor, and sending them would re-send every lyric line on each next/prev.
    LiveFixture fx;

    const nlohmann::json body = fx.bridge.section(Section::ProgramLines);
    REQUIRE(body["lines"].size() == 4);
    for (const nlohmann::json& row : body["lines"]) {
        REQUIRE(keys_of(row) == std::set<std::string>{"text", "label"});
    }
    CHECK(body["lines"][0] == nlohmann::json{{"text", "Praise to the Lord"}, {"label", "v1"}});

    // The section must not change when the cursor moves - that is the whole
    // point of stripping the flags.
    REQUIRE(fx.bridge.invoke(Command::SlideNext, nlohmann::json::object()).ok);
    REQUIRE(fx.bridge.section(Section::ProgramLines) == body);

    // The slide each line is on, for every output on.
    REQUIRE(body["slides"] == nlohmann::json{{"out-Main", {0, 0, 1, 1}}});
}

TEST_CASE("Bridge: the outputs section publishes status and nothing else", "[app][remote][bridge]")
{
    // Screen assignment, geometry, themes and preview URLs are operator
    // concerns. The remote is explicitly not a configuration surface, so this
    // section is a hand-built projection rather than the raw model rows:
    // anything more here means configuration leaked to the LAN.
    LiveFixture fx;

    CHECK(fx.bridge.section(Section::Outputs)
          == nlohmann::json{{"primary", "out-Main"},
                            {"list",
                             nlohmann::json::array({{{"id", "out-Main"},
                                                     {"name", "Main"},
                                                     {"blank", false},
                                                     {"frozen", false}}})}});
}

TEST_CASE("Bridge: an output switched off is left out of every section", "[app][remote][bridge]")
{
    LiveFixture fx;
    fx.facade.set_outputs({make_output("Main"), make_output("Stage")});
    fx.facade.library_show().live()->play_song(demo_song());
    const std::set<std::string> both{"out-Main", "out-Stage"};
    const std::set<std::string> one{"out-Main"};
    REQUIRE(fx.bridge.section(Section::Outputs)["list"].size() == 2);
    REQUIRE(keys_of(fx.bridge.program()["slides"]) == both);

    REQUIRE(fx.facade.library_show().outputSettings()->setOutputOn(QStringLiteral("Stage"), false).isEmpty());
    const nlohmann::json list = fx.bridge.section(Section::Outputs)["list"];
    REQUIRE(list.size() == 1);
    CHECK(list[0]["name"] == "Main");
    CHECK(keys_of(fx.bridge.program()["slides"]) == one);
    CHECK(keys_of(fx.bridge.section(Section::ProgramLines)["slides"]) == one);
    // Its strip of the Audio Mixer is gone, and is said to be switched off.
    CHECK(keys_of(fx.bridge.section(Section::Mixer)["outputs"]) == one);
    const auto off = fx.bridge.invoke(Command::OutputMute, {{"output", "out-Stage"}});
    CHECK_FALSE(off.ok);
    CHECK(off.error == SessionRemoteBridge::tr("That output is switched off.").toStdString());
    // And there is no command to leave one out from the remote.
    REQUIRE(fx.facade.library_show().outputSettings()->setOutputOn(QStringLiteral("Stage"), true).isEmpty());
    CHECK(fx.bridge.section(Section::Outputs)["list"].size() == 2);
}

TEST_CASE("Bridge: an output's blank and freeze toggle, or go where they are asked to",
          "[app][remote][bridge]")
{
    LiveFixture fx;
    const auto output = [&fx] { return fx.bridge.section(Section::Outputs)["list"][0]; };

    struct Mask {
        Command command;
        const char* field;
    };
    for (const Mask& mask : {Mask{Command::OutputBlank, "blank"},
                             Mask{Command::OutputFreeze, "frozen"}}) {
        INFO(mask.field);
        // Outputs are named by id on the wire.
        REQUIRE(fx.bridge.invoke(mask.command, {{"output", "out-Main"}}).ok);
        CHECK(output()[mask.field] == true);
        REQUIRE(fx.bridge.invoke(mask.command, {{"output", "out-Main"}}).ok);
        CHECK(output()[mask.field] == false);
        // Asked twice for the same, it is there twice: a script need not
        // look first.
        for (const bool on : {true, true, false, false}) {
            REQUIRE(fx.bridge.invoke(mask.command, {{"output", "out-Main"}, {"on", on}}).ok);
            CHECK(output()[mask.field] == on);
        }

        // An output the session does not have is refused, with a message, even
        // asked for what it would say of one that is not there.
        for (const auto& args : {nlohmann::json{{"output", "out-Nope"}},
                                 nlohmann::json{{"output", "out-Nope"}, {"on", false}}}) {
            const auto refused = fx.bridge.invoke(mask.command, args);
            CHECK_FALSE(refused.ok);
            CHECK(refused.error == seventhslide::app::refusal::output_gone().toStdString());
        }
    }
}

TEST_CASE("Bridge: the show's blank and freeze toggle, or go where they are asked to",
          "[app][remote][bridge]")
{
    LiveFixture fx;
    fx.facade.set_outputs({make_output("Main"), make_output("Stage")});
    const auto show = [&fx](const char* field) { return fx.bridge.section(Section::Show)[field]; };

    struct Mask {
        Command all;
        Command one;
        const char* field;
    };
    for (const Mask& mask : {Mask{Command::ShowBlank, Command::OutputBlank, "blank"},
                             Mask{Command::ShowFreeze, Command::OutputFreeze, "frozen"}}) {
        INFO(mask.field);
        const auto on_outputs = [&] {
            std::vector<bool> out;
            const auto outputs = fx.bridge.section(Section::Outputs);
            for (const auto& row : outputs["list"]) {
                out.push_back(row[mask.field].get<bool>());
            }
            return out;
        };
        REQUIRE(fx.bridge.invoke(mask.all, nlohmann::json::object()).ok);
        CHECK(show(mask.field) == true);
        REQUIRE(fx.bridge.invoke(mask.all, nlohmann::json::object()).ok);
        CHECK(show(mask.field) == false);
        for (const bool on : {true, true, false, false}) {
            REQUIRE(fx.bridge.invoke(mask.all, {{"on", on}}).ok);
            CHECK(show(mask.field) == on);
            CHECK(on_outputs() == std::vector<bool>{on, on});
        }

        // One output of the two: the show is not blank, and asked to be lit
        // it lights that one.
        REQUIRE(fx.bridge.invoke(mask.one, {{"output", "out-Stage"}, {"on", true}}).ok);
        CHECK(show(mask.field) == false);
        REQUIRE(fx.bridge.invoke(mask.all, {{"on", false}}).ok);
        CHECK(on_outputs() == std::vector<bool>{false, false});
    }
}

TEST_CASE("Bridge: stack blank and freeze name their stack; clearBlankFreeze lifts all", "[app][remote][bridge]")
{
    LiveFixture fx;
    const auto live = fx.facade.library_show().stacks()->focusedStackId().toStdString();

    REQUIRE(fx.bridge.invoke(Command::StackBlank, {{"stack", live}}).ok);
    REQUIRE(fx.bridge.invoke(Command::StackFreeze, {{"stack", live}}).ok);
    CHECK(fx.bridge.stack(live)["blank"] == true);
    CHECK(fx.bridge.stack(live)["frozen"] == true);
    CHECK(fx.bridge.section(Section::Show)["blank"] == false);

    REQUIRE(fx.bridge.invoke(Command::ShowFreeze, nlohmann::json::object()).ok);
    CHECK(fx.bridge.section(Section::Show)["frozen"] == true);

    REQUIRE(fx.bridge.invoke(Command::ShowClearBlankFreeze, nlohmann::json::object()).ok);
    CHECK(fx.bridge.stack(live)["blank"] == false);
    CHECK(fx.bridge.stack(live)["frozen"] == false);
    CHECK(fx.bridge.section(Section::Show)["frozen"] == false);

    for (const bool on : {true, true, false, false}) {
        REQUIRE(fx.bridge.invoke(Command::StackBlank, {{"stack", live}, {"on", on}}).ok);
        REQUIRE(fx.bridge.invoke(Command::StackFreeze, {{"stack", live}, {"on", on}}).ok);
        CHECK(fx.bridge.stack(live)["blank"] == on);
        CHECK(fx.bridge.stack(live)["frozen"] == on);
    }

    // A stack with nothing live on it is refused, with a message.
    REQUIRE(fx.facade.library_show().stacks()->clearStack(QString::fromStdString(live)).isEmpty());
    const auto refused = fx.bridge.invoke(Command::StackFreeze, {{"stack", live}});
    CHECK_FALSE(refused.ok);
    CHECK_FALSE(refused.error.empty());
    CHECK_FALSE(fx.facade.library_show().session().stack_is_frozen(live));
}

TEST_CASE("Bridge: the stacks section lists every stack, its icon one URL per strip state",
          "[app][remote][bridge]")
{
    // The client draws stack tabs without a second round trip. It tints each
    // glyph by focus the way the desktop strip does, and a data: URI cannot be
    // recoloured once it is in an <img>: so each state has to arrive as its
    // own URL, and the two must actually differ - a bug that collapsed them
    // would leave the focused tab indistinguishable.
    LiveFixture fx;
    const auto& session = fx.facade.library_show().session();
    const nlohmann::json list = fx.bridge.section(Section::Stacks)["list"];
    REQUIRE(list.size() == session.stack_defs().size());
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& row = list[i];
        CHECK(row["id"] == session.stack_defs()[i].id);
        CHECK(row["name"] == session.stack_defs()[i].name);
        for (const char* url : {"iconUrl", "iconUrlIdle", "iconUrlActive"}) {
            INFO(url);
            CHECK(row[url].get<std::string>().starts_with("data:"));
        }
        CHECK(row["iconUrlIdle"] != row["iconUrlActive"]);
        // A song is live, on the one stack it plays on.
        CHECK(row["live"] == (row["id"] == session.focused_stack_id()));
        CHECK(row["cued"] == false);
    }
}

TEST_CASE("Bridge: the remote and the console keep their own stack tabs", "[app][remote][bridge][stacks]")
{
    seventhslide::test::QtBootstrap qt;
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lobby"), QStringLiteral("info")).isEmpty());
    const auto stacks = facade.library_show().stacks()->stacks();
    const auto main = stacks.front().toMap().value(QStringLiteral("id")).toString();
    const auto lobby = stacks.back().toMap().value(QStringLiteral("id")).toString();

    const auto pinned_song = [](std::int64_t id, const char* title, const QString& stack) {
        return seventhslide::test::song_item_on_stack(id, title, stack.toStdString());
    };
    facade.library_show().rundown()->open_rundown(
        1, seventhslide::test::memory_rows({pinned_song(1, "Hymn", main),
                                            pinned_song(2, "Notice", lobby)}));
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    REQUIRE(facade.library_show().live()->selectServiceItem(1));
    REQUIRE(facade.library_show().stacks()->focusedStackId() == lobby);

    Remote bridge{facade};
    const auto remote_tab = [&] { return QString::fromStdString(bridge.tab()); };
    // The remote starts on the console's tab.
    REQUIRE(remote_tab() == lobby);

    // Picking a tab on the remote leaves the console where it is.
    REQUIRE(bridge.invoke(Command::TabSelect, {{"stack", main.toStdString()}}).ok);
    CHECK(remote_tab() == main);
    CHECK(facade.library_show().stacks()->focusedStackId() == lobby);
    CHECK(bridge.program()["title"] == "Hymn");
    const auto items = bridge.section(Section::Rundown)["items"];
    CHECK(items[0]["live"] == true);
    CHECK(facade.library_show().live()->current_title() == QStringLiteral("Notice"));

    // Picking a tab on the console leaves the remote where it is, and the
    // title follows the console's tab.
    facade.library_show().stacks()->setFocusedStackId(main);
    CHECK(facade.library_show().live()->current_title() == QStringLiteral("Hymn"));
    facade.library_show().stacks()->setFocusedStackId(lobby);
    CHECK(remote_tab() == main);

    // Navigation from the remote moves the remote's stack, not the console's.
    REQUIRE(bridge.invoke(Command::SlideNext, nlohmann::json::object()).ok);
    CHECK(facade.library_show().session().runtime({main.toStdString()})->player().line_cursor() > 0);
    CHECK(facade.library_show().session().runtime({lobby.toStdString()})->player().line_cursor() == 0);
    CHECK(facade.library_show().stacks()->focusedStackId() == lobby);
    CHECK(facade.library_show().live()->current_title() == QStringLiteral("Notice"));

    // Global blank from the remote reaches the outputs whichever tab either
    // side shows, and leaves both tabs where they are.
    REQUIRE(bridge.invoke(Command::ShowBlank, nlohmann::json::object()).ok);
    CHECK(facade.library_show().live()->global_blank());
    CHECK(bridge.section(Section::Show)["blank"] == true);
    CHECK(remote_tab() == main);
    CHECK(facade.library_show().stacks()->focusedStackId() == lobby);
    REQUIRE(bridge.invoke(Command::ShowBlank, nlohmann::json::object()).ok);
    CHECK_FALSE(facade.library_show().live()->global_blank());

    // Sending something live from the remote moves only the remote's tab.
    facade.library_show().stacks()->setFocusedStackId(main);
    Song song = demo_song();
    const auto song_id = facade.song_repo()->insert(song);
    REQUIRE(song_id > 0);
    REQUIRE(bridge
                .invoke(Command::SongPlay, {{"song", record_uid(facade, "songs", song_id)},
                                            {"stack", lobby.toStdString()}})
                .ok);
    CHECK(remote_tab() == lobby);
    CHECK(facade.library_show().stacks()->focusedStackId() == main);
}

TEST_CASE("Bridge: the images section is inert when no playlist is live", "[app][remote][bridge]")
{
    LiveFixture fx;
    CHECK(fx.bridge.section(Section::ProgramImages)
          == nlohmann::json{{"folderName", nullptr},
                            {"filenames", nlohmann::json::array()},
                            {"index", nullptr}});
}

TEST_CASE("Bridge: the auto-advance section reports every stack", "[app][remote][bridge]")
{
    LiveFixture fx;

    const nlohmann::json stacks = fx.bridge.section(Section::AutoAdvance)["stacks"];
    REQUIRE(stacks.size() == fx.facade.library_show().session().stack_defs().size());
    for (const auto& def : fx.facade.library_show().session().stack_defs()) {
        INFO("stack " << def.id);
        REQUIRE(stacks.contains(def.id));
        REQUIRE(stacks[def.id]["enabled"] == false);
    }
}

TEST_CASE("Bridge: auto-advance round-trips and reports seconds", "[app][remote][bridge]")
{
    // The wire speaks seconds while the session stores milliseconds, so the
    // conversion is worth pinning in both directions.
    LiveFixture fx;
    const std::string stack = fx.facade.library_show().session().stack_defs().front().id;

    nlohmann::json args;
    args["stack"] = stack;
    args["enabled"] = true;
    args["intervalSec"] = 12;
    args["loop"] = true;
    REQUIRE(fx.bridge.invoke(Command::StackSetAutoAdvance, args).ok);

    const nlohmann::json state = fx.bridge.section(Section::AutoAdvance)["stacks"][stack];
    REQUIRE(state["enabled"] == true);
    REQUIRE(state["intervalSec"] == 12);
    REQUIRE(state["loop"] == true);
}

TEST_CASE("Bridge: auto-advance keeps what it is not sent", "[app][remote][bridge]")
{
    LiveFixture fx;
    const std::string stack = fx.facade.library_show().session().stack_defs().front().id;

    nlohmann::json args;
    args["stack"] = stack;
    args["intervalSec"] = 12;
    args["loop"] = true;
    REQUIRE(fx.bridge.invoke(Command::StackSetAutoAdvance, args).ok);
    REQUIRE(fx.bridge.invoke(Command::StackSetAutoAdvance, {{"stack", stack}, {"enabled", true}}).ok);

    const nlohmann::json state = fx.bridge.section(Section::AutoAdvance)["stacks"][stack];
    CHECK(state["enabled"] == true);
    CHECK(state["intervalSec"] == 12);
    CHECK(state["loop"] == true);
}

TEST_CASE("Bridge: the mixer section has each stack's and output's strip, as the console sets it",
          "[app][remote][bridge]")
{
    LiveFixture fx;
    auto& show = fx.facade.library_show();
    const std::string main = show.session().stack_defs().front().id;
    const QString stack = QString::fromStdString(main);
    const nlohmann::json mixer = fx.bridge.section(Section::Mixer);
    CHECK(mixer["stacks"].size() == show.session().stack_defs().size());
    CHECK(mixer["stacks"][main]
          == nlohmann::json{
              {"gainDb", 0.0}, {"muted", false}, {"listen", false}, {"preview", nullptr}});
    CHECK(keys_of(mixer["outputs"]) == std::set<std::string>{"out-Main"});

    // The Preview's strip, once there is one, goes by its stack's id.
    REQUIRE(show.stacks()->setStackPreview(stack, true).isEmpty());
    REQUIRE(show.mixer()->setMuted(QStringLiteral("stack"), stack + QStringLiteral("#cue"), true)
                .isEmpty());
    REQUIRE(show.mixer()->setGainDb(QStringLiteral("stack"), stack, -200.0).isEmpty());
    const nlohmann::json stacks = fx.bridge.section(Section::Mixer)["stacks"];
    CHECK(stacks.size() == mixer["stacks"].size());
    CHECK(stacks[main]["gainDb"] == -96.0);  // silence, as a number
    CHECK(stacks[main]["muted"] == false);
    CHECK(stacks[main]["preview"]
          == nlohmann::json{{"gainDb", 0.0}, {"muted", true}, {"listen", false}});
}

TEST_CASE("Bridge: a strip's level, mute and Listen are set as on the console",
          "[app][remote][bridge]")
{
    LiveFixture fx;
    auto& show = fx.facade.library_show();
    const std::string main = show.session().stack_defs().front().id;
    REQUIRE(show.stacks()->setStackPreview(QString::fromStdString(main), true).isEmpty());

    struct Strip {
        Command gain;
        Command mute;
        Command listen;
        nlohmann::json args;
        nlohmann::json::json_pointer at;
    };
    const std::vector<Strip> strips{
        {Command::StackSetGain, Command::StackMute, Command::StackListen, {{"stack", main}},
         nlohmann::json::json_pointer("/stacks/" + main)},
        {Command::StackSetGain, Command::StackMute, Command::StackListen,
         {{"stack", main}, {"side", "preview"}},
         nlohmann::json::json_pointer("/stacks/" + main + "/preview")},
        {Command::OutputSetGain, Command::OutputMute, Command::OutputListen,
         {{"output", "out-Main"}}, nlohmann::json::json_pointer("/outputs/out-Main")},
    };
    for (const Strip& strip : strips) {
        INFO(strip.at.to_string());
        const auto now = [&] { return fx.bridge.section(Section::Mixer).at(strip.at); };
        const auto run = [&](Command command, const char* key, const nlohmann::json& value) {
            nlohmann::json args = strip.args;
            args[key] = value;
            REQUIRE(fx.bridge.invoke(command, args).ok);
        };
        const nlohmann::json before = fx.bridge.section(Section::Mixer);
        run(strip.gain, "gainDb", -12.5);
        CHECK(now()["gainDb"] == -12.5);
        run(strip.gain, "gainDb", 6);  // no louder than it is
        CHECK(now()["gainDb"] == 0.0);
        run(strip.gain, "gainDb", -96);
        CHECK(now()["gainDb"] == -96.0);

        for (const auto& [command, key] :
             {std::pair{strip.mute, "muted"}, std::pair{strip.listen, "listen"}}) {
            run(command, "on", true);
            run(command, "on", true);
            CHECK(now()[key] == true);
            run(command, "on", nullptr);  // the other of what it is
            CHECK(now()[key] == false);
        }

        // That strip, and no other.
        nlohmann::json others = fx.bridge.section(Section::Mixer);
        for (const char* key : {"gainDb", "muted", "listen"}) {
            others.at(strip.at)[key] = before.at(strip.at)[key];
        }
        CHECK(others == before);
        run(strip.gain, "gainDb", 0);
    }
}

TEST_CASE("Bridge: a strip that is not there is refused by a name a client knows",
          "[app][remote][bridge]")
{
    LiveFixture fx;
    namespace refusal = seventhslide::app::refusal;
    const std::string main = fx.facade.library_show().session().stack_defs().front().id;
    const auto why = [&fx](Command command, const nlohmann::json& args) {
        const auto result = fx.bridge.invoke(command, args);
        CHECK_FALSE(result.ok);
        return QString::fromStdString(result.error);
    };
    CHECK(why(Command::StackMute, {{"stack", main}, {"side", "preview"}}) == refusal::no_preview());
    CHECK(why(Command::StackListen, {{"stack", main + "#cue"}}) == refusal::stack_gone());
    CHECK(why(Command::OutputSetGain, {{"output", "gone"}, {"gainDb", 0}}) == refusal::output_gone());
}

TEST_CASE("Bridge: a strip set by a client on another tab leaves the console alone",
          "[app][remote][bridge]")
{
    LiveFixture fx;
    auto& show = fx.facade.library_show();
    REQUIRE(show.stacks()->addStack(QStringLiteral("Lower thirds"), QString()).isEmpty());
    const std::string main = show.session().stack_defs().front().id;
    const std::string lower = show.session().stack_defs().back().id;
    const std::string other = show.session().focused_stack_id() == main ? lower : main;
    REQUIRE(fx.bridge.invoke(Command::TabSelect, {{"stack", other}}).ok);

    // A fader is many of these a second, and each would refresh everything.
    const QSignalSpy changed(&show, &ShowConsole::sessionChanged);
    const QSignalSpy focused(&show, &ShowConsole::focusedStackChanged);
    REQUIRE(fx.bridge.invoke(Command::StackSetGain, {{"stack", main}, {"gainDb", -3}}).ok);
    CHECK(fx.bridge.section(Section::Mixer)["stacks"][main]["gainDb"] == -3.0);
    CHECK(changed.isEmpty());
    CHECK(focused.isEmpty());
}

namespace {

/// Two outputs, on a host that opens what they go to, as the app runs.
struct OutputsFixture {
    seventhslide::test::QtBootstrap qt_;
    SessionFacade facade;
    Remote bridge{facade};
    seventhslide::render::OutputWindowHost host;

    OutputsFixture()
    {
        facade.set_outputs({make_output("Main"), make_output("Lobby")});
        facade.set_output_host(&host);
        facade.set_audience_outputs_enabled(true);
    }

    /// The destinations section's entry of output ``id``.
    [[nodiscard]] nlohmann::json output(const std::string& id)
    {
        const auto body = bridge.section(Section::Destinations);
        for (const auto& row : body["outputs"]) {
            if (row["id"] == id) {
                return row;
            }
        }
        FAIL("no output " << id);
        return {};
    }
    /// What it says of destination ``id``.
    [[nodiscard]] nlohmann::json destination(const std::string& id)
    {
        const auto body = bridge.section(Section::Destinations);
        for (const auto& row : body["outputs"]) {
            for (const auto& dest : row["destinations"]) {
                if (dest["id"] == id) {
                    return dest;
                }
            }
        }
        FAIL("no destination " << id);
        return {};
    }
    [[nodiscard]] std::string state(const std::string& id) { return destination(id)["state"]; }
    /// ``command`` is run, and taken.
    void run(Command command, const nlohmann::json& args)
    {
        const auto result = bridge.invoke(command, args);
        INFO(result.error);
        REQUIRE(result.ok);
    }
    /// Why ``command`` is refused.
    [[nodiscard]] QString why(Command command, const nlohmann::json& args)
    {
        const auto result = bridge.invoke(command, args);
        CHECK_FALSE(result.ok);
        return QString::fromStdString(result.error);
    }
};

}  // namespace

TEST_CASE("Bridge: destinations are switched, held by Live and closed as on the console",
          "[app][remote][bridge][destinations]")
{
    OutputsFixture fx;
    const QString out = QStringLiteral("out-Main");
    const std::string id = seventhslide::test::open_on_first_display(fx.host, out).toStdString();
    const auto shown = fx.destination(id);
    CHECK(shown["type"] == "display");
    CHECK(shown["on"] == true);
    CHECK(shown["ignoreLive"] == false);
    CHECK(shown["target"].is_string());
    CHECK(shown["state"] == "sending");
    CHECK(shown["problem"] == nullptr);
    CHECK(fx.bridge.section(Section::Destinations)["live"] == true);

    // On already, it is let be: started anew, a stream or a card would break.
    {
        const QSignalSpy edited(&fx.host,
                                &seventhslide::render::OutputWindowHost::destinationsEdited);
        fx.run(Command::DestinationSetOn, {{"destination", id}, {"on", true}});
        CHECK(edited.isEmpty());
    }

    // Live off holds it, and on opens it.
    fx.run(Command::ShowSetLive, {{"on", false}});
    CHECK(fx.bridge.section(Section::Destinations)["live"] == false);
    CHECK(fx.state(id) == "held");
    CHECK_FALSE(fx.host.is_open(out));
    fx.run(Command::ShowSetLive, {{"on", true}});
    CHECK(fx.state(id) == "sending");
    CHECK(fx.host.is_open(out));

    // Closed at the computer, on opens it again.
    QTest::keyClick(fx.host.window(out), Qt::Key_Escape);
    CHECK(fx.state(id) == "closed");
    fx.run(Command::DestinationSetOn, {{"destination", id}, {"on", true}});
    CHECK(fx.state(id) == "sending");

    fx.run(Command::DestinationSetOn, {{"destination", id}, {"on", false}});
    CHECK(fx.state(id) == "off");
    CHECK_FALSE(fx.host.is_open(out));
}

TEST_CASE("Bridge: an output switched off stays in destinations, and holds its own",
          "[app][remote][bridge][destinations]")
{
    OutputsFixture fx;
    const std::string id =
        fx.host.add_destination(QStringLiteral("out-Lobby"), QStringLiteral("window")).toStdString();
    fx.run(Command::DestinationSetOn, {{"destination", id}, {"on", true}});
    CHECK(fx.state(id) == "sending");
    // A window on the desktop is sent nowhere else.
    CHECK(fx.destination(id)["target"] == nullptr);

    fx.run(Command::OutputSetOn, {{"output", "out-Lobby"}, {"on", false}});
    CHECK(fx.output("out-Lobby")["on"] == false);
    CHECK(fx.output("out-Lobby")["destinations"].size() == 1);
    CHECK(fx.state(id) == "held");
    CHECK(fx.bridge.section(Section::Outputs)["list"].size() == 1);

    CHECK_FALSE(fx.why(Command::OutputSetOn, {{"output", "out-Main"}, {"on", false}}).isEmpty());
    CHECK(fx.output("out-Main")["on"] == true);

    fx.run(Command::OutputSetOn, {{"output", "out-Lobby"}, {"on", true}});
    CHECK(fx.state(id) == "sending");
    CHECK(fx.bridge.section(Section::Outputs)["list"].size() == 2);
}

TEST_CASE("Bridge: a destination whose screen is away is missing, and one that did not start is stopped",
          "[app][remote][bridge][destinations]")
{
    OutputsFixture fx;
    // As loaded from the last run: on, and not opened yet.
    fx.host.replace_destinations(nlohmann::json::array(
        {{{"id", "away"}, {"output", "out-Main"}, {"type", "display"}, {"key", "serial:nope"},
          {"label", "HDMI-1"}, {"bounds", "0,0,1920,1080"}, {"enabled", true}},
         {{"id", "desk"}, {"output", "out-Lobby"}, {"type", "window"},
          {"bounds", "100,120,640,360"}, {"enabled", true}}}));
    CHECK(fx.state("away") == "missing");
    CHECK(fx.state("desk") == "stopped");
    // Missing says more than held: it will not send when Live is on either.
    fx.run(Command::ShowSetLive, {{"on", false}});
    CHECK(fx.state("away") == "missing");
    CHECK(fx.state("desk") == "held");
    fx.host.set_live(true);

    // It is on already, and is not sent to another screen for being asked.
    fx.run(Command::DestinationSetOn, {{"destination", "away"}, {"on", true}});
    CHECK(fx.state("away") == "missing");
    CHECK_FALSE(fx.host.is_open(QStringLiteral("out-Main")));
    fx.run(Command::DestinationSetOn, {{"destination", "desk"}, {"on", true}});
    CHECK(fx.state("desk") == "sending");
}

TEST_CASE("Bridge: an output or a destination that is not there is refused",
          "[app][remote][bridge][destinations]")
{
    namespace refusal = seventhslide::app::refusal;
    OutputsFixture fx;
    CHECK(fx.why(Command::OutputSetOn, {{"output", "gone"}, {"on", true}}) == refusal::output_gone());
    CHECK(fx.why(Command::DestinationSetOn, {{"destination", "gone"}, {"on", true}})
          == refusal::destination_gone());
    // One that cannot start says why, and is off. (No sound device is chosen.)
    const std::string sound =
        fx.host.add_destination(QStringLiteral("out-Main"), QStringLiteral("audio")).toStdString();
    CHECK(fx.why(Command::DestinationSetOn, {{"destination", sound}, {"on", true}})
          == QStringLiteral("Choose the sound device it plays on first."));
    CHECK(fx.state(sound) == "off");
    CHECK(fx.destination(sound)["target"] == nullptr);

    fx.facade.set_output_host(nullptr);
    CHECK(fx.why(Command::DestinationSetOn, {{"destination", "gone"}, {"on", true}})
          == refusal::outputs_not_running());
    CHECK(fx.why(Command::ShowSetLive, {{"on", true}}) == refusal::outputs_not_running());
    CHECK(fx.bridge.section(Section::Destinations)["live"] == false);
}

TEST_CASE("Bridge: a refused command answers with a message", "[app][remote][bridge]")
{
    // The protocol layer validates argument *types*, but only the session knows
    // whether a line exists. A refusal must carry text the remote can show.
    LiveFixture fx;

    nlohmann::json args;
    args["line"] = 99999;
    const auto refused = fx.bridge.invoke(Command::SlideGoTo, args);
    REQUIRE_FALSE(refused.ok);
    REQUIRE_FALSE(refused.error.empty());

    args["line"] = 1;
    const auto accepted = fx.bridge.invoke(Command::SlideGoTo, args);
    REQUIRE(accepted.ok);
    REQUIRE(fx.bridge.program()["line"] == 1);
}

TEST_CASE("Bridge: either end of the deck is a silent no-op", "[app][remote][bridge]")
{
    // Explicitly not an error: the operator console stays quiet at the end of a
    // song, and the remote must not start toasting where the console does not.
    LiveFixture fx;

    REQUIRE(fx.bridge.invoke(Command::SlidePrevious, nlohmann::json::object()).ok);
    for (int i = 0; i < 200; ++i) {
        REQUIRE(fx.bridge.invoke(Command::SlideNext, nlohmann::json::object()).ok);
    }
    REQUIRE(fx.bridge.invoke(Command::SlideNext, nlohmann::json::object()).ok);
    REQUIRE(fx.bridge.invoke(Command::SlidePrevious, nlohmann::json::object()).ok);
}

// --- show text -------------------------------------------------------------

namespace {

nlohmann::json slide_words(const char* text, const char* label)
{
    return {{"text", text}, {"label", label}};
}

/// ``name``, showing one line to a slide.
OutputConfig one_line_output(std::string name)
{
    OutputConfig oc = make_output(std::move(name));
    seventhslide::test::set_look(oc, {{"follow_lines", 1}});
    return oc;
}

}  // namespace

TEST_CASE("Bridge: the show text is the slide on now and the one after it",
          "[app][remote][bridge][show-text]")
{
    LiveFixture fx;
    const auto first = slide_words("Praise to the Lord\nThe Almighty", "v1");
    const auto second = slide_words("O my soul praise Him\nFor He is thy health", "v2");

    CHECK(fx.bridge.program()["slideText"] == first);
    CHECK(fx.bridge.program()["nextSlideText"] == second);
    // Another line of the same slide is the same words.
    REQUIRE(fx.bridge.invoke(Command::SlideGoTo, {{"line", 1}}).ok);
    CHECK(fx.bridge.program()["slideText"] == first);
    CHECK(fx.bridge.program()["nextSlideText"] == second);
    // The last slide has none after it.
    REQUIRE(fx.bridge.invoke(Command::SlideNext, nlohmann::json::object()).ok);
    CHECK(fx.bridge.program()["slideText"] == second);
    CHECK(fx.bridge.program()["nextSlideText"] == nullptr);
    // It says what the slide holds, blank or not: the mask is the stacks' and
    // the outputs' to say.
    REQUIRE(fx.bridge.invoke(Command::ShowBlank, {{"on", true}}).ok);
    CHECK(fx.bridge.program()["slideText"] == second);
}

TEST_CASE("Bridge: the show text is as the primary output divides it",
          "[app][remote][bridge][show-text]")
{
    LiveFixture fx;
    fx.facade.set_outputs({make_output("Main"), one_line_output("Stage")});
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(fx.bridge.section(Section::ProgramLines)["slides"]["out-Stage"]
            == nlohmann::json::array({0, 1, 2, 3}));
    REQUIRE(fx.bridge.invoke(Command::SlideGoTo, {{"line", 1}}).ok);
    CHECK(fx.bridge.program()["slideText"]
          == slide_words("Praise to the Lord\nThe Almighty", "v1"));

    // The same line, with the other output first.
    fx.facade.set_outputs({one_line_output("Stage"), make_output("Main")});
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(fx.bridge.section(Section::Outputs)["primary"] == "out-Stage");
    REQUIRE(fx.bridge.invoke(Command::SlideGoTo, {{"line", 1}}).ok);
    CHECK(fx.bridge.program()["slideText"] == slide_words("The Almighty", "v1"));
    CHECK(fx.bridge.program()["nextSlideText"] == slide_words("O my soul praise Him", "v2"));
}

TEST_CASE("Bridge: content with no words on the primary output has no show text",
          "[app][remote][bridge][show-text]")
{
    LiveFixture fx;
    const auto no_words = [&fx](const char* what) {
        INFO(what);
        const auto program = fx.bridge.program();
        CHECK(program["content"] != nullptr);
        CHECK(program["slideText"] == nullptr);
        CHECK(program["nextSlideText"] == nullptr);
    };
    auto& live = *fx.facade.library_show().live();
    REQUIRE(live.playVideo(QStringLiteral("clip.mp4")));
    no_words("a video");
    REQUIRE(live.playAudio(QStringLiteral("hymn.mp3")));
    no_words("audio");
    REQUIRE(live.playImage(QStringLiteral("sunrise.png")));
    no_words("an image");

    // A gallery's lines are its slides' numbers.
    const auto text_box = [](const char* text) {
        seventhslide::freeform::Object box;
        box.type = seventhslide::freeform::ObjectType::Text;
        box.w = 400;
        box.h = 100;
        box.text = text;
        return box;
    };
    auto doc = seventhslide::freeform::make_document("Notices", {"out-Main"});
    doc.decks[0].slides[0].objects = {text_box("Potluck")};
    seventhslide::session::LiveFreeformContent notices;
    notices.name = "Notices";
    notices.document = doc;
    fx.facade.library_show().session().play_freeform(std::move(notices));
    REQUIRE(fx.bridge.program()["gallery"] == true);
    no_words("a gallery");

    // A primary output whose theme hides Bible text shows none of a passage
    // another output shows.
    const auto bible_output = [](std::string name, bool shown) {
        OutputConfig oc = make_output(std::move(name));
        seventhslide::test::set_look(oc, {{"show_bible_text", shown}});
        return oc;
    };
    seventhslide::model::BiblePassage passage;
    passage.book = "John";
    passage.chapter = 3;
    passage.verses = {{16, "For God so loved the world"}};
    fx.facade.set_outputs({bible_output("Main", false), bible_output("Stage", true)});
    fx.facade.library_show().session().play_bible(passage);
    REQUIRE(fx.bridge.program()["lineCount"] == 1);
    no_words("a passage the primary output hides");

    fx.facade.set_outputs({bible_output("Stage", true), bible_output("Main", false)});
    fx.facade.library_show().session().play_bible(passage);
    CHECK(fx.bridge.program()["slideText"] == slide_words("For God so loved the world", "3:16"));
}

// --- library paging ------------------------------------------------------

TEST_CASE("Bridge: library_page lists and filters songs", "[app][remote][bridge]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    Remote bridge{facade};

    Song a;
    a.title = "Amazing Grace";
    a.lyrics = "[V1]\nOne\nTwo";
    a.verse_order = "v1";
    a.authors = {"Newton", "Excell"};
    const auto amazing_id = facade.song_repo()->insert(a);
    REQUIRE(amazing_id > 0);

    Song b;
    b.title = "Be Thou My Vision";
    b.lyrics = "[V1]\nThree\nFour";
    b.verse_order = "v1";
    REQUIRE(facade.song_repo()->insert(b) > 0);
    facade.refresh_library();

    seventhslide::remote::LibraryQuery q;
    q.kind = "songs";
    const nlohmann::json all = bridge.library_page(q);
    REQUIRE(all.is_object());
    REQUIRE(all["rows"].is_array());
    REQUIRE(all["rows"].size() == 2);

    // Authors are pre-joined for the client rather than sent as an array.
    const auto amazing =
        std::find_if(all["rows"].begin(), all["rows"].end(), [](const nlohmann::json& r) {
            return r["title"] == "Amazing Grace";
        });
    REQUIRE(amazing != all["rows"].end());
    REQUIRE((*amazing)["authors"] == "Newton, Excell");
    CHECK((*amazing)["type"] == "item");
    // Named by the uid the library holds for it.
    CHECK((*amazing)["id"] == record_uid(facade, "songs", amazing_id));

    // Search is case-insensitive substring, so a phone keyboard's lowercase
    // works without the operator thinking about it.
    q.query = "amazing";
    REQUIRE(bridge.library_page(q)["rows"].size() == 1);
    q.query = "AMAZING";
    REQUIRE(bridge.library_page(q)["rows"].size() == 1);
    q.query = "grace";
    REQUIRE(bridge.library_page(q)["rows"].size() == 1);
    q.query = "no such song";
    REQUIRE(bridge.library_page(q)["rows"].empty());

    // As the console searches: more than one word, the authors, and the
    // lyrics, which name the line that matched.
    q.query = "thou my";
    REQUIRE(bridge.library_page(q)["rows"].size() == 1);
    q.query = "excell";
    REQUIRE(bridge.library_page(q)["rows"].size() == 1);
    q.query = "three";
    const nlohmann::json by_lyrics = bridge.library_page(q)["rows"];
    REQUIRE(by_lyrics.size() == 1);
    CHECK(by_lyrics[0]["title"] == "Be Thou My Vision");
    CHECK(by_lyrics[0]["matchedLine"] == "Three");
    q.query = "amazing";
    CHECK(bridge.library_page(q)["rows"][0]["matchedLine"] == nullptr);
}

TEST_CASE("Bridge: a library page is the window of the whole list", "[app][remote][bridge]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    Remote bridge{facade};
    for (const char* title : {"Abide", "Be Still", "Come Thou", "Doxology", "Every Praise"}) {
        Song song;
        song.title = title;
        song.lyrics = "[V1]\nOne";
        song.verse_order = "v1";
        REQUIRE(facade.song_repo()->insert(song) > 0);
    }
    facade.refresh_library();

    seventhslide::remote::LibraryQuery q;
    q.kind = "songs";
    q.limit = 100;
    const nlohmann::json all = bridge.library_page(q);
    REQUIRE(all["rows"].size() == 5);
    REQUIRE(all["total"] == 5);
    for (const int offset : {0, 2, 4, 5, 9}) {
        INFO("offset " << offset);
        q.offset = offset;
        q.limit = 2;
        const nlohmann::json page = bridge.library_page(q);
        CHECK(page["total"] == 5);
        CHECK(page["offset"] == offset);
        nlohmann::json want = nlohmann::json::array();
        for (int i = offset; i < 5 && i < offset + 2; ++i) {
            want.push_back(all["rows"][static_cast<std::size_t>(i)]);
        }
        CHECK(page["rows"] == want);
    }
}

TEST_CASE("Bridge: library_page lists only the Bibles switched on", "[app][remote][bridge]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    Remote bridge{facade};
    const auto kjv = facade.bible_repo()->import_bible("King James", "", {});
    const auto web = facade.bible_repo()->import_bible("World English", "", {});
    REQUIRE(facade.bibles()->setBibleEnabled(web, false).isEmpty());

    seventhslide::remote::LibraryQuery q;
    q.kind = "bibles";
    const nlohmann::json page = bridge.library_page(q);
    REQUIRE(page["rows"].size() == 1);
    CHECK(page["rows"][0]["id"] == record_uid(facade, "bibles", kjv));
}

TEST_CASE("Bridge: library_page has no page of a list there is not", "[app][remote][bridge]")
{
    // Not an empty one: a list a client misnames must not read as a list with
    // nothing in it.
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const SessionRemoteBridge bridge{facade};

    seventhslide::remote::LibraryQuery q;
    q.kind = "not-a-kind";
    CHECK_FALSE(bridge.library_page(q));
    q.kind = "songs";
    CHECK(bridge.library_page(q));
}

// --- service list --------------------------------------------------------

namespace {

/// The library's services under ``tag`` that ``query`` finds, as listed.
nlohmann::json services(const Remote& bridge, std::string tag = {}, std::string query = {})
{
    seventhslide::remote::LibraryQuery q;
    q.kind = "services";
    q.tag = std::move(tag);
    q.query = std::move(query);
    return bridge.library_page(q)["rows"];
}

/// The tags in use that ``query`` finds.
nlohmann::json service_tags(const Remote& bridge, std::string query = {})
{
    seventhslide::remote::LibraryQuery q;
    q.kind = "service-tags";
    q.query = std::move(query);
    return bridge.library_page(q)["rows"];
}

std::vector<std::string> names_of(const nlohmann::json& rows)
{
    std::vector<std::string> out;
    for (const auto& row : rows) {
        out.push_back(row["name"].get<std::string>());
    }
    return out;
}

}  // namespace

TEST_CASE("Bridge: the library lists services and their tags, and narrows to a tag",
          "[app][remote][bridge]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    Remote bridge{facade};

    auto* library = facade.library();
    const qint64 easter = library->createService(QStringLiteral("Easter"));
    const qint64 vespers = library->createService(QStringLiteral("Vespers"));
    REQUIRE(library->updateService(easter, {{QStringLiteral("at"), QStringLiteral("2026-04-05T11:00:00")}}).isEmpty());
    REQUIRE(library->updateService(vespers, {{QStringLiteral("at"), QStringLiteral("2026-03-07T17:30:00")}}).isEmpty());
    REQUIRE(library->updateService(easter, {{QStringLiteral("tags"), QStringList{QStringLiteral("Spring"), QStringLiteral("Holidays")}}})
                .isEmpty());
    REQUIRE(library->updateService(vespers, {{QStringLiteral("tags"), QStringList{QStringLiteral("Youth")}}}).isEmpty());
    REQUIRE(facade.library_show().rundown()->serviceId() == vespers);

    // Every tag in use, by name; every service, newest first.
    const nlohmann::json tags = service_tags(bridge);
    REQUIRE(tags.size() == 3);
    CHECK(tags[0]["name"] == "Holidays");
    CHECK(tags[2] == nlohmann::json{{"type", "item"}, {"name", "Youth"}, {"count", 1}});
    const nlohmann::json all = services(bridge);
    CHECK(names_of(all) == std::vector<std::string>{"Easter", "Vespers"});
    CHECK(all[0]["open"] == false);
    CHECK(all[1]["open"] == true);
    CHECK(all[0]["tags"] == nlohmann::json::array({"Spring", "Holidays"}));

    // Inside a tag (any case): its services.
    CHECK(names_of(services(bridge, "spring")) == std::vector<std::string>{"Easter"});
}

TEST_CASE("Bridge: a search of the services finds them by name or tag, inside the tag listed",
          "[app][remote][bridge]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    Remote bridge{facade};

    auto* library = facade.library();
    const qint64 easter = library->createService(QStringLiteral("Easter"));
    REQUIRE(library->createService(QStringLiteral("Christmas")) > 0);
    REQUIRE(library->updateService(easter, {{QStringLiteral("tags"), QStringList{QStringLiteral("Spring")}}}).isEmpty());

    CHECK(names_of(services(bridge, "", "easter")) == std::vector<std::string>{"Easter"});
    CHECK(service_tags(bridge, "easter").empty());

    // A tag's name finds the tag and the services that carry it.
    CHECK(names_of(services(bridge, "", "Spr")) == std::vector<std::string>{"Easter"});
    CHECK(names_of(service_tags(bridge, "Spr")) == std::vector<std::string>{"Spring"});

    // Under a tag, only what carries it is searched.
    CHECK(names_of(services(bridge, "Spring", "east")) == std::vector<std::string>{"Easter"});
    CHECK(services(bridge, "Other", "Spr").empty());
    CHECK(services(bridge, "Spring", "christmas").empty());

    CHECK(services(bridge, "", "zzzz").empty());
    CHECK(service_tags(bridge, "zzzz").empty());
}

// --- thumbnails ----------------------------------------------------------

TEST_CASE("Bridge: an unknown thumb kind is not found", "[app][remote][bridge]")
{
    // serve_thumb turns !ok into a 404, so this is the path that keeps a bad
    // request from becoming a broken image.
    LiveFixture fx;

    seventhslide::remote::ThumbRequest r;
    r.kind = "no-such-kind";
    REQUIRE_FALSE(fx.bridge.thumb(r).encode);
}

TEST_CASE("Bridge: two remotes keep their own stack tabs", "[app][remote][bridge][stacks]")
{
    seventhslide::test::QtBootstrap qt;
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    facade.set_outputs({make_output("Main")});
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lobby"), QStringLiteral("info")).isEmpty());
    const auto lobby = facade.library_show().stacks()->stacks().back().toMap().value(QStringLiteral("id")).toString();
    const auto main = facade.library_show().session().focused_stack_id();
    facade.library_show().live()->play_song(demo_song());  // on main
    facade.library_show().stacks()->armSendTo(lobby);
    Song notice = demo_song();
    notice.title = "Notice";
    facade.library_show().live()->play_song(notice);  // on the lobby, which the console now shows

    Remote phone{facade};
    Remote tablet{facade};
    REQUIRE(phone.tab() == lobby.toStdString());
    REQUIRE(tablet.tab() == lobby.toStdString());

    // The phone picks main; the tablet stays where it was.
    REQUIRE(phone.invoke(Command::TabSelect, {{"stack", main}}).ok);
    CHECK(phone.tab() == main);
    CHECK(tablet.tab() == lobby.toStdString());
    CHECK(phone.program()["title"] == "Test Song");
    CHECK(tablet.program()["title"] == "Notice");

    // Each one's Next moves its own tab's stack.
    const auto cursor_on = [&](const std::string& stack) {
        return facade.library_show().session().runtime({stack})->player().line_cursor();
    };
    REQUIRE(cursor_on(main) == 0);
    REQUIRE(cursor_on(lobby.toStdString()) == 0);
    REQUIRE(phone.invoke(Command::SlideNext, nlohmann::json::object()).ok);
    const int main_after = cursor_on(main);
    CHECK(main_after > 0);
    CHECK(cursor_on(lobby.toStdString()) == 0);
    REQUIRE(tablet.invoke(Command::SlideNext, nlohmann::json::object()).ok);
    CHECK(cursor_on(lobby.toStdString()) > 0);
    CHECK(cursor_on(main) == main_after);
    CHECK(facade.library_show().session().focused_stack_id() == lobby.toStdString());
}

TEST_CASE("Bridge: a preview thumb renders PNG at the output's aspect", "[app][remote][bridge]")
{
    // PNG rather than JPEG for rendered slides, so lyric text stays crisp on a
    // phone; the height follows the output canvas rather than an assumed 16:9.
    LiveFixture fx;

    seventhslide::remote::ThumbRequest r;
    r.kind = "output";
    r.name = "out-Main";
    r.width = 320;
    r.slide_index = -1;

    const auto pending = fx.bridge.thumb(r);
    REQUIRE(pending.encode);
    const auto result = pending.encode();
    REQUIRE(result.ok);
    REQUIRE(result.mime == "image/png");
    REQUIRE_FALSE(result.bytes.empty());
    // PNG magic, so a silently-JPEG-encoded slide would fail here.
    REQUIRE(result.bytes.compare(1, 3, "PNG") == 0);
    // The output (named by id) was found: the picture is its 16:9 canvas.
    const QImage image = QImage::fromData(
        reinterpret_cast<const uchar*>(result.bytes.data()), static_cast<int>(result.bytes.size()));
    CHECK(image.size() == QSize(320, 180));
}

// The remote's Freeform slide grid asks for "slide N" of a deck. Its URL
// names the deck (stack) and its build, so the picture changes exactly when
// the slides do; before, it named neither and the server kept serving the
// first deck's slides for every later one.
TEST_CASE("Bridge: the lines section names the deck its rows are and its build",
          "[app][remote][bridge]")
{
    LiveFixture fx;
    const auto first = fx.bridge.section(Section::ProgramLines);
    REQUIRE(first["build"].is_number_integer());
    CHECK(first["stack"] == fx.facade.library_show().session().focused_stack_id());

    Song other = demo_song();
    other.title = "Another";
    other.lyrics = "[V1]\nSomething else\n\n[V2]\nAltogether";
    fx.facade.library_show().live()->play_song(other);
    const auto second = fx.bridge.section(Section::ProgramLines);
    CHECK(second["build"] != first["build"]);
}

TEST_CASE("Bridge: a slide thumb is of the stack it names", "[app][remote][bridge][stacks]")
{
    seventhslide::test::QtBootstrap qt;
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    facade.set_outputs({make_output("Main")});
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lobby"), QStringLiteral("info")).isEmpty());
    const auto lobby = facade.library_show().stacks()->stacks().back().toMap().value(QStringLiteral("id")).toString();
    const auto main = facade.library_show().session().focused_stack_id();

    facade.library_show().live()->play_song(demo_song());  // on main
    facade.library_show().stacks()->armSendTo(lobby);
    Song notice = demo_song();
    notice.title = "Notice";
    notice.lyrics = "[V1]\nCoffee after the service\n\n[V2]\nIn the hall";
    facade.library_show().live()->play_song(notice);  // on the lobby
    REQUIRE(facade.library_show().session().focused_stack_id() == lobby.toStdString());
    Remote bridge{facade};

    const auto slide_of = [&](const std::string& stack) {
        seventhslide::remote::ThumbRequest r;
        r.kind = "output";
        r.name = "out-Main";
        r.width = 320;
        r.slide_index = 0;
        r.stack = stack;
        const auto pending = bridge.thumb(r);
        REQUIRE(pending.encode);
        const auto result = pending.encode();
        REQUIRE(result.ok);
        return result.bytes;
    };
    const auto console = slide_of({});
    CHECK(slide_of(lobby.toStdString()) == console);
    CHECK(slide_of(main) != console);
    // A stack that does not exist is the console's, as one not named is.
    CHECK(slide_of("no-such-stack") == console);
}

TEST_CASE("Bridge: a preview thumb for an unknown output still answers", "[app][remote][bridge]")
{
    // An output id the session does not have falls back to a 16:9 guess
    // rather than dividing by a zero canvas width.
    LiveFixture fx;

    seventhslide::remote::ThumbRequest r;
    r.kind = "output";
    r.name = "Nonexistent";
    r.width = 160;

    const auto pending = fx.bridge.thumb(r);
    const auto result = pending.encode ? pending.encode() : seventhslide::remote::ThumbResult{};
    // Either a rendered fallback or a clean miss - never a crash or a
    // half-written buffer.
    REQUIRE((result.ok || result.bytes.empty()));
}

TEST_CASE("Bridge: a thumb encodes the same off the GUI thread", "[app][remote][bridge]")
{
    // The server runs the encode on a worker, which paints the thumbnail too.
    // It must read only what was prepared on the GUI thread, never the session.
    LiveFixture fx;
    seventhslide::remote::ThumbRequest r;
    r.kind = "output";
    r.name = "out-Main";
    r.width = 320;
    const auto pending = fx.bridge.thumb(r);
    REQUIRE(pending.encode);
    const auto here = pending.encode();
    const auto there = std::async(std::launch::async, pending.encode).get();
    REQUIRE(there.ok);
    CHECK(there.mime == here.mime);
    CHECK(there.bytes == here.bytes);
}

TEST_CASE("Bridge: a media thumb is decoded on the worker", "[app][remote][bridge]")
{
    // A phone scrolling the image library asks for a tile per image. The
    // decode, and the thumbnail write on a miss, belong to the encode, not
    // to the GUI thread that took the request.
    LiveFixture fx;
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto root = std::filesystem::path(dir.path().toStdString());
    std::filesystem::create_directories(root / "images");
    QImage red(640, 480, QImage::Format_RGB32);
    red.fill(Qt::red);
    REQUIRE(red.save(QString::fromStdString((root / "images" / "red.png").string())));
    fx.facade.set_media_root(root);

    seventhslide::remote::ThumbRequest r;
    r.kind = "media";
    r.sub = "images";
    r.name = "red.png";
    r.width = 160;
    const auto pending = fx.bridge.thumb(r);
    REQUIRE(pending.encode);
    const auto thumbs = seventhslide::app::media_thumbs_dir(root);
    CHECK_FALSE(std::filesystem::exists(thumbs));  // nothing read yet
    const auto result = std::async(std::launch::async, pending.encode).get();
    REQUIRE(result.ok);
    CHECK(result.mime == "image/jpeg");
    CHECK(std::filesystem::exists(thumbs));
}

TEST_CASE("Bridge: a stale Freeform tile is painted and stored on the worker",
          "[app][remote][bridge]")
{
    seventhslide::test::QtBootstrap qt;
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const auto root = std::filesystem::path(dir.path().toStdString());
    SessionFacade facade;
    REQUIRE(facade.open_database(root / "library.db"));
    Remote bridge{facade};

    auto doc = seventhslide::freeform::make_document(
        "Tile", {facade.library_show().session().primary_output()->id});
    seventhslide::freeform::Object box;
    box.type = seventhslide::freeform::ObjectType::Text;
    box.w = 800;
    box.h = 200;
    box.text = "Hello";
    doc.decks[0].slides[0].objects.push_back(box);
    seventhslide::model::FreeformItem item;
    item.name = "Tile";
    item.document = doc.to_json();
    const auto id = facade.freeform_repo()->create_item(item);  // no tile on disk yet

    seventhslide::remote::ThumbRequest r;
    r.kind = "freeform";
    r.name = record_uid(facade, "freeform_items", id);
    r.width = 320;
    const auto pending = bridge.thumb(r);
    REQUIRE(pending.encode);
    const auto tile = seventhslide::app::freeform_thumb_path(facade.media_root(), id,
                                                              seventhslide::app::k_media_thumb_tier_lg);
    CHECK_FALSE(std::filesystem::exists(tile));  // not painted yet
    const auto result = std::async(std::launch::async, pending.encode).get();
    REQUIRE(result.ok);
    CHECK(result.mime == "image/png");
    CHECK(std::filesystem::exists(tile));
}

TEST_CASE("Bridge: every command answers arguments that name nothing", "[app][remote][bridge]")
{
    // Each command, with ids, names and indexes that match nothing.
    namespace protocol = seventhslide::remote::protocol;
    LiveFixture fx;
    const std::string live = fx.bridge.tab();
    // On a stack there is, then one there is not: a stack that has gone is
    // what every command that names one says.
    for (const std::string& stack : {live, std::string("no-such-thing")}) {
        for (const auto& spec : protocol::command_table()) {
            nlohmann::json args = nlohmann::json::object();
            for (const auto& arg : spec.args) {
                const std::string key(arg.key);
                switch (arg.type) {
                case protocol::ArgType::Int:
                    args[key] = 987654;
                    break;
                case protocol::ArgType::Number:
                    args[key] = 0.0;
                    break;
                case protocol::ArgType::Bool:
                    args[key] = false;
                    break;
                case protocol::ArgType::String:
                    args[key] = arg.values.empty() ? "no-such-thing" : arg.values.front();
                    break;
                case protocol::ArgType::StringArray:
                case protocol::ArgType::ObjectArray:
                    args[key] = nlohmann::json::array();
                    break;
                }
            }
            const bool names_a_stack = args.contains("stack");
            if (names_a_stack) {
                args["stack"] = stack;
            }
            INFO("command " << spec.name << " on " << stack);
            const auto result = fx.bridge.invoke(spec.command, args);
            REQUIRE((result.ok || !result.error.empty()));
            CHECK(result.error != seventhslide::app::refusal::unknown_command().toStdString());
            if (names_a_stack && stack != live) {
                CHECK_FALSE(result.ok);
                CHECK(result.error == seventhslide::app::refusal::stack_gone().toStdString());
            }
        }
    }
}

TEST_CASE("Bridge: the glyph sprite holds every glyph, painted by the page",
          "[app][remote][bridge]")
{
    LiveFixture fx;
    SessionRemoteBridge bridge(fx.facade);
    const std::string sprite = bridge.glyph_sprite();
    REQUIRE(sprite.starts_with("<svg"));
    for (const auto& glyph : seventhslide::app::glyphs::all()) {
        INFO(glyph.name);
        const std::string symbol = "<symbol id=\"ic-" + std::string(glyph.name) + "\"";
        CHECK(sprite.find(symbol) != std::string::npos);
    }
    // In the page's colour and stroke width, never a fixed one.
    CHECK(sprite.find("{ink}") == std::string::npos);
    CHECK(sprite.find("stroke-width:2.5") == std::string::npos);
    CHECK(sprite.find("currentColor") != std::string::npos);
}

// --- commands for other clients -------------------------------------------
//
// The bundled client plays; it opens no service and edits none. These
// commands stay in the protocol for other clients (a Stream Deck, a script),
// so each is held to what it does here (tests/remote_web/commands.mjs fails
// for a command with neither a client caller nor a test).

namespace {

/// The sample library open on disk, with an output, and a remote on it.
struct SampleFixture {
    seventhslide::test::QtBootstrap qt_;
    seventhslide::test::TempDir dir;
    SessionFacade facade;
    seventhslide::test::SampleLibrary lib;
    Remote bridge{facade};

    SampleFixture()
    {
        REQUIRE(facade.open_database(dir.path / "library.db"));
        lib = seventhslide::test::fill_sample_library(facade);
        facade.set_outputs({make_output("Main")});
    }

    [[nodiscard]] nlohmann::json items() { return bridge.section(Section::Rundown)["items"]; }

    [[nodiscard]] std::vector<std::string> titles()
    {
        std::vector<std::string> out;
        for (const auto& item : items()) {
            out.push_back(item["title"].get<std::string>());
        }
        return out;
    }

    /// The uid the rundown's item ``title`` has on the wire.
    [[nodiscard]] std::string item_id(std::string_view title)
    {
        for (const auto& item : items()) {
            if (item["title"] == title) {
                return item["id"].get<std::string>();
            }
        }
        FAIL("no rundown item " << title);
        return {};
    }

    /// Something is live or cued on a stack.
    [[nodiscard]] bool holds_anything()
    {
        const auto stacks = bridge.section(Section::Stacks);
        return std::ranges::any_of(stacks["list"], [](const nlohmann::json& stack) {
            return stack["live"] == true || stack["cued"] == true;
        });
    }

    /// A new stack called ``name``; its id.
    [[nodiscard]] std::string add_stack(const char* name)
    {
        REQUIRE(facade.library_show().stacks()->addStack(QString::fromUtf8(name)).isEmpty());
        const QVariantMap made = facade.library_show().stacks()->stacks().back().toMap();
        return made.value(QStringLiteral("id")).toString().toStdString();
    }

    [[nodiscard]] bool run(Command command, const nlohmann::json& args = nlohmann::json::object())
    {
        const auto result = bridge.invoke(command, args);
        INFO(result.error);
        return result.ok;
    }
};

/// The row of ``rows`` whose ``key`` is ``value``; fails the test when none is.
nlohmann::json row_where(const nlohmann::json& rows, const char* key, std::string_view value)
{
    for (const auto& row : rows) {
        if (row.contains(key) && row[key] == std::string(value)) {
            return row;
        }
    }
    FAIL("no row with " << key << " " << value);
    return {};
}

}  // namespace

TEST_CASE("Bridge: service.open opens a service, and refuses one there is not",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    REQUIRE(fx.run(Command::ServiceOpen,
                   {{"service", record_uid(fx.facade, "services", fx.lib.other_service)}}));
    CHECK(fx.bridge.section(Section::Rundown)["service"]["name"] == "Good Friday");
    CHECK(fx.items().empty());
    CHECK_FALSE(fx.run(Command::ServiceOpen, {{"service", k_unknown_uid}}));
    CHECK(fx.facade.library_show().rundown()->serviceId() == fx.lib.other_service);
}

TEST_CASE("Bridge: service.close leaves no service open, and refuses when none is",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    const auto services_before = fx.facade.library()->services()->rowCount();
    REQUIRE(fx.facade.library_show().rundown()->serviceId() >= 0);
    REQUIRE_FALSE(fx.items().empty());
    // Its first item live.
    const auto first = fx.items()[0]["id"].get<std::string>();
    REQUIRE(fx.run(Command::RundownPlay, {{"item", first}}));
    REQUIRE(fx.bridge.program()["item"] == first);
    REQUIRE(fx.holds_anything());

    REQUIRE(fx.run(Command::ServiceClose, {}));
    CHECK(fx.bridge.section(Section::Rundown)
          == nlohmann::json{{"service", nullptr}, {"items", nlohmann::json::array()}});
    CHECK(fx.bridge.program()["item"] == nullptr);
    // What was live is cleared, as opening another service clears it.
    CHECK_FALSE(fx.holds_anything());
    // Closed, not deleted: the service is still in the library, to open again.
    CHECK(fx.facade.library()->services()->rowCount() == services_before);

    const auto refused = fx.bridge.invoke(Command::ServiceClose, nlohmann::json::object());
    CHECK_FALSE(refused.ok);
    CHECK(refused.error == seventhslide::app::refusal::no_service_open().toStdString());
    REQUIRE(fx.run(Command::ServiceOpen,
                   {{"service", record_uid(fx.facade, "services", fx.lib.other_service)}}));
    CHECK(fx.facade.library_show().rundown()->serviceId() == fx.lib.other_service);
}

TEST_CASE("Bridge: the remote works the library show while the console shows another",
          "[app][remote][bridge][rundown][shows]")
{
    SampleFixture fx;
    const auto library_service = fx.facade.library_show().rundown()->serviceId();
    REQUIRE(library_service >= 0);
    const auto rows_before = fx.items().size();

    // A second show, shown on the console, with a rundown of its own.
    auto setup = std::make_unique<seventhslide::test::MemoryShowSetup>();
    setup->outputs = {seventhslide::theme::new_output("Lobby", {})};
    auto* other = fx.facade.open_show(std::move(setup));
    REQUIRE(other != nullptr);
    REQUIRE(&fx.facade.shown_show() == other);
    const auto rehearsal = fx.facade.service_repo()->create_service("Rehearsal");
    other->rundown()->open_rundown(rehearsal, seventhslide::test::memory_rows({}));
    REQUIRE(other->rundown()->addDivider(QStringLiteral("From the console")));

    REQUIRE(fx.run(Command::RundownAddDivider, {{"title", "From the phone"}}));
    REQUIRE(fx.run(Command::RundownAddSong,
                   {{"song", record_uid(fx.facade, "songs", fx.lib.first_song)}}));
    REQUIRE(fx.run(Command::SongPlay,
                   {{"song", record_uid(fx.facade, "songs", fx.lib.first_song)}}));

    // The library's service has the remote's rows and the library show plays
    // its song; the shown show has its own row alone, and nothing live.
    CHECK(fx.facade.library_show().rundown()->serviceId() == library_service);
    const auto titles = fx.titles();
    REQUIRE(titles.size() == rows_before + 2);
    CHECK(titles[rows_before] == "From the phone");
    CHECK(titles[rows_before + 1] == "Amazing Grace");
    CHECK(fx.facade.library_show().session().focused_stack().program.occupied());
    REQUIRE(other->session().service_items().size() == 1);
    CHECK(other->session().service_items().front().title() == "From the console");
    CHECK(other->session().occupied_stacks().empty());
    CHECK(fx.facade.service_repo()->list_items(rehearsal).empty());
    CHECK(&fx.facade.shown_show() == other);
}

TEST_CASE("Bridge: the add commands put library content in the open service",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    REQUIRE(fx.run(Command::ServiceOpen,
                   {{"service", record_uid(fx.facade, "services", fx.lib.other_service)}}));

    REQUIRE(fx.run(Command::RundownAddSong,
                   {{"song", record_uid(fx.facade, "songs", fx.lib.first_song)}}));
    REQUIRE(fx.run(Command::RundownAddFreeform,
                   {{"freeform", record_uid(fx.facade, "freeform_items", fx.lib.freeform)}}));
    REQUIRE(fx.run(Command::RundownAddBible,
                   {{"bible", record_uid(fx.facade, "bibles", fx.lib.bible)},
                    {"book", "John"},
                    {"chapter", 3},
                    {"verseStart", 16},
                    {"verseEnd", 18}}));
    REQUIRE(fx.run(Command::RundownAddImage, {{"filename", "city.png"}}));
    REQUIRE(fx.run(Command::RundownAddVideo, {{"filename", "welcome loop.mp4"}}));
    REQUIRE(fx.run(Command::RundownAddImageFolder,
                   {{"folder", record_uid(fx.facade, "image_folders", fx.lib.image_folder)}}));
    // An index puts it there rather than at the end.
    REQUIRE(fx.run(Command::RundownAddDivider, {{"title", "Opening"}, {"index", 0}}));

    const auto items = fx.items();
    REQUIRE(items.size() == 8);
    CHECK(items[0]["type"] == "divider");
    CHECK(items[0]["title"] == "Opening");
    CHECK(items[1]["type"] == "song");
    CHECK(items[1]["title"] == "Amazing Grace");
    CHECK(items[2]["type"] == "freeform");
    CHECK(items[3]["type"] == "bible");
    CHECK(items[3]["title"] == "John 3:16-18");
    CHECK(items[4]["type"] == "image");
    CHECK(items[4]["filename"] == "city.png");
    CHECK(items[5]["type"] == "video");
    // A folder goes in as its images.
    CHECK(items[6]["type"] == "image");
    CHECK(items[6]["filename"] == "ocean.png");
    CHECK(items[7]["filename"] == "forest.png");

    // A song that is not there adds nothing.
    CHECK_FALSE(fx.run(Command::RundownAddSong, {{"song", k_unknown_uid}}));
    CHECK(fx.items().size() == 8);
}

TEST_CASE("Bridge: an add answers the ids of the items it made, in order",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    namespace refusal = seventhslide::app::refusal;
    using seventhslide::db::MediaKind;
    const auto added = [&fx](Command c, const nlohmann::json& args) {
        const auto result = fx.bridge.invoke(c, args);
        INFO(result.error);
        REQUIRE(result.ok);
        return result.data.at("items").get<std::vector<std::string>>();
    };
    const auto ids = [&fx] {
        std::vector<std::string> out;
        for (const auto& item : fx.items()) {
            out.push_back(item["id"].get<std::string>());
        }
        return out;
    };
    const auto before = ids();

    // One in the middle, among those there.
    const auto pad = added(Command::RundownAddAudio, {{"filename", "Gathering pad.wav"}, {"index", 1}});
    REQUIRE(pad.size() == 1);
    CHECK(ids().at(1) == pad.front());
    CHECK(fx.items()[1]["type"] == "audio");

    auto* repo = fx.facade.media_repo();
    const auto music = repo->folders(MediaKind::Audio).create("Music");
    (void)repo->add_folder_item(MediaKind::Audio, music, "Postlude.flac");
    (void)repo->add_folder_item(MediaKind::Audio, music, "Prelude in G.mp3");
    const auto folder = added(Command::RundownAddAudioFolder,
                              {{"folder", record_uid(fx.facade, "audio_folders", music)}, {"index", 0}});
    REQUIRE(folder.size() == 2);
    CHECK(ids().at(0) == folder[0]);
    CHECK(ids().at(1) == folder[1]);
    CHECK(fx.titles()[0] == "Postlude.flac");
    CHECK(fx.titles()[1] == "Prelude in G.mp3");

    seventhslide::remote::LibraryQuery q;
    q.kind = "web-pages";
    q.limit = 50;
    const auto pages = fx.bridge.library_page(q)["rows"];
    const auto page = std::find_if(pages.begin(), pages.end(), [](const nlohmann::json& row) {
        return row["type"] == "item";
    });
    REQUIRE(page != pages.end());
    const auto web = added(Command::RundownAddWebPage, {{"page", (*page)["id"]}});
    CHECK(ids().back() == web.at(0));
    CHECK(fx.items().back()["type"] == "web");
    CHECK(fx.items().back()["title"] == (*page)["name"]);

    auto* library = fx.facade.webLibrary();
    const auto notices = library->createFolder(QStringLiteral("Notices"));
    REQUIRE(notices > 0);
    seventhslide::db::RecordUids uids(*fx.facade.open_library().database());
    const auto page_id = uids.id_of("web_pages", (*page)["id"].get<std::string>());
    REQUIRE(page_id.has_value());
    REQUIRE(library->moveItems(QVariantList{static_cast<qint64>(*page_id)}, notices).isEmpty());
    CHECK(added(Command::RundownAddWebPageFolder,
                {{"folder", record_uid(fx.facade, "web_folders", notices)}})
              .size()
          == 1);

    // A source that is not there now may come back, so it is taken.
    const auto camera = added(Command::RundownAddLiveSource, {{"source", "ndi:STAGE (Camera 1)"}});
    CHECK(ids().back() == camera.at(0));
    CHECK(fx.items().back()["type"] == "live");

    // The id is good at once: pinned to a stack with it.
    const std::string lower = fx.add_stack("Lower thirds");
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", pad.front()}, {"stack", lower}}));

    // What is not there adds nothing, and says why.
    const auto full = ids();
    CHECK(full.size() == before.size() + 6);
    const auto refused = [&fx](Command c, const nlohmann::json& args) {
        const auto result = fx.bridge.invoke(c, args);
        CHECK_FALSE(result.ok);
        return result.error;
    };
    const std::string no_file = refusal::media_file_gone().toStdString();
    CHECK(refused(Command::RundownAddAudio, {{"filename", "none.mp3"}}) == no_file);
    CHECK(refused(Command::RundownAddImage, {{"filename", "none.png"}}) == no_file);
    CHECK(refused(Command::RundownAddVideo, {{"filename", "none.mp4"}}) == no_file);
    CHECK_FALSE(refused(Command::RundownAddWebPage, {{"page", k_unknown_uid}}).empty());
    CHECK_FALSE(refused(Command::RundownAddLiveSource, {{"source", "no key"}}).empty());
    CHECK(ids() == full);
    REQUIRE(fx.run(Command::ServiceClose));
    const std::string none_open = refusal::no_service_open().toStdString();
    CHECK(refused(Command::RundownAddDivider, {{"title", "A"}}) == none_open);
    CHECK(refused(Command::RundownPlay, {{"item", full.front()}}) == none_open);
    CHECK(refused(Command::RundownReorder, {{"items", full}}) == none_open);
}

TEST_CASE("Bridge: a divider keeps what a change to it leaves out",
          "[app][remote][bridge][other-clients][sections]")
{
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    const auto made = fx.bridge.invoke(
        Command::RundownAddDivider,
        {{"title", "Before we start"}, {"intervalSec", 12}, {"loop", true}, {"index", 0}});
    REQUIRE(made.ok);
    const auto id = made.data.at("items").at(0);
    const auto divider = [&fx] { return fx.items()[0]; };
    CHECK(divider()["title"] == "Before we start");
    CHECK(divider()["section"]
          == nlohmann::json{{"playing", false}, {"intervalSec", 12}, {"loop", true}});

    REQUIRE(fx.run(Command::RundownSetDivider, {{"item", id}, {"title", "Welcome loop"}}));
    CHECK(divider()["title"] == "Welcome loop");
    CHECK(divider()["section"]["intervalSec"] == 12);
    CHECK(divider()["section"]["loop"] == true);
    REQUIRE(fx.run(Command::RundownSetDivider, {{"item", id}, {"loop", false}}));
    CHECK(divider()["title"] == "Welcome loop");
    CHECK(divider()["section"]["intervalSec"] == 12);
    CHECK(divider()["section"]["loop"] == false);
    // Brought to the nearest end.
    REQUIRE(fx.run(Command::RundownSetDivider, {{"item", id}, {"intervalSec", 2147483647}}));
    CHECK(divider()["section"]["intervalSec"] == 3600);
    REQUIRE(fx.run(Command::RundownSetDivider, {{"item", id}, {"intervalSec", 0}}));
    CHECK(divider()["section"]["intervalSec"] == 1);

    CHECK(fx.bridge.invoke(Command::RundownSetDivider, {{"item", fx.item_id("Amazing Grace")}}).error
          == refusal::not_a_divider().toStdString());
    CHECK(fx.bridge.invoke(Command::RundownSetDivider, {{"item", k_unknown_uid}}).error
          == refusal::service_item_gone().toStdString());
}

TEST_CASE("Bridge: section.play plays the items under a divider, and section.stop stops them",
          "[app][remote][bridge][other-clients][sections]")
{
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    auto& show = fx.facade.library_show();
    const std::string main = show.session().focused_stack_id();
    REQUIRE(show.stacks()->setStackPreview(QString::fromStdString(main), true).isEmpty());
    const std::string lower = fx.add_stack("Lower thirds");
    const auto items = fx.items();
    REQUIRE(items.at(2)["type"] == "divider");
    const auto divider = items[2]["id"];
    const auto reading = items[3]["id"];
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", lower}}));
    const auto playing = [&fx] { return fx.items()[2]["section"]["playing"] == true; };
    const auto on = [&fx](const std::string& stack) {
        return fx.bridge.section_of(stack, Section::Program)["item"];
    };

    // Not playing, it is stopped already.
    REQUIRE(fx.run(Command::SectionStop, {{"item", divider}}));
    CHECK_FALSE(fx.holds_anything());

    // Its first item goes to its own stack, and no tab moves.
    REQUIRE(fx.run(Command::RundownPlay, {{"item", items[0]["id"]}, {"live", true}}));
    REQUIRE(fx.bridge.tab() == main);
    REQUIRE(fx.run(Command::SectionPlay, {{"item", divider}}));
    CHECK(playing());
    CHECK(on(lower) == reading);
    CHECK(on(main) == items[0]["id"]);
    CHECK(fx.bridge.tab() == main);
    CHECK(fx.bridge.section(Section::AutoAdvance)["stacks"][lower]["enabled"] == true);

    REQUIRE(fx.run(Command::SectionStop, {{"item", divider}}));
    CHECK_FALSE(playing());
    CHECK(on(lower) == reading);
    CHECK(fx.bridge.section(Section::AutoAdvance)["stacks"][lower]["enabled"] == false);

    // Cleared and played again with no turn of the event loop between them,
    // as two messages read together are: it plays.
    REQUIRE(fx.run(Command::SectionPlay, {{"item", divider}}));
    REQUIRE(fx.run(Command::StackClear, {{"stack", lower}}));
    CHECK(on(lower) == nullptr);
    REQUIRE(fx.run(Command::SectionPlay, {{"item", divider}}));
    CHECK(playing());
    CHECK(on(lower) == reading);
    // Cleared alone, it stops.
    REQUIRE(fx.run(Command::StackClear, {{"stack", lower}}));
    CHECK(QTest::qWaitFor([&playing] { return !playing(); }, 1000));

    const auto refused = [&fx](const nlohmann::json& item) {
        const auto result = fx.bridge.invoke(Command::SectionPlay, {{"item", item}});
        CHECK_FALSE(result.ok);
        return result.error;
    };
    CHECK(refused(reading) == refusal::not_a_divider().toStdString());
    CHECK(refused(k_unknown_uid) == refusal::service_item_gone().toStdString());

    // Past a Preview: its first item goes live on Main.
    REQUIRE(fx.run(Command::SectionStop, {{"item", divider}}));
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", ""}}));
    REQUIRE(fx.run(Command::SectionPlay, {{"item", divider}}));
    CHECK(on(main) == reading);

    // Asked again, a section plays on from where it is.
    const auto songs = fx.bridge.invoke(Command::RundownAddDivider, {{"title", "Songs"}, {"index", 0}});
    REQUIRE(songs.ok);
    const auto of_songs = songs.data.at("items").at(0);
    REQUIRE(fx.run(Command::SectionPlay, {{"item", of_songs}}));
    CHECK(on(main) == items[0]["id"]);
    REQUIRE(fx.run(Command::SlideGoTo, {{"stack", main}, {"line", 1}}));
    REQUIRE(fx.run(Command::SectionPlay, {{"item", of_songs}}));
    CHECK(fx.items()[0]["section"]["playing"] == true);
    CHECK(fx.bridge.section_of(main, Section::Program)["line"] == 1);
}

TEST_CASE("Bridge: a play with live goes past the Preview, and one without is cued",
          "[app][remote][bridge][other-clients][preview]")
{
    SampleFixture fx;
    seventhslide::test::FakeLiveReceivers receivers;
    fx.facade.set_live_receiver_factory(receivers.factory());
    auto& show = fx.facade.library_show();
    const std::string main = show.session().focused_stack_id();
    REQUIRE(show.stacks()->setStackPreview(QString::fromStdString(main), true).isEmpty());
    const auto items = fx.items();
    const std::vector<std::pair<Command, nlohmann::json>> plays{
        {Command::SongPlay, {{"song", record_uid(fx.facade, "songs", fx.lib.first_song)}}},
        {Command::BiblePlay,
         {{"bible", record_uid(fx.facade, "bibles", fx.lib.bible)},
          {"book", "John"},
          {"chapter", 3},
          {"verseStart", 16},
          {"verseEnd", 17}}},
        {Command::FreeformPlay,
         {{"freeform", record_uid(fx.facade, "freeform_items", fx.lib.freeform)}}},
        {Command::ImagePlay, {{"filename", "city.png"}}},
        {Command::ImageFolderPlay,
         {{"folder", record_uid(fx.facade, "image_folders", fx.lib.image_folder)}}},
        {Command::VideoPlay, {{"filename", "welcome loop.mp4"}}},
        {Command::AudioPlay, {{"filename", "Postlude.flac"}}},
        {Command::LiveSourcePlay, {{"source", "ndi:STAGE (Camera 1)"}}},
        {Command::RundownPlay, {{"item", items[1]["id"]}}},
        {Command::RundownPlay, {{"item", items[0]["id"]}, {"line", 1}}},
    };
    for (const auto& [command, args] : plays) {
        INFO(seventhslide::remote::protocol::command_spec(command).name);
        REQUIRE(fx.run(Command::ShowClear));
        REQUIRE(fx.run(Command::StackClear, {{"stack", main}, {"side", "either"}}));
        auto sent = args;
        sent["stack"] = main;
        REQUIRE(fx.run(command, sent));
        CHECK(fx.bridge.stack(main)["cued"] == true);
        CHECK(fx.bridge.stack(main)["live"] == false);
        REQUIRE(fx.run(Command::StackClear, {{"stack", main}, {"side", "preview"}}));
        sent["live"] = true;
        REQUIRE(fx.run(command, sent));
        CHECK(fx.bridge.stack(main)["cued"] == false);
        CHECK(fx.bridge.stack(main)["live"] == true);
    }
    CHECK(fx.bridge.program()["line"] == 1);

    // And the item after it.
    REQUIRE(fx.run(Command::RundownPlay, {{"item", items[0]["id"]}, {"live", true}}));
    REQUIRE(fx.run(Command::RundownNext, {{"live", true}}));
    CHECK(fx.bridge.program()["item"] == items[1]["id"]);
    REQUIRE(fx.run(Command::RundownPrevious, {{"live", true}}));
    CHECK(fx.bridge.program()["item"] == items[0]["id"]);
    CHECK(fx.bridge.stack(main)["cued"] == false);
}

TEST_CASE("Bridge: rundown.play on another stack than the item's plays it there alone",
          "[app][remote][bridge][other-clients][stacks]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    const std::string lobby = fx.add_stack("Lobby");
    const auto items = fx.items();
    const auto grace = items[0]["id"];
    const auto picture = items[4]["id"];
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", picture}, {"stack", lobby}}));
    REQUIRE(fx.run(Command::RundownLink, {{"items", {grace, picture}}}));

    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}, {"stack", lower}}));
    CHECK(fx.bridge.tab() == lower);
    CHECK(fx.bridge.program()["title"] == "Amazing Grace");
    CHECK(fx.bridge.stack(lobby)["live"] == false);
    CHECK(fx.items()[0]["live"] == false);
    CHECK_FALSE(fx.run(Command::RundownNext, {{"stack", lower}}));

    // From a line of it, too.
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}, {"stack", lower}, {"line", 1}}));
    CHECK(fx.bridge.program()["stack"] == lower);
    CHECK(fx.bridge.program()["line"] == 1);
}

TEST_CASE("Bridge: a video or Freeform folder goes into the service whole",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    REQUIRE(fx.run(Command::ServiceOpen,
                   {{"service", record_uid(fx.facade, "services", fx.lib.other_service)}}));

    auto* repo = fx.facade.media_repo();
    const auto clips = repo->folders(seventhslide::db::MediaKind::Video).create("Clips");
    (void)repo->add_folder_item(seventhslide::db::MediaKind::Video, clips, "welcome loop.mp4");
    REQUIRE(fx.run(Command::RundownAddVideoFolder,
                   {{"folder", record_uid(fx.facade, "video_folders", clips)}}));

    REQUIRE(fx.facade.freeformLibrary()
                ->moveItems(QVariantList{fx.lib.freeform}, fx.lib.freeform_folder)
                .isEmpty());
    REQUIRE(fx.run(Command::RundownAddFreeformFolder,
                   {{"folder",
                     record_uid(fx.facade, "freeform_folders", fx.lib.freeform_folder)}}));

    const auto items = fx.items();
    REQUIRE(items.size() == 2);
    CHECK(items[0]["type"] == "video");
    CHECK(items[1]["type"] == "freeform");
    CHECK(items[1]["title"] == "Welcome");
}

TEST_CASE("Bridge: the rundown's items move, reorder and go",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    const auto start = fx.titles();
    REQUIRE(start.front() == "Amazing Grace");
    REQUIRE(start.back() == "Welcome");

    const auto grace = fx.item_id("Amazing Grace");
    REQUIRE(fx.run(Command::RundownMove, {{"item", grace}, {"index", 1}}));
    CHECK(fx.titles()[0] == "Holy Holy Holy");
    CHECK(fx.titles()[1] == "Amazing Grace");
    // Asked again, it is there; a place past the end is none.
    const auto moved = fx.titles();
    CHECK(fx.run(Command::RundownMove, {{"item", grace}, {"index", 1}}));
    CHECK_FALSE(fx.run(Command::RundownMove, {{"item", grace}, {"index", 99}}));
    CHECK_FALSE(fx.run(Command::RundownMove, {{"item", grace}, {"index", -1}}));
    CHECK(fx.titles() == moved);

    std::vector<std::string> reversed;
    for (const auto& item : fx.items()) {
        reversed.insert(reversed.begin(), item["id"].get<std::string>());
    }
    REQUIRE(fx.run(Command::RundownReorder, {{"items", reversed}}));
    CHECK(fx.titles().front() == "Welcome");
    CHECK(fx.titles().back() == "Holy Holy Holy");

    const auto removed = fx.item_id("Welcome");
    REQUIRE(fx.run(Command::RundownRemove, {{"item", removed}}));
    const auto left = fx.titles();
    CHECK(left.size() == start.size() - 1);
    CHECK(std::ranges::find(left, "Welcome") == left.end());
    CHECK_FALSE(fx.run(Command::RundownRemove, {{"item", removed}}));
}

TEST_CASE("Bridge: a divider is not played, and what is live stays", "[app][remote][bridge]")
{
    SampleFixture fx;
    const auto items = fx.items();
    REQUIRE(items.at(2)["type"] == "divider");
    REQUIRE(fx.run(Command::RundownPlay, {{"item", items[0]["id"]}}));
    const auto divider = items[2]["id"];
    CHECK_FALSE(fx.run(Command::RundownPlay, {{"item", divider}}));
    CHECK_FALSE(fx.run(Command::RundownPlay, {{"item", divider}, {"line", 0}}));
    CHECK(fx.bridge.program()["item"] == items[0]["id"]);
    CHECK(fx.bridge.program()["content"] == "song");
}

TEST_CASE("Bridge: service.rename and service.delete change the service library",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    REQUIRE(fx.run(Command::ServiceRename,
                   {{"service", record_uid(fx.facade, "services", fx.lib.service)},
                    {"name", "Morning Worship"}}));
    CHECK(fx.bridge.section(Section::Rundown)["service"]["name"] == "Morning Worship");

    const auto good_friday = record_uid(fx.facade, "services", fx.lib.other_service);
    REQUIRE(fx.run(Command::ServiceDelete, {{"service", good_friday}}));
    CHECK(names_of(services(fx.bridge)) == std::vector<std::string>{"Morning Worship"});
    CHECK_FALSE(fx.run(Command::ServiceDelete, {{"service", good_friday}}));
}

TEST_CASE("Bridge: a service made or copied does not open, and is dated and tagged",
          "[app][remote][bridge][other-clients]")
{
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    const auto row_of = [&fx](const nlohmann::json& id) {
        seventhslide::remote::LibraryQuery q;
        q.kind = "services";
        q.limit = 50;
        const auto rows = fx.bridge.library_page(q)["rows"];
        for (const auto& row : rows) {
            if (row["id"] == id) {
                return row;
            }
        }
        FAIL("no service " << id);
        return nlohmann::json();
    };
    const auto refused = [&fx](Command c, const nlohmann::json& args) {
        const auto result = fx.bridge.invoke(c, args);
        CHECK_FALSE(result.ok);
        return result.error;
    };
    // Something live, which making a service must not take off the screens.
    const auto rundown = fx.bridge.section(Section::Rundown);
    REQUIRE(fx.run(Command::RundownPlay, {{"item", rundown["items"][0]["id"]}}));
    const auto live = fx.bridge.program();

    const auto made = fx.bridge.invoke(Command::ServiceCreate, {{"name", " Christmas Eve "}});
    REQUIRE(made.ok);
    const auto eve = made.data.at("service");
    CHECK(row_of(eve)["name"] == "Christmas Eve");
    CHECK(row_of(eve)["open"] == false);
    CHECK(row_of(eve)["serviceAt"] == row_of(eve)["createdAt"]);

    const auto copied = fx.bridge.invoke(
        Command::ServiceDuplicate, {{"service", rundown["service"]["id"]}, {"name", "Next Sunday"}});
    REQUIRE(copied.ok);
    const auto next = copied.data.at("service");
    CHECK(row_of(next)["open"] == false);

    CHECK(fx.bridge.section(Section::Rundown)["service"] == rundown["service"]);
    CHECK(fx.bridge.program() == live);

    REQUIRE(fx.run(Command::ServiceSetDate, {{"service", eve}, {"serviceAt", "2026-12-24T19:00:00"}}));
    CHECK(row_of(eve)["serviceAt"] == "2026-12-24T19:00:00");
    CHECK_FALSE(refused(Command::ServiceSetDate, {{"service", eve}, {"serviceAt", "Christmas"}}).empty());
    CHECK(row_of(eve)["serviceAt"] == "2026-12-24T19:00:00");
    REQUIRE(fx.run(Command::ServiceSetDate, {{"service", eve}, {"serviceAt", ""}}));
    CHECK(row_of(eve)["serviceAt"] == nullptr);

    REQUIRE(fx.run(Command::ServiceSetTags, {{"service", eve}, {"tags", {"Advent", " advent", "Youth"}}}));
    CHECK(row_of(eve)["tags"] == nlohmann::json{"Advent", "Youth"});
    REQUIRE(fx.run(Command::ServiceSetTags, {{"service", eve}, {"tags", nlohmann::json::array()}}));
    CHECK(row_of(eve)["tags"].empty());

    const std::string gone = refusal::service_gone().toStdString();
    CHECK(refused(Command::ServiceDuplicate, {{"service", k_unknown_uid}, {"name", "A"}}) == gone);
    CHECK(refused(Command::ServiceSetDate, {{"service", k_unknown_uid}, {"serviceAt", ""}}) == gone);
    CHECK(refused(Command::ServiceSetTags, {{"service", k_unknown_uid}, {"tags", {"A"}}}) == gone);
    const std::string unnamed = refusal::name_required().toStdString();
    CHECK(refused(Command::ServiceCreate, {{"name", "  "}}) == unnamed);
    CHECK(refused(Command::ServiceDuplicate, {{"service", eve}, {"name", ""}}) == unnamed);

    // Opened, the copy has the same items, of its own.
    std::vector<std::string> titles;
    for (const auto& item : rundown["items"]) {
        titles.push_back(item["title"].get<std::string>());
    }
    REQUIRE(fx.run(Command::ServiceOpen, {{"service", next}}));
    CHECK(fx.titles() == titles);
    CHECK(fx.items()[0]["id"] != rundown["items"][0]["id"]);
}

namespace {

/// Every detail a song has beside its title and words, as a program sends it.
nlohmann::json every_song_detail()
{
    return {{"authors",
             {{{"name", "Mary Byrne"}, {"roles", {{{"type", "translation"}, {"lang", "en"}}}}},
              {{"name", "Eleanor Hull"}, {"roles", {{{"type", "words"}, {"lang", nullptr}}}}}}},
            {"songbooks",
             {{{"name", "Hymnal"}, {"entry", "547"}, {"tune", "Slane"}},
              {{"name", nullptr}, {"entry", "12a"}, {"tune", nullptr}}}},
            {"copyright", "Public domain"},
            {"ccliSongNumber", "30639"},
            {"showCopyright", true},
            {"key", "Eb"},
            {"transpose", 3},
            {"capo", 2},
            {"playSpelling", "flats"},
            {"meter", "10.10.9.10"},
            {"topics", {"Prayer", "Trust"}},
            {"comments", "Quiet last verse."}};
}

}  // namespace

TEST_CASE("Bridge: a song is made with all its details, and read back as it was sent",
          "[app][remote][bridge][other-clients][songs]")
{
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    auto sent = every_song_detail();
    sent["title"] = " Be Thou My Vision (new) ";
    sent["lyrics"] = "---[Verse:1]---\n[Eb]Be Thou my vision\n\n---[Verse:2]---\nBe Thou my wisdom";
    sent["verseOrder"] = "V2 V1";
    const int songs_before = fx.facade.library()->songs()->rowCount();
    const auto made = fx.bridge.invoke(Command::SongCreate, sent);
    INFO(made.error);
    REQUIRE(made.ok);
    const auto id = made.data.at("song");
    CHECK(id.get<std::string>().size() == 32);
    // On the console's list at once.
    CHECK(fx.facade.library()->songs()->rowCount() == songs_before + 1);

    const auto read = fx.bridge.invoke(Command::SongGet, {{"song", id}});
    REQUIRE(read.ok);
    auto expected = sent;
    expected["song"] = id;
    expected["title"] = "Be Thou My Vision (new)";
    CHECK(read.data == expected);

    // What was read can be sent back, and changes nothing.
    REQUIRE(fx.run(Command::SongUpdate, read.data));
    CHECK(fx.bridge.invoke(Command::SongGet, {{"song", id}}).data == read.data);

    // With its words alone, the rest is nothing: null, or an empty list.
    const auto bare = fx.bridge.invoke(Command::SongCreate,
                                       {{"title", "Doxology"},
                                        {"lyrics", "---[Verse:1]---\nPraise God"},
                                        {"verseOrder", "V1"}});
    REQUIRE(bare.ok);
    CHECK(fx.bridge.invoke(Command::SongGet, {{"song", bare.data["song"]}}).data
          == nlohmann::json{{"song", bare.data["song"]},
                            {"title", "Doxology"},
                            {"lyrics", "---[Verse:1]---\nPraise God"},
                            {"verseOrder", "V1"},
                            {"authors", nlohmann::json::array()},
                            {"songbooks", nlohmann::json::array()},
                            {"copyright", nullptr},
                            {"ccliSongNumber", nullptr},
                            {"showCopyright", false},
                            {"key", nullptr},
                            {"transpose", 0},
                            {"capo", 0},
                            {"playSpelling", "auto"},
                            {"meter", nullptr},
                            {"topics", nlohmann::json::array()},
                            {"comments", nullptr}});

    // What the song editor refuses is refused here, and nothing is made.
    const int songs = fx.facade.library()->songs()->rowCount();
    CHECK_FALSE(fx.run(Command::SongCreate, {{"title", "  "}}));
    CHECK_FALSE(fx.run(Command::SongCreate, {{"title", "A"},
                                             {"lyrics", "---[Verse:1]---\nWords"},
                                             {"verseOrder", "V1 C1"}}));
    CHECK_FALSE(fx.run(Command::SongCreate,
                       {{"title", "A"}, {"lyrics", "---[Verse:1]---\nOne\n\nTwo"}}));
    CHECK(fx.facade.library()->songs()->rowCount() == songs);
    CHECK(fx.bridge.invoke(Command::SongGet, {{"song", k_unknown_uid}}).error
          == refusal::song_gone().toStdString());
}

TEST_CASE("Bridge: song.update changes what it is sent, and leaves the rest",
          "[app][remote][bridge][other-clients][songs]")
{
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    auto* library = fx.facade.library();
    // A song with a theme change, which this API does not name.
    const auto before = library->song(fx.lib.first_song).value();
    const nlohmann::json themes{
        {"active", "a1"},
        {"arrangements",
         {{{"id", "a1"}, {"name", "Default"}, {"order", "TH1 V1 V2"}, {"chips", {{"TH1", nlohmann::json::object()}}}},
          {{"id", "a2"}, {"name", "Short"}, {"order", "V1"}, {"chips", nlohmann::json::object()}}}}};
    fx.facade.song_repo()->set_theme_maps({{fx.lib.first_song, themes}});
    const auto id = record_uid(fx.facade, "songs", fx.lib.first_song);
    const auto song = [&] { return library->song(fx.lib.first_song).value(); };

    REQUIRE(fx.run(Command::SongUpdate, {{"song", id}, {"copyright", "Olney Hymns, 1779"}}));
    auto expected = before;
    expected.theme_map = themes;
    expected.copyright = "Olney Hymns, 1779";
    CHECK(song() == expected);

    // A null leaves it, an empty text or list clears it.
    REQUIRE(fx.run(Command::SongUpdate, {{"song", id}, {"comments", nullptr}, {"topics", nullptr}}));
    CHECK(song() == expected);
    REQUIRE(fx.run(Command::SongUpdate,
                   {{"song", id}, {"comments", ""}, {"topics", nlohmann::json::array()}}));
    expected.comments.clear();
    expected.topics.clear();
    CHECK(song() == expected);

    // A song keeps its lyrics and its order: neither can be cleared.
    CHECK_FALSE(fx.run(Command::SongUpdate, {{"song", id}, {"lyrics", ""}}));
    CHECK_FALSE(fx.run(Command::SongUpdate, {{"song", id}, {"verseOrder", ""}}));
    CHECK(song() == expected);

    // An order goes to the arrangement in use too, where the song editor
    // would find the old one again.
    REQUIRE(fx.run(Command::SongUpdate, {{"song", id}, {"verseOrder", "V2"}}));
    CHECK(song().verse_order == "V2");
    CHECK(song().theme_map["arrangements"][0]["order"] == "V2");
    CHECK(song().theme_map["arrangements"][0]["chips"].contains("TH1"));
    CHECK(song().theme_map["arrangements"][1]["order"] == "V1");

    // Lyrics are checked with the order the song has.
    REQUIRE(fx.run(Command::SongUpdate, {{"song", id}, {"verseOrder", "V2 V1"}}));
    const auto words = song().lyrics;
    CHECK_FALSE(fx.run(Command::SongUpdate, {{"song", id}, {"lyrics", "---[Verse:1]---\nWords"}}));
    CHECK(song().lyrics == words);
    // Windows' line breaks are line breaks.
    REQUIRE(fx.run(Command::SongUpdate, {{"song", id},
                                         {"lyrics", "---[Verse:1]---\r\nOne\r\n\r\n---[Chorus:1]---\r\nTwo"},
                                         {"verseOrder", "C1 V1"}}));
    CHECK(song().lyrics == "---[Verse:1]---\nOne\n\n---[Chorus:1]---\nTwo");

    // The service's own copy is as it was.
    CHECK(fx.bridge.invoke(Command::RundownGetSong, {{"item", fx.item_id("Amazing Grace")}})
              .data["lyrics"]
          == before.lyrics);

    REQUIRE(fx.run(Command::SongDelete, {{"song", id}}));
    CHECK_FALSE(library->song(fx.lib.first_song));
    CHECK(fx.titles()[0] == "Amazing Grace");
    for (const auto command : {Command::SongUpdate, Command::SongDelete}) {
        CHECK(fx.bridge.invoke(command, {{"song", id}}).error == refusal::song_gone().toStdString());
    }
}

TEST_CASE("Bridge: a web page is made where it is asked for, read, changed and deleted",
          "[app][remote][bridge][other-clients][web]")
{
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    auto* web = fx.facade.webLibrary();
    seventhslide::remote::LibraryQuery q;
    q.kind = "web-pages";
    const auto folder = row_where(fx.bridge.library_page(q)["rows"], "name", "Announcements")["id"];
    const auto read = [&fx](const nlohmann::json& page) {
        const auto result = fx.bridge.invoke(Command::WebPageGet, {{"page", page}});
        INFO(result.error);
        REQUIRE(result.ok);
        return result.data;
    };
    const auto make = [&fx](const nlohmann::json& args) {
        const auto result = fx.bridge.invoke(Command::WebPageCreate, args);
        INFO(result.error);
        REQUIRE(result.ok);
        return result.data.at("page");
    };

    // An address alone: the site's name, the usual size, and the top level,
    // whatever folder the console shows.
    const auto inside = web->repo()->folders().children(std::nullopt).front().id.value();
    web->setFolder(inside);
    const auto plain = make({{"url", " example.com/clock "}});
    CHECK(read(plain)
          == nlohmann::json{{"page", plain}, {"name", "example.com"},
                            {"url", "https://example.com/clock"},
                            {"width", 1920}, {"height", 1080}, {"zoom", 1.0}});
    CHECK(row_where(fx.bridge.library_page(q)["rows"], "name", "example.com")["id"] == plain);

    // All of it, in a folder, each number brought to the nearest it may be.
    const auto wall = make({{"url", "http://10.0.0.5:8080/wall"}, {"name", "Wall"},
                            {"width", 100000}, {"height", 1}, {"zoom", 9},
                            {"folder", folder}});
    CHECK(read(wall)
          == nlohmann::json{{"page", wall}, {"name", "Wall"}, {"url", "http://10.0.0.5:8080/wall"},
                            {"width", 7680}, {"height", 160}, {"zoom", 5.0}});
    q.folder = folder.get<std::string>();
    CHECK(row_where(fx.bridge.library_page(q)["rows"], "name", "Wall")["id"] == wall);
    q.folder.clear();

    // What is not sent stays.
    REQUIRE(fx.run(Command::WebPageUpdate, {{"page", wall}, {"height", 720}, {"name", nullptr}}));
    auto changed = read(wall);
    CHECK(changed["height"] == 720);
    CHECK(changed["name"] == "Wall");
    CHECK(changed["zoom"] == 5.0);
    CHECK(changed["url"] == "http://10.0.0.5:8080/wall");
    REQUIRE(fx.run(Command::WebPageUpdate, {{"page", wall}, {"url", "10.0.0.6/new"}}));
    changed["url"] = "https://10.0.0.6/new";
    CHECK(read(wall) == changed);
    // An empty name is the site's again.
    REQUIRE(fx.run(Command::WebPageUpdate, {{"page", wall}, {"name", ""}, {"zoom", 1.5}}));
    CHECK(read(wall)["name"] == "10.0.0.6");
    CHECK(read(wall)["zoom"] == 1.5);

    REQUIRE(fx.run(Command::WebPageDelete, {{"page", wall}}));
    for (const auto command :
         {Command::WebPageGet, Command::WebPageUpdate, Command::WebPageDelete}) {
        const auto gone = fx.bridge.invoke(command, {{"page", wall}});
        CHECK_FALSE(gone.ok);
        CHECK(gone.error == refusal::web_page_gone().toStdString());
    }
    const auto nowhere =
        fx.bridge.invoke(Command::WebPageCreate, {{"url", "example.com"}, {"folder", k_unknown_uid}});
    CHECK_FALSE(nowhere.ok);
    CHECK(nowhere.error == refusal::folder_gone().toStdString());
}

TEST_CASE("Bridge: a program cannot make a web page of a file on this computer",
          "[app][remote][bridge][other-clients][web]")
{
    // It could then read the file from the page's picture.
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    auto* web = fx.facade.webLibrary();
    const auto page = record_uid(
        fx.facade, "web_pages",
        web->savePage(-1, {{QStringLiteral("url"), QStringLiteral("/srv/wall.html")}})
            .value(QStringLiteral("id")).toLongLong());
    const auto pages = web->repo()->all_items();
    for (const char* file : {"file:///etc/passwd", " FILE://localhost/etc/passwd", "/etc/passwd",
                             "C:\\Users\\me\\notes.txt", "c:/notes.txt",
                             "\\\\server\\share\\notes.txt"}) {
        INFO(file);
        for (const auto& result :
             {fx.bridge.invoke(Command::WebPageCreate, {{"url", file}}),
              fx.bridge.invoke(Command::WebPageUpdate, {{"page", page}, {"url", file}})}) {
            CHECK_FALSE(result.ok);
            CHECK(result.error
                  == "A page added by another program must be on a website, not a file.");
        }
    }
    for (const char* none : {"", "two words", "javascript:alert(1)", "ftp://example.com/a"}) {
        INFO(none);
        CHECK_FALSE(fx.bridge.invoke(Command::WebPageCreate, {{"url", none}}).ok);
        CHECK_FALSE(fx.bridge.invoke(Command::WebPageUpdate, {{"page", page}, {"url", none}}).ok);
    }
    CHECK(web->repo()->all_items() == pages);

    // One the console made of a file keeps it: what is read can be sent back.
    auto read = fx.bridge.invoke(Command::WebPageGet, {{"page", page}});
    REQUIRE(read.ok);
    CHECK(read.data["url"] == "file:///srv/wall.html");
    read.data["name"] = "Wall";
    REQUIRE(fx.run(Command::WebPageUpdate, read.data));
    CHECK(fx.bridge.invoke(Command::WebPageGet, {{"page", page}}).data == read.data);
}

TEST_CASE("Bridge: a song item's own copy is read and changed, live or not",
          "[app][remote][bridge][other-clients][songs]")
{
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    const auto library_song = fx.facade.library()->song(fx.lib.first_song).value();
    const auto grace = fx.items()[0]["id"];
    const auto copy = [&fx](const nlohmann::json& item) {
        const auto read = fx.bridge.invoke(Command::RundownGetSong, {{"item", item}});
        REQUIRE(read.ok);
        return read.data;
    };
    const auto before = copy(grace);
    CHECK(before["item"] == grace);
    CHECK(before["title"] == "Amazing Grace");
    CHECK(before["authors"][0]["name"] == "John Newton");
    CHECK_FALSE(before.contains("themeMap"));

    // Live at its second line, it is shown again there.
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}, {"line", 1}}));
    auto lyrics = before["lyrics"].get<std::string>();
    const std::string typed = "That saved a wretch like me";
    lyrics.replace(lyrics.find(typed), typed.size(), "That saved and set me free");
    REQUIRE(fx.run(Command::RundownUpdateSong,
                   {{"item", grace}, {"lyrics", lyrics}, {"transpose", -2}, {"capo", 40}}));
    CHECK(fx.bridge.program()["line"] == 1);
    CHECK(fx.bridge.program()["slideText"]["text"].get<std::string>().find("set me free")
          != std::string::npos);
    auto expected = before;
    expected["lyrics"] = lyrics;
    expected["transpose"] = -2;
    expected["capo"] = 11;
    CHECK(copy(grace) == expected);
    CHECK(fx.facade.library()->song(fx.lib.first_song).value() == library_song);

    REQUIRE(fx.run(Command::RundownUpdateSong, {{"item", grace}, {"title", "Grace"}}));
    CHECK(fx.titles()[0] == "Grace");
    CHECK_FALSE(fx.run(Command::RundownUpdateSong, {{"item", grace}, {"verseOrder", "B1"}}));

    const auto divider = fx.items()[2]["id"];
    for (const auto command : {Command::RundownGetSong, Command::RundownUpdateSong}) {
        CHECK(fx.bridge.invoke(command, {{"item", divider}}).error
              == refusal::not_a_song().toStdString());
        CHECK(fx.bridge.invoke(command, {{"item", k_unknown_uid}}).error
              == refusal::service_item_gone().toStdString());
    }
    REQUIRE(fx.run(Command::ServiceClose));
    CHECK(fx.bridge.invoke(Command::RundownGetSong, {{"item", grace}}).error
          == refusal::no_service_open().toStdString());
}

TEST_CASE("Bridge: items are pinned to a stack and linked to play together",
          "[app][remote][bridge][other-clients][stacks]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto reading = fx.item_id("John 3:16-17");
    const auto picture = fx.item_id("sunrise.png");

    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", lower}}));
    CHECK(fx.items()[3]["stack"] == lower);

    // Together: only items on different stacks.
    CHECK_FALSE(fx.run(Command::RundownLink, {{"items", {grace, picture}}}));
    REQUIRE(fx.run(Command::RundownLink, {{"items", {grace, reading}}}));
    CHECK(fx.items()[0]["alsoPlay"] == nlohmann::json::array({reading}));
    REQUIRE(fx.run(Command::RundownUnlink, {{"item", grace}}));
    CHECK(fx.items()[0]["alsoPlay"].empty());

    // Back to its type's stack.
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", ""}}));
    CHECK(fx.items()[3]["stack"] == nullptr);
}

TEST_CASE("Bridge: a command that names a stack works it without moving any tab",
          "[app][remote][bridge][other-clients][stacks]")
{
    SampleFixture fx;
    seventhslide::test::FakeWebRenderers renderers;
    fx.facade.set_web_renderer_factory(renderers.factory());
    const std::string lower = fx.add_stack("Lower thirds");
    const std::string lobby = fx.add_stack("Lobby");
    REQUIRE(fx.run(Command::RundownPlay, {{"item", fx.item_id("Amazing Grace")}}));
    const std::string main = fx.bridge.tab();
    REQUIRE(fx.run(Command::VideoPlay, {{"filename", "welcome loop.mp4"}, {"stack", lower}}));
    REQUIRE(fx.bridge.tab() == lower);
    seventhslide::remote::LibraryQuery q;
    q.kind = "web-pages";
    const auto pages = fx.bridge.library_page(q)["rows"];
    const auto page = std::ranges::find(pages, "Countdown", [](const nlohmann::json& row) {
        return row["name"].get<std::string>();
    });
    REQUIRE(page != pages.end());
    REQUIRE(fx.run(Command::WebPagePlay, {{"page", (*page)["id"]}, {"stack", lobby}}));
    REQUIRE(fx.bridge.tab() == lobby);
    const std::string console = fx.facade.library_show().session().focused_stack_id();

    const auto on = [&fx](const std::string& stack) {
        return fx.bridge.section_of(stack, Section::Program);
    };
    // The text of one, from a tab that shows another.
    REQUIRE(on(main)["line"] == 0);
    REQUIRE(fx.run(Command::SlideNext, {{"stack", main}}));
    const int after = on(main)["line"];
    CHECK(after > 0);
    REQUIRE(fx.run(Command::SlidePrevious, {{"stack", main}}));
    CHECK(on(main)["line"] < after);
    REQUIRE(fx.run(Command::SlideGoTo, {{"stack", main}, {"line", after}}));
    CHECK(on(main)["line"] == after);

    // The transport of another, which the tab has none of.
    CHECK_FALSE(fx.run(Command::PlaybackPause));
    REQUIRE(fx.run(Command::PlaybackPause, {{"stack", lower}}));
    CHECK(on(lower)["playback"]["playing"] == false);
    REQUIRE(fx.run(Command::PlaybackPlay, {{"stack", lower}}));
    CHECK(on(lower)["playback"]["playing"] == true);

    // And a page, from the song's tab.
    REQUIRE(fx.run(Command::TabSelect, {{"stack", main}}));
    REQUIRE(renderers.last() != nullptr);
    const int reloads = renderers.last()->reloads_;
    CHECK_FALSE(fx.run(Command::WebPageReload));
    REQUIRE(fx.run(Command::WebPageReload, {{"stack", lobby}}));
    CHECK(renderers.last()->reloads_ == reloads + 1);

    CHECK(fx.bridge.tab() == main);
    CHECK(fx.facade.library_show().session().focused_stack_id() == console);
}

TEST_CASE("Bridge: rundown.next and rundown.previous play the item after and before the one "
          "live on a stack",
          "[app][remote][bridge][other-clients][stacks]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    // Two songs, a divider, John 3:16-17, three pictures and a Freeform item;
    // the pictures play on Lower thirds.
    const auto items = fx.items();
    REQUIRE(items.size() == 8);
    REQUIRE(items[2]["type"] == "divider");
    const auto grace = items[0]["id"];
    const auto second = items[1]["id"];
    const auto reading = items[3]["id"];
    const std::vector<nlohmann::json> pictures{items[4]["id"], items[5]["id"], items[6]["id"]};
    const auto freeform = items[7]["id"];
    for (const auto& picture : pictures) {
        REQUIRE(fx.run(Command::RundownSetStack, {{"item", picture}, {"stack", lower}}));
    }

    const auto refused = [&fx](Command c, const nlohmann::json& args) {
        const auto result = fx.bridge.invoke(c, args);
        CHECK_FALSE(result.ok);
        return result.error;
    };
    const auto none = nlohmann::json::object();
    const std::string nothing_live =
        SessionRemoteBridge::tr("Nothing of the service is live on that stack.").toStdString();
    const std::string none_after =
        SessionRemoteBridge::tr("There is no item after this one for that stack.").toStdString();
    const std::string none_before =
        SessionRemoteBridge::tr("There is no item before this one for that stack.").toStdString();

    // Nothing of the service live: a client starts it with rundown.play.
    CHECK(refused(Command::RundownNext, none) == nothing_live);
    CHECK_FALSE(fx.holds_anything());
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}}));
    const std::string main = fx.bridge.tab();

    // On through the rundown, past the divider and Lower thirds' items.
    REQUIRE(fx.run(Command::RundownNext));
    CHECK(fx.bridge.program()["item"] == second);
    CHECK(fx.items()[1]["live"] == true);
    REQUIRE(fx.run(Command::RundownNext));
    CHECK(fx.bridge.program()["item"] == reading);
    REQUIRE(fx.run(Command::RundownNext));
    CHECK(fx.bridge.program()["item"] == freeform);
    CHECK(fx.bridge.stack(lower)["live"] == false);
    CHECK(refused(Command::RundownNext, none) == none_after);
    CHECK(fx.bridge.program()["item"] == freeform);
    REQUIRE(fx.run(Command::RundownPrevious));
    CHECK(fx.bridge.program()["item"] == reading);

    // A stack named goes on from its own row, and no tab moves.
    REQUIRE(fx.run(Command::RundownPlay, {{"item", pictures[1]}}));
    REQUIRE(fx.run(Command::TabSelect, {{"stack", main}}));
    const std::string console = fx.facade.library_show().session().focused_stack_id();
    const auto on_lower = [&fx, &lower] {
        return fx.bridge.section_of(lower, Section::Program)["item"];
    };
    REQUIRE(fx.run(Command::RundownNext, {{"stack", lower}}));
    CHECK(on_lower() == pictures[2]);
    CHECK(fx.bridge.program()["item"] == reading);
    CHECK(fx.bridge.tab() == main);
    CHECK(fx.facade.library_show().session().focused_stack_id() == console);
    CHECK(refused(Command::RundownNext, {{"stack", lower}}) == none_after);
    REQUIRE(fx.run(Command::RundownPrevious, {{"stack", lower}}));
    CHECK(on_lower() == pictures[1]);
    REQUIRE(fx.run(Command::RundownPrevious, {{"stack", lower}}));
    CHECK(on_lower() == pictures[0]);
    CHECK(refused(Command::RundownPrevious, {{"stack", lower}}) == none_before);
    CHECK(fx.bridge.tab() == main);

    // A clear leaves the stack none of the service's rows to go on from.
    REQUIRE(fx.run(Command::StackClear, {{"stack", main}}));
    CHECK(refused(Command::RundownNext, {{"stack", main}}) == nothing_live);

    REQUIRE(fx.run(Command::ServiceClose));
    CHECK(refused(Command::RundownNext, none)
          == seventhslide::app::refusal::no_service_open().toStdString());
}

TEST_CASE("Bridge: rundown.next cues on a stack with a Preview, and goes on from what the take "
          "puts live",
          "[app][remote][bridge][other-clients][preview]")
{
    SampleFixture fx;
    const std::string main = fx.facade.library_show().session().focused_stack_id();
    REQUIRE(fx.facade.library_show().stacks()->setStackPreview(QString::fromStdString(main), true).isEmpty());
    const auto items = fx.items();
    REQUIRE(items.size() == 8);
    const auto grace = items[0]["id"];
    const auto second = items[1]["id"];
    const auto reading = items[3]["id"];

    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}}));
    CHECK(fx.bridge.preview()["item"] == grace);
    REQUIRE(fx.run(Command::StackTake, {{"stack", main}}));
    CHECK(fx.bridge.program()["item"] == grace);

    // Cued, as rundown.play cues it.
    REQUIRE(fx.run(Command::RundownNext));
    CHECK(fx.bridge.preview()["item"] == second);
    CHECK(fx.bridge.program()["item"] == grace);
    // Until the take, the item after the one live is the same one.
    REQUIRE(fx.run(Command::RundownNext));
    CHECK(fx.bridge.preview()["item"] == second);
    CHECK(fx.bridge.program()["item"] == grace);

    // The take swaps the sides, and it goes on from what went live.
    REQUIRE(fx.run(Command::StackTake, {{"stack", main}}));
    CHECK(fx.bridge.program()["item"] == second);
    CHECK(fx.bridge.preview()["item"] == grace);
    REQUIRE(fx.run(Command::RundownNext));
    CHECK(fx.bridge.preview()["item"] == reading);
    CHECK(fx.bridge.program()["item"] == second);
}

TEST_CASE("Bridge: a stack asked for by name is shown as it is, empty or not",
          "[app][remote][bridge][stacks]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    REQUIRE(fx.run(Command::RundownPlay, {{"item", fx.item_id("Amazing Grace")}}));
    const std::string main = fx.bridge.tab();
    REQUIRE(main != lower);

    const auto empty = fx.bridge.section_of(lower, Section::Program);
    CHECK(empty["stack"] == lower);
    CHECK(empty["content"] == nullptr);
    CHECK(empty["lineCount"] == 0);
    CHECK(fx.bridge.section_of(lower, Section::ProgramLines)["stack"] == lower);
    CHECK(fx.bridge.section_of(lower, Section::ProgramLines)["lines"].empty());
    CHECK(fx.bridge.section_of(main, Section::Program)["title"] == "Amazing Grace");

    // A tab on it shows the stack in front that has something instead.
    REQUIRE(fx.run(Command::TabSelect, {{"stack", lower}}));
    CHECK(fx.bridge.tab() == main);
    CHECK(fx.bridge.program()["title"] == "Amazing Grace");
}

TEST_CASE("Bridge: imageFolder.play plays a folder from the picture asked for",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    REQUIRE(fx.run(Command::ImageFolderPlay,
                   {{"folder", record_uid(fx.facade, "image_folders", fx.lib.image_folder)},
                    {"line", 1}}));
    const auto images = fx.bridge.section(Section::ProgramImages);
    CHECK(images["folderName"] == "Backgrounds");
    CHECK(images["filenames"].size() == 2);
    CHECK(images["index"] == 1);
    CHECK(fx.bridge.program()["line"] == 1);
    CHECK(fx.bridge.program()["filename"] == images["filenames"][1]);
    // Its pictures are there, not among the lines.
    CHECK(fx.bridge.section(Section::ProgramLines)["lines"].empty());
    // A picture has no builds, but build 0 is the picture itself.
    CHECK_FALSE(fx.run(Command::SlideGoTo, {{"line", 0}, {"step", 1}}));
    CHECK(fx.bridge.program()["line"] == 1);
    REQUIRE(fx.run(Command::SlideGoTo, {{"line", 0}, {"step", 0}}));
    CHECK(fx.bridge.program()["line"] == 0);
    CHECK_FALSE(fx.run(Command::ImageFolderPlay, {{"folder", k_unknown_uid}}));

    // One image is a list of one, with no folder.
    REQUIRE(fx.run(Command::ImagePlay, {{"filename", "city.png"}}));
    CHECK(fx.bridge.section(Section::ProgramImages)
          == nlohmann::json{{"folderName", nullptr},
                            {"filenames", nlohmann::json::array({"city.png"})},
                            {"index", 0}});
}

TEST_CASE("Bridge: rundown.play starts an item at the line asked for",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    const nlohmann::json grace = fx.items()[0]["id"];
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}, {"line", 1}}));
    CHECK(fx.bridge.program()["line"] == 1);
    CHECK(fx.bridge.program()["item"] == grace);
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}}));
    CHECK(fx.bridge.program()["line"] == 0);
}

// --- records named by uid -------------------------------------------------

TEST_CASE("Bridge: reading and changing the library from another tab leaves the console alone",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    REQUIRE(fx.run(Command::TabSelect, {{"stack", fx.add_stack("Lower thirds")}}));
    const auto song = record_uid(fx.facade, "songs", fx.lib.first_song);
    const auto bible = record_uid(fx.facade, "bibles", fx.lib.bible);

    const QSignalSpy focused(&fx.facade.library_show(), &ShowConsole::focusedStackChanged);
    REQUIRE(fx.run(Command::SongGet, {{"song", song}}));
    REQUIRE(fx.run(Command::BibleResolve, {{"reference", "John 3:16"}, {"bible", bible}}));
    REQUIRE(fx.run(Command::BibleSuggestBooks, {{"reference", "Jo"}, {"bible", bible}}));
    REQUIRE(fx.run(Command::RundownGetSong, {{"item", fx.item_id("Amazing Grace")}}));
    REQUIRE(fx.run(Command::SongUpdate, {{"song", song}, {"copyright", "Public domain"}}));
    CHECK(focused.isEmpty());
}

TEST_CASE("Bridge: a uid no record has is refused as a record that is gone",
          "[app][remote][bridge]")
{
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    // Well formed or not, a uid that names nothing is answered as a record
    // that has gone, never as another error.
    for (const char* uid : {k_unknown_uid, "not a uid"}) {
        INFO("uid " << uid);
        const auto refused = [&fx](Command c, const nlohmann::json& args) {
            const auto result = fx.bridge.invoke(c, args);
            CHECK_FALSE(result.ok);
            CHECK(result.code == seventhslide::remote::ErrorCode::NotFound);
            return result.error;
        };
        CHECK(refused(Command::SongPlay, {{"song", uid}}) == refusal::song_gone().toStdString());
        CHECK(refused(Command::FreeformPlay, {{"freeform", uid}})
              == refusal::freeform_gone().toStdString());
        CHECK(refused(Command::WebPagePlay, {{"page", uid}})
              == refusal::web_page_gone().toStdString());
        CHECK(refused(Command::ImageFolderPlay, {{"folder", uid}})
              == refusal::folder_gone().toStdString());
        CHECK(refused(Command::ServiceOpen, {{"service", uid}})
              == refusal::service_gone().toStdString());
        CHECK(refused(Command::ServiceDelete, {{"service", uid}})
              == refusal::service_gone().toStdString());
        CHECK(refused(Command::RundownRemove, {{"item", uid}})
              == refusal::service_item_gone().toStdString());
        CHECK(refused(Command::RundownPlay, {{"item", uid}})
              == refusal::service_item_gone().toStdString());
        CHECK(refused(Command::RundownMove, {{"item", uid}, {"index", 0}})
              == refusal::service_item_gone().toStdString());
        CHECK(refused(Command::RundownSetStack, {{"item", uid}, {"stack", ""}})
              == refusal::service_item_gone().toStdString());
        CHECK(refused(Command::BibleResolve, {{"reference", "John 3:16"}, {"bible", uid}})
              == refusal::bible_gone().toStdString());
        CHECK(refused(Command::VideoPlay, {{"filename", uid}})
              == refusal::media_file_gone().toStdString());
        CHECK(refused(Command::LiveSourcePlay, {{"source", uid}})
              == refusal::live_source_gone().toStdString());
        CHECK(refused(Command::OutputBlank, {{"output", uid}})
              == refusal::output_gone().toStdString());
    }
    // A uid is one table's: a Bible's names no song.
    const auto bible = record_uid(fx.facade, "bibles", fx.lib.bible);
    const auto by_bible = fx.bridge.invoke(Command::SongPlay, {{"song", bible}});
    CHECK_FALSE(by_bible.ok);
    CHECK(by_bible.error == refusal::song_gone().toStdString());
    // Nothing changed: the service that was open still is, whole.
    CHECK(fx.facade.library_show().rundown()->serviceId() == fx.lib.service);
    CHECK(fx.titles().size() == 8);
}

TEST_CASE("Bridge: a list of items with one uid no item has is refused whole",
          "[app][remote][bridge][stacks]")
{
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    const auto grace = fx.item_id("Amazing Grace");
    const auto reading = fx.item_id("John 3:16-17");

    const auto linked = fx.bridge.invoke(Command::RundownLink,
                                         {{"items", {grace, reading, k_unknown_uid}}});
    CHECK_FALSE(linked.ok);
    CHECK(linked.error == refusal::items_gone().toStdString());
    CHECK(fx.items()[0]["alsoPlay"].empty());

    const auto start = fx.titles();
    std::vector<std::string> reversed;
    for (const auto& item : fx.items()) {
        reversed.insert(reversed.begin(), item["id"].get<std::string>());
    }
    // One that names no item, one named twice, and one left out.
    for (const auto& last : {std::string(k_unknown_uid), reversed.front()}) {
        reversed.back() = last;
        CHECK_FALSE(fx.run(Command::RundownReorder, {{"items", reversed}}));
    }
    reversed.pop_back();
    CHECK_FALSE(fx.run(Command::RundownReorder, {{"items", reversed}}));
    CHECK(fx.titles() == start);
}

TEST_CASE("Bridge: an item's uid names it wherever it moves in the rundown",
          "[app][remote][bridge][stacks]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto welcome = fx.item_id("Welcome");

    REQUIRE(fx.run(Command::RundownMove, {{"item", grace}, {"index", 1}}));
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", grace}, {"stack", lower}}));
    CHECK(fx.items()[1]["id"] == grace);
    CHECK(fx.items()[1]["stack"] == lower);

    std::vector<std::string> reversed;
    for (const auto& item : fx.items()) {
        reversed.insert(reversed.begin(), item["id"].get<std::string>());
    }
    REQUIRE(fx.run(Command::RundownReorder, {{"items", reversed}}));
    REQUIRE(fx.titles().front() == "Welcome");
    REQUIRE(fx.run(Command::RundownRemove, {{"item", welcome}}));
    const auto left = fx.titles();
    CHECK(std::ranges::find(left, "Welcome") == left.end());
}

TEST_CASE("Bridge: an item of a service that is not open is refused as gone",
          "[app][remote][bridge][stacks]")
{
    namespace refusal = seventhslide::app::refusal;
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto reading = fx.item_id("John 3:16-17");
    const auto start = fx.titles();

    // Another service open, with a row of its own.
    REQUIRE(fx.run(Command::ServiceOpen,
                   {{"service", record_uid(fx.facade, "services", fx.lib.other_service)}}));
    REQUIRE(fx.run(Command::RundownAddSong,
                   {{"song", record_uid(fx.facade, "songs", fx.lib.first_song)}}));
    const auto own = fx.item_id("Amazing Grace");

    const auto refused = [&fx](Command c, const nlohmann::json& args) {
        const auto result = fx.bridge.invoke(c, args);
        CHECK_FALSE(result.ok);
        return result.error;
    };
    CHECK(refused(Command::RundownRemove, {{"item", grace}})
          == refusal::service_item_gone().toStdString());
    CHECK(refused(Command::RundownSetStack, {{"item", grace}, {"stack", lower}})
          == refusal::service_item_gone().toStdString());
    CHECK(refused(Command::RundownUnlink, {{"item", grace}})
          == refusal::service_item_gone().toStdString());
    CHECK(refused(Command::RundownLink, {{"items", {own, reading}}})
          == refusal::items_gone().toStdString());
    (void)refused(Command::RundownReorder, {{"items", {grace}}});
    REQUIRE(fx.items().size() == 1);
    CHECK(fx.items()[0]["alsoPlay"].empty());

    // The first service, opened again, is as it was.
    REQUIRE(fx.run(Command::ServiceOpen,
                   {{"service", record_uid(fx.facade, "services", fx.lib.service)}}));
    CHECK(fx.titles() == start);
    CHECK(fx.items()[0]["id"] == grace);
    CHECK(fx.items()[0]["stack"] == nullptr);
}

TEST_CASE("Bridge: library_page browses into a folder by its uid", "[app][remote][bridge]")
{
    SampleFixture fx;
    seventhslide::remote::LibraryQuery q;
    q.kind = "images";
    const auto top = fx.bridge.library_page(q)["rows"];
    const auto backgrounds = row_where(top, "name", "Backgrounds");
    CHECK(backgrounds
          == nlohmann::json{{"type", "folder"},
                            {"id", record_uid(fx.facade, "image_folders", fx.lib.image_folder)},
                            {"name", "Backgrounds"}});

    q.folder = backgrounds["id"].get<std::string>();
    const auto inside = fx.bridge.library_page(q)["rows"];
    REQUIRE(inside.size() == 2);
    CHECK(row_where(inside, "filename", "ocean.png")["type"] == "item");
    (void)row_where(inside, "filename", "forest.png");

    // A Bible's books are listed under its uid.
    q = {};
    q.kind = "bible-books";
    q.bible = record_uid(fx.facade, "bibles", fx.lib.bible);
    const auto books = fx.bridge.library_page(q)["rows"];
    REQUIRE(books.size() == 2);
    (void)row_where(books, "book", "Psalms");
    (void)row_where(books, "book", "John");
    q.kind = "bible-chapters";
    q.book = "John";
    CHECK(fx.bridge.library_page(q)["rows"]
          == nlohmann::json::array({{{"type", "item"}, {"chapter", 3}}}));
    q.kind = "bible-verses";
    q.chapter = 3;
    const auto verses = fx.bridge.library_page(q)["rows"];
    REQUIRE(verses.size() == 3);
    CHECK(verses[2]
          == nlohmann::json{{"type", "item"},
                            {"verse", 18},
                            {"text", "Whoever believes in him is not condemned."}});
}

TEST_CASE("Bridge: library_page lists nothing in a folder or Bible that has gone",
          "[app][remote][bridge]")
{
    SampleFixture fx;
    const auto bible = record_uid(fx.facade, "bibles", fx.lib.bible);
    for (const char* kind : {"images", "videos", "audio", "freeform", "web-pages", "bible-books",
                             "bible-chapters", "bible-verses"}) {
        INFO("kind " << kind);
        const bool of_bible = std::string_view(kind).starts_with("bible-");
        seventhslide::remote::LibraryQuery q;
        q.kind = kind;
        if (of_bible) {
            q.bible = bible;
            q.book = "John";
            q.chapter = 3;
        }
        // Where it is asked for, the list has rows: none below is for want
        // of them.
        REQUIRE_FALSE(fx.bridge.library_page(q)["rows"].empty());

        (of_bible ? q.bible : q.folder) = k_unknown_uid;
        const auto page = fx.bridge.library_page(q);
        CHECK(page["rows"].empty());
        CHECK(page["total"] == 0);
    }
}

TEST_CASE("Bridge: rows and sections name records by the uid the library holds",
          "[app][remote][bridge]")
{
    SampleFixture fx;
    seventhslide::remote::LibraryQuery q;
    q.kind = "songs";
    CHECK(row_where(fx.bridge.library_page(q)["rows"], "title", "Amazing Grace")["id"]
          == record_uid(fx.facade, "songs", fx.lib.first_song));
    q.kind = "bibles";
    CHECK(row_where(fx.bridge.library_page(q)["rows"], "name", "Sample Bible")["id"]
          == record_uid(fx.facade, "bibles", fx.lib.bible));
    q.kind = "freeform";
    const auto freeform = fx.bridge.library_page(q)["rows"];
    CHECK(row_where(freeform, "name", "Announcements")["id"]
          == record_uid(fx.facade, "freeform_folders", fx.lib.freeform_folder));
    CHECK(row_where(freeform, "name", "Welcome")["id"]
          == record_uid(fx.facade, "freeform_items", fx.lib.freeform));
    q.kind = "web-pages";
    const auto countdown = row_where(fx.bridge.library_page(q)["rows"], "name", "Countdown");
    const auto pages = fx.facade.webLibrary()->repo()->list_items_in_folder(std::nullopt);
    const auto page = std::ranges::find(pages, std::string("Countdown"),
                                        &seventhslide::model::WebPage::name);
    REQUIRE(page != pages.end());
    REQUIRE(page->id);
    CHECK(countdown["id"] == record_uid(fx.facade, "web_pages", *page->id));

    CHECK(row_where(services(fx.bridge), "name", "Sunday Service")["id"]
          == record_uid(fx.facade, "services", fx.lib.service));
    CHECK(fx.bridge.section(Section::Rundown)["service"]["id"]
          == record_uid(fx.facade, "services", fx.lib.service));

    // The rundown's rows, and the rows each plays with.
    const auto& held = fx.facade.library_show().session().service_items();
    REQUIRE(held.size() == fx.items().size());
    for (std::size_t i = 0; i < held.size(); ++i) {
        REQUIRE(held[i].item_id);
        CHECK(fx.items()[i]["id"] == record_uid(fx.facade, "service_items", *held[i].item_id));
    }
    // Linked items play on stacks of their own.
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto reading = fx.item_id("John 3:16-17");
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", lower}}));
    REQUIRE(fx.run(Command::RundownLink, {{"items", {grace, reading}}}));
    CHECK(fx.items()[0]["alsoPlay"] == nlohmann::json::array({reading}));

    // A passage is resolved against the Bible the uid names, and says so.
    const auto bible = record_uid(fx.facade, "bibles", fx.lib.bible);
    const auto resolved = fx.bridge.invoke(Command::BibleResolve,
                                           {{"reference", "John 3:16"}, {"bible", bible}});
    REQUIRE(resolved.ok);
    CHECK(resolved.data
          == nlohmann::json{
              {"found", true},
              {"bible", bible},
              {"book", "John"},
              {"chapter", 3},
              {"verseStart", 16},
              {"verseEnd", 16},
              {"reference", "John 3:16"},
              {"verses",
               nlohmann::json::array(
                   {{{"verse", 16},
                     {"text", "For God so loved the world, that he gave his only Son."}}})}});
    // One that names no passage is answered, not refused.
    const auto none = fx.bridge.invoke(Command::BibleResolve,
                                       {{"reference", "Nowhere 3:16"}, {"bible", bible}});
    REQUIRE(none.ok);
    CHECK(none.data.at("found") == false);
    CHECK_FALSE(none.data.at("message").get<std::string>().empty());
}

// --- audio, web pages, live sources ----------------------------------------

TEST_CASE("Bridge: library_page lists audio, and web pages with their folders",
          "[app][remote][bridge]")
{
    SampleFixture fx;
    seventhslide::remote::LibraryQuery q;
    q.kind = "audio";
    const auto audio = fx.bridge.library_page(q)["rows"];
    REQUIRE(audio.size() == 3);
    CHECK(audio[0]["name"] == "Preludes");
    CHECK(audio[1]["filename"] == "Gathering pad.wav");
    CHECK(audio[2]["title"] == "Postlude.flac");

    q.kind = "web-pages";
    const auto web = fx.bridge.library_page(q)["rows"];
    REQUIRE(web.size() == 3);
    CHECK(web[0]["name"] == "Announcements");
    CHECK(web[0]["type"] == "folder");
    CHECK(web[1]["name"] == "Countdown");
    CHECK(web[1]["url"] == "https://example.com/countdown");
    CHECK(web[1]["id"].get<std::string>().size() == 32);
    // The still is named by the page's look.
    CHECK_FALSE(web[1]["revision"].get<std::string>().empty());

    q.query = "welcome";
    const auto found = fx.bridge.library_page(q)["rows"];
    REQUIRE(found.size() == 1);
    CHECK(found[0]["name"] == "Welcome slides");
}

TEST_CASE("Bridge: reading the Live tab looks for sources for a while",
          "[app][remote][bridge][live]")
{
    seventhslide::test::QtBootstrap qt;
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    Remote bridge{facade};
    auto* live = facade.liveLibrary();
    live->set_finder([] {
        return std::vector<seventhslide::model::LiveSource>{{"ndi", "STAGE (Camera 1)", ""},
                                                            {"ndi", "STAGE (Camera 2)", ""}};
    });
    REQUIRE_FALSE(live->searching());

    seventhslide::remote::LibraryQuery q;
    q.kind = "live-sources";
    const auto rows = bridge.library_page(q)["rows"];
    CHECK(live->searching());
    REQUIRE(rows.size() == 2);
    CHECK(rows[0]["name"] == "STAGE (Camera 1)");
    CHECK(rows[0]["kind"] == "ndi");
    CHECK(rows[0]["id"] == "ndi:STAGE (Camera 1)");
    CHECK(rows[0]["revision"].is_number_integer());
    q.query = "camera 2";
    CHECK(bridge.library_page(q)["rows"].size() == 1);

    // The lease runs out unless read again; the console's tab keeps its own.
    // Its timer fires when the event loop next gets to it, which on a busy
    // computer can be well past its millisecond.
    live->keep_searching_for(std::chrono::milliseconds(1));
    CHECK(QTest::qWaitFor([&] { return !live->searching(); }, 5000));
    live->setSearching(true);
    live->keep_searching_for(std::chrono::milliseconds(1));
    QTest::qWait(20);
    CHECK(live->searching());
    // With neither, it rests: at once, or once a lease the event loop has
    // not got to yet runs out.
    live->setSearching(false);
    CHECK(QTest::qWaitFor([&] { return !live->searching(); }, 5000));
}

TEST_CASE("Bridge: audio, a web page and a live source play on the remote's tab",
          "[app][remote][bridge][live]")
{
    seventhslide::test::QtBootstrap qt;
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    facade.set_outputs({make_output("Main")});
    seventhslide::test::FakeWebRenderers renderers;
    facade.set_web_renderer_factory(renderers.factory());
    seventhslide::test::FakeLiveReceivers receivers;
    facade.set_live_receiver_factory(receivers.factory());
    facade.liveLibrary()->set_finder([] {
        return std::vector<seventhslide::model::LiveSource>{{"ndi", "STAGE (Camera 1)", ""}};
    });
    Remote bridge{facade};
    const auto run = [&bridge](Command c, const nlohmann::json& args = nlohmann::json::object()) {
        const auto result = bridge.invoke(c, args);
        INFO(result.error);
        return result.ok;
    };

    // One the library does not have is refused, not played as silence.
    CHECK_FALSE(run(Command::AudioPlay, {{"filename", "hymn.mp3"}}));
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Audio, "hymn.mp3", "hymn.mp3");
    REQUIRE(run(Command::AudioPlay, {{"filename", "hymn.mp3"}}));
    CHECK(bridge.program()["content"] == "audio");

    const auto saved = facade.webLibrary()->savePage(
        -1, {{QStringLiteral("name"), QStringLiteral("Countdown")},
             {QStringLiteral("url"), QStringLiteral("example.com/countdown")}});
    const auto page = saved.value(QStringLiteral("id")).toLongLong();
    REQUIRE(page > 0);
    REQUIRE(run(Command::WebPagePlay, {{"page", record_uid(facade, "web_pages", page)}}));
    auto program = bridge.program();
    CHECK(program["content"] == "web");
    CHECK(program["web"]
          == nlohmann::json{{"url", "https://example.com/countdown"},
                            {"loading", false},
                            {"problem", nullptr},
                            {"canGoBack", false}});
    CHECK(program["playback"] == nullptr);
    CHECK(program["pictureRevision"].is_number_integer());
    CHECK_FALSE(run(Command::WebPageBack));
    // A link followed on it, and back.
    REQUIRE(renderers.last() != nullptr);
    renderers.last()->follow(QUrl(QStringLiteral("https://example.com/more")));
    CHECK(bridge.program()["web"]["url"] == "https://example.com/more");
    CHECK(bridge.program()["web"]["canGoBack"] == true);
    REQUIRE(run(Command::WebPageBack));
    CHECK(bridge.program()["web"]["url"] == "https://example.com/countdown");
    CHECK(run(Command::WebPageReload));
    CHECK_FALSE(run(Command::WebPagePlay, {{"page", k_unknown_uid}}));

    // A source is named by its id in the library's list.
    seventhslide::remote::LibraryQuery q;
    q.kind = "live-sources";
    const auto source = bridge.library_page(q)["rows"][0]["id"];
    REQUIRE(run(Command::LiveSourcePlay, {{"source", source}}));
    program = bridge.program();
    CHECK(program["content"] == "live");
    CHECK(program["web"] == nullptr);
    CHECK(program["liveSource"] == nlohmann::json{{"problem", nullptr}, {"lost", false}});
    CHECK(program["pictureRevision"].is_number_integer());
    // An id with no kind is none.
    for (const char* none : {"STAGE (Camera 1)", ":", ""}) {
        INFO(none);
        CHECK_FALSE(run(Command::LiveSourcePlay, {{"source", none}}));
    }
    CHECK(bridge.program()["content"] == "live");
    // One not on the network now plays, as the console plays a saved one:
    // it shows when it comes.
    CHECK(run(Command::LiveSourcePlay, {{"source", "ndi:STAGE (Camera 2)"}}));
}

TEST_CASE("Bridge: a stream's passphrase is never sent, and its id still names it",
          "[app][remote][bridge][live]")
{
    SampleFixture fx;
    seventhslide::test::FakeLiveReceivers receivers;
    fx.facade.set_live_receiver_factory(receivers.factory());
    auto* live = fx.facade.liveLibrary();
    live->set_finder([] { return std::vector<seventhslide::model::LiveSource>{}; });
    const std::string address = "srt://stage.local:9000?passphrase=first-phrase";
    // Two that differ by their passphrase alone.
    REQUIRE(live->saveStream({}, QStringLiteral("Hall"), QString::fromStdString(address))
                .contains(QStringLiteral("key")));
    REQUIRE(live->saveStream({}, QStringLiteral("Lobby"),
                             QStringLiteral("srt://stage.local:9000?passphrase=second-phrase"))
                .contains(QStringLiteral("key")));

    seventhslide::remote::LibraryQuery q;
    q.kind = "live-sources";
    const auto page = fx.bridge.library_page(q);
    CHECK(page.dump().find("-phrase") == std::string::npos);
    const auto hall = row_where(page["rows"], "name", "Hall");
    const auto lobby = row_where(page["rows"], "name", "Lobby");
    CHECK(hall["id"] != lobby["id"]);

    REQUIRE(fx.run(Command::LiveSourcePlay, {{"source", hall["id"]}}));
    REQUIRE(receivers.last() != nullptr);
    CHECK(receivers.last()->source_.url == address);
    REQUIRE(fx.run(Command::RundownAddLiveSource, {{"source", hall["id"]}}));
    CHECK(fx.titles().back() == "Hall");
    for (const Section s : seventhslide::remote::all_sections()) {
        CHECK(fx.bridge.section(s).dump().find("-phrase") == std::string::npos);
    }
    // One nobody saved is no source, though the address is right.
    CHECK_FALSE(fx.run(Command::LiveSourcePlay, {{"source", "stream:srt://stage.local:9001"}}));
}

TEST_CASE("Bridge: a live source's still and a web page's are thumbnails",
          "[app][remote][bridge][live]")
{
    seventhslide::test::QtBootstrap qt;
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    seventhslide::test::FakeLiveReceivers receivers;
    facade.set_live_receiver_factory(receivers.factory());
    auto* live = facade.liveLibrary();
    live->set_finder([] {
        return std::vector<seventhslide::model::LiveSource>{{"ndi", "STAGE (Camera 1)", ""}};
    });
    live->setSearching(true);
    Remote bridge{facade};

    seventhslide::remote::ThumbRequest r;
    r.kind = "live-source";
    r.name = "ndi:STAGE (Camera 1)";
    r.width = 160;
    const auto pending = bridge.thumb(r);
    REQUIRE(pending.encode);
    const auto still = pending.encode();
    CHECK(still.ok);
    CHECK(still.mime == "image/jpeg");
    r.name = "ndi:Nothing";
    CHECK_FALSE(bridge.thumb(r).encode);

    // A page that names nothing has no still.
    r = {};
    r.kind = "web-page";
    r.name = k_unknown_uid;
    CHECK_FALSE(bridge.thumb(r).encode);
    r.kind = "freeform";
    CHECK_FALSE(bridge.thumb(r).encode);
    live->setSearching(false);
}

TEST_CASE("Bridge: a slide's build steps reach the remote and the controller", "[app][remote][builds]")
{
    LiveFixture fx;
    // A slide whose box comes in on the first click and goes on the second.
    auto doc = seventhslide::freeform::make_document("Builds", {"out-Main"});
    seventhslide::freeform::Object box;
    box.id = "box";
    box.type = seventhslide::canvas::ObjectType::Text;
    box.text = "Potluck";
    box.w = 400;
    box.h = 100;
    seventhslide::canvas::Animation in;
    in.order = 1;
    in.effect = seventhslide::canvas::AnimationEffect::Fade;
    seventhslide::canvas::Animation out = in;
    out.order = 2;
    out.effect = seventhslide::canvas::AnimationEffect::FadeOut;
    box.animations = {in, out};
    doc.decks[0].slides[0].objects = {box};
    seventhslide::session::LiveFreeformContent live;
    live.name = "Builds";
    live.document = doc;
    fx.facade.library_show().session().play_freeform(std::move(live));

    auto* program = fx.facade.library_show().program();
    CHECK(program->step_count() == 3);
    CHECK(program->currentStep() == 0);
    nlohmann::json body = fx.bridge.program();
    CHECK(body["step"] == 0);
    CHECK(body["stepCount"] == 3);

    // Next is a step, on the same slide.
    REQUIRE(fx.bridge.invoke(Command::SlideNext, nlohmann::json::object()).ok);
    body = fx.bridge.program();
    CHECK(body["step"] == 1);
    CHECK(body["line"] == 0);

    // The controller's line map: the slide's steps, and the live one.
    auto* map = fx.facade.library_show().program()->lines();
    map->reload();
    REQUIRE(map->rowCount() == 1);
    CHECK(map->data(map->index(0), seventhslide::app::LineMapModel::StepsRole).toInt() == 3);
    CHECK(map->data(map->index(0), seventhslide::app::LineMapModel::CurrentStepRole).toInt() == 1);

    // A client goes to a step as the mark does, and to none the slide lacks.
    REQUIRE(fx.bridge.invoke(Command::SlideGoTo, {{"line", 0}, {"step", 2}}).ok);
    CHECK(fx.bridge.program()["step"] == 2);
    const auto past = fx.bridge.invoke(Command::SlideGoTo, {{"line", 0}, {"step", 3}});
    CHECK_FALSE(past.ok);
    CHECK(past.error == SessionRemoteBridge::tr("That line or build is not in what is showing.")
                            .toStdString());
    CHECK(fx.bridge.program()["step"] == 2);
    REQUIRE(fx.bridge.invoke(Command::SlideGoTo, {{"line", 0}, {"step", 1}}).ok);
    CHECK(fx.bridge.program()["step"] == 1);

    // A mark on the thumbnail goes to its step.
    REQUIRE(program->jumpToStep(0, 2));
    CHECK(program->currentStep() == 2);
    CHECK_FALSE(program->jumpToStep(0, 3));
}

namespace {

/// A facade with one output and a library, whose Main stack has a Preview
/// and whose Lobby stack, in front of it, has none.
struct PreviewFixture {
    seventhslide::test::QtBootstrap qt_;
    SessionFacade facade;
    std::string main;
    std::string lobby;

    PreviewFixture()
    {
        REQUIRE(facade.open_memory_database());
        facade.set_outputs({make_output("Main")});
        REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lobby"), QStringLiteral("info")).isEmpty());
        const auto stacks = facade.library_show().stacks()->stacks();
        main = stacks.front().toMap().value(QStringLiteral("id")).toString().toStdString();
        lobby = stacks.back().toMap().value(QStringLiteral("id")).toString().toStdString();
        REQUIRE(facade.library_show().stacks()->setStackPreview(QString::fromStdString(main), true).isEmpty());
        facade.library_show().stacks()->setFocusedStackId(QString::fromStdString(main));
    }

    [[nodiscard]] const seventhslide::session::StackRuntime& program() const
    {
        return *facade.library_show().session().runtime({main});
    }
    [[nodiscard]] const seventhslide::session::StackRuntime& preview() const
    {
        return *facade.library_show().session().runtime({main, seventhslide::session::StackSide::Preview});
    }
};

}  // namespace

TEST_CASE("Bridge: the preview sections are the tab's Preview, as the live ones are its Program",
          "[app][remote][bridge][preview]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};

    // Nothing cued: there is a Preview, empty.
    CHECK(bridge.stack(fx.main)["hasPreview"] == true);
    auto preview = bridge.preview();
    CHECK(preview["content"] == nullptr);
    CHECK(preview["stack"] == fx.main);

    fx.facade.library_show().live()->play_song(demo_song());
    preview = bridge.preview();
    const auto program = bridge.program();
    CHECK(preview["content"] == "song");
    CHECK(preview["stack"] == fx.main);
    CHECK(preview["title"] == "Test Song");
    CHECK(preview["lineCount"].get<int>() > 0);
    CHECK(preview["line"] == 0);
    CHECK(preview["slideText"]["text"] == "Praise to the Lord\nThe Almighty");
    CHECK(program["lineCount"] == 0);
    CHECK(program["line"] == nullptr);
    CHECK(program["slideText"] == nullptr);
    // Each field the one has of its side, the other has of its own.
    CHECK(keys_of(preview) == keys_of(program));

    const auto lines = bridge.section(Section::PreviewLines);
    CHECK(lines["stack"] == fx.main);
    CHECK(lines["build"] == fx.preview().build_id());
    CHECK(lines["lines"].size() == static_cast<std::size_t>(preview["lineCount"].get<int>()));
    CHECK(lines["next"].size() == lines["lines"].size());
    CHECK(bridge.section(Section::ProgramLines)["lines"].empty());
    CHECK(bridge.section(Section::PreviewImages)["filenames"].empty());

    // A stack without a Preview has none to describe.
    fx.facade.library_show().stacks()->armSendTo(QString::fromStdString(fx.lobby));
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(bridge.invoke(Command::TabSelect, {{"stack", fx.lobby}}).ok);
    CHECK(bridge.stack(fx.lobby)["hasPreview"] == false);
    preview = bridge.preview();
    CHECK(preview["content"] == nullptr);
    CHECK(keys_of(preview) == keys_of(program));
    CHECK(bridge.section(Section::PreviewLines)["lines"].empty());
}

TEST_CASE("Bridge: the stacks section says what is cued, and the show's this computer's Fade length",
          "[app][remote][bridge][preview]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};
    fx.facade.library_show().live()->play_song(demo_song());

    const auto main = bridge.stack(fx.main);
    CHECK(main["cued"] == true);
    CHECK(main["live"] == false);
    CHECK(main["hasPreview"] == true);
    const auto lobby = bridge.stack(fx.lobby);
    CHECK(lobby["cued"] == false);
    CHECK(lobby["live"] == false);
    CHECK(lobby["hasPreview"] == false);

    // The take's Fade, which show.setTakeFade sets and the section follows.
    CHECK(bridge.section(Section::Show)["takeFadeMs"] == 500);
    REQUIRE(bridge.invoke(Command::ShowSetTakeFade, {{"durationMs", 1500}}).ok);
    CHECK(bridge.section(Section::Show)["takeFadeMs"] == 1500);
    CHECK(fx.facade.library_show().stacks()->takeFadeMs() == 1500);
}

TEST_CASE("Bridge: a side names the Preview for moving through it and its media",
          "[app][remote][bridge][preview]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};
    fx.facade.library_show().live()->play_song(demo_song());
    fx.facade.library_show().live()->play_song(demo_song(), seventhslide::session::Land::Live);

    // Named, the Preview moves, as the Program does unnamed: the same song,
    // the same moves, the same lines.
    REQUIRE(bridge.invoke(Command::SlideNext, {{"side", "preview"}}).ok);
    const int next = fx.preview().player().line_cursor();
    CHECK(next > 0);
    CHECK(fx.program().player().line_cursor() == 0);
    REQUIRE(bridge.invoke(Command::SlidePrevious, {{"side", "preview"}}).ok);
    const int back = fx.preview().player().line_cursor();
    CHECK(back < next);
    REQUIRE(bridge.invoke(Command::SlideNext, nlohmann::json::object()).ok);
    CHECK(fx.program().player().line_cursor() == next);
    REQUIRE(bridge.invoke(Command::SlidePrevious, {{"side", "program"}}).ok);
    CHECK(fx.program().player().line_cursor() == back);
    CHECK(fx.preview().player().line_cursor() == back);
    // Back to the start of each, for what follows.
    REQUIRE(bridge.invoke(Command::SlideGoTo, {{"line", 0}, {"side", "preview"}}).ok);
    REQUIRE(bridge.invoke(Command::SlideGoTo, {{"line", 0}}).ok);
    REQUIRE(bridge.invoke(Command::SlideGoTo, {{"line", 1}, {"side", "preview"}}).ok);
    CHECK(fx.preview().player().line_cursor() == 1);
    CHECK(bridge.preview()["line"] == 1);
    REQUIRE(bridge.invoke(Command::SlideGoTo, {{"line", 1}, {"side", "program"}}).ok);
    CHECK(fx.program().player().line_cursor() == 1);
    // A build is the side's too. A song's line has one build, build 0: the
    // line itself.
    CHECK_FALSE(
        bridge.invoke(Command::SlideGoTo, {{"line", 0}, {"step", 1}, {"side", "preview"}}).ok);
    CHECK(fx.preview().player().line_cursor() == 1);
    REQUIRE(bridge.invoke(Command::SlideGoTo, {{"line", 0}, {"step", 0}, {"side", "preview"}}).ok);
    CHECK(fx.preview().player().line_cursor() == 0);
    CHECK(fx.program().player().line_cursor() == 1);

    // Video cued: its transport drives the Preview's, and the Program has none.
    REQUIRE(fx.facade.library()->createService(QStringLiteral("Media")) > 0);
    REQUIRE(add_video(*fx.facade.library_show().rundown(), QStringLiteral("clip.mp4")));
    REQUIRE(fx.facade.library_show().live()->selectServiceItem(0));
    REQUIRE(fx.preview().has_transport());
    CHECK_FALSE(bridge.invoke(Command::PlaybackPlay, nlohmann::json::object()).ok);
    REQUIRE(bridge.invoke(Command::PlaybackPlay, {{"side", "preview"}}).ok);
    CHECK(bridge.preview()["playback"]["playing"] == true);
    REQUIRE(bridge.invoke(Command::PlaybackPause, {{"side", "preview"}}).ok);
    CHECK(bridge.preview()["playback"]["playing"] == false);
    REQUIRE(bridge.invoke(Command::PlaybackSeek, {{"positionSec", 4.0}, {"side", "preview"}}).ok);
    CHECK(bridge.preview()["playback"]["positionSec"] == 4.0);
    REQUIRE(bridge.invoke(Command::PlaybackRestart, {{"side", "preview"}}).ok);
    CHECK(bridge.preview()["playback"]["playing"] == true);
    CHECK(bridge.program()["playback"] == nullptr);

    // A stack with no Preview refuses one.
    fx.facade.library_show().stacks()->armSendTo(QString::fromStdString(fx.lobby));
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(bridge.invoke(Command::TabSelect, {{"stack", fx.lobby}}).ok);
    const auto refused = bridge.invoke(Command::SlideNext, {{"side", "preview"}});
    CHECK_FALSE(refused.ok);
    CHECK(refused.error == seventhslide::app::refusal::no_preview().toStdString());
}

TEST_CASE("Bridge: stack.take takes what is cued, by the theme's way or the one named",
          "[app][remote][bridge][preview]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(bridge.invoke(Command::StackTake, {{"stack", fx.main}}).ok);
    CHECK(fx.program().song().title == "Test Song");
    CHECK_FALSE(fx.preview().occupied());
    CHECK(bridge.preview()["content"] == nullptr);
    CHECK(bridge.program()["content"] == "song");
    // Nothing cued: what is live goes back to the Preview, and on again.
    REQUIRE(bridge.invoke(Command::StackTake, {{"stack", fx.main}}).ok);
    CHECK_FALSE(fx.program().occupied());
    CHECK(fx.preview().song().title == "Test Song");
    CHECK(bridge.preview()["content"] == "song");
    CHECK(bridge.program()["content"] == nullptr);
    REQUIRE(bridge.invoke(Command::StackTake, {{"stack", fx.main}}).ok);
    CHECK(fx.program().song().title == "Test Song");
    CHECK_FALSE(fx.preview().occupied());

    // By one of its own, as Transition's menu names it.
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(bridge.invoke(Command::StackTake, {{"stack", fx.main},
                                                {"transition", "push"},
                                                {"durationMs", 800},
                                                {"direction", "left"}})
                .ok);
    CHECK(fx.facade.library_show().session().transition_ms_on(fx.main) == 800);
    // What was live went back.
    CHECK(fx.preview().occupied());

    // What it is not told cannot be guessed: an unknown name, or a length
    // with no transition.
    fx.facade.library_show().live()->play_song(demo_song());
    CHECK_FALSE(bridge.invoke(Command::StackTake, {{"stack", fx.main}, {"transition", "swirl"}}).ok);
    CHECK_FALSE(bridge.invoke(Command::StackTake,
                              {{"stack", fx.main}, {"transition", "push"}, {"direction", "inward"}})
                    .ok);
    CHECK_FALSE(bridge.invoke(Command::StackTake, {{"stack", fx.main}, {"durationMs", 300}}).ok);
    CHECK_FALSE(bridge.invoke(Command::StackTake, {{"stack", fx.main}, {"easing", "linear"}}).ok);
    CHECK(fx.preview().occupied());
    CHECK_FALSE(bridge.invoke(Command::StackTake, {{"stack", fx.lobby}}).ok);

    // Neither side holds anything: nothing to take.
    REQUIRE(fx.facade.library_show().stacks()->clearStack(QString::fromStdString(fx.main)).isEmpty());
    REQUIRE(fx.facade.library_show().stacks()->clearPreview(QString::fromStdString(fx.main)).isEmpty());
    CHECK_FALSE(bridge.invoke(Command::StackTake, {{"stack", fx.main}}).ok);
}

TEST_CASE("Bridge: a take from the remote trades the Controller's sides only on the stack it shows",
          "[app][remote][bridge][preview][scroll]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};
    QSignalSpy swapping(&fx.facade.library_show(), &ShowConsole::focusedSidesSwapping);
    fx.facade.library_show().live()->play_song(demo_song(), seventhslide::session::Land::Live);
    fx.facade.library_show().live()->play_song(demo_song());

    // The console shows Main, as the remote does: said once, the console's
    // focus back on Main by then.
    QString focused_then;
    QObject::connect(&fx.facade.library_show(), &ShowConsole::focusedSidesSwapping,
                     [&] { focused_then = fx.facade.library_show().stacks()->focusedStackId(); });
    REQUIRE(bridge.invoke(Command::StackTake, {{"stack", fx.main}}).ok);
    CHECK(swapping.count() == 1);
    CHECK(focused_then.toStdString() == fx.main);

    // The console on the Lobby: the remote's take on Main trades nothing the
    // Controller shows.
    fx.facade.library_show().stacks()->armSendTo(QString::fromStdString(fx.lobby));
    fx.facade.library_show().live()->play_song(demo_song());
    fx.facade.library_show().stacks()->setFocusedStackId(QString::fromStdString(fx.lobby));
    REQUIRE(fx.facade.library_show().stacks()->focusedStackId().toStdString() == fx.lobby);
    REQUIRE(fx.preview().occupied());
    REQUIRE(bridge.invoke(Command::StackTake, {{"stack", fx.main}}).ok);
    CHECK(swapping.count() == 1);
    CHECK(fx.facade.library_show().stacks()->focusedStackId().toStdString() == fx.lobby);

    // The remote on the Lobby's tab, the console on Main: the remote's take
    // on Main is on the stack the Controller shows, so it trades there,
    // once the console's focus is back.
    fx.facade.library_show().stacks()->setFocusedStackId(QString::fromStdString(fx.main));
    REQUIRE(bridge.invoke(Command::TabSelect, {{"stack", fx.lobby}}).ok);
    REQUIRE(fx.facade.library_show().stacks()->focusedStackId().toStdString() == fx.main);
    REQUIRE(fx.preview().occupied());
    focused_then.clear();
    REQUIRE(bridge.invoke(Command::StackTake, {{"stack", fx.main}}).ok);
    CHECK(swapping.count() == 2);
    CHECK(focused_then.toStdString() == fx.main);
}

TEST_CASE("Bridge: stack.clear with the preview side drops what is cued and leaves what is live",
          "[app][remote][bridge][preview]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};
    fx.facade.library_show().live()->play_song(demo_song(), seventhslide::session::Land::Live);
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(fx.preview().occupied());

    REQUIRE(bridge.invoke(Command::StackClear, {{"stack", fx.main}, {"side", "preview"}}).ok);
    CHECK_FALSE(fx.preview().occupied());
    CHECK(fx.program().occupied());
    CHECK(bridge.stack(fx.main)["cued"] == false);
    CHECK(bridge.stack(fx.main)["live"] == true);
    // A stack without one has none to clear.
    CHECK_FALSE(
        bridge.invoke(Command::StackClear, {{"stack", fx.lobby}, {"side", "preview"}}).ok);

    // With no side, or the program's, it is what is live that goes.
    for (const nlohmann::json& args :
         {nlohmann::json{{"stack", fx.main}},
          nlohmann::json{{"stack", fx.main}, {"side", "program"}}}) {
        fx.facade.library_show().live()->play_song(demo_song(), seventhslide::session::Land::Live);
        fx.facade.library_show().live()->play_song(demo_song());
        REQUIRE(bridge.invoke(Command::StackClear, args).ok);
        CHECK_FALSE(fx.program().occupied());
        CHECK(fx.preview().occupied());
    }
}

TEST_CASE("Bridge: stack.clear of either side clears what is live, then what is cued",
          "[app][remote][bridge][preview][stacks]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};
    const auto main_tab = [&] {
        const nlohmann::json main = bridge.stack(fx.main);
        return main["live"] == true || main["cued"] == true;
    };
    const nlohmann::json on_main{{"stack", fx.main}, {"side", "either"}};
    fx.facade.library_show().live()->play_song(demo_song(), seventhslide::session::Land::Live);
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(fx.program().occupied());
    REQUIRE(fx.preview().occupied());

    // Live and cued: what is live goes, and the tab stays for what is cued.
    REQUIRE(bridge.invoke(Command::StackClear, on_main).ok);
    CHECK_FALSE(fx.program().occupied());
    CHECK(fx.preview().occupied());
    CHECK(main_tab());
    // Only cued: the tab goes.
    REQUIRE(bridge.invoke(Command::StackClear, on_main).ok);
    CHECK_FALSE(fx.preview().occupied());
    CHECK_FALSE(main_tab());

    // Cued alone from the first, one clear closes it.
    fx.facade.library_show().stacks()->armSendTo(QString::fromStdString(fx.main));
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(fx.preview().occupied());
    REQUIRE(bridge.invoke(Command::StackClear, on_main).ok);
    CHECK_FALSE(fx.preview().occupied());
    CHECK_FALSE(main_tab());

    // A stack without a Preview clears what is live.
    fx.facade.library_show().stacks()->armSendTo(QString::fromStdString(fx.lobby));
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(fx.facade.library_show().session().runtime({fx.lobby})->occupied());
    REQUIRE(bridge.invoke(Command::StackClear, {{"stack", fx.lobby}, {"side", "either"}}).ok);
    CHECK_FALSE(fx.facade.library_show().session().runtime({fx.lobby})->occupied());
}

TEST_CASE("Bridge: stack.blank with a side blanks what is cued, to go live blanked",
          "[app][remote][bridge][preview]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};
    const auto& session = fx.facade.library_show().session();
    fx.facade.library_show().live()->play_song(demo_song(), seventhslide::session::Land::Live);
    // Nothing cued has nothing to blank.
    const nlohmann::json cued_blank{{"stack", fx.main}, {"side", "preview"}};
    CHECK_FALSE(bridge.invoke(Command::StackBlank, cued_blank).ok);
    fx.facade.library_show().live()->play_song(demo_song());

    // To where it is asked, twice over, then to the other of what it is.
    for (const bool on : {true, true, false, false}) {
        nlohmann::json args = cued_blank;
        args["on"] = on;
        REQUIRE(bridge.invoke(Command::StackBlank, args).ok);
        CHECK(bridge.stack(fx.main)["previewBlank"] == on);
    }
    REQUIRE(bridge.invoke(Command::StackBlank, cued_blank).ok);
    CHECK(session.preview_is_blank(fx.main));
    CHECK_FALSE(session.stack_is_blank(fx.main));
    CHECK(bridge.stack(fx.main)["previewBlank"] == true);
    CHECK(bridge.stack(fx.main)["blank"] == false);

    // The take: it goes live blanked.
    REQUIRE(bridge.invoke(Command::StackTake, {{"stack", fx.main}}).ok);
    CHECK(session.stack_is_blank(fx.main));
    CHECK_FALSE(session.preview_is_blank(fx.main));
    CHECK(bridge.stack(fx.main)["previewBlank"] == false);
    CHECK(bridge.stack(fx.main)["blank"] == true);

    // A stack without a Preview has none to blank.
    REQUIRE(bridge.invoke(Command::TabSelect, {{"stack", fx.lobby}}).ok);
    fx.facade.library_show().stacks()->armSendTo(QString::fromStdString(fx.lobby));
    fx.facade.library_show().live()->play_song(demo_song());
    CHECK_FALSE(bridge.invoke(Command::StackBlank,
                              {{"stack", fx.lobby}, {"side", "preview"}}).ok);
}

TEST_CASE("Bridge: a tab with only something cued stays the remote's",
          "[app][remote][bridge][preview][stacks]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};
    fx.facade.library_show().stacks()->armSendTo(QString::fromStdString(fx.lobby));
    fx.facade.library_show().live()->play_song(demo_song());
    fx.facade.library_show().stacks()->armSendTo(QString::fromStdString(fx.main));
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(fx.preview().occupied());
    REQUIRE_FALSE(fx.program().occupied());

    // Main shows nothing live, but is being worked: the remote stays on it.
    REQUIRE(bridge.invoke(Command::TabSelect, {{"stack", fx.main}}).ok);
    CHECK(bridge.tab() == fx.main);
    CHECK(bridge.preview()["content"] == "song");
    // Cleared there too, it shows the stack in front that has something.
    REQUIRE(bridge.invoke(Command::StackClear, {{"stack", fx.main}, {"side", "preview"}}).ok);
    CHECK(bridge.tab() == fx.lobby);
}

TEST_CASE("Bridge: a Preview's slide thumb is of the Preview", "[app][remote][bridge][preview]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};
    fx.facade.library_show().live()->play_song(demo_song(), seventhslide::session::Land::Live);
    // Two lines to a slide: a line is not a slide.
    Song cued = demo_song();
    cued.title = "Cued";
    cued.lyrics = "[V1]\nCoffee after the service\nIn the hall\n\n[V2]\nTea as well\nAnd cake";
    fx.facade.library_show().live()->play_song(cued);
    REQUIRE(fx.preview().player().outputs().front().line_to_slide.at(1) == 0);

    const auto slide_of = [&](const std::string& side, int slide) {
        seventhslide::remote::ThumbRequest r;
        r.kind = "output";
        r.name = "out-Main";
        r.width = 320;
        r.slide_index = slide;
        r.stack = fx.main;
        r.side = side;
        const auto pending = bridge.thumb(r);
        REQUIRE(pending.encode);
        const auto result = pending.encode();
        REQUIRE(result.ok);
        return result.bytes;
    };
    CHECK(slide_of("preview", 0) != slide_of("", 0));
    // Without a slide, the one its current line is on.
    REQUIRE(bridge.invoke(Command::SlideGoTo, {{"line", 1}, {"side", "preview"}}).ok);
    CHECK(slide_of("preview", -1) == slide_of("preview", 0));
    REQUIRE(bridge.invoke(Command::SlideGoTo, {{"line", 2}, {"side", "preview"}}).ok);
    CHECK(slide_of("preview", -1) == slide_of("preview", 1));
    CHECK(slide_of("preview", -1) != slide_of("preview", 0));
}

TEST_CASE("Bridge: each book offered for a reference comes with the reference it makes",
          "[app][remote][bridge]")
{
    SampleFixture fx;
    const auto bible = record_uid(fx.facade, "bibles", fx.lib.bible);
    const auto result = fx.bridge.invoke(Command::BibleSuggestBooks,
                                         {{"reference", " Jo 3:16"}, {"bible", bible}});
    REQUIRE(result.ok);
    REQUIRE(result.data.at("books")
            == nlohmann::json::array({{{"name", "John"}, {"reference", "John 3:16"}}}));
    // The book typed in full is offered no more.
    const auto typed = fx.bridge.invoke(Command::BibleSuggestBooks,
                                        {{"reference", "john 3"}, {"bible", bible}});
    REQUIRE(typed.ok);
    REQUIRE(typed.data.at("books").empty());
}

// --- the sections against the protocol's table -----------------------------

namespace {

/// Holds ``body`` to ``fields``: exactly those, each of its type, null only
/// where it may be. ``seen`` gains the path of each that held a value.
void check_fields(const nlohmann::json& body,
                  const std::vector<seventhslide::remote::protocol::FieldSpec>& fields,
                  const std::string& path, std::set<std::string>& seen)
{
    using Type = seventhslide::remote::protocol::FieldType;
    INFO(path);
    REQUIRE(body.is_object());
    std::set<std::string> names;
    for (const auto& field : fields) {
        names.emplace(field.name);
    }
    CHECK(keys_of(body) == names);

    const auto is_int = [](const nlohmann::json& v) { return v.is_number_integer(); };
    const auto is_int_array = [](const nlohmann::json& v) {
        return v.is_array() && std::ranges::all_of(v, [](const nlohmann::json& e) {
                   return e.is_number_integer() || e.is_null();
               });
    };
    for (const auto& field : fields) {
        const std::string here = path + "." + std::string(field.name);
        INFO(here);
        const auto it = body.find(std::string(field.name));
        if (it == body.end()) {
            continue;  // said above
        }
        const nlohmann::json& value = *it;
        INFO(value.dump());
        if (value.is_null()) {
            CHECK(field.nullable);
            continue;
        }
        seen.insert(here);
        switch (field.type) {
        case Type::Int:
            CHECK(is_int(value));
            break;
        case Type::Number:
            CHECK(value.is_number());
            break;
        case Type::Bool:
            CHECK(value.is_boolean());
            break;
        case Type::String:
            CHECK(value.is_string());
            // Nothing is said with null, never with "", where it may be.
            CHECK_FALSE((field.nullable && value == ""));
            break;
        case Type::StringArray:
            REQUIRE(value.is_array());
            CHECK(std::ranges::all_of(value, [](const nlohmann::json& e) { return e.is_string(); }));
            break;
        case Type::IntArray:
            CHECK(is_int_array(value));
            break;
        case Type::Object:
            check_fields(value, field.fields, here, seen);
            break;
        case Type::ObjectArray:
            REQUIRE(value.is_array());
            for (const auto& entry : value) {
                check_fields(entry, field.fields, here, seen);
            }
            break;
        case Type::IntMap:
            REQUIRE(value.is_object());
            CHECK(std::ranges::all_of(value, is_int));
            break;
        case Type::IntArrayMap:
            REQUIRE(value.is_object());
            CHECK(std::ranges::all_of(value, [](const nlohmann::json& v) {
                return v.is_array() && std::ranges::all_of(v, [](const nlohmann::json& e) {
                           return e.is_number_integer();
                       });
            }));
            break;
        case Type::ObjectMap:
            REQUIRE(value.is_object());
            for (const auto& entry : value) {
                check_fields(entry, field.fields, here, seen);
            }
            break;
        }
    }
}

/// The path of every field of ``fields``, and of theirs.
void add_paths(const std::vector<seventhslide::remote::protocol::FieldSpec>& fields,
               const std::string& path, std::set<std::string>& out)
{
    for (const auto& field : fields) {
        const std::string here = path + "." + std::string(field.name);
        out.insert(here);
        add_paths(field.fields, here, out);
    }
}

}  // namespace

TEST_CASE("Bridge: every section holds what the protocol's table says, whatever is live",
          "[app][remote][bridge][preview][live]")
{
    // The reference clients are written from is made of that table, so a field
    // the bridge adds, drops or sends as another type is a lie in it.
    namespace protocol = seventhslide::remote::protocol;
    SampleFixture fx;
    seventhslide::test::FakeWebRenderers renderers;
    fx.facade.set_web_renderer_factory(renderers.factory());
    seventhslide::test::FakeLiveReceivers receivers;
    receivers.on = false;  // it waits for its source: the problem it says
    fx.facade.set_live_receiver_factory(receivers.factory());
    fx.facade.liveLibrary()->set_finder([] {
        return std::vector<seventhslide::model::LiveSource>{{"ndi", "STAGE (Camera 1)", ""}};
    });

    // A stream that cannot run, for the problem it says: no encoder works.
    seventhslide::render::OutputWindowHost host;
    fx.facade.set_output_host(&host);
    seventhslide::stream::set_encoder_trial_for_tests([](const std::string&) { return false; });
    struct PutBack {
        ~PutBack() { seventhslide::stream::set_encoder_trial_for_tests({}); }
    } put_back;
    const std::string passphrase = "correct horse battery";
    host.replace_destinations(nlohmann::json::array(
        {{{"id", "stream"}, {"output", "out-Main"}, {"type", "srt"}, {"enabled", false}}}));
    seventhslide::stream::StreamSettings settings;
    settings.passphrase = passphrase;
    REQUIRE(host.set_destination_stream(QStringLiteral("stream"), settings));
    const bool streams = seventhslide::stream::srt_supported();
    if (streams) {
        REQUIRE(fx.run(Command::DestinationSetOn, {{"destination", "stream"}, {"on", true}}));
        const auto stream = [&fx] {
            return fx.bridge.section(Section::Destinations)["outputs"][0]["destinations"][0];
        };
        REQUIRE(seventhslide::test::wait_until([&] { return stream()["state"] == "failed"; }));
        CHECK(stream()["target"] == "srt://:" + std::to_string(settings.port));
    }
    CHECK(fx.bridge.section(Section::Destinations).dump().find(passphrase) == std::string::npos);

    std::set<std::string> seen;
    const auto check_all = [&] {
        for (const auto& spec : protocol::section_table()) {
            check_fields(fx.bridge.section(spec.section), spec.fields,
                         std::string(seventhslide::remote::section_name(spec.section)), seen);
        }
    };
    check_all();

    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto reading = fx.item_id("John 3:16-17");
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", lower}}));
    REQUIRE(fx.run(Command::RundownLink, {{"items", {grace, reading}}}));
    const std::string main = fx.facade.library_show().session().focused_stack_id();
    REQUIRE(fx.facade.library_show().stacks()->setStackPreview(QString::fromStdString(main), true).isEmpty());

    seventhslide::remote::LibraryQuery q;
    q.kind = "web-pages";
    const auto page = row_where(fx.bridge.library_page(q)["rows"], "name", "Countdown");
    q.kind = "live-sources";
    const auto source = fx.bridge.library_page(q)["rows"].at(0);

    struct Play {
        Command command;
        nlohmann::json args;
        const char* content;
    };
    const std::vector<Play> plays{
        {Command::SongPlay, {{"song", record_uid(fx.facade, "songs", fx.lib.first_song)}}, "song"},
        {Command::BiblePlay,
         {{"bible", record_uid(fx.facade, "bibles", fx.lib.bible)},
          {"book", "John"},
          {"chapter", 3},
          {"verseStart", 16},
          {"verseEnd", 18}},
         "bible"},
        {Command::FreeformPlay,
         {{"freeform", record_uid(fx.facade, "freeform_items", fx.lib.freeform)}},
         "freeform"},
        {Command::ImagePlay, {{"filename", "city.png"}}, "image"},
        {Command::ImageFolderPlay,
         {{"folder", record_uid(fx.facade, "image_folders", fx.lib.image_folder)}},
         "image"},
        {Command::VideoPlay, {{"filename", "welcome loop.mp4"}}, "video"},
        {Command::AudioPlay, {{"filename", "Postlude.flac"}}, "audio"},
        {Command::WebPagePlay, {{"page", page["id"]}}, "web"},
        {Command::LiveSourcePlay, {{"source", source["id"]}}, "live"},
    };
    for (const auto& play : plays) {
        INFO(play.content);
        auto args = play.args;
        args["stack"] = main;
        REQUIRE(fx.run(play.command, args));
        CHECK(fx.bridge.preview()["content"] == play.content);
        for (const auto& renderer : renderers.made) {
            if (renderer) {
                renderer->fail(QStringLiteral("The page cannot be reached."));
            }
        }
        check_all();
        REQUIRE(fx.run(Command::StackTake, {{"stack", main}}));
        CHECK(fx.bridge.program()["content"] == play.content);
        check_all();
    }
    // One from the rundown, on both sides.
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}}));
    REQUIRE(fx.run(Command::TabSelect, {{"stack", main}}));
    CHECK(fx.bridge.preview()["item"] == grace);
    check_all();
    REQUIRE(fx.run(Command::StackTake, {{"stack", main}}));
    CHECK(fx.bridge.program()["item"] == grace);
    check_all();

    // Every field held a value at some time above: none was let off as null.
    std::set<std::string> all;
    for (const auto& spec : protocol::section_table()) {
        add_paths(spec.fields, std::string(seventhslide::remote::section_name(spec.section)), all);
    }
    if (!streams) {
        all.erase("destinations.outputs.destinations.problem");
    }
    CHECK(seen == all);

    REQUIRE(fx.run(Command::ServiceClose));
    check_all();
}

// --- the events' data against the protocol's table -------------------------

TEST_CASE("Bridge: each event's data has exactly its table's fields", "[app][remote][bridge][events]")
{
    // Clients are written from the table, as for the sections.
    namespace protocol = seventhslide::remote::protocol;
    using seventhslide::remote::Event;
    SampleFixture fx;
    const SessionRemoteBridge bridge(fx.facade);
    const std::string main = fx.facade.library_show().session().focused_stack_id();
    const std::string output = fx.facade.library_show().session().outputs().front().id;
    auto* stacks = fx.facade.library_show().stacks();
    REQUIRE(stacks->setStackPreview(QString::fromStdString(main), true).isEmpty());
    // A row of the service live, and again cued beside it: each event is
    // raised only of a side that holds something.
    const auto grace = fx.item_id("Amazing Grace");
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}}));
    REQUIRE(fx.run(Command::StackTake, {{"stack", main}}));
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}}));

    REQUIRE(protocol::event_table().size() == seventhslide::remote::k_event_count);
    std::set<std::string> seen;
    const auto check = [&](const protocol::EventSpec& spec) {
        const seventhslide::app::ShowEvent event{.event = spec.event,
                                                 .stack = main,
                                                 .output = output,
                                                 .side = seventhslide::session::StackSide::Preview,
                                                 .on = true};
        check_fields(bridge.event_data(event), spec.fields,
                     std::string(seventhslide::remote::event_name(spec.event)), seen);
    };
    for (const auto& spec : protocol::event_table()) {
        check(spec);
    }
    // Every field held a value.
    std::set<std::string> all;
    for (const auto& spec : protocol::event_table()) {
        add_paths(spec.fields, std::string(seventhslide::remote::event_name(spec.event)), all);
    }
    CHECK(seen == all);

    // The service closed: its fields are null.
    REQUIRE(fx.run(Command::ServiceClose));
    for (const auto& spec : protocol::event_table()) {
        if (spec.event == Event::ServiceOpened) {
            check(spec);
        }
    }
}

TEST_CASE("Bridge: events name records by uid", "[app][remote][bridge][events]")
{
    using seventhslide::remote::Event;
    SampleFixture fx;
    const SessionRemoteBridge bridge(fx.facade);
    const auto grace = fx.item_id("Amazing Grace");
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}}));
    const std::string stack = fx.bridge.program()["stack"];
    CHECK(bridge.event_data({.event = Event::ItemLive, .stack = stack})["item"] == grace);

    const auto service = fx.bridge.section(Section::Rundown)["service"]["id"];
    REQUIRE(service.is_string());
    CHECK(bridge.event_data({.event = Event::ServiceOpened})["service"] == service);
    CHECK(bridge.event_data({.event = Event::RundownChanged})["service"] == service);
    // What the events compare is the same uid.
    CHECK(bridge.show_keys().service == service.get<std::string>());
}
