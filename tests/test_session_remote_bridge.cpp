// The real SessionRemoteBridge, over a live SessionFacade: test_remote_protocol
// and test_remote_server drive a fake one.

#include "scene_object_helpers.hpp"
#include "scene_test_helpers.hpp"
#include "theme_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include "facade_helpers.hpp"
#include "file_test_helpers.hpp"
#include "media_import_helpers.hpp"
#include "media_uploads.hpp"
#include "memory_rundown_rows.hpp"
#include "memory_show_setup.hpp"
#include "mixer_test_helpers.hpp"
#include "output_host_test_helpers.hpp"
#include "pixel_compare.hpp"
#include "fake_live_receiver.hpp"
#include "fake_web_renderer.hpp"
#include "freeform_thumb_cache.hpp"
#include "glyphs.hpp"
#include "live_library_controller.hpp"
#include "row_signals.hpp"
#include "rundown_adds.hpp"
#include "media_thumb_cache.hpp"
#include "refusals.hpp"
#include "sample_library.hpp"
#include "session_remote_bridge.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "timers_controller.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/remote/remote_bridge.hpp>
#include <seventhslide/remote/remote_protocol.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/stream/encoder_catalog.hpp>
#include <seventhslide/stream/stream_settings.hpp>
#include <seventhslide/theme/theme_library.hpp>
#include <seventhslide/util/find.hpp>

#include <nlohmann/json.hpp>

#include <QBuffer>
#include <QByteArray>
#include <QColor>
#include <QDateTime>
#include <QImage>
#include <QImageWriter>
#include <QSignalSpy>
#include <QString>
#include <QTest>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <future>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace seventhslide::test::rundown_adds;
using seventhslide::test::DiskFacade;
using seventhslide::test::InOwnFolder;
using seventhslide::test::MediaFacade;
using seventhslide::test::MemoryFacade;
using seventhslide::test::cell;
using seventhslide::test::insert_song;
using seventhslide::test::new_stack;

using seventhslide::app::SessionFacade;
using seventhslide::app::ShowConsole;
using seventhslide::app::SessionRemoteBridge;
using seventhslide::canvas::ObjectType;
using seventhslide::model::OutputConfig;
using seventhslide::remote::Command;
using seventhslide::remote::CommandResult;
using seventhslide::remote::ErrorCode;
using seventhslide::remote::Section;
using seventhslide::model::Song;
using seventhslide::test::demo_song;
using seventhslide::test::make_output;
using seventhslide::test::output_id;
using seventhslide::test::placed;
using seventhslide::test::record_uid;
using seventhslide::test::save_page;
namespace protocol = seventhslide::remote::protocol;
using seventhslide::app::refusal;

namespace {

/// A uid that no record has: 32 lower-case hex digits, as a uid is.
constexpr const char* k_unknown_uid = "0123456789abcdef0123456789abcdef";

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
    [[nodiscard]] nlohmann::json meters() const { return bridge_.meters(); }
    [[nodiscard]] seventhslide::remote::CommandResult invoke(Command command,
                                                           const nlohmann::json& args)
    {
        bridge_.settle(view_);
        return bridge_.invoke(command, args, view_);
    }
    /// Run ``command``; whether it was done.
    [[nodiscard]] bool run(Command command, const nlohmann::json& args = nlohmann::json::object())
    {
        const auto result = invoke(command, args);
        UNSCOPED_INFO(result.error);  // for the caller's check
        return result.ok;
    }
    /// What ``command`` answers, done.
    [[nodiscard]] nlohmann::json answer(Command command, const nlohmann::json& args)
    {
        const auto result = invoke(command, args);
        INFO(result.error);
        REQUIRE(result.ok);
        return result.data;
    }
    [[nodiscard]] QString refused(Command command,
                                  const nlohmann::json& args = nlohmann::json::object())
    {
        const auto result = invoke(command, args);
        CHECK_FALSE(result.ok);
        UNSCOPED_INFO(result.error);  // for the caller's check, which cannot print a QString
        return QString::fromStdString(result.error);
    }
    /// Send ``bytes`` of a file; ``answer`` gets the answer when it comes.
    void send_part(const std::string& upload, std::uint64_t offset, std::string bytes,
                   std::optional<CommandResult>& answer)
    {
        bridge_.receive_upload(upload, offset, std::move(bytes),
                               [&answer](CommandResult result) { answer = std::move(result); });
    }
    /// The answer to ``bytes`` of a file.
    [[nodiscard]] CommandResult part(const std::string& upload, std::uint64_t offset, std::string bytes)
    {
        std::optional<CommandResult> answer;
        send_part(upload, offset, std::move(bytes), answer);
        REQUIRE(seventhslide::test::wait_until([&] { return answer.has_value(); }));
        return *answer;
    }
    [[nodiscard]] seventhslide::remote::PendingThumb thumb(
        const seventhslide::remote::ThumbRequest& r) const
    {
        return bridge_.thumb(r);
    }
    /// The picture of ``slide`` of ``stack`` on the output Main, made.
    [[nodiscard]] std::string slide_png(const std::string& stack, const std::string& side = {},
                                        int slide = 0) const
    {
        const auto pending = thumb({.kind = "output",
                                    .name = "out-Main",
                                    .stack = stack,
                                    .side = side,
                                    .slide_index = slide});
        REQUIRE(pending.encode);
        const auto result = pending.encode();
        REQUIRE(result.ok);
        return result.bytes;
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
        return row_where(section(Section::Stacks)["list"], "id", id);
    }

private:
    SessionRemoteBridge bridge_;
    seventhslide::remote::View view_;
};

/// A facade with one output and a live song - the state most sections describe.
struct LiveFixture {
    SessionFacade facade;
    Remote bridge{facade};

    LiveFixture()
    {
        facade.set_outputs({make_output("Main")});
        facade.library_show().live()->play_song(demo_song());
    }
};

std::set<std::string> keys_of(const nlohmann::json& obj)
{
    std::set<std::string> keys;
    for (const auto& [key, value] : obj.items()) {
        keys.insert(key);
    }
    return keys;
}

} // namespace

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
    for (const char* other : {"filename", "playback", "web", "liveSource"}) {
        INFO(other);
        REQUIRE(body[other] == nullptr);
    }

    // The slide each output on shows, by its id.
    REQUIRE(body["slides"] == nlohmann::json{{"out-Main", 0}});

    // Cleared, nothing is there: not a song at no line.
    REQUIRE(fx.bridge.run(Command::ShowClear));
    const nlohmann::json cleared = fx.bridge.program();
    for (const char* key : {"content", "title", "item", "line", "slideText", "nextSlideText"}) {
        INFO(key);
        CHECK(cleared[key] == nullptr);
    }
    CHECK(cleared["lineCount"] == 0);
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
        REQUIRE(fx.bridge.run(Command::SlideNext));
        const int after_next = fx.bridge.program()["line"];
        REQUIRE(after_next == (next[at].is_null() ? line : next[at].get<int>()));

        REQUIRE(fx.bridge.invoke(Command::SlideGoTo, jump).ok);
        REQUIRE(fx.bridge.run(Command::SlidePrevious));
        const int after_prev = fx.bridge.program()["line"];
        REQUIRE(after_prev == (prev[at].is_null() ? line : prev[at].get<int>()));
    }
}

TEST_CASE("Bridge: audio and a video have the transport", "[app][remote][bridge][audio]")
{
    LiveFixture fx;
    REQUIRE(fx.facade.library_show().live()->playAudio(QStringLiteral("hymn.mp3")));

    const nlohmann::json body = fx.bridge.program();
    REQUIRE(body["content"] == "audio");
    REQUIRE(body["playback"]["playing"].is_boolean());

    REQUIRE(fx.facade.library_show().live()->playVideo(QStringLiteral("clip.mp4")));
    REQUIRE(fx.bridge.program()["content"] == "video");
    REQUIRE(fx.bridge.program()["playback"]["playing"].is_boolean());
}

TEST_CASE("Bridge: an image row names its file, not its title", "[app][remote][bridge]")
{
    // An imported image is stored under a name of its own and shown under
    // its title: the remote asks for its thumbnail by the file.
    MemoryFacade facade;
    Remote bridge{facade};
    const seventhslide::model::ServiceItem image{.item_id = 1, .item_type = "image",
                                                 .data = {{"filename", "3f2a9c.png"}, {"title", "Sunrise"}}};
    facade.library_show().rundown()->open_rundown(1, seventhslide::test::memory_rows({image}));

    const nlohmann::json items = bridge.section(Section::Rundown)["items"];
    REQUIRE(items.size() == 1);
    CHECK(items[0]["title"] == "Sunrise");
    CHECK(items[0]["filename"] == "3f2a9c.png");
}

TEST_CASE("Bridge: a rundown row sends exactly its wire fields", "[app][remote][bridge]")
{
    // The fields are the remote's list, not the model's roles: a role added
    // for QML must not reach the phone, and none may silently go missing.
    MemoryFacade facade;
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
                            {"actions", nlohmann::json::array()},
                            {"filename", nullptr},
                            {"section", nullptr}});
    // A divider is not counted, and has its section.
    CHECK(items[1]["type"] == "divider");
    CHECK(items[1]["number"] == nullptr);
    CHECK(items[1]["section"]
          == nlohmann::json{{"playing", false}, {"intervalSec", 8}, {"loop", false}, {"playNext", false}});
}

TEST_CASE("Bridge: the lines section leaves out per-row cursor flags", "[app][remote][bridge]")
{
    // LineMapModel really does expose isCurrent / isNext / isVisible, for QML.
    // The wire leaves them out on purpose: the client derives them from the
    // cursor, and sending them would re-send every lyric line on each next/prev.
    LiveFixture fx;

    const nlohmann::json body = fx.bridge.section(Section::ProgramLines);
    REQUIRE(body["lines"].size() == 4);
    CHECK(body["lines"][0] == nlohmann::json{{"text", "Praise to the Lord"}, {"label", "v1"}, {"verse", "v1"}});
    CHECK(body["lines"][1]["verse"] == nullptr);

    REQUIRE(fx.bridge.run(Command::SlideNext));
    REQUIRE(fx.bridge.section(Section::ProgramLines) == body);

    // The slide each line is on, for every output on.
    REQUIRE(body["slides"] == nlohmann::json{{"out-Main", {0, 0, 1, 1}}});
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

    REQUIRE(fx.facade.library_show().outputSettings()
                ->setOutputOn(output_id(fx.facade, QStringLiteral("Stage")), false)
                .isEmpty());
    const nlohmann::json list = fx.bridge.section(Section::Outputs)["list"];
    REQUIRE(list.size() == 1);
    CHECK(list[0]["id"] == "out-Main");
    CHECK(list[0]["name"] == "Main");
    CHECK(keys_of(fx.bridge.program()["slides"]) == one);
    CHECK(keys_of(fx.bridge.section(Section::ProgramLines)["slides"]) == one);
    // Its strip of the Audio Mixer is gone, and is said to be switched off.
    CHECK(keys_of(fx.bridge.section(Section::Mixer)["outputs"]) == one);
    CHECK(fx.bridge.refused(Command::OutputMute, {{"output", "out-Stage"}})
          == SessionRemoteBridge::tr("That output is switched off."));
}

TEST_CASE("Bridge: of two outputs with one name, the one asked for is switched", "[app][remote][bridge]")
{
    LiveFixture fx;
    auto other = make_output("Main");
    other.id = "out-other";
    fx.facade.set_outputs({make_output("Main"), other});
    const auto& session = fx.facade.library_show().session();
    REQUIRE(fx.bridge.run(Command::OutputSetOn, {{"output", "out-other"}, {"on", false}}));
    CHECK(session.output_is_on("out-Main"));
    CHECK_FALSE(session.output_is_on("out-other"));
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
        REQUIRE(fx.bridge.run(mask.all));
        CHECK(show(mask.field) == true);
        REQUIRE(fx.bridge.run(mask.all));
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

    REQUIRE(fx.bridge.run(Command::ShowFreeze));
    CHECK(fx.bridge.section(Section::Show)["frozen"] == true);

    REQUIRE(fx.bridge.run(Command::ShowClearBlankFreeze));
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
    CHECK_FALSE(fx.bridge.refused(Command::StackFreeze, {{"stack", live}}).isEmpty());
    CHECK_FALSE(fx.facade.library_show().session().stack_is_frozen(live));
}

TEST_CASE("Bridge: the stacks section lists every stack, its icon one URL per strip state",
          "[app][remote][bridge]")
{
    // The client tints each glyph by focus as the desktop strip does, and a
    // data: URI cannot be recolored once it is in an <img>: so each state
    // arrives as its own URL.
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
    MemoryFacade facade;
    const auto main = QStringLiteral("main");
    const auto lobby = new_stack(facade, "Lobby", "info");

    facade.library_show().rundown()->open_rundown(
        1, seventhslide::test::memory_rows(
               {seventhslide::test::song_item_on_stack(1, "Hymn", main.toStdString()),
                seventhslide::test::song_item_on_stack(2, "Notice", lobby.toStdString())}));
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
    REQUIRE(bridge.run(Command::SlideNext));
    CHECK(facade.library_show().session().runtime({main.toStdString()})->player().line_cursor() > 0);
    CHECK(facade.library_show().session().runtime({lobby.toStdString()})->player().line_cursor() == 0);
    CHECK(facade.library_show().stacks()->focusedStackId() == lobby);
    CHECK(facade.library_show().live()->current_title() == QStringLiteral("Notice"));

    // Sending something live from the remote moves only the remote's tab.
    facade.library_show().stacks()->setFocusedStackId(main);
    Song song = demo_song();
    const auto song_id = facade.song_repo()->insert(song);
    REQUIRE(song_id > 0);
    REQUIRE(bridge.run(Command::SongPlay, {{"song", record_uid(facade, "songs", song_id)},
                                           {"stack", lobby.toStdString()}}));
    CHECK(remote_tab() == lobby);
    CHECK(facade.library_show().stacks()->focusedStackId() == main);
}

TEST_CASE("Bridge: auto-advance is set in seconds, and keeps what it is not sent",
          "[app][remote][bridge]")
{
    LiveFixture fx;
    const std::string stack = fx.facade.library_show().session().stack_defs().front().id;
    const auto state = [&] { return fx.bridge.section(Section::AutoAdvance)["stacks"][stack]; };

    // An entry for each stack, off until it is set.
    CHECK(fx.bridge.section(Section::AutoAdvance)["stacks"].size()
          == fx.facade.library_show().session().stack_defs().size());
    CHECK(state()["enabled"] == false);
    REQUIRE(fx.bridge.run(Command::StackSetAutoAdvance,
                          {{"stack", stack}, {"enabled", true}, {"intervalSec", 12}, {"loop", true}}));
    CHECK(state() == nlohmann::json{{"enabled", true}, {"intervalSec", 12}, {"loop", true}});
    REQUIRE(fx.bridge.run(Command::StackSetAutoAdvance, {{"stack", stack}, {"intervalSec", 5}}));
    CHECK(state() == nlohmann::json{{"enabled", true}, {"intervalSec", 5}, {"loop", true}});
    for (const bool on : {false, true}) {
        REQUIRE(fx.bridge.run(Command::StackSetAutoAdvance, {{"stack", stack}, {"enabled", on}}));
        CHECK(state() == nlohmann::json{{"enabled", on}, {"intervalSec", 5}, {"loop", true}});
    }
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

TEST_CASE("Bridge: the meters have the mixer section's strips, after the fader and before the mute",
          "[app][remote][bridge]")
{
    seventhslide::test::TestSource tone(0.5f, 0.25f);
    seventhslide::test::TestSource cued(0.25f, 0.5f);
    LiveFixture fx;
    // Blocks are mixed here alone, so each reading is of a known one.
    fx.facade.audio().stop();
    auto& show = fx.facade.library_show();
    const std::string main = show.session().stack_defs().front().id;
    const QString stack = QString::fromStdString(main);
    REQUIRE(show.stacks()->setStackPreview(stack, true).isEmpty());

    const nlohmann::json silence{{"levelDb", {-96.0, -96.0}}, {"peakHoldDb", {-96.0, -96.0}}};
    const nlohmann::json quiet = fx.bridge.meters();
    const nlohmann::json mixer = fx.bridge.section(Section::Mixer);
    CHECK(keys_of(quiet["stacks"]) == keys_of(mixer["stacks"]));
    CHECK(keys_of(quiet["outputs"]) == keys_of(mixer["outputs"]));
    nlohmann::json with_preview = silence;
    with_preview["preview"] = silence;
    CHECK(quiet["stacks"][main] == with_preview);
    CHECK(quiet["outputs"]["out-Main"] == silence);

    // Set over a silent block, so the fader is down before the tone starts.
    REQUIRE(show.mixer()->setGainDb(QStringLiteral("stack"), stack, -12.0).isEmpty());
    REQUIRE(show.mixer()->setMuted(QStringLiteral("output"), QStringLiteral("out-Main"), true)
                .isEmpty());
    auto& sound = show.mixer()->mixer();
    seventhslide::test::mix_block(sound);
    sound.add_source(main, &tone);
    sound.add_source(seventhslide::audio::cue_strip_id(main), &cued);
    seventhslide::test::mix_block(sound);
    const nlohmann::json heard{{"levelDb", {-18.0, -24.0}}, {"peakHoldDb", {-18.0, -24.0}}};
    nlohmann::json beside_preview = heard;
    beside_preview["preview"] = {{"levelDb", {-12.0, -6.0}}, {"peakHoldDb", {-12.0, -6.0}}};
    const nlohmann::json loud = fx.bridge.meters();
    CHECK(loud["stacks"][main] == beside_preview);
    CHECK(loud["outputs"]["out-Main"] == heard);

    // The sound over, the level falls and the peak is held.
    sound.remove_source(&tone);
    sound.remove_source(&cued);
    for (int block = 0; block < 40; ++block) {
        seventhslide::test::mix_block(sound);
    }
    const nlohmann::json after = fx.bridge.meters()["outputs"]["out-Main"];
    CHECK(after["levelDb"][0] < -20.0);
    CHECK(after["peakHoldDb"] == heard["peakHoldDb"]);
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
    const std::string main = fx.facade.library_show().session().stack_defs().front().id;
    CHECK(fx.bridge.refused(Command::StackMute, {{"stack", main}, {"side", "preview"}})
          == refusal::no_preview());
    CHECK(fx.bridge.refused(Command::StackListen, {{"stack", main + "#cue"}})
          == refusal::stack_gone());
}

TEST_CASE("Bridge: a strip set by a client on another tab leaves the console alone",
          "[app][remote][bridge]")
{
    LiveFixture fx;
    auto& show = fx.facade.library_show();
    const std::string main = show.session().stack_defs().front().id;
    const std::string lower = new_stack(fx.facade, "Lower thirds").toStdString();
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
    SessionFacade facade;
    Remote bridge{facade};
    seventhslide::render::OutputWindowHost host;

    OutputsFixture()
    {
        facade.set_outputs({make_output("Main"), make_output("Lobby")});
        facade.set_output_host(&host);
        facade.enable_audience_outputs();
    }

    [[nodiscard]] nlohmann::json output(const std::string& id)
    {
        return row_where(bridge.section(Section::Destinations)["outputs"], "id", id);
    }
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
    void run(Command command, const nlohmann::json& args)
    {
        REQUIRE(bridge.run(command, args));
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

    CHECK_FALSE(
        fx.bridge.refused(Command::OutputSetOn, {{"output", "out-Main"}, {"on", false}}).isEmpty());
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

TEST_CASE("Bridge: a destination that is not there is refused",
          "[app][remote][bridge][destinations]")
{
    OutputsFixture fx;
    CHECK(fx.bridge.refused(Command::DestinationSetOn, {{"destination", "gone"}, {"on", true}})
          == refusal::destination_gone());
    // One that cannot start says why, and is off. (No sound device is chosen.)
    const std::string sound =
        fx.host.add_destination(QStringLiteral("out-Main"), QStringLiteral("audio")).toStdString();
    CHECK(fx.bridge.refused(Command::DestinationSetOn, {{"destination", sound}, {"on", true}})
          == QStringLiteral("Choose the sound device it plays on first."));
    CHECK(fx.state(sound) == "off");
    CHECK(fx.destination(sound)["target"] == nullptr);

    fx.facade.set_output_host(nullptr);
    CHECK(fx.bridge.section(Section::Destinations)["live"] == false);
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
    REQUIRE(fx.bridge.run(Command::SlideNext));
    CHECK(fx.bridge.program()["slides"]["out-Main"] == 1);
    CHECK(fx.bridge.program()["slideText"] == second);
    CHECK(fx.bridge.program()["nextSlideText"] == nullptr);
    // It says what the slide holds, blank or not: the mask is the stacks' and
    // the outputs' to say.
    REQUIRE(fx.bridge.invoke(Command::ShowBlank, {{"on", true}}).ok);
    CHECK(fx.bridge.program()["slideText"] == second);
    // A line there is not is refused, and says why.
    CHECK_FALSE(fx.bridge.refused(Command::SlideGoTo, {{"line", 99999}}).isEmpty());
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
    auto box = placed<seventhslide::freeform::Object>(ObjectType::Text, 0, 0, 400, 100);
    box.text = "Potluck";
    auto doc = seventhslide::freeform::make_document("Notices", {"out-Main"});
    doc.decks[0].slides[0].objects = {box};
    fx.facade.library_show().session().play_freeform({.name = "Notices", .document = doc});
    REQUIRE(fx.bridge.program()["gallery"] == true);
    no_words("a gallery");

    // A primary output whose theme hides Bible text shows none of a passage
    // another output shows.
    const auto bible_output = [](std::string name, bool shown) {
        OutputConfig oc = make_output(std::move(name));
        seventhslide::test::set_look(oc, {{"show_bible_text", shown}});
        return oc;
    };
    const seventhslide::model::BiblePassage passage{.book = "John", .chapter = 3,
                                                    .verses = {{16, "For God so loved the world"}}};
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
    MemoryFacade facade;
    Remote bridge{facade};

    Song a{.title = "Amazing Grace", .lyrics = "[V1]\nOne\nTwo", .verse_order = "v1",
           .authors = {"Newton", "Excell"}};
    const auto amazing_id = facade.song_repo()->insert(a);
    REQUIRE(amazing_id > 0);

    REQUIRE(insert_song(facade, "Be Thou My Vision", "[V1]\nThree\nFour") > 0);
    facade.refresh_library();

    seventhslide::remote::LibraryQuery q{.kind = "songs"};
    const nlohmann::json all = bridge.library_page(q);
    REQUIRE(all["rows"].size() == 2);

    // Authors are pre-joined for the client rather than sent as an array.
    const nlohmann::json& amazing = all["rows"][0];
    REQUIRE(amazing["title"] == "Amazing Grace");
    REQUIRE(amazing["authors"] == "Newton, Excell");
    CHECK(amazing["type"] == "item");
    // Named by the uid the library holds for it.
    CHECK(amazing["id"] == record_uid(facade, "songs", amazing_id));

    // The lyrics are searched too, naming the line that matched.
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
    MemoryFacade facade;
    Remote bridge{facade};
    for (const char* title : {"Abide", "Be Still", "Come Thou", "Doxology", "Every Praise"}) {
        REQUIRE(insert_song(facade, title, "[V1]\nOne") > 0);
    }
    facade.refresh_library();

    const nlohmann::json all = bridge.library_page({.kind = "songs", .limit = 100});
    REQUIRE(all["rows"].size() == 5);
    REQUIRE(all["total"] == 5);
    for (const int offset : {0, 2, 4, 5, 9}) {
        INFO("offset " << offset);
        const nlohmann::json page =
            bridge.library_page({.kind = "songs", .offset = offset, .limit = 2});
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
    MemoryFacade facade;
    Remote bridge{facade};
    const auto kjv = facade.bible_repo()->import_bible("King James", "", {});
    const auto web = facade.bible_repo()->import_bible("World English", "", {});
    REQUIRE(facade.bibles()->setBibleEnabled(web, false).isEmpty());

    const nlohmann::json page = bridge.library_page({.kind = "bibles"});
    REQUIRE(page["rows"].size() == 1);
    CHECK(page["rows"][0]["id"] == record_uid(facade, "bibles", kjv));
}

TEST_CASE("Bridge: library_page has no page of a list there is not", "[app][remote][bridge]")
{
    // Not an empty one: a list a client misnames must not read as a list with
    // nothing in it.
    MemoryFacade facade;
    const SessionRemoteBridge bridge{facade};

    CHECK_FALSE(bridge.library_page({.kind = "not-a-kind"}));
}

// --- service list --------------------------------------------------------

namespace {

/// The library's services under ``tag`` that ``query`` finds, as listed.
nlohmann::json services(const Remote& bridge, std::string tag = {}, std::string query = {})
{
    return bridge.library_page(
        {.kind = "services", .query = std::move(query), .tag = std::move(tag)})["rows"];
}

/// The tags in use that ``query`` finds.
nlohmann::json service_tags(const Remote& bridge, std::string query = {})
{
    return bridge.library_page({.kind = "service-tags", .query = std::move(query)})["rows"];
}

std::vector<std::string> texts(const nlohmann::json& rows, const char* key)
{
    std::vector<std::string> out;
    for (const auto& row : rows) {
        out.push_back(row[key].get<std::string>());
    }
    return out;
}

}  // namespace

TEST_CASE("Bridge: the library lists services and their tags, and narrows to a tag",
          "[app][remote][bridge]")
{
    MemoryFacade facade;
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
    CHECK(texts(all, "name") == std::vector<std::string>{"Easter", "Vespers"});
    CHECK(all[0]["open"] == false);
    CHECK(all[1]["open"] == true);
    CHECK(all[0]["tags"] == nlohmann::json::array({"Spring", "Holidays"}));

    // Inside a tag (any case): its services.
    CHECK(texts(services(bridge, "spring"), "name") == std::vector<std::string>{"Easter"});
}

TEST_CASE("Bridge: a search of the services finds them by name or tag, inside the tag listed",
          "[app][remote][bridge]")
{
    MemoryFacade facade;
    Remote bridge{facade};

    auto* library = facade.library();
    const qint64 easter = library->createService(QStringLiteral("Easter"));
    REQUIRE(library->createService(QStringLiteral("Christmas")) > 0);
    REQUIRE(library->updateService(easter, {{QStringLiteral("tags"), QStringList{QStringLiteral("Spring")}}}).isEmpty());

    CHECK(service_tags(bridge, "easter").empty());

    // A tag's name finds the tag and the services that carry it.
    CHECK(texts(services(bridge, "", "Spr"), "name") == std::vector<std::string>{"Easter"});
    CHECK(texts(service_tags(bridge, "Spr"), "name") == std::vector<std::string>{"Spring"});

    // Under a tag, only what carries it is searched.
    CHECK(texts(services(bridge, "Spring", "east"), "name") == std::vector<std::string>{"Easter"});
    CHECK(services(bridge, "Other", "Spr").empty());
    CHECK(services(bridge, "Spring", "christmas").empty());
}

// --- thumbnails ----------------------------------------------------------

TEST_CASE("Bridge: an unknown kind or output has no thumbnail", "[app][remote][bridge]")
{
    // serve_thumb turns !ok into a 404, so this is the path that keeps a bad
    // request from becoming a broken image.
    LiveFixture fx;

    CHECK_FALSE(fx.bridge.thumb({.kind = "no-such-kind"}).encode);
    CHECK_FALSE(fx.bridge.thumb({.kind = "output", .name = "Nonexistent", .width = 160}).encode);
}

TEST_CASE("Bridge: a preview thumb renders PNG at the output's aspect", "[app][remote][bridge]")
{
    // PNG rather than JPEG for rendered slides, so lyric text stays crisp on a
    // phone; the height follows the output canvas rather than an assumed 16:9.
    LiveFixture fx;

    const auto pending = fx.bridge.thumb({.kind = "output", .name = "out-Main", .width = 320});
    REQUIRE(pending.encode);
    const auto result = pending.encode();
    REQUIRE(result.ok);
    REQUIRE(result.mime == "image/png");
    // PNG magic, so a silently-JPEG-encoded slide would fail here.
    REQUIRE(result.bytes.compare(1, 3, "PNG") == 0);
    // The output (named by id) was found: the picture is its 16:9 canvas.
    const QImage image = QImage::fromData(
        reinterpret_cast<const uchar*>(result.bytes.data()), static_cast<int>(result.bytes.size()));
    CHECK(image.size() == QSize(320, 180));
}

TEST_CASE("Bridge: a slide thumb is of the stack it names", "[app][remote][bridge][stacks]")
{
    MemoryFacade facade;
    facade.set_outputs({make_output("Main")});
    const auto lobby = new_stack(facade, "Lobby", "info");
    const auto main = facade.library_show().session().focused_stack_id();

    facade.library_show().live()->play_song(demo_song());  // on main
    facade.library_show().stacks()->armSendTo(lobby);
    Song notice = demo_song();
    notice.title = "Notice";
    notice.lyrics = "[V1]\nCoffee after the service\n\n[V2]\nIn the hall";
    facade.library_show().live()->play_song(notice);  // on the lobby
    REQUIRE(facade.library_show().session().focused_stack_id() == lobby.toStdString());
    Remote bridge{facade};

    const auto console = bridge.slide_png({});
    CHECK(bridge.slide_png(lobby.toStdString()) == console);
    CHECK(bridge.slide_png(main) != console);
    // A stack that does not exist is the console's, as one not named is.
    CHECK(bridge.slide_png("no-such-stack") == console);
}

TEST_CASE("Bridge: a thumb encodes the same off the GUI thread", "[app][remote][bridge]")
{
    // The server runs the encode on a worker, which paints the thumbnail too.
    // It must read only what was prepared on the GUI thread, never the session.
    LiveFixture fx;
    const auto pending = fx.bridge.thumb({.kind = "output", .name = "out-Main"});
    REQUIRE(pending.encode);
    const auto here = pending.encode();
    REQUIRE(fx.bridge.run(Command::ShowClear));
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
    const seventhslide::test::TempDir dir;
    const auto& root = dir.path;
    seventhslide::test::save_picture(root / "images" / "red.png", {640, 480}, Qt::red);
    fx.facade.set_media_root(root);

    const auto pending = fx.bridge.thumb(
        {.kind = "media", .name = "red.png", .sub = "images", .width = 160});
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
    InOwnFolder<DiskFacade> facade;
    Remote bridge{facade};

    auto doc = seventhslide::freeform::make_document(
        "Tile", {facade.library_show().session().primary_output()->id});
    auto box = placed<seventhslide::freeform::Object>(ObjectType::Text, 0, 0, 800, 200);
    box.text = "Hello";
    doc.decks[0].slides[0].objects.push_back(box);
    seventhslide::model::FreeformItem item{.name = "Tile", .document = doc.to_json()};
    const auto id = facade.freeform_repo()->create_item(item);  // no tile on disk yet

    const auto pending =
        bridge.thumb({.kind = "freeform", .name = record_uid(facade, "freeform_items", id)});
    REQUIRE(pending.encode);
    const auto tile = seventhslide::app::freeform_thumb_path(facade.media_root(), id,
                                                              seventhslide::app::k_media_thumb_tier_lg);
    CHECK_FALSE(std::filesystem::exists(tile));  // not painted yet
    const auto result = std::async(std::launch::async, pending.encode).get();
    REQUIRE(result.ok);
    CHECK(result.mime == "image/png");
    CHECK(std::filesystem::exists(tile));
}

TEST_CASE("Bridge: a Freeform item's revision changes when its picture does", "[app][remote][bridge]")
{
    MemoryFacade facade;
    facade.set_outputs({make_output("Main")});
    Remote bridge{facade};
    seventhslide::model::FreeformItem item{
        .name = "Notices",
        .document = seventhslide::freeform::make_document("Notices", {"out-Main"}).to_json()};
    item.id = facade.freeform_repo()->create_item(item);

    const auto revision = [&] {
        return bridge.library_page({.kind = "freeform"})["rows"][0]["revision"].get<std::string>();
    };
    const auto first = revision();
    CHECK(revision() == first);
    item.name = "Notices this week";
    facade.freeform_repo()->update_item(item);
    CHECK(revision() == first);

    // Its first slide edited.
    auto doc = seventhslide::freeform::make_document("Notices", {"out-Main"});
    doc.decks[0].slides[0].background.kind = seventhslide::freeform::SlideBackgroundKind::Color;
    doc.decks[0].slides[0].background.color = "#336699";
    item.document = doc.to_json();
    facade.freeform_repo()->update_item(item);
    const auto edited = revision();
    CHECK(edited != first);

    // Drawn for another output.
    doc.decks[0].output_id = "out-Lobby";
    item.document = doc.to_json();
    facade.freeform_repo()->update_item(item);
    const auto moved = revision();
    CHECK(moved != edited);

    // The outputs changed.
    auto output = make_output("Main");
    output.canvas_width = 1024;
    facade.set_outputs({output});
    CHECK(revision() != moved);
}

TEST_CASE("Bridge: every command answers arguments that name nothing", "[app][remote][bridge]")
{
    // Each command, with ids, names and indexes that match nothing.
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
            CHECK(result.error != refusal::unknown_command().toStdString());
            if (names_a_stack && stack != live) {
                CHECK_FALSE(result.ok);
                CHECK(result.error == refusal::stack_gone().toStdString());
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
    InOwnFolder<DiskFacade> facade;
    seventhslide::test::SampleLibrary lib;
    /// What the remote names ``lib``'s records by.
    struct Uids {
        std::string song, bible, service, other_service, freeform, freeform_folder, image_folder;
    } uids;
    Remote bridge{facade};

    SampleFixture()
    {
        lib = seventhslide::test::fill_sample_library(facade);
        facade.set_outputs({make_output("Main")});
        uids = {.song = record_uid(facade, "songs", lib.first_song),
                .bible = record_uid(facade, "bibles", lib.bible),
                .service = record_uid(facade, "services", lib.service),
                .other_service = record_uid(facade, "services", lib.other_service),
                .freeform = record_uid(facade, "freeform_items", lib.freeform),
                .freeform_folder = record_uid(facade, "freeform_folders", lib.freeform_folder),
                .image_folder = record_uid(facade, "image_folders", lib.image_folder)};
    }

    [[nodiscard]] nlohmann::json items() { return bridge.section(Section::Rundown)["items"]; }

    [[nodiscard]] std::vector<std::string> titles() { return texts(items(), "title"); }
    [[nodiscard]] std::vector<std::string> ids() { return texts(items(), "id"); }

    /// The uid the rundown's item ``title`` has on the wire.
    [[nodiscard]] std::string item_id(std::string_view title)
    {
        return row_where(items(), "title", title)["id"].get<std::string>();
    }

    /// Something is live or cued on a stack.
    [[nodiscard]] bool holds_anything()
    {
        const auto stacks = bridge.section(Section::Stacks);
        return std::ranges::any_of(stacks["list"], [](const nlohmann::json& stack) {
            return stack["live"] == true || stack["cued"] == true;
        });
    }

    [[nodiscard]] std::string add_stack(const char* name)
    {
        return new_stack(facade, name).toStdString();
    }

    [[nodiscard]] bool run(Command command, const nlohmann::json& args = nlohmann::json::object())
    {
        return bridge.run(command, args);
    }
};

/// A play from the library, and the content and title it puts on a stack.
struct Play {
    Command command;
    nlohmann::json args;
    const char* content;
    const char* title;
};

/// One of each kind of content the library can play.
std::vector<Play> library_plays(SampleFixture& fx)
{
    const auto pages = fx.bridge.library_page({.kind = "web-pages"})["rows"];
    return {
        {Command::SongPlay, {{"song", fx.uids.song}}, "song", "Amazing Grace"},
        {Command::BiblePlay,
         {{"bible", fx.uids.bible},
          {"book", "John"},
          {"chapter", 3},
          {"verseStart", 16},
          {"verseEnd", 18}},
         "bible", "John 3:16-18"},
        {Command::FreeformPlay, {{"freeform", fx.uids.freeform}}, "freeform", "Welcome"},
        {Command::ImagePlay, {{"filename", "city.png"}}, "image", "city.png"},
        {Command::ImageFolderPlay, {{"folder", fx.uids.image_folder}}, "image", "Backgrounds"},
        {Command::VideoPlay, {{"filename", "welcome loop.mp4"}}, "video", "welcome loop.mp4"},
        {Command::AudioPlay, {{"filename", "Postlude.flac"}}, "audio", "Postlude.flac"},
        {Command::WebPagePlay, {{"page", row_where(pages, "name", "Countdown")["id"]}}, "web", "Countdown"},
        {Command::LiveSourcePlay, {{"source", "ndi:STAGE (Camera 1)"}}, "live", "STAGE (Camera 1)"},
    };
}

}  // namespace

TEST_CASE("Bridge: service.close leaves no service open, and refuses when none is; service.open "
          "opens another",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    const auto services_before = fx.facade.library()->services()->services().size();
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
    CHECK(fx.facade.library()->services()->services().size() == services_before);

    CHECK(fx.bridge.refused(Command::ServiceClose) == refusal::no_service_open());
    REQUIRE(fx.run(Command::ServiceOpen, {{"service", fx.uids.other_service}}));
    CHECK(fx.facade.library_show().rundown()->serviceId() == fx.lib.other_service);
    CHECK(fx.bridge.section(Section::Rundown)["service"]["name"] == "Good Friday");
    CHECK(fx.items().empty());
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
    REQUIRE(fx.run(Command::RundownAddSong, {{"song", fx.uids.song}}));
    REQUIRE(fx.run(Command::SongPlay, {{"song", fx.uids.song}}));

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
    REQUIRE(fx.run(Command::ServiceOpen, {{"service", fx.uids.other_service}}));

    REQUIRE(fx.run(Command::RundownAddSong, {{"song", fx.uids.song}}));
    REQUIRE(fx.run(Command::RundownAddFreeform, {{"freeform", fx.uids.freeform}}));
    REQUIRE(fx.run(Command::RundownAddBible,
                   {{"bible", fx.uids.bible},
                    {"book", "John"},
                    {"chapter", 3},
                    {"verseStart", 16},
                    {"verseEnd", 18}}));
    REQUIRE(fx.run(Command::RundownAddImage, {{"filename", "city.png"}}));
    REQUIRE(fx.run(Command::RundownAddVideo, {{"filename", "welcome loop.mp4"}}));
    REQUIRE(fx.run(Command::RundownAddImageFolder, {{"folder", fx.uids.image_folder}}));
    auto* repo = fx.facade.media_repo();
    const auto clips = repo->folders(seventhslide::db::MediaKind::Video).create("Clips");
    (void)repo->add_folder_item(seventhslide::db::MediaKind::Video, clips, "welcome loop.mp4");
    REQUIRE(fx.run(Command::RundownAddVideoFolder,
                   {{"folder", record_uid(fx.facade, "video_folders", clips)}}));
    REQUIRE(fx.facade.freeformLibrary()
                ->moveItems(QVariantList{fx.lib.freeform}, fx.lib.freeform_folder)
                .isEmpty());
    REQUIRE(fx.run(Command::RundownAddFreeformFolder, {{"folder", fx.uids.freeform_folder}}));
    // An index puts it there rather than at the end.
    REQUIRE(fx.run(Command::RundownAddDivider, {{"title", "Opening"}, {"index", 0}}));

    const auto items = fx.items();
    REQUIRE(items.size() == 10);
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
    // A folder goes in as its items.
    CHECK(items[6]["type"] == "image");
    CHECK(items[6]["filename"] == "ocean.png");
    CHECK(items[7]["filename"] == "forest.png");
    CHECK(items[8]["type"] == "video");
    CHECK(items[9]["type"] == "freeform");
    CHECK(items[9]["title"] == "Welcome");
}

TEST_CASE("Bridge: an add answers the ids of the items it made, in order",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    using seventhslide::db::MediaKind;
    const auto added = [&fx](Command c, const nlohmann::json& args) {
        return fx.bridge.answer(c, args).at("items").get<std::vector<std::string>>();
    };
    const auto before = fx.ids();

    // One in the middle, among those there.
    const auto pad = added(Command::RundownAddAudio, {{"filename", "Gathering pad.wav"}, {"index", 1}});
    REQUIRE(pad.size() == 1);
    CHECK(fx.ids().at(1) == pad.front());
    CHECK(fx.items()[1]["type"] == "audio");

    auto* repo = fx.facade.media_repo();
    const auto music = repo->folders(MediaKind::Audio).create("Music");
    (void)repo->add_folder_item(MediaKind::Audio, music, "Postlude.flac");
    (void)repo->add_folder_item(MediaKind::Audio, music, "Prelude in G.mp3");
    const auto folder = added(Command::RundownAddAudioFolder,
                              {{"folder", record_uid(fx.facade, "audio_folders", music)}, {"index", 0}});
    REQUIRE(folder.size() == 2);
    CHECK(fx.ids().at(0) == folder[0]);
    CHECK(fx.ids().at(1) == folder[1]);
    CHECK(fx.titles()[0] == "Postlude.flac");
    CHECK(fx.titles()[1] == "Prelude in G.mp3");

    const auto pages = fx.bridge.library_page({.kind = "web-pages"})["rows"];
    const auto page = row_where(pages, "type", "item");
    const auto web = added(Command::RundownAddWebPage, {{"page", page["id"]}});
    CHECK(fx.ids().back() == web.at(0));
    CHECK(fx.items().back()["type"] == "web");
    CHECK(fx.items().back()["title"] == page["name"]);

    const auto announcements = row_where(pages, "name", "Announcements")["id"];
    REQUIRE(fx.run(Command::WebPageCreate,
                   {{"url", "example.com/notices"}, {"folder", announcements}}));
    CHECK(added(Command::RundownAddWebPageFolder, {{"folder", announcements}}).size() == 1);

    // A source that is not there now may come back, so it is taken.
    const auto camera = added(Command::RundownAddLiveSource, {{"source", "ndi:STAGE (Camera 1)"}});
    CHECK(fx.ids().back() == camera.at(0));
    CHECK(fx.items().back()["type"] == "live");

    // The id is good at once: pinned to a stack with it.
    const std::string lower = fx.add_stack("Lower thirds");
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", pad.front()}, {"stack", lower}}));

    const auto full = fx.ids();
    CHECK(full.size() == before.size() + 6);
    REQUIRE(fx.run(Command::ServiceClose));
    const QString none_open = refusal::no_service_open();
    CHECK(fx.bridge.refused(Command::RundownAddDivider, {{"title", "A"}}) == none_open);
    CHECK(fx.bridge.refused(Command::RundownPlay, {{"item", full.front()}}) == none_open);
    CHECK(fx.bridge.refused(Command::RundownReorder, {{"items", full}}) == none_open);
}

TEST_CASE("Bridge: a divider keeps what a change to it leaves out",
          "[app][remote][bridge][other-clients][sections]")
{
    SampleFixture fx;
    const auto made = fx.bridge.answer(
        Command::RundownAddDivider,
        {{"title", "Before we start"}, {"intervalSec", 12}, {"loop", true}, {"index", 0}});
    const auto id = made.at("items").at(0);
    const auto divider = [&fx] { return fx.items()[0]; };
    CHECK(divider()["title"] == "Before we start");
    CHECK(divider()["section"]
          == nlohmann::json{{"playing", false}, {"intervalSec", 12}, {"loop", true},
                           {"playNext", false}});

    REQUIRE(fx.run(Command::RundownSetDivider, {{"item", id}, {"title", "Welcome loop"}}));
    CHECK(divider()["title"] == "Welcome loop");
    CHECK(divider()["section"]["intervalSec"] == 12);
    CHECK(divider()["section"]["loop"] == true);
    REQUIRE(fx.run(Command::RundownSetDivider, {{"item", id}, {"loop", false}, {"playNext", true}}));
    CHECK(divider()["title"] == "Welcome loop");
    CHECK(divider()["section"]["intervalSec"] == 12);
    CHECK(divider()["section"]["loop"] == false);
    CHECK(divider()["section"]["playNext"] == true);
    // Brought to the nearest end.
    REQUIRE(fx.run(Command::RundownSetDivider, {{"item", id}, {"intervalSec", 2147483647}}));
    CHECK(divider()["section"]["intervalSec"] == 3600);
    REQUIRE(fx.run(Command::RundownSetDivider, {{"item", id}, {"intervalSec", 0}}));
    CHECK(divider()["section"]["intervalSec"] == 1);

    CHECK(fx.bridge.refused(Command::RundownSetDivider, {{"item", fx.item_id("Amazing Grace")}})
          == refusal::not_a_divider());
}

TEST_CASE("Bridge: an item's action starts a section, at the take when the item is cued",
          "[app][remote][bridge][sections][actions]")
{
    SampleFixture fx;
    auto& show = fx.facade.library_show();
    const auto main = QString::fromStdString(show.session().focused_stack_id());
    REQUIRE(show.stacks()->setStackPreview(main, true).isEmpty());
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto reading = fx.item_id("John 3:16-17");
    // A section of its own at the end, with the reading in it.
    REQUIRE(fx.run(Command::RundownAddDivider, {{"title", "Readings"}}));
    const auto divider = fx.items().back()["id"];
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", lower}}));
    REQUIRE(fx.run(Command::RundownMove, {{"item", reading}, {"index", fx.items().size() - 1}}));
    REQUIRE(fx.run(Command::RundownSetActions, {{"item", grace}, {"actions", {{{"play", divider}}}}}));
    const auto playing = [&] { return fx.items()[fx.items().size() - 2]["section"]["playing"] == true; };

    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}}));
    CHECK_FALSE(QTest::qWaitFor(playing, 100));
    REQUIRE(show.stacks()->transition(main).isEmpty());
    CHECK(QTest::qWaitFor(playing, 1000));
    CHECK(fx.bridge.section_of(lower, Section::Program)["item"] == reading);

    REQUIRE(fx.run(Command::SectionStop, {{"item", divider}}));
    REQUIRE_FALSE(playing());
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}, {"live", true}}));
    CHECK(QTest::qWaitFor(playing, 1000));
}

TEST_CASE("Bridge: section.play plays the items under a divider, and section.stop stops them",
          "[app][remote][bridge][other-clients][sections]")
{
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

    CHECK(fx.bridge.refused(Command::SectionPlay, {{"item", reading}}) == refusal::not_a_divider());

    // Past a Preview: its first item goes live on Main.
    REQUIRE(fx.run(Command::SectionStop, {{"item", divider}}));
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", ""}}));
    REQUIRE(fx.run(Command::SectionPlay, {{"item", divider}}));
    CHECK(on(main) == reading);

    // Asked again, a section plays on from where it is.
    const auto songs = fx.bridge.answer(Command::RundownAddDivider, {{"title", "Songs"}, {"index", 0}});
    const auto of_songs = songs.at("items").at(0);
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
    seventhslide::test::FakeWebRenderers renderers{fx.facade};
    seventhslide::test::FakeLiveReceivers receivers{fx.facade};
    auto& show = fx.facade.library_show();
    const std::string main = show.session().focused_stack_id();
    REQUIRE(show.stacks()->setStackPreview(QString::fromStdString(main), true).isEmpty());
    const auto items = fx.items();
    auto plays = library_plays(fx);
    plays.push_back({Command::RundownPlay, {{"item", items[1]["id"]}}, "song", "Holy Holy Holy"});
    plays.push_back({Command::RundownPlay, {{"item", items[0]["id"]}, {"line", 1}}, "song", "Amazing Grace"});
    for (const auto& play : plays) {
        INFO(protocol::command_spec(play.command).name);
        REQUIRE(fx.run(Command::ShowClear));
        REQUIRE(fx.run(Command::StackClear, {{"stack", main}, {"side", "either"}}));
        auto sent = play.args;
        sent["stack"] = main;
        REQUIRE(fx.run(play.command, sent));
        CHECK(fx.bridge.stack(main)["cued"] == true);
        CHECK(fx.bridge.stack(main)["live"] == false);
        CHECK(fx.bridge.preview()["title"] == play.title);
        REQUIRE(fx.run(Command::StackClear, {{"stack", main}, {"side", "preview"}}));
        sent["live"] = true;
        REQUIRE(fx.run(play.command, sent));
        CHECK(fx.bridge.stack(main)["cued"] == false);
        CHECK(fx.bridge.stack(main)["live"] == true);
        CHECK(fx.bridge.program()["title"] == play.title);
    }
    CHECK(fx.bridge.program()["line"] == 1);

    REQUIRE(fx.run(Command::RundownPlay, {{"item", items[0]["id"]}, {"live", true}}));
    CHECK(fx.bridge.program()["line"] == 0);
    // And the item after it.
    REQUIRE(fx.run(Command::RundownNext, {{"live", true}}));
    CHECK(fx.bridge.program()["item"] == items[1]["id"]);
    REQUIRE(fx.run(Command::RundownPrevious, {{"live", true}}));
    CHECK(fx.bridge.program()["item"] == items[0]["id"]);
    CHECK(fx.bridge.stack(main)["cued"] == false);

    // A picture taken out of the service while it is live keeps its title.
    REQUIRE(fx.run(Command::RundownPlay, {{"item", items[4]["id"]}, {"live", true}}));
    REQUIRE(fx.run(Command::RundownRemove, {{"item", items[4]["id"]}}));
    CHECK(fx.bridge.program()["title"] == "sunrise.png");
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
    REQUIRE(fx.run(Command::RundownSetActions, {{"item", grace}, {"actions", {{{"play", picture}}}}}));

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

TEST_CASE("Bridge: the rundown's items move, reorder and go, each named by its uid throughout",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    const auto start = fx.titles();
    REQUIRE(start.front() == "Amazing Grace");
    REQUIRE(start.back() == "Welcome");

    const auto grace = fx.item_id("Amazing Grace");
    const auto welcome = fx.item_id("Welcome");
    REQUIRE(fx.run(Command::RundownMove, {{"item", grace}, {"index", 1}}));
    CHECK(fx.titles()[0] == "Holy Holy Holy");
    CHECK(fx.titles()[1] == "Amazing Grace");
    // Its uid names it where it is now.
    const std::string lower = fx.add_stack("Lower thirds");
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", grace}, {"stack", lower}}));
    CHECK(fx.items()[1]["id"] == grace);
    CHECK(fx.items()[1]["stack"] == lower);
    // Asked again, it is there; a place past the end is none.
    const auto moved = fx.titles();
    CHECK(fx.run(Command::RundownMove, {{"item", grace}, {"index", 1}}));
    CHECK_FALSE(fx.run(Command::RundownMove, {{"item", grace}, {"index", 99}}));
    CHECK_FALSE(fx.run(Command::RundownMove, {{"item", grace}, {"index", -1}}));
    CHECK(fx.titles() == moved);

    auto reversed = fx.ids();
    std::ranges::reverse(reversed);
    REQUIRE(fx.run(Command::RundownReorder, {{"items", reversed}}));
    CHECK(fx.titles().front() == "Welcome");
    CHECK(fx.titles().back() == "Holy Holy Holy");

    REQUIRE(fx.run(Command::RundownRemove, {{"item", welcome}}));
    const auto left = fx.titles();
    CHECK(left.size() == start.size() - 1);
    CHECK(std::ranges::find(left, "Welcome") == left.end());
}

TEST_CASE("Bridge: a divider is not played, and what is live stays", "[app][remote][bridge]")
{
    SampleFixture fx;
    const auto items = fx.items();
    REQUIRE(items.at(2)["type"] == "divider");
    REQUIRE(fx.run(Command::RundownPlay, {{"item", items[0]["id"]}}));
    const auto divider = items[2]["id"];
    CHECK_FALSE(fx.run(Command::RundownPlay, {{"item", divider}}));
    CHECK(fx.bridge.program()["item"] == items[0]["id"]);
}

TEST_CASE("Bridge: service.rename and service.delete change the service library",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    REQUIRE(fx.run(Command::ServiceRename,
                   {{"service", fx.uids.service},
                    {"name", "Morning Worship"}}));
    CHECK(fx.bridge.section(Section::Rundown)["service"]["name"] == "Morning Worship");

    const auto good_friday = fx.uids.other_service;
    REQUIRE(fx.run(Command::ServiceDelete, {{"service", good_friday}}));
    CHECK(texts(services(fx.bridge), "name") == std::vector<std::string>{"Morning Worship"});
}

TEST_CASE("Bridge: a service made or copied does not open, and is dated and tagged",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    const auto row_of = [&fx](const nlohmann::json& id) {
        return row_where(services(fx.bridge), "id", id.get<std::string>());
    };
    // Something live, which making a service must not take off the screens.
    const auto rundown = fx.bridge.section(Section::Rundown);
    REQUIRE(fx.run(Command::RundownPlay, {{"item", rundown["items"][0]["id"]}}));
    const auto live = fx.bridge.program();

    const auto eve =
        fx.bridge.answer(Command::ServiceCreate, {{"name", " Christmas Eve "}}).at("service");
    CHECK(row_of(eve)["name"] == "Christmas Eve");
    CHECK(row_of(eve)["open"] == false);
    CHECK(row_of(eve)["serviceAt"] == row_of(eve)["createdAt"]);

    const auto copied = fx.bridge.answer(
        Command::ServiceDuplicate, {{"service", rundown["service"]["id"]}, {"name", "Next Sunday"}});
    const auto next = copied.at("service");
    CHECK(row_of(next)["open"] == false);

    CHECK(fx.bridge.section(Section::Rundown)["service"] == rundown["service"]);
    CHECK(fx.bridge.program() == live);

    REQUIRE(fx.run(Command::ServiceSetDate, {{"service", eve}, {"serviceAt", "2026-12-24T19:00:00"}}));
    CHECK(row_of(eve)["serviceAt"] == "2026-12-24T19:00:00");
    CHECK_FALSE(fx.bridge.refused(Command::ServiceSetDate, {{"service", eve}, {"serviceAt", "Christmas"}})
                    .isEmpty());
    CHECK(row_of(eve)["serviceAt"] == "2026-12-24T19:00:00");
    REQUIRE(fx.run(Command::ServiceSetDate, {{"service", eve}, {"serviceAt", ""}}));
    CHECK(row_of(eve)["serviceAt"] == nullptr);

    REQUIRE(fx.run(Command::ServiceSetTags, {{"service", eve}, {"tags", {"Advent", " advent", "Youth"}}}));
    CHECK(row_of(eve)["tags"] == nlohmann::json{"Advent", "Youth"});
    REQUIRE(fx.run(Command::ServiceSetTags, {{"service", eve}, {"tags", nlohmann::json::array()}}));
    CHECK(row_of(eve)["tags"].empty());

    const QString unnamed = refusal::name_required();
    CHECK(fx.bridge.refused(Command::ServiceCreate, {{"name", "  "}}) == unnamed);
    CHECK(fx.bridge.refused(Command::ServiceDuplicate, {{"service", eve}, {"name", ""}}) == unnamed);

    // Opened, the copy has the same items, of its own.
    REQUIRE(fx.run(Command::ServiceOpen, {{"service", next}}));
    CHECK(fx.titles() == texts(rundown["items"], "title"));
    CHECK(fx.items()[0]["id"] != rundown["items"][0]["id"]);
}

TEST_CASE("Bridge: a song is made with all its details, and read back as it was sent",
          "[app][remote][bridge][other-clients][songs]")
{
    SampleFixture fx;
    const nlohmann::json sent{
        {"title", " Be Thou My Vision (new) "},
        {"lyrics", "---[Verse:1]---\n[Eb]Be Thou my vision\n\n---[Verse:2]---\nBe Thou my wisdom"},
        {"verseOrder", "V2 V1"},
        {"authors",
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
    const int songs_before = fx.facade.library()->songs()->rowCount();
    const auto id = fx.bridge.answer(Command::SongCreate, sent).at("song");
    CHECK(id.get<std::string>().size() == 32);
    // On the console's list at once.
    CHECK(fx.facade.library()->songs()->rowCount() == songs_before + 1);

    const auto read = fx.bridge.answer(Command::SongGet, {{"song", id}});
    auto expected = sent;
    expected["song"] = id;
    expected["title"] = "Be Thou My Vision (new)";
    CHECK(read == expected);

    // What was read can be sent back, and changes nothing.
    REQUIRE(fx.run(Command::SongUpdate, read));
    CHECK(fx.bridge.answer(Command::SongGet, {{"song", id}}) == read);

    // With its words alone, the rest is nothing: null, or an empty list.
    const auto bare = fx.bridge
                          .answer(Command::SongCreate, {{"title", "Doxology"},
                                                        {"lyrics", "---[Verse:1]---\nPraise God"},
                                                        {"verseOrder", "V1"}})
                          .at("song");
    CHECK(fx.bridge.answer(Command::SongGet, {{"song", bare}})
          == nlohmann::json{{"song", bare},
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
}

TEST_CASE("Bridge: song.update changes what it is sent, and leaves the rest",
          "[app][remote][bridge][other-clients][songs]")
{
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
    const auto id = fx.uids.song;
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
    CHECK(fx.bridge.answer(Command::RundownGetSong, {{"item", fx.item_id("Amazing Grace")}})["lyrics"]
          == before.lyrics);

    REQUIRE(fx.run(Command::SongDelete, {{"song", id}}));
    CHECK_FALSE(library->song(fx.lib.first_song));
    CHECK(fx.titles()[0] == "Amazing Grace");
}

TEST_CASE("Bridge: a web page is made where it is asked for, read, changed and deleted",
          "[app][remote][bridge][other-clients][web]")
{
    SampleFixture fx;
    auto* web = fx.facade.webLibrary();
    const auto listed = [&fx](const std::string& in = {}) {
        return fx.bridge.library_page({.kind = "web-pages", .folder = in})["rows"];
    };
    const auto folder = row_where(listed(), "name", "Announcements")["id"];
    const auto read = [&fx](const nlohmann::json& page) {
        return fx.bridge.answer(Command::WebPageGet, {{"page", page}});
    };
    const auto make = [&fx](const nlohmann::json& args) {
        return fx.bridge.answer(Command::WebPageCreate, args).at("page");
    };

    // An address alone: the site's name, the usual size, and the top level,
    // whatever folder the console shows.
    const auto inside = web->repo()->folders().children(std::nullopt).front().id;
    web->setFolder(inside);
    const auto plain = make({{"url", " example.com/clock "}});
    CHECK(read(plain)
          == nlohmann::json{{"page", plain}, {"name", "example.com"},
                            {"url", "https://example.com/clock"},
                            {"width", 1920}, {"height", 1080}, {"zoom", 1.0}});
    CHECK(row_where(listed(), "name", "example.com")["id"] == plain);

    // All of it, in a folder, each number brought to the nearest it may be.
    const auto wall = make({{"url", "http://10.0.0.5:8080/wall"}, {"name", "Wall"},
                            {"width", 100000}, {"height", 1}, {"zoom", 9},
                            {"folder", folder}});
    CHECK(read(wall)
          == nlohmann::json{{"page", wall}, {"name", "Wall"}, {"url", "http://10.0.0.5:8080/wall"},
                            {"width", 7680}, {"height", 160}, {"zoom", 5.0}});
    CHECK(row_where(listed(folder.get<std::string>()), "name", "Wall")["id"] == wall);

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
    CHECK(fx.bridge.refused(Command::WebPageGet, {{"page", wall}}) == refusal::web_page_gone());
}

TEST_CASE("Bridge: a media file or folder is deleted from the library of its kind",
          "[app][remote][bridge][other-clients][media]")
{
    using seventhslide::db::MediaKind;
    SampleFixture fx;
    auto* repo = fx.facade.media_repo();
    struct Library {
        MediaKind kind;
        Command delete_file;
    };
    const Library libraries[] = {
        {MediaKind::Image, Command::ImageDelete},
        {MediaKind::Video, Command::VideoDelete},
        {MediaKind::Audio, Command::AudioDelete},
    };
    const auto path = [](MediaKind kind, const char* name) {
        return std::string(seventhslide::db::media_subdir(kind)) + "/" + name;
    };
    // The same names in every library: a delete in the wrong one is seen.
    constexpr const char* names[] = {"loose.ogg", "filed.ogg"};
    std::set<std::string> expected;
    for (const auto& library : libraries) {
        for (const char* name : names) {
            seventhslide::test::add_file(fx.facade, library.kind, name, name, "x");
            expected.insert(path(library.kind, name));
        }
    }
    const auto left = [&] {
        std::set<std::string> files;
        for (const auto& library : libraries) {
            for (const char* name : names) {
                const bool listed = repo->get_file(library.kind, name).has_value();
                CHECK(listed == std::filesystem::exists(fx.facade.media_root() / path(library.kind, name)));
                if (listed) {
                    files.insert(path(library.kind, name));
                }
            }
        }
        return files;
    };

    REQUIRE(fx.run(Command::TabSelect, {{"stack", fx.add_stack("Lower thirds")}}));
    const QSignalSpy focused(&fx.facade.library_show(), &ShowConsole::focusedStackChanged);
    for (const auto& library : libraries) {
        INFO(seventhslide::db::media_subdir(library.kind));
        auto folders = repo->folders(library.kind);
        const auto outer = folders.create("Clips");
        const auto inner = folders.create("More", outer);
        (void)repo->add_folder_item(library.kind, inner, "filed.ogg");

        REQUIRE(fx.run(library.delete_file, {{"filename", "loose.ogg"}}));
        expected.erase(path(library.kind, "loose.ogg"));
        CHECK(left() == expected);

        const auto table = seventhslide::db::media_tables(library.kind).folders;
        REQUIRE(fx.run(Command::FolderDelete, {{"kind", seventhslide::db::media_subdir(library.kind)},
                                               {"folder", record_uid(fx.facade, table, outer)}}));
        expected.erase(path(library.kind, "filed.ogg"));
        CHECK(left() == expected);
        CHECK_FALSE(folders.get(outer));
        CHECK_FALSE(folders.get(inner));
    }
    // The console was not refreshed.
    CHECK(focused.isEmpty());
}

TEST_CASE("Bridge: an image that is live is deleted from the library, and is not cleared",
          "[app][remote][bridge][other-clients][media]")
{
    SampleFixture fx;
    REQUIRE(fx.run(Command::ImagePlay, {{"filename", "city.png"}}));
    REQUIRE(fx.run(Command::ImageDelete, {{"filename", "city.png"}}));
    CHECK_FALSE(std::filesystem::exists(fx.facade.media_root() / "images" / "city.png"));
    CHECK(fx.bridge.program()["filename"] == "city.png");
}

TEST_CASE("Bridge: folders of every kind are made, renamed and moved, and items moved into them",
          "[app][remote][bridge][other-clients][media][freeform][web]")
{
    SampleFixture fx;
    using seventhslide::db::MediaKind;
    auto& media = *fx.facade.media();
    struct List {
        const char* kind;
        seventhslide::app::FolderLibrary& library;
        Command move;
        /// What names its item, and the folder of ``elsewhere``'s kind.
        nlohmann::json item;
        const char* elsewhere;
    };
    const auto page = record_uid(fx.facade, "web_pages", fx.lib.web_page);
    const List lists[] = {
        {"images", media.library_for(MediaKind::Image), Command::ImageMove, {{"filename", "ocean.png"}}, "videos"},
        {"videos", media.library_for(MediaKind::Video), Command::VideoMove, {{"filename", "countdown.mp4"}}, "audio"},
        {"audio", media.library_for(MediaKind::Audio), Command::AudioMove, {{"filename", "Postlude.flac"}}, "freeform"},
        {"freeform", *fx.facade.freeformLibrary(), Command::FreeformMove, {{"freeform", fx.uids.freeform}}, "web-pages"},
        {"web-pages", *fx.facade.webLibrary(), Command::WebPageMove, {{"page", page}}, "images"},
    };
    REQUIRE(fx.run(Command::TabSelect, {{"stack", fx.add_stack("Lower thirds")}}));
    const QSignalSpy focused(&fx.facade.library_show(), &ShowConsole::focusedStackChanged);
    for (const auto& list : lists) {
        INFO(list.kind);
        const auto rows = [&](const nlohmann::json& folder) {
            const auto uid = folder.is_string() ? folder.get<std::string>() : std::string();
            return fx.bridge.library_page({.kind = list.kind, .folder = uid})["rows"];
        };
        // The rows' folders, by name; and how many items there are.
        const auto folders = [&](const nlohmann::json& folder) {
            std::vector<std::string> names;
            for (const auto& row : rows(folder)) {
                if (row["type"] == "folder") {
                    names.push_back(row["name"]);
                }
            }
            return names;
        };
        const auto items = [&](const nlohmann::json& folder) {
            const auto all = rows(folder);
            return std::ranges::count_if(all, [](const nlohmann::json& row) { return row["type"] == "item"; });
        };
        // The operator is in a folder: the API's are not made there.
        const auto shown = list.library.createFolder(QStringLiteral("Shown"));
        list.library.setFolder(shown);
        const auto make = [&](nlohmann::json args) {
            args["kind"] = list.kind;
            return fx.bridge.answer(Command::FolderCreate, args).at("folder");
        };
        const auto outer = make({{"name", " Outer "}});
        const auto inner = make({{"name", "Inner"}, {"folder", outer}});
        CHECK(std::ranges::count(folders(nullptr), "Outer") == 1);
        CHECK(folders(outer) == std::vector<std::string>{"Inner"});

        REQUIRE(fx.run(Command::FolderRename, {{"kind", list.kind}, {"folder", inner}, {"name", "Renamed"}}));
        CHECK(folders(outer) == std::vector<std::string>{"Renamed"});
        const auto blank = refusal::name_required();
        CHECK(fx.bridge.refused(Command::FolderCreate, {{"kind", list.kind}, {"name", " "}}) == blank);
        CHECK(fx.bridge.refused(Command::FolderRename, {{"kind", list.kind}, {"folder", inner}, {"name", " "}})
              == blank);

        // An item goes in, and out to the top level.
        auto into = list.item;
        into["folder"] = inner;
        REQUIRE(fx.run(list.move, into));
        CHECK(items(inner) == 1);
        REQUIRE(fx.run(list.move, list.item));
        CHECK(items(inner) == 0);
        const auto out = items(nullptr);
        REQUIRE(fx.run(list.move, into));
        CHECK(items(nullptr) == out - 1);

        // So does a folder, with what is in it.
        CHECK(fx.bridge.invoke(Command::FolderMove, {{"kind", list.kind}, {"folder", outer}, {"into", inner}}).code
              == ErrorCode::Refused);
        REQUIRE(fx.run(Command::FolderMove, {{"kind", list.kind}, {"folder", inner}}));
        CHECK(folders(outer).empty());
        CHECK(std::ranges::count(folders(nullptr), "Renamed") == 1);
        CHECK(items(inner) == 1);
        REQUIRE(fx.run(Command::FolderMove, {{"kind", list.kind}, {"folder", inner}, {"into", outer}}));

        // Another kind's folder is none of this one's, and nothing moves.
        const auto other =
            fx.bridge.answer(Command::FolderCreate, {{"kind", list.elsewhere}, {"name", "Other"}}).at("folder");
        auto astray = list.item;
        astray["folder"] = other;
        const auto gone = refusal::folder_gone();
        CHECK(fx.bridge.refused(list.move, astray) == gone);
        CHECK(fx.bridge.refused(Command::FolderMove, {{"kind", list.kind}, {"folder", inner}, {"into", other}})
              == gone);
        CHECK(fx.bridge.refused(Command::FolderCreate,
                                {{"kind", list.kind}, {"name", "New"}, {"folder", other}})
              == gone);
        CHECK(fx.bridge.refused(Command::FolderDelete, {{"kind", list.kind}, {"folder", other}}) == gone);
        CHECK(folders(outer) == std::vector<std::string>{"Renamed"});
        CHECK(items(inner) == 1);
        CHECK(list.library.folderId() == shown);
    }
    // The console was not refreshed.
    CHECK(focused.isEmpty());
}

TEST_CASE("Bridge: folders, and what is in them, go to the place asked for",
          "[app][remote][bridge][other-clients][media][freeform][web]")
{
    SampleFixture fx;
    struct List {
        const char* kind;
        Command move;
        nlohmann::json one;
        nlohmann::json two;
    };
    const auto pages = fx.bridge.library_page({.kind = "web-pages"})["rows"];
    const auto second = record_uid(fx.facade, "freeform_items",
                                   fx.facade.freeformLibrary()->createFreeform(QStringLiteral("Second")));
    const List lists[] = {
        {"images", Command::ImageMove, {{"filename", "city.png"}}, {{"filename", "snow.png"}}},
        {"videos", Command::VideoMove, {{"filename", "countdown.mp4"}}, {{"filename", "welcome loop.mp4"}}},
        {"audio", Command::AudioMove, {{"filename", "Postlude.flac"}}, {{"filename", "Gathering pad.wav"}}},
        {"freeform", Command::FreeformMove, {{"freeform", fx.uids.freeform}}, {{"freeform", second}}},
        {"web-pages", Command::WebPageMove, {{"page", row_where(pages, "name", "Countdown")["id"]}},
         {{"page", row_where(pages, "name", "Welcome slides")["id"]}}},
    };
    for (const auto& list : lists) {
        INFO(list.kind);
        std::vector<std::string> folders;
        for (const char* name : {"Outer", "A", "B"}) {
            nlohmann::json args{{"kind", list.kind}, {"name", name}};
            if (!folders.empty()) {
                args["folder"] = folders.front();
            }
            folders.push_back(fx.bridge.answer(Command::FolderCreate, args).at("folder"));
        }
        const auto& outer = folders.front();
        // What names the rows of ``outer``, in order: its folders, then its items.
        const auto rows = [&] {
            std::vector<nlohmann::json> out;
            const auto page = fx.bridge.library_page({.kind = list.kind, .folder = outer});
            for (const auto& row : page["rows"]) {
                out.push_back(row.contains("filename") ? row["filename"] : row["id"]);
            }
            return out;
        };
        const auto one = list.one.front();
        const auto two = list.two.front();
        const auto item_to = [&](nlohmann::json args, int index) {
            args["folder"] = outer;
            args["index"] = index;
            return fx.run(list.move, args);
        };
        using Rows = std::vector<nlohmann::json>;
        REQUIRE(item_to(list.one, 0));
        REQUIRE(item_to(list.two, 0));
        CHECK(rows() == Rows{folders[1], folders[2], two, one});
        REQUIRE(item_to(list.one, 0));
        CHECK(rows() == Rows{folders[1], folders[2], one, two});
        REQUIRE(item_to(list.one, 9));
        REQUIRE(fx.run(Command::FolderMove,
                       {{"kind", list.kind}, {"folder", folders[2]}, {"into", outer}, {"index", 0}}));
        CHECK(rows() == Rows{folders[2], folders[1], two, one});

        // Files in no folder have no order; other items do.
        auto to_top = list.two;
        to_top["index"] = 0;
        const bool files = list.two.contains("filename");
        CHECK(fx.bridge.invoke(list.move, to_top).ok != files);
        CHECK(rows().size() == (files ? 4 : 3));
    }
}

TEST_CASE("Bridge: a Freeform item is renamed, and what is live keeps its name",
          "[app][remote][bridge][other-clients][freeform]")
{
    SampleFixture fx;
    auto& freeform = *fx.facade.freeformLibrary();
    auto* repo = freeform.repo();
    const auto rename = [&](const char* name) {
        return nlohmann::json{{"freeform", fx.uids.freeform}, {"name", name}};
    };
    const nlohmann::json play{{"freeform", fx.uids.freeform}};
    REQUIRE(fx.run(Command::FreeformPlay, play));
    const QSignalSpy sent_live(&freeform, &seventhslide::app::FreeformLibraryController::documentSaved);
    REQUIRE(fx.run(Command::FreeformRename, rename(" Harvest ")));
    CHECK(repo->get_item(fx.lib.freeform)->name == "Harvest");
    CHECK(fx.bridge.program()["title"] == "Welcome");
    CHECK(sent_live.isEmpty());
    // Played or opened again, it has the new one.
    REQUIRE(fx.run(Command::FreeformPlay, play));
    CHECK(fx.bridge.program()["title"] == "Harvest");
    REQUIRE(fx.facade.slideEdit()->openFreeform(fx.lib.freeform));
    CHECK(fx.facade.slideEdit()->name() == "Harvest");

    // The editor's save would undo it.
    CHECK(fx.bridge.invoke(Command::FreeformRename, rename("Advent")).code == ErrorCode::Refused);
    fx.facade.slideEdit()->cancel();
    CHECK(fx.bridge.refused(Command::FreeformRename, rename(" ")) == refusal::name_required());
    CHECK(repo->get_item(fx.lib.freeform)->name == "Harvest");

    // One with no document yet still has none; one that cannot be read stays as it is.
    auto item = *repo->get_item(fx.lib.freeform);
    item.document = nlohmann::json::object();
    repo->update_item(item);
    REQUIRE(fx.run(Command::FreeformRename, rename("Advent")));
    CHECK(repo->get_item(fx.lib.freeform)->name == "Advent");
    CHECK(repo->get_item(fx.lib.freeform)->document == nlohmann::json::object());
    item.document = {{"schema", "another"}};
    repo->update_item(item);
    CHECK_FALSE(fx.run(Command::FreeformRename, rename("Lent")));
    CHECK(repo->get_item(fx.lib.freeform)->name == "Harvest");
}

TEST_CASE("Bridge: a media file is renamed in the library of its kind, and keeps its id",
          "[app][remote][bridge][other-clients][media]")
{
    using seventhslide::db::MediaKind;
    SampleFixture fx;
    auto* repo = fx.facade.media_repo();
    const std::pair<MediaKind, Command> renames[] = {{MediaKind::Image, Command::ImageRename},
                                                     {MediaKind::Video, Command::VideoRename},
                                                     {MediaKind::Audio, Command::AudioRename}};
    for (const auto& [kind, rename] : renames) {
        // The same name in every library: a rename in the wrong one is seen.
        seventhslide::test::add_file(fx.facade, kind, "file.ogg", "Before.ogg", "x");
    }
    for (const auto& [kind, rename] : renames) {
        INFO(seventhslide::db::media_subdir(kind));
        REQUIRE(repo->get_file(kind, "file.ogg")->title() == "Before.ogg");
        REQUIRE(fx.run(rename, {{"filename", "file.ogg"}, {"name", "After"}}));
        CHECK(repo->get_file(kind, "file.ogg")->title() == "After.ogg");
        CHECK(std::filesystem::exists(fx.facade.media_root() / seventhslide::db::media_subdir(kind) / "file.ogg"));
        CHECK(fx.bridge.refused(rename, {{"filename", "file.ogg"}, {"name", " "}}) == refusal::name_required());
    }
}

TEST_CASE("Bridge: a file deleted while a service uses it is not brought back",
          "[app][remote][bridge][other-clients][media]")
{
    using seventhslide::db::MediaKind;
    SampleFixture fx;
    REQUIRE(fx.run(Command::RundownAddImage, {{"filename", "city.png"}}));
    REQUIRE(fx.run(Command::ImageDelete, {{"filename", "city.png"}}));
    const auto gone = refusal::media_file_gone();
    CHECK(fx.bridge.refused(Command::ImageMove, {{"filename", "city.png"}, {"folder", fx.uids.image_folder}})
          == gone);
    CHECK(fx.bridge.refused(Command::ImageRename, {{"filename", "city.png"}, {"name", "Town"}}) == gone);
    CHECK(fx.bridge.refused(Command::ImageDelete, {{"filename", "city.png"}}) == gone);
    const auto file = fx.facade.media_repo()->get_file(MediaKind::Image, "city.png");
    REQUIRE(file);
    CHECK_FALSE(file->library_visible);
    // It still plays, and is listed again once a folder holds it.
    CHECK(fx.run(Command::ImagePlay, {{"filename", "city.png"}}));
    (void)fx.facade.media_repo()->add_folder_item(MediaKind::Image, fx.lib.image_folder, "city.png");
    CHECK(fx.run(Command::ImageMove, {{"filename", "city.png"}}));
}

TEST_CASE("Bridge: a Freeform item, and folders of them and of web pages, are deleted",
          "[app][remote][bridge][other-clients][freeform][web]")
{
    SampleFixture fx;
    // A folder in ``library`` with another in it, which holds ``item``.
    const auto file_away = [](auto& library, qint64 item) {
        const auto outer = library.createFolder(QStringLiteral("Outer"));
        const auto inner = library.createFolder(QStringLiteral("Inner"));
        REQUIRE(library.moveFolder(inner, outer).isEmpty());
        REQUIRE(library.moveItems({item}, inner).isEmpty());
        return std::pair(outer, inner);
    };
    auto& freeform = *fx.facade.freeformLibrary();
    const auto filed = freeform.createFreeform(QStringLiteral("Filed"));
    const auto [items, items_inner] = file_away(freeform, filed);
    auto& web = *fx.facade.webLibrary();
    const auto page = seventhslide::test::save_page(fx.facade, QStringLiteral("https://example.com/filed"));
    const auto [pages, pages_inner] = file_away(web, page);

    REQUIRE(fx.run(Command::TabSelect, {{"stack", fx.add_stack("Lower thirds")}}));
    const QSignalSpy focused(&fx.facade.library_show(), &ShowConsole::focusedStackChanged);
    REQUIRE(fx.run(Command::FreeformDelete, {{"freeform", fx.uids.freeform}}));
    CHECK_FALSE(freeform.repo()->get_item(fx.lib.freeform));
    CHECK(freeform.repo()->get_item(filed));

    REQUIRE(fx.run(Command::FolderDelete,
                   {{"kind", "freeform"}, {"folder", record_uid(fx.facade, "freeform_folders", items)}}));
    CHECK_FALSE(freeform.repo()->get_item(filed));
    CHECK_FALSE(freeform.has_folder(items));
    CHECK_FALSE(freeform.has_folder(items_inner));
    CHECK(freeform.has_folder(fx.lib.freeform_folder));
    CHECK(web.has_folder(pages));

    REQUIRE(fx.run(Command::FolderDelete,
                   {{"kind", "web-pages"}, {"folder", record_uid(fx.facade, "web_folders", pages)}}));
    CHECK(web.page(page).isEmpty());
    CHECK_FALSE(web.has_folder(pages));
    CHECK_FALSE(web.has_folder(pages_inner));
    CHECK_FALSE(web.page(fx.lib.web_page).isEmpty());
    // The console was not refreshed.
    CHECK(focused.isEmpty());
}

TEST_CASE("Bridge: a Freeform item open in the slide editor is moved, and not deleted",
          "[app][remote][bridge][other-clients][freeform]")
{
    SampleFixture fx;
    auto& freeform = *fx.facade.freeformLibrary();
    REQUIRE(fx.facade.slideEdit()->openFreeform(fx.lib.freeform));
    REQUIRE(fx.run(Command::FreeformMove,
                   {{"freeform", fx.uids.freeform}, {"folder", fx.uids.freeform_folder}}));
    CHECK(fx.bridge.invoke(Command::FreeformDelete, {{"freeform", fx.uids.freeform}}).code == ErrorCode::Refused);
    const nlohmann::json folder{{"kind", "freeform"}, {"folder", fx.uids.freeform_folder}};
    CHECK(fx.bridge.invoke(Command::FolderDelete, folder).code == ErrorCode::Refused);
    CHECK(freeform.repo()->get_item(fx.lib.freeform));

    // What is saved stays in the folder it was moved to.
    CHECK(fx.facade.slideEdit()->save().isEmpty());
    CHECK(freeform.repo()->list_items_in_folder(fx.lib.freeform_folder).size() == 1);
    CHECK(fx.run(Command::FolderDelete, folder));
}

TEST_CASE("Bridge: a Freeform item that is live is deleted from the library, and is not cleared",
          "[app][remote][bridge][other-clients][freeform]")
{
    SampleFixture fx;
    REQUIRE(fx.run(Command::FreeformPlay, {{"freeform", fx.uids.freeform}}));
    REQUIRE(fx.run(Command::FreeformDelete, {{"freeform", fx.uids.freeform}}));
    CHECK_FALSE(fx.facade.freeformLibrary()->repo()->get_item(fx.lib.freeform));
    CHECK(fx.bridge.program()["title"] == "Welcome");
}

TEST_CASE("Bridge: nothing is filed in or deleted from a library that is view only",
          "[app][remote][bridge][other-clients][media]")
{
    SampleFixture fx;
    const auto pages = fx.bridge.library_page({.kind = "web-pages"});
    const auto images = fx.bridge.library_page({.kind = "images"});
    const auto folder = row_where(pages["rows"], "name", "Announcements")["id"];
    const auto page = row_where(pages["rows"], "name", "Countdown")["id"];
    fx.facade.set_read_only(true);
    const std::pair<Command, nlohmann::json> changes[] = {
        {Command::FreeformRename, {{"freeform", fx.uids.freeform}, {"name", "New"}}},
        {Command::FreeformMove, {{"freeform", fx.uids.freeform}, {"folder", fx.uids.freeform_folder}}},
        {Command::FreeformDelete, {{"freeform", fx.uids.freeform}}},
        {Command::WebPageMove, {{"page", page}, {"folder", folder}}},
        {Command::ImageRename, {{"filename", "city.png"}, {"name", "Town"}}},
        {Command::ImageMove, {{"filename", "city.png"}, {"folder", fx.uids.image_folder}}},
        {Command::ImageDelete, {{"filename", "city.png"}}},
        {Command::FolderCreate, {{"kind", "images"}, {"name", "New"}}},
        {Command::FolderRename, {{"kind", "images"}, {"folder", fx.uids.image_folder}, {"name", "New"}}},
        {Command::FolderMove, {{"kind", "web-pages"}, {"folder", folder}}},
        {Command::FolderDelete, {{"kind", "web-pages"}, {"folder", folder}}},
        {Command::FolderDelete, {{"kind", "images"}, {"folder", fx.uids.image_folder}}},
    };
    for (const auto& [command, args] : changes) {
        INFO(protocol::command_spec(command).name << " " << args.dump());
        CHECK(fx.bridge.refused(command, args) == refusal::view_only());
    }
    CHECK(fx.bridge.library_page({.kind = "web-pages"}) == pages);
    CHECK(fx.bridge.library_page({.kind = "images"}) == images);
    CHECK(std::filesystem::exists(fx.facade.media_root() / "images" / "city.png"));
}

TEST_CASE("Bridge: timers are made, changed, moved and deleted, a service's as the library's",
          "[app][remote][bridge][timers]")
{
    SampleFixture fx;
    const auto list = [&fx](const char* level) { return fx.bridge.section(Section::Timers)[level]; };
    const auto make = [&fx](nlohmann::json args) {
        return fx.bridge.answer(Command::TimerCreate, args)["timer"].get<std::string>();
    };
    using Names = std::vector<std::string>;
    for (const char* level : {"library", "service"}) {
        INFO(level);
        const bool of_service = level == std::string_view("service");
        const auto made = [&](nlohmann::json args) {
            if (of_service) {
                args["service"] = fx.uids.service;
            }
            return make(std::move(args));
        };
        const auto doors = made({{"name", " Doors "}, {"kind", "countdown"}});
        CHECK(list(level)[0]
              == nlohmann::json{{"id", doors},
                                {"name", "Doors"},
                                {"kind", "countdown"},
                                {"lengthSec", 300},
                                {"limitSec", nullptr},
                                {"timeOfDaySec", 36000},
                                {"state", "idle"},
                                {"text", "5:00"},
                                {"shownSec", 300}});
        const auto sermon = made({{"name", "Sermon"}, {"kind", "elapsed"}, {"limitSec", 1800}});
        (void)made({{"name", "Break"}, {"kind", "countdown_to"}, {"timeOfDaySec", 45000}});
        CHECK(texts(list(level), "name") == Names{"Doors", "Sermon", "Break"});

        // What is left out stays, and it runs on.
        REQUIRE(fx.run(Command::TimerStart, {{"timer", sermon}}));
        REQUIRE(fx.run(Command::TimerUpdate, {{"timer", sermon}, {"name", "Message"}, {"limitSec", 0}}));
        const auto message = row_where(list(level), "id", sermon);
        CHECK(message["name"] == "Message");
        CHECK(message["kind"] == "elapsed");
        CHECK(message["limitSec"] == nullptr);
        CHECK(message["state"] == "running");

        // A name is one timer's in its list, however it is written.
        CHECK_FALSE(fx.run(Command::TimerUpdate, {{"timer", sermon}, {"name", "doors"}}));
        CHECK(fx.bridge.refused(Command::TimerUpdate, {{"timer", sermon}, {"name", " "}})
              == refusal::name_required());
        CHECK(texts(list(level), "name") == Names{"Doors", "Message", "Break"});

        REQUIRE(fx.run(Command::TimerMove, {{"timer", doors}, {"index", 1}}));
        CHECK(texts(list(level), "name") == Names{"Message", "Doors", "Break"});
        REQUIRE(fx.run(Command::TimerMove, {{"timer", doors}, {"index", 99}}));
        CHECK(texts(list(level), "name") == Names{"Message", "Break", "Doors"});
        REQUIRE(fx.run(Command::TimerDelete, {{"timer", sermon}}));
        CHECK(texts(list(level), "name") == Names{"Break", "Doors"});
    }

    // One of a service that is not open is changed, and listed once it opens.
    const auto other = make({{"name", "Later"}, {"kind", "countdown"}, {"service", fx.uids.other_service}});
    REQUIRE(fx.run(Command::TimerUpdate, {{"timer", other}, {"lengthSec", 60}}));
    CHECK(list("service").size() == 2);
    REQUIRE(fx.run(Command::ServiceOpen, {{"service", fx.uids.other_service}}));
    REQUIRE(texts(list("service"), "name") == Names{"Later"});
    CHECK(list("service")[0]["lengthSec"] == 60);
    REQUIRE(fx.run(Command::ServiceClose));
    CHECK(list("service").empty());
    CHECK(list("library").size() == 2);
}

TEST_CASE("Bridge: a timer is started, paused and reset, and says what it reads",
          "[app][remote][bridge][timers]")
{
    auto now = QDateTime(QDate(2026, 12, 20), QTime(10, 0));
    const auto start = now;
    SampleFixture fx;
    fx.facade.timers()->set_clocks([&] {
        return seventhslide::app::TimersController::Clocks{now, start.msecsTo(now)};
    });
    const auto made = [&fx](nlohmann::json args) {
        return fx.bridge.answer(Command::TimerCreate, args)["timer"].get<std::string>();
    };
    const auto down = made({{"name", "Down"}, {"kind", "countdown"}, {"lengthSec", 90}});
    const auto noon = made({{"name", "Noon"}, {"kind", "countdown_to"}, {"timeOfDaySec", 43200}});
    const auto reads = [&fx](const std::string& timer, const char* state, const char* text, int sec) {
        const auto row = row_where(fx.bridge.section(Section::Timers)["library"], "id", timer);
        INFO(row.dump());
        return row["state"] == state && row["text"] == text && row["shownSec"] == sec;
    };
    // Each done again changes nothing.
    const auto twice = [&](Command command) {
        return fx.run(command, {{"timer", down}}) && fx.run(command, {{"timer", down}});
    };
    REQUIRE(twice(Command::TimerPause));
    CHECK(reads(down, "idle", "1:30", 90));
    REQUIRE(twice(Command::TimerStart));
    now = now.addMSecs(30'500);
    CHECK(reads(down, "running", "1:00", 60));
    now = now.addSecs(75);
    REQUIRE(twice(Command::TimerPause));
    CHECK(reads(down, "paused", "-0:15", -15));
    REQUIRE(twice(Command::TimerReset));
    CHECK(reads(down, "idle", "1:30", 90));

    now = QDateTime(QDate(2026, 12, 20), QTime(11, 0));
    CHECK(reads(noon, "running", "1:00:00", 3600));
    for (const auto command : {Command::TimerStart, Command::TimerPause, Command::TimerReset}) {
        CHECK_FALSE(fx.run(command, {{"timer", noon}}));
    }

    // How a timer runs is this computer's, so it is worked in a library that
    // is view only; what it is, is not changed there.
    fx.facade.set_read_only(true);
    REQUIRE(fx.run(Command::TimerStart, {{"timer", down}}));
    CHECK(reads(down, "running", "1:30", 90));
    const std::pair<Command, nlohmann::json> changes[] = {
        {Command::TimerCreate, {{"name", "New"}, {"kind", "countdown"}}},
        {Command::TimerUpdate, {{"timer", down}, {"name", "New"}}},
        {Command::TimerMove, {{"timer", down}, {"index", 1}}},
        {Command::TimerDelete, {{"timer", down}}}};
    for (const auto& [command, args] : changes) {
        INFO(protocol::command_spec(command).name);
        CHECK(fx.bridge.refused(command, args) == refusal::view_only());
    }
}

TEST_CASE("Bridge: a stage message is sent and cleared, and the show's section says it",
          "[app][remote][bridge][message]")
{
    LiveFixture fx;
    const auto up = [&fx] { return fx.bridge.section(Section::Show)["message"]; };
    CHECK(up() == nullptr);
    REQUIRE(fx.bridge.run(Command::MessageSend, {{"text", " Please\nstand "}}));
    CHECK(up() == "Please stand");
    // One that is refused leaves the one that is up.
    for (const auto& text : {std::string(" \n "), std::string(501, 'a')}) {
        CHECK_FALSE(fx.bridge.run(Command::MessageSend, {{"text", text}}));
    }
    CHECK(up() == "Please stand");
    REQUIRE(fx.bridge.run(Command::MessageSend, {{"text", std::string(500, 'a')}}));
    REQUIRE(fx.bridge.run(Command::MessageClear));
    CHECK(up() == nullptr);
}

TEST_CASE("Bridge: a program cannot make a web page of a file on this computer",
          "[app][remote][bridge][other-clients][web]")
{
    // It could then read the file from the page's picture.
    SampleFixture fx;
    auto* web = fx.facade.webLibrary();
    const auto page = record_uid(fx.facade, "web_pages", save_page(fx.facade, QStringLiteral("/srv/wall.html")));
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

    // A site's address with a file's in it is the site's.
    const auto site = fx.bridge.answer(Command::WebPageCreate, {{"url", "example.com/?u=file:///etc/passwd"}});
    CHECK(fx.bridge.answer(Command::WebPageGet, site)["url"] == "https://example.com/?u=file:///etc/passwd");

    // One the console made of a file keeps it: what is read can be sent back.
    auto read = fx.bridge.answer(Command::WebPageGet, {{"page", page}});
    CHECK(read["url"] == "file:///srv/wall.html");
    read["name"] = "Wall";
    REQUIRE(fx.run(Command::WebPageUpdate, read));
    CHECK(fx.bridge.answer(Command::WebPageGet, {{"page", page}}) == read);
}

namespace {

/// A picture's bytes, in ``format``.
std::string picture_bytes(const char* format)
{
    QByteArray bytes;
    QBuffer out(&bytes);
    REQUIRE(seventhslide::test::solid_image({40, 30}, QColor(20, 120, 220), QImage::Format_RGB32)
                .save(&out, format));
    return bytes.toStdString();
}

/// Whether what is left of the uploads dropped goes, as it does off the GUI
/// thread.
bool staging_goes(const SessionFacade& facade)
{
    return seventhslide::test::wait_until([&facade] {
        return std::ranges::none_of(seventhslide::db::k_media_kinds, [&facade](auto kind) {
            return seventhslide::test::any_staging(facade, kind);
        });
    });
}

nlohmann::json progress(std::size_t received, const nlohmann::json& filename = nullptr)
{
    return {{"received", received}, {"filename", filename}};
}

}  // namespace

TEST_CASE("Bridge: a file sent in parts is in the library as it was",
          "[app][remote][bridge][other-clients][uploads]")
{
    SampleFixture fx;
    const std::string png = picture_bytes("png");
    REQUIRE(png.size() > 60);
    const auto started = fx.bridge.answer(Command::UploadStart,
                                          {{"kind", "images"}, {"name", "DCIM\\Camera/Beach day.PNG"},
                                           {"bytes", png.size()}, {"folder", fx.uids.image_folder}});
    const auto id = started.at("upload").get<std::string>();
    CHECK(started.at("partBytes") == protocol::k_max_upload_part);

    CHECK(fx.bridge.part(id, 0, png.substr(0, 50)).data == progress(50));
    // Sent again, sent past a gap, or nothing sent: where to go on from.
    CHECK(fx.bridge.part(id, 0, png.substr(0, 50)).data == progress(50));
    CHECK(fx.bridge.part(id, 55, png.substr(55)).data == progress(50));
    CHECK(fx.bridge.part(id, 50, "").data == progress(50));
    CHECK(fx.bridge.part(id, 50, png.substr(50) + "x").code == ErrorCode::InvalidArgs);
    CHECK(fx.bridge.part(id, 50, png.substr(50, 7)).data == progress(57));
    const auto done = fx.bridge.part(id, 57, png.substr(57));
    REQUIRE(done.ok);
    const auto filename = done.data.at("filename").get<std::string>();
    CHECK(done.data == progress(png.size(), filename));
    // The answer was lost: it is given again, and the file is there once.
    CHECK(fx.bridge.part(id, 57, png.substr(57)).data == done.data);
    CHECK(fx.bridge.invoke(Command::UploadCancel, {{"upload", id}}).code == ErrorCode::NotFound);

    CHECK(seventhslide::test::read_file(fx.facade.media_root() / "images" / filename) == png);
    const auto rows = fx.bridge.library_page({.kind = "images", .folder = fx.uids.image_folder})["rows"];
    CHECK(rows.size() == 3);
    CHECK(row_where(rows, "filename", filename)["title"] == "Beach day.PNG");
    CHECK(staging_goes(fx.facade));
}

TEST_CASE("Bridge: a file the library does not take is refused before any of it is sent",
          "[app][remote][bridge][other-clients][uploads]")
{
    SampleFixture fx;
    const auto start = [&fx](const char* kind, const char* name, const nlohmann::json& bytes) {
        return fx.bridge.invoke(Command::UploadStart, {{"kind", kind}, {"name", name}, {"bytes", bytes}});
    };
    CHECK(start("images", "song.mp3", 10).error == "song.mp3: not a picture SeventhSlide can use");
    CHECK(start("videos", "beach.jpg", 10).error == "beach.jpg: not a video SeventhSlide can use");
    CHECK(start("audio", "beach", 10).error == "beach: not an audio file SeventhSlide can use");
    CHECK(start("images", "Logo.SVG", 10).error
          == "Logo.SVG: an SVG picture can only be imported on the computer itself");
    CHECK(start("images", "DCIM/.jpg", 10).error == "The file needs a name before its extension.");
    CHECK(start("images", "beach.jpg", 51 << 20).error == "beach.jpg: the file is larger than a library takes");
    CHECK(start("videos", "film.mp4", 9'000'000'000).error == "film.mp4: the file is larger than a library takes");
    for (const nlohmann::json& bytes : {nlohmann::json(0), nlohmann::json(-5), nlohmann::json(1.5)}) {
        INFO(bytes.dump());
        CHECK(start("images", "beach.jpg", bytes).code == ErrorCode::InvalidArgs);
    }
    CHECK(fx.bridge.refused(Command::UploadStart, {{"kind", "videos"}, {"name", "a.mp4"}, {"bytes", 10},
                                                   {"folder", fx.uids.image_folder}})
          == refusal::folder_gone());
    fx.facade.set_read_only(true);
    CHECK(start("images", "beach.jpg", 10).error == refusal::view_only().toStdString());
    fx.facade.set_read_only(false);
}

TEST_CASE("Bridge: files that do not all fit on the disk are not all begun",
          "[app][remote][bridge][other-clients][uploads]")
{
    SampleFixture fx;
    const auto available = std::filesystem::space(fx.facade.media_root()).available;
    const auto bytes = std::min<std::uintmax_t>(
        available / 2, seventhslide::db::max_import_bytes(seventhslide::db::MediaKind::Video));
    std::vector<std::string> ids;
    for (std::uintmax_t i = 0; i < available / bytes + 2; ++i) {
        ids.push_back(fx.bridge.answer(Command::UploadStart, {{"kind", "videos"}, {"name", "film.mp4"},
                                                              {"bytes", bytes}})
                          .at("upload"));
    }
    CHECK(fx.bridge.part(ids.front(), 0, "x").data == progress(1));
    for (std::size_t i = 1; i + 1 < ids.size(); ++i) {
        (void)fx.bridge.part(ids[i], 0, "x");
    }
    CHECK(fx.bridge.part(ids.back(), 0, "x").error == "film.mp4: there is not room enough on the disk");
    CHECK(fx.bridge.part(ids.back(), 0, "x").code == ErrorCode::NotFound);
}

TEST_CASE("Bridge: what is sent as a picture and is not one stays out of the library",
          "[app][remote][bridge][other-clients][uploads]")
{
    // An SVG shows any picture its text names, so its thumbnail would give a
    // program every picture on the computer.
    SampleFixture fx;
    const auto pictures = fx.bridge.library_page({.kind = "images"});
    for (const std::string& body :
         {std::string(R"(<svg xmlns="http://www.w3.org/2000/svg" width="9" height="9"/>)"),
          std::string("no picture at all")}) {
        INFO(body);
        const auto id = fx.bridge.answer(Command::UploadStart, {{"kind", "images"}, {"name", "beach.png"},
                                                                {"bytes", body.size()}})
                            .at("upload").get<std::string>();
        CHECK(fx.bridge.part(id, 0, body).error == "beach.png: not a picture SeventhSlide can use");
        CHECK(fx.bridge.part(id, 0, body).code == ErrorCode::NotFound);
    }
    CHECK(fx.bridge.library_page({.kind = "images"}) == pictures);
    CHECK(staging_goes(fx.facade));
}

TEST_CASE("Bridge: a picture of each format the library has may be sent",
          "[app][remote][bridge][other-clients][uploads]")
{
    SampleFixture fx;
    // Qt writes no GIF.
    std::vector<std::pair<std::string, std::string>> pictures{
        {"dot.gif", std::string("GIF89a\x01\0\x01\0\x80\0\0\0\0\0\xff\xff\xff,\0\0\0\0\x01\0\x01\0"
                                "\0\x02\x02\x44\x01\0;", 35)}};
    const auto written = QImageWriter::supportedImageFormats();
    for (const char* format : {"png", "jpg", "jpeg", "bmp", "webp"}) {
        if (written.contains(format)) {
            pictures.emplace_back(std::string("beach.") + format, picture_bytes(format));
        }
    }
    REQUIRE(pictures.size() >= 5);
    for (const auto& [name, bytes] : pictures) {
        INFO(name);
        const auto id = fx.bridge.answer(Command::UploadStart,
                                         {{"kind", "images"}, {"name", name}, {"bytes", bytes.size()}})
                            .at("upload").get<std::string>();
        const auto done = fx.bridge.part(id, 0, bytes);
        INFO(done.error);
        CHECK(done.ok);
    }
}

TEST_CASE("Bridge: an upload given up, or whose library closed, is answered and leaves nothing",
          "[app][remote][bridge][other-clients][uploads]")
{
    SampleFixture fx;
    const auto start = [&fx] {
        return fx.bridge.answer(Command::UploadStart, {{"kind", "audio"}, {"name", "a.mp3"}, {"bytes", 6}})
            .at("upload").get<std::string>();
    };
    for (const bool closes : {false, true}) {
        INFO(closes);
        const auto id = start();
        REQUIRE(fx.bridge.part(id, 0, "one").ok);
        // While its next part is being written, and one more comes.
        std::optional<CommandResult> written;
        fx.bridge.send_part(id, 3, "two", written);
        CHECK(fx.bridge.part(id, 3, "two").code == ErrorCode::Busy);
        REQUIRE_FALSE(written);
        if (closes) {
            // The same library, opened again: what was sent is swept.
            REQUIRE(fx.facade.open_database(fx.facade.media_root().parent_path() / "library.db"));
        } else {
            REQUIRE(fx.run(Command::UploadCancel, {{"upload", id}}));
        }
        REQUIRE(seventhslide::test::wait_until([&] { return written.has_value(); }));
        CHECK(written->code == ErrorCode::NotFound);
        CHECK(fx.bridge.part(id, 3, "two").code == ErrorCode::NotFound);
        CHECK(staging_goes(fx.facade));
    }

    // A library that becomes view only takes no more.
    const auto viewed = start();
    fx.facade.set_read_only(true);
    CHECK(fx.bridge.part(viewed, 0, "one").code == ErrorCode::NotFound);
    fx.facade.set_read_only(false);

    // One whose file is not as it was left does not go on.
    const auto id = start();
    REQUIRE(fx.bridge.part(id, 0, "one").ok);
    for (const auto& file : std::filesystem::directory_iterator(fx.facade.media_root() / "audio")) {
        if (seventhslide::library::is_staging_name(file.path().filename().string())) {
            std::filesystem::resize_file(file.path(), 2);
        }
    }
    CHECK(fx.bridge.part(id, 3, "two").code == ErrorCode::Failed);
    CHECK(staging_goes(fx.facade));
}

TEST_CASE("Bridge: an upload sent nothing for long is forgotten", "[app][remote][bridge][uploads]")
{
    SampleFixture fx;
    seventhslide::app::MediaUploads uploads(fx.facade);
    const auto id = uploads.start(seventhslide::db::MediaKind::Audio, "a.mp3", 6, std::nullopt)
                        .data.at("upload").get<std::string>();
    const auto received = [&](std::uint64_t offset, const char* bytes) {
        std::optional<CommandResult> answer;
        uploads.receive(id, offset, bytes, [&](CommandResult result) { answer = std::move(result); });
        REQUIRE(seventhslide::test::wait_until([&] { return answer.has_value(); }));
        return *answer;
    };
    CHECK(received(0, "one").data == progress(3));
    uploads.drop_idle();
    CHECK(received(3, "").data == progress(3));
    uploads.drop_idle(std::chrono::seconds(0));
    CHECK(received(3, "two").code == ErrorCode::NotFound);
    CHECK(staging_goes(fx.facade));
}

TEST_CASE("Bridge: a song item's own copy is read and changed, live or not",
          "[app][remote][bridge][other-clients][songs]")
{
    SampleFixture fx;
    const auto library_song = fx.facade.library()->song(fx.lib.first_song).value();
    const auto grace = fx.items()[0]["id"];
    const auto copy = [&fx](const nlohmann::json& item) {
        return fx.bridge.answer(Command::RundownGetSong, {{"item", item}});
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
        CHECK(fx.bridge.refused(command, {{"item", divider}}) == refusal::not_a_song());
    }
}

TEST_CASE("Bridge: items are pinned to a stack and given actions",
          "[app][remote][bridge][other-clients][stacks]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto reading = fx.item_id("John 3:16-17");
    const auto picture = fx.item_id("sunrise.png");

    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", lower}}));
    CHECK(fx.items()[3]["stack"] == lower);

    const auto act = [&](const nlohmann::json& actions) {
        return fx.run(Command::RundownSetActions, {{"item", grace}, {"actions", actions}});
    };
    const nlohmann::json play_reading{{"play", reading}};
    REQUIRE(act({{{"clear", lower}}, play_reading}));
    const auto listed = [](const char* kind, const std::string& id) {
        nlohmann::json action{{"play", nullptr}, {"clear", nullptr}, {"startTimer", nullptr},
                              {"pauseTimer", nullptr}, {"resetTimer", nullptr}, {"blank", nullptr},
                              {"freeze", nullptr}, {"output", nullptr}, {"stack", nullptr},
                              {"sendMessage", nullptr}, {"clearMessage", nullptr}, {"playMedia", nullptr},
                              {"pauseMedia", nullptr}, {"restartMedia", nullptr}, {"seekMedia", nullptr},
                              {"skipMedia", nullptr}, {"showStack", nullptr}, {"hideStack", nullptr},
                              {"showContent", nullptr}, {"hideContent", nullptr}, {"seconds", nullptr},
                              {"gainDb", nullptr}, {"mute", nullptr}, {"headerOnly", nullptr}};
        action[kind] = id;
        return action;
    };
    const nlohmann::json kept = {listed("clear", lower), listed("play", reading)};
    CHECK(fx.items()[0]["actions"] == kept);
    // One on its own stack, or that names nothing here, or not one thing.
    CHECK_FALSE(act({play_reading, {{"play", picture}}}));
    CHECK_FALSE(act({{{"play", k_unknown_uid}}}));
    CHECK_FALSE(act({{{"clear", "no such stack"}}}));
    CHECK_FALSE(act({{{"play", reading}, {"clear", lower}}}));
    CHECK_FALSE(act(nlohmann::json::array({nlohmann::json::object()})));
    CHECK(fx.items()[0]["actions"] == kept);
    // One that cannot run is not listed, and is kept.
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", grace}, {"stack", lower}}));
    CHECK(fx.items()[0]["actions"].empty());
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", grace}, {"stack", ""}}));
    CHECK(fx.items()[0]["actions"] == kept);
    REQUIRE(act(nlohmann::json::array()));
    CHECK(fx.items()[0]["actions"].empty());

    // On a timer: the library's or the open service's, but none that counts to
    // a time.
    const auto timer = [&fx](nlohmann::json args) {
        return fx.bridge.answer(Command::TimerCreate, args)["timer"].get<std::string>();
    };
    const auto doors = timer({{"name", "Doors"}, {"kind", "countdown"}});
    const auto sermon = timer({{"name", "Sermon"}, {"kind", "elapsed"}, {"service", fx.uids.service}});
    const auto noon = timer({{"name", "Noon"}, {"kind", "countdown_to"}});
    REQUIRE(act({{{"resetTimer", sermon}}, {{"startTimer", sermon}}, {{"pauseTimer", doors}}}));
    const nlohmann::json works = {listed("resetTimer", sermon), listed("startTimer", sermon),
                                  listed("pauseTimer", doors)};
    CHECK(fx.items()[0]["actions"] == works);
    CHECK_FALSE(act({{{"startTimer", noon}}}));
    CHECK_FALSE(act({{{"startTimer", k_unknown_uid}}}));
    CHECK_FALSE(act({{{"startTimer", doors}, {"resetTimer", doors}}}));
    CHECK_FALSE(act({{{"startTimer", doors}, {"clear", lower}}}));
    CHECK(fx.items()[0]["actions"] == works);
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}, {"live", true}}));
    CHECK(row_where(fx.bridge.section(Section::Timers)["service"], "id", sermon)["state"] == "running");
    REQUIRE(fx.run(Command::TimerDelete, {{"timer", sermon}}));
    CHECK(fx.items()[0]["actions"] == nlohmann::json::array({listed("pauseTimer", doors)}));

    // Back to its type's stack.
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", ""}}));
    CHECK(fx.items()[3]["stack"] == nullptr);
}

TEST_CASE("Bridge: an item's actions turn a stack or a content type on or off on an output",
          "[app][remote][bridge][actions]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto output = fx.facade.library_show().session().outputs().front().id;
    const auto invoke = [&](nlohmann::json action) {
        return fx.bridge.invoke(Command::RundownSetActions,
                                {{"item", grace}, {"actions", nlohmann::json::array({std::move(action)})}});
    };
    REQUIRE(fx.run(Command::RundownSetActions,
                   {{"item", grace},
                    {"actions", {{{"showStack", lower}, {"output", output}},
                                 {{"hideContent", "video"}, {"output", output}}}}}));
    const auto kept = fx.items()[0]["actions"];
    REQUIRE(kept.size() == 2);
    CHECK(kept[0]["showStack"] == lower);
    CHECK(kept[0]["output"] == output);
    CHECK(kept[0]["stack"] == nullptr);
    CHECK(kept[1]["hideContent"] == "video");
    CHECK(kept[1]["hideStack"] == nullptr);
    // As it lists them, it takes them back.
    REQUIRE(fx.run(Command::RundownSetActions, {{"item", grace}, {"actions", kept}}));
    CHECK(fx.items()[0]["actions"] == kept);

    for (const auto& refused : std::vector<nlohmann::json>{
             {{"showStack", lower}},
             {{"showStack", lower}, {"output", output}, {"stack", lower}},
             {{"showStack", lower}, {"hideStack", lower}, {"output", output}},
             {{"showStack", lower}, {"output", output}, {"seconds", 5}},
             {{"hideContent", "smell"}, {"output", output}}}) {
        INFO(refused.dump());
        CHECK_FALSE(invoke(refused).ok);
    }
    CHECK(invoke({{"showStack", "gone"}, {"output", output}}).code == ErrorCode::NotFound);
    CHECK(invoke({{"showStack", lower}, {"output", "gone"}}).code == ErrorCode::NotFound);
    CHECK(invoke({{"showContent", "video"}, {"output", "gone"}}).code == ErrorCode::NotFound);
    CHECK(fx.items()[0]["actions"] == kept);
}

TEST_CASE("Bridge: an item's actions blank, freeze and send the message", "[app][remote][bridge][actions]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto output = fx.facade.library_show().session().outputs().front().id;
    const std::string own = fx.facade.library_show().session().focused_stack_id();
    const auto act = [&](const nlohmann::json& actions) {
        return fx.run(Command::RundownSetActions, {{"item", grace}, {"actions", actions}});
    };
    const auto listed = [&] { return fx.items()[0]["actions"]; };

    const nlohmann::json sent = {{{"freeze", true}, {"output", output}},
                                 {{"blank", true}, {"stack", own}},
                                 {{"freeze", false}, {"stack", lower}},
                                 {{"blank", false}},
                                 {{"sendMessage", " Please\n stand "}}};
    REQUIRE(act(sent));
    const auto kept = listed();
    REQUIRE(kept.size() == 5);
    CHECK(kept[0]["freeze"] == true);
    CHECK(kept[0]["output"] == output);
    CHECK(kept[0]["stack"] == nullptr);
    CHECK(kept[0]["blank"] == nullptr);
    CHECK(kept[1]["blank"] == true);
    CHECK(kept[1]["stack"] == own);
    CHECK(kept[3]["blank"] == false);
    CHECK(kept[3]["output"] == nullptr);
    CHECK(kept[4]["sendMessage"] == "Please stand");
    CHECK(kept[4]["clearMessage"] == nullptr);
    // As it lists them, it takes them back.
    REQUIRE(act(kept));
    CHECK(listed() == kept);

    const std::string longest(500, 'x');
    for (const auto& refused : std::vector<nlohmann::json>{
             {{"blank", true}, {"freeze", true}},
             {{"blank", true}, {"output", output}, {"stack", lower}},
             {{"freeze", true}, {"stack", own}},
             {{"clear", lower}, {"output", output}},
             {{"output", output}},
             {{"sendMessage", "  "}},
             {{"sendMessage", longest + "x"}},
             {{"clearMessage", false}}}) {
        INFO(refused.dump());
        CHECK_FALSE(act(nlohmann::json::array({refused})));
    }
    for (const char* of : {"output", "stack"}) {
        const nlohmann::json gone{{"blank", true}, {of, "gone"}};
        CHECK(fx.bridge.invoke(Command::RundownSetActions, {{"item", grace}, {"actions", nlohmann::json::array({gone})}})
                  .code
              == ErrorCode::NotFound);
    }
    CHECK(listed() == kept);

    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}, {"live", true}}));
    CHECK(fx.bridge.section(Section::Show)["message"] == "Please stand");
    CHECK(row_where(fx.bridge.section(Section::Outputs)["list"], "id", output)["frozen"] == true);
    REQUIRE(act({{{"sendMessage", longest}}, {{"clearMessage", true}}}));
    CHECK(listed()[1]["clearMessage"] == true);
    CHECK(listed()[1]["sendMessage"] == nullptr);
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}, {"live", true}}));
    CHECK(fx.bridge.section(Section::Show)["message"] == nullptr);

    // A divider's can be for its header alone, and no other item's.
    auto header = kept;
    for (auto& action : header) {
        action["headerOnly"] = true;
    }
    CHECK_FALSE(act(header));
    REQUIRE(fx.run(Command::RundownAddDivider, {{"title", "Sermon"}}));
    const auto divider = fx.item_id("Sermon");
    REQUIRE(fx.run(Command::RundownSetActions, {{"item", divider}, {"actions", header}}));
    CHECK(fx.items().back()["actions"] == header);
    REQUIRE(fx.run(Command::RundownSetActions, {{"item", divider}, {"actions", kept}}));
    CHECK(fx.items().back()["actions"][0]["headerOnly"] == false);
}

TEST_CASE("Bridge: an item's actions work a stack's media", "[app][remote][bridge][actions]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    auto& session = fx.facade.library_show().session();
    const std::string own = session.focused_stack_id();
    const auto act = [&](const nlohmann::json& action) {
        return fx.bridge.invoke(Command::RundownSetActions,
                                {{"item", grace}, {"actions", nlohmann::json::array({action})}});
    };
    const auto listed = [&] { return fx.items()[0]["actions"]; };

    REQUIRE(fx.run(Command::RundownSetActions,
                   {{"item", grace},
                    {"actions", {{{"pauseMedia", lower}}, {{"seekMedia", lower}, {"seconds", 0}},
                                 {{"skipMedia", lower}, {"seconds", -10}}}}}));
    const auto kept = listed();
    REQUIRE(kept.size() == 3);
    CHECK(kept[0]["pauseMedia"] == lower);
    CHECK(kept[0]["seconds"] == nullptr);
    CHECK(kept[0]["playMedia"] == nullptr);
    CHECK(kept[1]["seekMedia"] == lower);
    CHECK(kept[1]["seconds"] == 0);
    CHECK(kept[2]["seconds"] == -10);
    // As it lists them, it takes them back.
    REQUIRE(fx.run(Command::RundownSetActions, {{"item", grace}, {"actions", kept}}));
    CHECK(listed() == kept);

    for (const auto& refused : std::vector<nlohmann::json>{
             {{"playMedia", own}},
             {{"playMedia", lower}, {"pauseMedia", lower}},
             {{"playMedia", lower}, {"clear", lower}},
             {{"playMedia", lower}, {"seconds", 5}},
             {{"playMedia", lower}, {"stack", lower}},
             {{"clear", lower}, {"seconds", 5}},
             {{"seekMedia", lower}},
             {{"seekMedia", lower}, {"seconds", -1}},
             {{"skipMedia", lower}, {"seconds", 0}},
             {{"skipMedia", lower}, {"seconds", 360000}}}) {
        INFO(refused.dump());
        CHECK_FALSE(act(refused).ok);
    }
    CHECK(act({{"playMedia", "gone"}}).code == ErrorCode::NotFound);
    CHECK(listed() == kept);

    REQUIRE(fx.run(Command::VideoPlay, {{"filename", "welcome loop.mp4"}, {"stack", lower}}));
    REQUIRE(session.find_stack(lower)->program.is_playing());
    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}, {"live", true}}));
    CHECK_FALSE(session.find_stack(lower)->program.is_playing());
}

TEST_CASE("Bridge: an item's actions set a level, mute and unmute", "[app][remote][bridge][actions]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const std::string own = fx.facade.library_show().session().focused_stack_id();
    const std::string output = fx.facade.library_show().session().outputs().front().id;
    const auto act = [&](const nlohmann::json& action) {
        return fx.bridge.invoke(Command::RundownSetActions,
                                {{"item", grace}, {"actions", nlohmann::json::array({action})}});
    };
    const auto listed = [&] { return fx.items()[0]["actions"]; };

    // Above 0 dB is 0 dB, as where a level is set at once.
    REQUIRE(fx.run(Command::RundownSetActions,
                   {{"item", grace},
                    {"actions", {{{"gainDb", 6}, {"stack", lower}}, {{"gainDb", -12.5}, {"stack", own}},
                                 {{"gainDb", -200}, {"output", output}}, {{"mute", true}, {"output", output}},
                                 {{"mute", false}, {"stack", lower}}}}}));
    const auto kept = listed();
    REQUIRE(kept.size() == 5);
    CHECK(kept[0]["gainDb"] == 0.0);
    CHECK(kept[0]["stack"] == lower);
    CHECK(kept[0]["output"] == nullptr);
    CHECK(kept[0]["mute"] == nullptr);
    CHECK(kept[1]["gainDb"] == -12.5);
    CHECK(kept[2]["gainDb"] == -96.0);
    CHECK(kept[2]["output"] == output);
    CHECK(kept[3]["mute"] == true);
    CHECK(kept[3]["gainDb"] == nullptr);
    CHECK(kept[4]["mute"] == false);
    // As it lists them, it takes them back.
    REQUIRE(fx.run(Command::RundownSetActions, {{"item", grace}, {"actions", kept}}));
    CHECK(listed() == kept);

    // Each for its own reason, and not as something that is gone.
    const auto refused = [&](const nlohmann::json& action, const std::string& why) {
        INFO(action.dump());
        const auto result = act(action);
        CHECK_FALSE(result.ok);
        CHECK(result.code == ErrorCode::Refused);
        INFO(result.error);
        CHECK(result.error.find(why) != std::string::npos);
    };
    refused({{"gainDb", -6}}, "with gainDb and mute");
    refused({{"mute", true}}, "with gainDb and mute");
    refused({{"gainDb", "-6"}, {"stack", lower}}, "0 dB or lower");
    refused({{"gainDb", -6}, {"stack", lower}, {"output", output}}, "only one of them");
    refused({{"gainDb", -6}, {"mute", true}, {"stack", lower}}, "does one thing");
    refused({{"mute", true}, {"blank", true}, {"stack", lower}}, "does one thing");
    refused({{"mute", true}, {"stack", lower}, {"seconds", 5}}, "seekMedia");
    for (const char* of : {"output", "stack"}) {
        CHECK(act({{"gainDb", -6}, {of, "gone"}}).code == ErrorCode::NotFound);
    }
    CHECK(listed() == kept);

    REQUIRE(fx.run(Command::RundownPlay, {{"item", grace}, {"live", true}}));
    const auto mixer = fx.bridge.section(Section::Mixer);
    CHECK(mixer["stacks"][own]["gainDb"] == -12.5);
    CHECK(mixer["outputs"][output]["gainDb"] == -96.0);
    CHECK(mixer["outputs"][output]["muted"] == true);
}

TEST_CASE("Bridge: a command that names a stack works it without moving any tab",
          "[app][remote][bridge][other-clients][stacks]")
{
    SampleFixture fx;
    seventhslide::test::FakeWebRenderers renderers{fx.facade};
    const std::string lower = fx.add_stack("Lower thirds");
    const std::string lobby = fx.add_stack("Lobby");
    REQUIRE(fx.run(Command::RundownPlay, {{"item", fx.item_id("Amazing Grace")}}));
    const std::string main = fx.bridge.tab();
    REQUIRE(fx.run(Command::VideoPlay, {{"filename", "welcome loop.mp4"}, {"stack", lower}}));
    REQUIRE(fx.bridge.tab() == lower);
    const auto pages = fx.bridge.library_page({.kind = "web-pages"})["rows"];
    const auto page = row_where(pages, "name", "Countdown")["id"];
    REQUIRE(fx.run(Command::WebPagePlay, {{"page", page}, {"stack", lobby}}));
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

    const QString nothing_live =
        SessionRemoteBridge::tr("Nothing of the service is live on that stack.");
    const QString none_after =
        SessionRemoteBridge::tr("There is no item after this one for that stack.");
    const QString none_before =
        SessionRemoteBridge::tr("There is no item before this one for that stack.");

    // Nothing of the service live: a client starts it with rundown.play.
    CHECK(fx.bridge.refused(Command::RundownNext) == nothing_live);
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
    CHECK(fx.bridge.refused(Command::RundownNext) == none_after);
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
    CHECK(fx.bridge.refused(Command::RundownNext, {{"stack", lower}}) == none_after);
    REQUIRE(fx.run(Command::RundownPrevious, {{"stack", lower}}));
    CHECK(on_lower() == pictures[1]);
    REQUIRE(fx.run(Command::RundownPrevious, {{"stack", lower}}));
    CHECK(on_lower() == pictures[0]);
    CHECK(fx.bridge.refused(Command::RundownPrevious, {{"stack", lower}}) == none_before);
    CHECK(fx.bridge.tab() == main);

    // A clear leaves the stack none of the service's rows to go on from.
    REQUIRE(fx.run(Command::StackClear, {{"stack", main}}));
    CHECK(fx.bridge.refused(Command::RundownNext, {{"stack", main}}) == nothing_live);

    REQUIRE(fx.run(Command::ServiceClose));
    CHECK(fx.bridge.refused(Command::RundownNext) == refusal::no_service_open());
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
                   {{"folder", fx.uids.image_folder},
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

    // One image is a list of one, with no folder.
    REQUIRE(fx.run(Command::ImagePlay, {{"filename", "city.png"}}));
    CHECK(fx.bridge.section(Section::ProgramImages)
          == nlohmann::json{{"folderName", nullptr},
                            {"filenames", nlohmann::json::array({"city.png"})},
                            {"index", 0}});
}

// --- records named by uid -------------------------------------------------

TEST_CASE("Bridge: reading and changing the library from another tab leaves the console alone",
          "[app][remote][bridge][other-clients]")
{
    SampleFixture fx;
    REQUIRE(fx.run(Command::TabSelect, {{"stack", fx.add_stack("Lower thirds")}}));
    const auto song = fx.uids.song;
    const auto bible = fx.uids.bible;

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
    SampleFixture fx;
    const std::vector<std::pair<const char*, QString>> records{
        {"song", refusal::song_gone()},       {"bible", refusal::bible_gone()},
        {"page", refusal::web_page_gone()},   {"freeform", refusal::freeform_gone()},
        {"folder", refusal::folder_gone()},   {"into", refusal::folder_gone()},
        {"filename", refusal::media_file_gone()},
        {"output", refusal::output_gone()},   {"source", refusal::live_source_gone()},
        {"service", refusal::service_gone()}, {"item", refusal::service_item_gone()},
        {"timer", refusal::timer_gone()}};
    for (const auto& spec : protocol::command_table()) {
        for (const auto& [key, gone] : records) {
            if (seventhslide::util::find_by(spec.args, key, &protocol::ArgSpec::key) == nullptr) {
                continue;
            }
            // Well formed or not, a uid that names nothing is answered as a
            // record that has gone, never as another error.
            for (const char* uid : {k_unknown_uid, "not a uid"}) {
                INFO(spec.name << " with " << key << " " << uid);
                // Some need a ``kind`` to know whose folder it is.
                const auto result = fx.bridge.invoke(spec.command, {{key, uid}, {"kind", "images"}});
                CHECK(result.code == ErrorCode::NotFound);
                CHECK(result.error == gone.toStdString());
            }
        }
    }
    // A uid is one table's: a Bible's names no song.
    const auto bible = fx.uids.bible;
    CHECK(fx.bridge.refused(Command::SongPlay, {{"song", bible}}) == refusal::song_gone());
    // Nothing changed: the service that was open still is, whole.
    CHECK(fx.facade.library_show().rundown()->serviceId() == fx.lib.service);
    CHECK(fx.titles().size() == 8);
}

TEST_CASE("Bridge: a list of items with one uid no item has is refused whole",
          "[app][remote][bridge][stacks]")
{
    SampleFixture fx;
    const auto start = fx.titles();
    auto reversed = fx.ids();
    std::ranges::reverse(reversed);
    // One that names no item, one named twice, and one left out.
    for (const auto& last : {std::string(k_unknown_uid), reversed.front()}) {
        reversed.back() = last;
        CHECK_FALSE(fx.run(Command::RundownReorder, {{"items", reversed}}));
    }
    reversed.pop_back();
    CHECK_FALSE(fx.run(Command::RundownReorder, {{"items", reversed}}));
    CHECK(fx.titles() == start);
}

TEST_CASE("Bridge: an item of a service that is not open is refused as gone",
          "[app][remote][bridge][stacks]")
{
    SampleFixture fx;
    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto reading = fx.item_id("John 3:16-17");
    const auto start = fx.titles();

    // Another service open, with a row of its own.
    REQUIRE(fx.run(Command::ServiceOpen, {{"service", fx.uids.other_service}}));
    REQUIRE(fx.run(Command::RundownAddSong, {{"song", fx.uids.song}}));
    const auto own = fx.item_id("Amazing Grace");

    CHECK(fx.bridge.refused(Command::RundownRemove, {{"item", grace}}) == refusal::service_item_gone());
    CHECK(fx.bridge.refused(Command::RundownSetStack, {{"item", grace}, {"stack", lower}})
          == refusal::service_item_gone());
    CHECK(fx.bridge.refused(Command::RundownSetActions, {{"item", own}, {"actions", {{{"play", reading}}}}})
          == refusal::service_item_gone());
    CHECK_FALSE(fx.run(Command::RundownReorder, {{"items", {grace}}}));
    REQUIRE(fx.items().size() == 1);
    CHECK(fx.items()[0]["actions"].empty());

    // The first service, opened again, is as it was.
    REQUIRE(fx.run(Command::ServiceOpen, {{"service", fx.uids.service}}));
    CHECK(fx.titles() == start);
    CHECK(fx.items()[0]["id"] == grace);
    CHECK(fx.items()[0]["stack"] == nullptr);
}

TEST_CASE("Bridge: library_page browses into a folder by its uid", "[app][remote][bridge]")
{
    SampleFixture fx;
    const auto top = fx.bridge.library_page({.kind = "images"})["rows"];
    const auto backgrounds = row_where(top, "name", "Backgrounds");
    CHECK(backgrounds
          == nlohmann::json{{"type", "folder"},
                            {"id", fx.uids.image_folder},
                            {"name", "Backgrounds"}});

    const auto inside =
        fx.bridge.library_page({.kind = "images", .folder = fx.uids.image_folder})["rows"];
    REQUIRE(inside.size() == 2);
    CHECK(row_where(inside, "filename", "ocean.png")["type"] == "item");
    (void)row_where(inside, "filename", "forest.png");

    // A Bible's books are listed under its uid.
    const auto& bible = fx.uids.bible;
    const auto books = fx.bridge.library_page({.kind = "bible-books", .bible = bible})["rows"];
    REQUIRE(books.size() == 2);
    (void)row_where(books, "book", "Psalms");
    (void)row_where(books, "book", "John");
    CHECK(fx.bridge.library_page({.kind = "bible-chapters", .bible = bible, .book = "John"})["rows"]
          == nlohmann::json::array({{{"type", "item"}, {"chapter", 3}}}));
    const auto verses = fx.bridge.library_page(
        {.kind = "bible-verses", .bible = bible, .book = "John", .chapter = 3})["rows"];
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
    const auto bible = fx.uids.bible;
    for (const char* kind : {"images", "videos", "audio", "freeform", "web-pages", "bible-books",
                             "bible-chapters", "bible-verses"}) {
        INFO("kind " << kind);
        const bool of_bible = std::string_view(kind).starts_with("bible-");
        seventhslide::remote::LibraryQuery q{.kind = kind};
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

TEST_CASE("Bridge: library rows name records by the uid the library holds",
          "[app][remote][bridge]")
{
    SampleFixture fx;
    const auto freeform = fx.bridge.library_page({.kind = "freeform"})["rows"];
    CHECK(row_where(freeform, "name", "Announcements")["id"] == fx.uids.freeform_folder);
    CHECK(row_where(freeform, "name", "Welcome")["id"] == fx.uids.freeform);

    // A passage is resolved against the Bible the uid names, and says so.
    const auto bible = fx.uids.bible;
    CHECK(fx.bridge.answer(Command::BibleResolve, {{"reference", "John 3:16"}, {"bible", bible}})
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
    const auto none = fx.bridge.answer(Command::BibleResolve,
                                       {{"reference", "Nowhere 3:16"}, {"bible", bible}});
    CHECK(none.at("found") == false);
    CHECK_FALSE(none.at("message").get<std::string>().empty());
}

// --- audio, web pages, live sources ----------------------------------------

TEST_CASE("Bridge: library_page lists audio, and web pages with their folders",
          "[app][remote][bridge]")
{
    SampleFixture fx;
    const auto audio = fx.bridge.library_page({.kind = "audio"})["rows"];
    REQUIRE(audio.size() == 3);
    CHECK(audio[0]["name"] == "Preludes");
    CHECK(audio[1]["filename"] == "Gathering pad.wav");
    CHECK(audio[2]["title"] == "Postlude.flac");

    const auto web = fx.bridge.library_page({.kind = "web-pages"})["rows"];
    REQUIRE(web.size() == 3);
    CHECK(web[0]["name"] == "Announcements");
    CHECK(web[0]["type"] == "folder");
    CHECK(web[1]["name"] == "Countdown");
    CHECK(web[1]["url"] == "https://example.com/countdown");
    // The still is named by the page's look.
    CHECK_FALSE(web[1]["revision"].get<std::string>().empty());

    const auto found = fx.bridge.library_page({.kind = "web-pages", .query = "welcome"})["rows"];
    REQUIRE(found.size() == 1);
    CHECK(found[0]["name"] == "Welcome slides");
}

TEST_CASE("Bridge: reading the Live tab looks for sources for a while",
          "[app][remote][bridge][live]")
{
    MemoryFacade facade;
    Remote bridge{facade};
    auto* live = facade.liveLibrary();
    live->set_finder([] {
        return std::vector<seventhslide::model::LiveSource>{{"ndi", "STAGE (Camera 1)", ""},
                                                            {"ndi", "STAGE (Camera 2)", ""}};
    });
    REQUIRE_FALSE(live->searching());

    const auto rows = bridge.library_page({.kind = "live-sources"})["rows"];
    CHECK(live->searching());
    REQUIRE(rows.size() == 2);
    CHECK(rows[0]["name"] == "STAGE (Camera 1)");
    CHECK(rows[0]["kind"] == "ndi");
    CHECK(rows[0]["id"] == "ndi:STAGE (Camera 1)");
    CHECK(rows[0]["revision"].is_number_integer());
    CHECK(bridge.library_page({.kind = "live-sources", .query = "camera 2"})["rows"].size() == 1);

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

TEST_CASE("Bridge: the live sources are the library's with a signage program open",
          "[app][remote][bridge][live]")
{
    MemoryFacade facade;
    facade.set_outputs({make_output("Main")});
    seventhslide::test::FakeLiveReceivers receivers{facade};
    auto* live = facade.liveLibrary();
    live->set_finder([] {
        return std::vector<seventhslide::model::LiveSource>{{"device", "Webcam", ""},
                                                            {"ndi", "STAGE (Camera 1)", ""}};
    });
    REQUIRE_FALSE(live->addDeviceSpecific(QStringLiteral("Lobby camera")).contains(QStringLiteral("error")));
    live->set_signage(true);
    Remote bridge{facade};

    const auto rows = bridge.library_page({.kind = "live-sources"})["rows"];
    REQUIRE(rows.size() == 2);
    CHECK(rows[0]["name"] == "STAGE (Camera 1)");
    CHECK(rows[1]["name"] == "Webcam");
    CHECK(rows[1]["kind"] == "device");
    // One listed plays by its id.
    CHECK(bridge.run(Command::LiveSourcePlay, {{"source", rows[1]["id"]}}));
}

TEST_CASE("Bridge: audio, a web page and a live source play on the remote's tab",
          "[app][remote][bridge][live]")
{
    MemoryFacade facade;
    facade.set_outputs({make_output("Main")});
    seventhslide::test::FakeWebRenderers renderers{facade};
    seventhslide::test::FakeLiveReceivers receivers{facade};
    facade.liveLibrary()->set_finder([] {
        return std::vector<seventhslide::model::LiveSource>{{"ndi", "STAGE (Camera 1)", ""}};
    });
    Remote bridge{facade};

    // One the library does not have is refused, not played as silence.
    CHECK_FALSE(bridge.run(Command::AudioPlay, {{"filename", "hymn.mp3"}}));
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Audio, "hymn.mp3", "hymn.mp3");
    REQUIRE(bridge.run(Command::AudioPlay, {{"filename", "hymn.mp3"}}));
    CHECK(bridge.program()["content"] == "audio");

    const auto page = save_page(facade, QStringLiteral("example.com/countdown"),
                                {{QStringLiteral("name"), QStringLiteral("Countdown")}});
    REQUIRE(bridge.run(Command::WebPagePlay, {{"page", record_uid(facade, "web_pages", page)}}));
    auto program = bridge.program();
    CHECK(program["content"] == "web");
    CHECK(program["web"]
          == nlohmann::json{{"url", "https://example.com/countdown"},
                            {"loading", false},
                            {"problem", nullptr},
                            {"canGoBack", false}});
    CHECK(program["playback"] == nullptr);
    CHECK_FALSE(bridge.run(Command::WebPageBack));
    // A link followed on it, and back.
    REQUIRE(renderers.last() != nullptr);
    renderers.last()->follow(QUrl(QStringLiteral("https://example.com/more")));
    CHECK(bridge.program()["web"]["url"] == "https://example.com/more");
    CHECK(bridge.program()["web"]["canGoBack"] == true);
    REQUIRE(bridge.run(Command::WebPageBack));
    CHECK(bridge.program()["web"]["url"] == "https://example.com/countdown");
    CHECK(bridge.run(Command::WebPageReload));

    // A source is named by its id in the library's list.
    const auto source = bridge.library_page({.kind = "live-sources"})["rows"][0]["id"];
    REQUIRE(bridge.run(Command::LiveSourcePlay, {{"source", source}}));
    program = bridge.program();
    CHECK(program["content"] == "live");
    CHECK(program["web"] == nullptr);
    CHECK(program["liveSource"] == nlohmann::json{{"problem", nullptr}, {"lost", false}});
    // An id with no kind is none.
    for (const char* none : {"STAGE (Camera 1)", ":", ""}) {
        INFO(none);
        CHECK_FALSE(bridge.run(Command::LiveSourcePlay, {{"source", none}}));
    }
    CHECK(bridge.program()["content"] == "live");
    // One not on the network now plays, as the console plays a saved one:
    // it shows when it comes.
    CHECK(bridge.run(Command::LiveSourcePlay, {{"source", "ndi:STAGE (Camera 2)"}}));
}

TEST_CASE("Bridge: a stream's passphrase is never sent, and its id still names it",
          "[app][remote][bridge][live]")
{
    SampleFixture fx;
    seventhslide::test::FakeLiveReceivers receivers{fx.facade};
    auto* live = fx.facade.liveLibrary();
    live->set_finder([] { return std::vector<seventhslide::model::LiveSource>{}; });
    const std::string address = "srt://stage.local:9000?passphrase=first-phrase";
    // Two that differ by their passphrase alone.
    REQUIRE(live->saveStream({}, QStringLiteral("Hall"), QString::fromStdString(address))
                .contains(QStringLiteral("key")));
    REQUIRE(live->saveStream({}, QStringLiteral("Lobby"),
                             QStringLiteral("srt://stage.local:9000?passphrase=second-phrase"))
                .contains(QStringLiteral("key")));
    // One nobody named is called by its address, without its passphrase.
    REQUIRE(live->saveStream({}, {}, QStringLiteral("srt://stage.local:9002?passphrase=third-phrase"))
                .contains(QStringLiteral("key")));
    const std::string unnamed = "srt://stage.local:9002?passphrase=\u2022\u2022\u2022";

    const auto page = fx.bridge.library_page({.kind = "live-sources"});
    CHECK(page.dump().find("-phrase") == std::string::npos);
    const auto hall = row_where(page["rows"], "name", "Hall");
    const auto lobby = row_where(page["rows"], "name", "Lobby");
    CHECK(hall["id"] != lobby["id"]);

    REQUIRE(fx.run(Command::LiveSourcePlay, {{"source", hall["id"]}}));
    REQUIRE(receivers.last() != nullptr);
    CHECK(receivers.last()->source_.url == address);
    REQUIRE(fx.run(Command::RundownAddLiveSource, {{"source", hall["id"]}}));
    CHECK(fx.titles().back() == "Hall");
    REQUIRE(fx.run(Command::LiveSourcePlay, {{"source", row_where(page["rows"], "name", unnamed)["id"]}}));
    CHECK(fx.bridge.program()["title"] == unnamed);
    for (const Section s : seventhslide::remote::all_sections()) {
        CHECK(fx.bridge.section(s).dump().find("-phrase") == std::string::npos);
    }
    // One nobody saved is no source, though the address is right.
    CHECK_FALSE(fx.run(Command::LiveSourcePlay, {{"source", "stream:srt://stage.local:9001"}}));
}

TEST_CASE("Bridge: a live source's still and a web page's are thumbnails",
          "[app][remote][bridge][live]")
{
    MediaFacade facade;
    seventhslide::test::FakeLiveReceivers receivers{facade};
    auto* live = facade.liveLibrary();
    live->set_finder([] {
        return std::vector<seventhslide::model::LiveSource>{{"ndi", "STAGE (Camera 1)", ""}};
    });
    live->setSearching(true);
    Remote bridge{facade};

    const auto pending =
        bridge.thumb({.kind = "live-source", .name = "ndi:STAGE (Camera 1)", .width = 160});
    REQUIRE(pending.encode);
    const auto still = pending.encode();
    CHECK(still.ok);
    CHECK(still.mime == "image/jpeg");
    CHECK_FALSE(bridge.thumb({.kind = "live-source", .name = "ndi:Nothing"}).encode);

    auto* web = facade.webLibrary();
    const auto id = save_page(facade, QStringLiteral("https://example.com/"));
    seventhslide::test::save_picture(web->thumbs().path_of(*web->repo()->get_item(id)), {512, 288}, Qt::red);
    const auto page =
        bridge.thumb({.kind = "web-page", .name = record_uid(facade, "web_pages", id), .width = 160});
    REQUIRE(page.encode);
    CHECK(page.encode().mime == "image/jpeg");

    // A page that names nothing has no still.
    CHECK_FALSE(bridge.thumb({.kind = "web-page", .name = k_unknown_uid}).encode);
    CHECK_FALSE(bridge.thumb({.kind = "freeform", .name = k_unknown_uid}).encode);
    live->setSearching(false);
}

TEST_CASE("Bridge: a slide's build steps reach the remote and the controller", "[app][remote][builds]")
{
    LiveFixture fx;
    // A slide whose box comes in on the first click and goes on the second.
    auto doc = seventhslide::freeform::make_document("Builds", {"out-Main"});
    using seventhslide::canvas::AnimationEffect;
    auto box = placed<seventhslide::freeform::Object>(ObjectType::Text, 0, 0, 400, 100, "box");
    box.text = "Potluck";
    box.animations = {{.order = 1, .effect = AnimationEffect::Fade},
                      {.order = 2, .effect = AnimationEffect::FadeOut}};
    doc.decks[0].slides[0].objects = {box};
    fx.facade.library_show().session().play_freeform({.name = "Builds", .document = doc});

    nlohmann::json body = fx.bridge.program();
    CHECK(body["step"] == 0);
    CHECK(body["stepCount"] == 3);

    // Next is a step, on the same slide.
    REQUIRE(fx.bridge.run(Command::SlideNext));
    body = fx.bridge.program();
    CHECK(body["step"] == 1);
    CHECK(body["line"] == 0);

    // The controller's line map: the slide's steps, and the live one.
    auto* map = fx.facade.library_show().program()->lines();
    map->reload();
    REQUIRE(map->rowCount() == 1);
    CHECK(cell(*map, 0, seventhslide::app::LineMapModel::StepsRole).toInt() == 3);
    CHECK(cell(*map, 0, seventhslide::app::LineMapModel::CurrentStepRole).toInt() == 1);

    // A client goes to a step as the mark does, and to none the slide lacks.
    REQUIRE(fx.bridge.invoke(Command::SlideGoTo, {{"line", 0}, {"step", 2}}).ok);
    CHECK(fx.bridge.program()["step"] == 2);
    CHECK(fx.bridge.refused(Command::SlideGoTo, {{"line", 0}, {"step", 3}})
          == SessionRemoteBridge::tr("That line or build is not in what is showing."));
    CHECK(fx.bridge.program()["step"] == 2);
    REQUIRE(fx.bridge.invoke(Command::SlideGoTo, {{"line", 0}, {"step", 1}}).ok);
    CHECK(fx.bridge.program()["step"] == 1);
}

namespace {

/// A facade with one output and a library, whose Main stack has a Preview
/// and whose Lobby stack, in front of it, has none.
struct PreviewFixture {
    MemoryFacade facade;
    std::string main;
    std::string lobby;

    PreviewFixture()
    {
        facade.set_outputs({make_output("Main")});
        main = facade.library_show().session().stack_defs().front().id;
        lobby = new_stack(facade, "Lobby", "info").toStdString();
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
    CHECK(bridge.stack(fx.lobby)["cued"] == false);
    // Each field the one has of its side, the other has of its own.
    CHECK(keys_of(preview) == keys_of(program));

    const auto lines = bridge.section(Section::PreviewLines);
    CHECK(lines["stack"] == fx.main);
    CHECK(lines["build"] == fx.preview().build_id());
    CHECK(lines["lines"].size() == static_cast<std::size_t>(preview["lineCount"].get<int>()));
    CHECK(lines["next"].size() == lines["lines"].size());
    CHECK(bridge.section(Section::ProgramLines)["lines"].empty());
    CHECK(bridge.section(Section::PreviewImages)
          == nlohmann::json{{"folderName", nullptr},
                            {"filenames", nlohmann::json::array()},
                            {"index", nullptr}});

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

TEST_CASE("Bridge: show.setTakeFade sets the Fade length, and the show's section says it",
          "[app][remote][bridge]")
{
    MemoryFacade facade;
    Remote bridge{facade};
    CHECK(bridge.section(Section::Show)["takeFadeMs"] == 500);
    REQUIRE(bridge.invoke(Command::ShowSetTakeFade, {{"durationMs", 1500}}).ok);
    CHECK(bridge.section(Section::Show)["takeFadeMs"] == 1500);
    CHECK(facade.library_show().stacks()->takeFadeMs() == 1500);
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
    REQUIRE(bridge.run(Command::SlideNext));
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
    CHECK_FALSE(bridge.run(Command::SlideGoTo, {{"line", 0}, {"step", 1}, {"side", "preview"}}));
    CHECK(fx.preview().player().line_cursor() == 1);
    REQUIRE(bridge.invoke(Command::SlideGoTo, {{"line", 0}, {"step", 0}, {"side", "preview"}}).ok);
    CHECK(fx.preview().player().line_cursor() == 0);
    CHECK(fx.program().player().line_cursor() == 1);

    // Video cued: its transport drives the Preview's, and the Program has none.
    REQUIRE(fx.facade.library()->createService(QStringLiteral("Media")) > 0);
    REQUIRE(add_video(*fx.facade.library_show().rundown(), QStringLiteral("clip.mp4")));
    REQUIRE(fx.facade.library_show().live()->selectServiceItem(0));
    REQUIRE(fx.preview().has_transport());
    CHECK_FALSE(bridge.run(Command::PlaybackPlay));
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
    CHECK(bridge.refused(Command::SlideNext, {{"side", "preview"}}) == refusal::no_preview());
}

TEST_CASE("Bridge: a verse is gone to by name, or the next or the one before",
          "[app][remote][bridge][preview]")
{
    PreviewFixture fx;
    Remote bridge{fx.facade};
    seventhslide::model::Song song{
        .title = "Verses",
        .lyrics = "---[Verse:1]---\nA\nB\n\n---[Chorus:1]---\nC\nD\n\n---[Verse:2]---\nE\nF",
        .verse_order = "v1 c1 v2 c1"};
    auto* live = fx.facade.library_show().live();
    live->play_song(song);
    live->play_song(song, seventhslide::session::Land::Live);
    // The line the answer gives, which is where the side is.
    const auto went = [&](Command command, nlohmann::json args = nlohmann::json::object()) {
        const auto& side = args.value("side", "") == "preview" ? fx.preview() : fx.program();
        const auto result = bridge.invoke(command, args);
        REQUIRE(result.ok);
        CHECK(result.data == nlohmann::json{{"line", side.player().line_cursor()}});
        return side.player().line_cursor();
    };

    CHECK(went(Command::SlideGoToVerse, {{"verse", "C1"}}) == 2);
    CHECK(went(Command::SlideGoToVerse, {{"verse", "v2"}}) == 4);
    CHECK(went(Command::SlideGoToVerse, {{"verse", "c"}}) == 6);
    CHECK(went(Command::SlideGoToVerse, {{"verse", "b1"}}) == 6);
    CHECK(went(Command::SlideNextVerse) == 6);
    CHECK(went(Command::SlidePreviousVerse) == 4);
    CHECK(went(Command::SlidePrevious) < 4);
    CHECK(went(Command::SlideNext) == 4);
    CHECK(fx.preview().player().line_cursor() == 0);
    CHECK(went(Command::SlideNextVerse, {{"side", "preview"}}) == 2);
    CHECK(went(Command::SlidePreviousVerse, {{"side", "preview"}}) == 0);
    CHECK(went(Command::SlideGoToVerse, {{"verse", "v2"}, {"side", "preview"}}) == 4);

    REQUIRE(fx.facade.updateAppSettings({{QStringLiteral("repeatsGoToFirst"), true}}).isEmpty());
    CHECK(went(Command::SlideGoToVerse, {{"verse", "c1"}}) == 2);

    // The stack named is worked, whichever is shown.
    fx.facade.library_show().stacks()->armSendTo(QString::fromStdString(fx.lobby));
    CHECK(bridge.invoke(Command::SlideNext, {{"stack", fx.lobby}}).data
          == nlohmann::json{{"line", nullptr}});
    song.verse_order = "c1 v1";
    live->play_song(song);
    const auto verses = [&](const std::string& stack) {
        std::vector<std::string> out;
        const auto body = bridge.section_of(stack, Section::ProgramLines);
        for (const auto& line : body["lines"]) {
            out.push_back(line["verse"].is_null() ? "" : line["verse"].get<std::string>());
        }
        return out;
    };
    using Verses = std::vector<std::string>;
    CHECK(verses(fx.main) == Verses{"v1", "", "c1", "", "v2", "", "c1", ""});
    CHECK(verses(fx.lobby) == Verses{"c1", "", "v1", ""});
    REQUIRE(bridge.invoke(Command::TabSelect, {{"stack", fx.lobby}}).ok);
    for (const auto& [command, line] :
         {std::pair{Command::SlideNextVerse, 4}, {Command::SlidePreviousVerse, 2}}) {
        CHECK(went(command, {{"stack", fx.main}}) == line);
        CHECK(bridge.refused(command, {{"side", "preview"}}) == refusal::no_preview());
    }
    CHECK(went(Command::SlideGoToVerse, {{"verse", "v2"}, {"stack", fx.main}}) == 4);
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

    // By one of its own, as Transition's menu names it.
    fx.facade.library_show().live()->play_song(demo_song());
    REQUIRE(bridge.run(Command::StackTake, {{"stack", fx.main},
                                            {"transition", "push"},
                                            {"durationMs", 800},
                                            {"direction", "left"},
                                            {"easing", "linear"}}));
    CHECK(fx.facade.library_show().session().scene_frames().front().content_transition
          == seventhslide::model::Transition{
              .type = seventhslide::model::TransitionType::Push,
              .duration_ms = 800,
              .easing = seventhslide::model::TransitionEasing::Linear,
              .direction = seventhslide::model::TransitionDirection::Left});
    // What was live went back.
    CHECK(fx.preview().occupied());

    // What it is not told cannot be guessed: an unknown name, or a length
    // with no transition.
    fx.facade.library_show().live()->play_song(demo_song());
    CHECK_FALSE(bridge.invoke(Command::StackTake, {{"stack", fx.main}, {"transition", "swirl"}}).ok);
    CHECK_FALSE(bridge.invoke(Command::StackTake, {{"stack", fx.main}, {"durationMs", 300}}).ok);
    CHECK_FALSE(bridge.invoke(Command::StackTake, {{"stack", fx.main}, {"easing", "linear"}}).ok);
    CHECK(fx.preview().occupied());
    CHECK_FALSE(bridge.invoke(Command::StackTake, {{"stack", fx.lobby}}).ok);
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
    CHECK_FALSE(bridge.run(Command::StackClear, {{"stack", fx.lobby}, {"side", "preview"}}));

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
    CHECK(bridge.stack(fx.main)["previewBlank"] == true);
    CHECK(bridge.stack(fx.main)["blank"] == false);

    // The take: it goes live blanked.
    REQUIRE(bridge.invoke(Command::StackTake, {{"stack", fx.main}}).ok);
    CHECK(bridge.stack(fx.main)["previewBlank"] == false);
    CHECK(bridge.stack(fx.main)["blank"] == true);

    // A stack without a Preview has none to blank.
    REQUIRE(bridge.invoke(Command::TabSelect, {{"stack", fx.lobby}}).ok);
    fx.facade.library_show().stacks()->armSendTo(QString::fromStdString(fx.lobby));
    fx.facade.library_show().live()->play_song(demo_song());
    CHECK_FALSE(bridge.run(Command::StackBlank, {{"stack", fx.lobby}, {"side", "preview"}}));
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

    CHECK(bridge.slide_png(fx.main, "preview") != bridge.slide_png(fx.main));
    // Without a slide, the one its current line is on.
    REQUIRE(bridge.invoke(Command::SlideGoTo, {{"line", 1}, {"side", "preview"}}).ok);
    CHECK(bridge.slide_png(fx.main, "preview", -1) == bridge.slide_png(fx.main, "preview", 0));
    REQUIRE(bridge.invoke(Command::SlideGoTo, {{"line", 2}, {"side", "preview"}}).ok);
    CHECK(bridge.slide_png(fx.main, "preview", -1) == bridge.slide_png(fx.main, "preview", 1));
    CHECK(bridge.slide_png(fx.main, "preview", -1) != bridge.slide_png(fx.main, "preview", 0));
}

TEST_CASE("Bridge: each book offered for a reference comes with the reference it makes",
          "[app][remote][bridge]")
{
    SampleFixture fx;
    const auto bible = fx.uids.bible;
    const auto result = fx.bridge.answer(Command::BibleSuggestBooks,
                                         {{"reference", " Jo 3:16"}, {"bible", bible}});
    REQUIRE(result.at("books")
            == nlohmann::json::array({{{"name", "John"}, {"reference", "John 3:16"}}}));
    // The book typed in full is offered no more.
    const auto typed = fx.bridge.answer(Command::BibleSuggestBooks,
                                        {{"reference", "john 3"}, {"bible", bible}});
    REQUIRE(typed.at("books").empty());
}

// --- the sections against the protocol's table -----------------------------

namespace {

/// Holds ``body`` to ``fields``: exactly those, each of its type, null only
/// where it may be. ``seen`` gains the path of each that held a value.
void check_fields(const nlohmann::json& body,
                  const std::vector<protocol::FieldSpec>& fields,
                  const std::string& path, std::set<std::string>& seen)
{
    using Type = protocol::FieldType;
    INFO(path);
    REQUIRE(body.is_object());
    std::set<std::string> names;
    for (const auto& field : fields) {
        names.emplace(field.name);
    }
    CHECK(keys_of(body) == names);

    const auto is_int = [](const nlohmann::json& v) { return v.is_number_integer(); };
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
            REQUIRE(value.is_array());
            CHECK(std::ranges::all_of(
                value, [&](const nlohmann::json& e) { return is_int(e) || e.is_null(); }));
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
            CHECK(std::ranges::all_of(value, [&](const nlohmann::json& v) {
                return v.is_array() && std::ranges::all_of(v, is_int);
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
void add_paths(const std::vector<protocol::FieldSpec>& fields,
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
    SampleFixture fx;
    seventhslide::test::FakeWebRenderers renderers{fx.facade};
    seventhslide::test::FakeLiveReceivers receivers{fx.facade};
    receivers.on = false;  // it waits for its source: the problem it says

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

    REQUIRE(fx.run(Command::MessageSend, {{"text", "Please stand"}}));
    nlohmann::json timer{{"name", "Sermon"}, {"kind", "elapsed"}, {"limitSec", 1800}};
    const auto sermon = fx.bridge.answer(Command::TimerCreate, timer)["timer"];
    timer["service"] = fx.uids.service;
    REQUIRE(fx.run(Command::TimerCreate, timer));

    const std::string lower = fx.add_stack("Lower thirds");
    const auto grace = fx.item_id("Amazing Grace");
    const auto reading = fx.item_id("John 3:16-17");
    const auto output = fx.facade.library_show().session().outputs().front().id;
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", reading}, {"stack", lower}}));
    REQUIRE(fx.run(Command::RundownSetActions,
                   {{"item", grace},
                    {"actions", {{{"clear", lower}}, {{"play", reading}}, {{"startTimer", sermon}},
                                 {{"pauseTimer", sermon}}, {{"resetTimer", sermon}}, {{"blank", false}},
                                 {{"freeze", false}, {"stack", lower}},
                                 {{"freeze", false}, {"output", output}},
                                 {{"sendMessage", "Welcome"}}, {{"clearMessage", true}},
                                 {{"playMedia", lower}}, {{"pauseMedia", lower}}, {{"restartMedia", lower}},
                                 {{"seekMedia", lower}, {"seconds", 5}}, {{"skipMedia", lower}, {"seconds", 5}},
                                 {{"gainDb", -6}, {"stack", lower}}, {{"mute", true}, {"stack", lower}},
                                 {{"showStack", lower}, {"output", output}}, {{"hideStack", lower}, {"output", output}},
                                 {{"showContent", "video"}, {"output", output}},
                                 {{"hideContent", "video"}, {"output", output}}}}}));
    const auto section = fx.bridge.answer(Command::RundownAddDivider, {{"title", "Sermon"}})["items"][0];
    REQUIRE(fx.run(Command::RundownSetActions,
                   {{"item", section}, {"actions", {{{"clearMessage", true}, {"headerOnly", true}}}}}));
    const std::string main = fx.facade.library_show().session().focused_stack_id();
    REQUIRE(fx.facade.library_show().stacks()->setStackPreview(QString::fromStdString(main), true).isEmpty());

    for (const auto& play : library_plays(fx)) {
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
    check(protocol::event_table().at(static_cast<std::size_t>(Event::ServiceOpened)));
}
