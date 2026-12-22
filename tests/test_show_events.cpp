// The API's events: what is compared of the show (events_between, over keys
// made by hand), and the feed that raises them over a live SessionFacade,
// with no server. The server's side, which sends them after the patch that
// shows them, is test_remote_server.cpp's; both together,
// test_remote_controller.cpp's.

#include "facade_all.hpp"
#include "library_switcher.hpp"
#include "sample_library.hpp"
#include "session_remote_bridge.hpp"
#include "show_events.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"
#include "rundown_adds.hpp"

#include <seventhslide/model/content.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/remote/remote_bridge.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/sync/changed.hpp>

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <QString>
#include <QVariant>
#include <QVariantMap>

#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide::test::rundown_adds;

using seventhslide::app::OutputKeys;
using seventhslide::app::SessionFacade;
using seventhslide::app::SessionRemoteBridge;
using seventhslide::app::ShowEvent;
using seventhslide::app::ShowEventFeed;
using seventhslide::app::ShowKeys;
using seventhslide::app::SideKeys;
using seventhslide::app::StackKeys;
using seventhslide::app::events_between;
using seventhslide::model::Song;
using seventhslide::remote::Command;
using seventhslide::remote::Event;
using seventhslide::remote::Section;
using seventhslide::session::Land;
using seventhslide::session::StackSide;
using seventhslide::test::record_uid;

namespace {

// --- keys made by hand ------------------------------------------------------

/// A side holding the content ``arrival`` names, at ``line`` and ``step``.
SideKeys holding(std::uint64_t arrival, int line = 0, int step = 0)
{
    return {.arrival = arrival, .holds = true, .line = line, .step = step};
}

/// A side left holding nothing by the clear that named it ``arrival``.
SideKeys cleared(std::uint64_t arrival)
{
    return {.arrival = arrival};
}

StackKeys stack(std::string id, SideKeys live, SideKeys cued = {})
{
    return {.id = std::move(id), .live = live, .cued = cued};
}

ShowKeys show_keys(std::vector<StackKeys> stacks, std::vector<OutputKeys> outputs = {})
{
    ShowKeys keys;
    keys.stacks = std::move(stacks);
    keys.outputs = std::move(outputs);
    return keys;
}

/// ``event`` in a few words: its name, then what it is about.
std::string said(const ShowEvent& event)
{
    std::string out(seventhslide::remote::event_name(event.event));
    switch (event.event) {
    case Event::ServiceOpened:
    case Event::RundownChanged:
        return out;
    case Event::ItemLive:
    case Event::ItemCued:
    case Event::SlideChanged:
    case Event::MediaEnded:
        return out + " " + event.stack;
    case Event::StackCleared:
        return out + " " + event.stack
               + (event.side == StackSide::Preview ? " preview" : " program");
    case Event::StackBlanked:
    case Event::StackFrozen:
        return out + " " + event.stack + (event.on ? " on" : " off");
    case Event::OutputBlanked:
    case Event::OutputFrozen:
        return out + " " + event.output + (event.on ? " on" : " off");
    }
    return out;
}

std::vector<std::string> said(const std::vector<ShowEvent>& events)
{
    std::vector<std::string> out;
    for (const auto& event : events) {
        out.push_back(said(event));
    }
    return out;
}

/// What events_between says of ``before`` and ``after``.
std::vector<std::string> between(const ShowKeys& before, const ShowKeys& after)
{
    return said(events_between(before, after));
}

using Said = std::vector<std::string>;

}  // namespace

TEST_CASE("Events: nothing changed, nothing raised", "[app][events]")
{
    auto keys = show_keys({stack("main", holding(1, 2, 1), holding(2)), stack("lower", cleared(3))},
                          {{.id = "out-Main", .blank = false, .frozen = true}});
    keys.service = "s1";
    keys.rundown = 4;
    keys.stacks[0].blank = true;
    CHECK(events_between(keys, keys).empty());
}

TEST_CASE("Events: new content on a Program is item.live; in a Preview, item.cued; the same sent "
          "again is item.live again",
          "[app][events]")
{
    const auto before = show_keys({stack("main", cleared(1), cleared(2))});
    CHECK(between(before, show_keys({stack("main", holding(3), cleared(2))}))
          == Said{"item.live main"});
    CHECK(between(before, show_keys({stack("main", cleared(1), holding(3))}))
          == Said{"item.cued main"});
    // Sent again, where it already was: new all the same.
    CHECK(between(show_keys({stack("main", holding(3), holding(4))}),
                  show_keys({stack("main", holding(5), holding(6))}))
          == Said{"item.live main", "item.cued main"});
}

TEST_CASE("Events: moving within content is slide.changed, a build step too; never for a Preview",
          "[app][events]")
{
    CHECK(between(show_keys({stack("main", holding(3, 0))}),
                  show_keys({stack("main", holding(3, 2))}))
          == Said{"slide.changed main"});
    CHECK(between(show_keys({stack("main", holding(3, 2, 0))}),
                  show_keys({stack("main", holding(3, 2, 1))}))
          == Said{"slide.changed main"});
    // Where the Preview stands is the operator's own.
    CHECK(between(show_keys({stack("main", holding(3), holding(4, 0))}),
                  show_keys({stack("main", holding(3), holding(4, 3, 1))}))
              .empty());
}

TEST_CASE("Events: a take is item.live for what was cued and item.cued for what went back, and "
          "does not clear the Preview",
          "[app][events]")
{
    CHECK(between(show_keys({stack("main", holding(3, 2), holding(4))}),
                  show_keys({stack("main", holding(4), holding(3, 2))}))
          == Said{"item.live main", "item.cued main"});
    // Nothing was live: the Preview is left with nothing, and that is no
    // clear, as what was there went live.
    CHECK(between(show_keys({stack("main", cleared(1), holding(4))}),
                  show_keys({stack("main", holding(4), cleared(1))}))
          == Said{"item.live main"});
}

TEST_CASE("Events: a take with nothing cued clears the Program and cues what was live",
          "[app][events]")
{
    CHECK(between(show_keys({stack("main", holding(3), cleared(2))}),
                  show_keys({stack("main", cleared(2), holding(3))}))
          == Said{"stack.cleared main program", "item.cued main"});
}

TEST_CASE("Events: a side left with nothing is stack.cleared, with its side", "[app][events]")
{
    const auto before = show_keys({stack("main", holding(3), holding(4))});
    CHECK(between(before, show_keys({stack("main", cleared(5), holding(4))}))
          == Said{"stack.cleared main program"});
    CHECK(between(before, show_keys({stack("main", holding(3), cleared(5))}))
          == Said{"stack.cleared main preview"});
    CHECK(between(before, show_keys({stack("main", cleared(5), cleared(6))}))
          == Said{"stack.cleared main program", "stack.cleared main preview"});
    // A Preview switched off: what was cued is gone with it.
    CHECK(between(before, show_keys({stack("main", holding(3))}))
          == Said{"stack.cleared main preview"});
    // Cleared when it held nothing: nothing was cleared.
    CHECK(between(show_keys({stack("main", cleared(1), cleared(2))}),
                  show_keys({stack("main", cleared(5), cleared(6))}))
              .empty());
}

TEST_CASE("Events: stack and output blank and freeze, each way", "[app][events]")
{
    for (const bool on : {true, false}) {
        INFO(on);
        auto before = show_keys({stack("main", holding(3))}, {{.id = "out-Main"}});
        before.stacks[0].blank = !on;
        before.stacks[0].frozen = !on;
        before.outputs[0].blank = !on;
        before.outputs[0].frozen = !on;
        const std::string now = on ? " on" : " off";
        auto after = before;
        after.stacks[0].blank = on;
        CHECK(between(before, after) == Said{"stack.blanked main" + now});
        after.stacks[0].frozen = on;
        after.outputs[0].blank = on;
        after.outputs[0].frozen = on;
        CHECK(between(before, after)
              == Said{"stack.blanked main" + now, "stack.frozen main" + now,
                      "output.blanked out-Main" + now, "output.frozen out-Main" + now});
    }
}

TEST_CASE("Events: a stack or output that came or went raises nothing", "[app][events]")
{
    const auto one = show_keys({stack("main", holding(3))}, {{.id = "out-Main"}});
    auto lower = stack("lower", holding(9, 2), holding(10));
    lower.blank = true;
    const auto two = show_keys({stack("main", holding(3)), lower},
                          {{.id = "out-Main"}, {.id = "out-Stage", .blank = true, .frozen = true}});
    CHECK(events_between(one, two).empty());
    CHECK(events_between(two, one).empty());
}

TEST_CASE("Events: another service, none, or the same one's rundown read again", "[app][events]")
{
    const auto with = [](std::string service, std::uint64_t rundown) {
        auto keys = show_keys({});
        keys.service = std::move(service);
        keys.rundown = rundown;
        return keys;
    };
    // Opened, its items with it: only that it opened.
    CHECK(between(with("", 1), with("s1", 2)) == Said{"service.opened"});
    CHECK(between(with("s1", 2), with("s2", 3)) == Said{"service.opened"});
    CHECK(between(with("s1", 2), with("", 3)) == Said{"service.opened"});
    // Its items changed.
    CHECK(between(with("s1", 2), with("s1", 3)) == Said{"rundown.changed"});
    // Read again as they were; or none open.
    CHECK(between(with("s1", 2), with("s1", 2)).empty());
    CHECK(between(with("", 2), with("", 3)).empty());
}

TEST_CASE("Events: one change's events come in the documented order", "[app][events]")
{
    auto before = show_keys({stack("main", holding(3), holding(4)), stack("lower", holding(7, 0))},
                       {{.id = "out-Main"}, {.id = "out-Stage"}});
    before.service = "s1";
    before.rundown = 1;
    auto after = show_keys({stack("main", holding(4), holding(3)), stack("lower", holding(7, 1))},
                      {{.id = "out-Main", .blank = true, .frozen = true},
                       {.id = "out-Stage", .blank = true}});
    after.service = "s2";
    after.rundown = 2;
    after.stacks[0].blank = true;
    after.stacks[0].frozen = true;
    CHECK(between(before, after)
          == Said{"service.opened", "item.live main", "item.cued main", "stack.blanked main on",
                  "stack.frozen main on", "slide.changed lower", "output.blanked out-Main on",
                  "output.frozen out-Main on", "output.blanked out-Stage on"});
}

// --- the feed over the library show -----------------------------------------

namespace {

seventhslide::model::OutputConfig make_output(std::string name)
{
    seventhslide::model::OutputConfig oc;
    oc.id = "out-" + name;
    oc.name = std::move(name);
    oc.canvas_width = 1920;
    oc.canvas_height = 1080;
    return oc;
}

/// Two slides, of two lines each: v1 and v2.
Song demo_song()
{
    Song out;
    out.title = "Test Song";
    out.lyrics =
        "---[Verse:1]---\nPraise to the Lord\nThe Almighty\n\n"
        "---[Verse:2]---\nO my soul praise Him\nFor He is thy health";
    out.verse_order = "v1 v2";
    return out;
}

/// ``slides`` slides of one line each.
Song song(const char* title, int slides)
{
    Song out;
    out.title = title;
    out.lyrics = "---[Verse:1]---\n";
    for (int i = 0; i < slides; ++i) {
        out.lyrics += std::string(title) + " line " + std::to_string(i + 1) + "\n[---][---]\n";
    }
    out.verse_order = "v1";
    return out;
}

/// What the feed's listener was told.
struct Heard {
    Event event;
    nlohmann::json data;
    /// The stack the console had in front when it was told.
    std::string focus;
};

/// A library in memory, its show on one output, Main, with two stacks: Main
/// and Lower thirds. The feed's listener wants what ``wanted`` holds, nothing
/// until ``listen``, and keeps what it is told.
struct Feed {
    seventhslide::test::QtBootstrap qt_;
    SessionFacade facade;
    SessionRemoteBridge bridge{facade};
    std::set<Event> wanted;
    std::vector<Heard> heard;
    ShowEventFeed feed{facade, bridge,
                       {.wants = [this](Event event) { return wanted.contains(event); },
                        .raise =
                            [this](Event event, const nlohmann::json& data) {
                                const auto& session = facade.library_show().session();
                                heard.push_back({event, data, session.focused_stack_id()});
                            }}};
    /// A client's tab, for the commands run as a client runs them.
    seventhslide::remote::View view;
    std::string main;
    std::string lower;

    Feed()
    {
        REQUIRE(facade.open_memory_database());
        facade.set_outputs({make_output("Main")});
        auto* stacks = facade.library_show().stacks();
        REQUIRE(stacks->addStack(QStringLiteral("Lower thirds"), QStringLiteral("info")).isEmpty());
        const auto id = [](const QVariant& row) {
            return row.toMap().value(QStringLiteral("id")).toString().toStdString();
        };
        main = id(stacks->stacks().front());
        lower = id(stacks->stacks().back());
        stacks->setFocusedStackId(QString::fromStdString(main));
    }

    /// Listen for every event from now on.
    void listen()
    {
        const auto& all = seventhslide::remote::all_events();
        wanted = std::set<Event>(all.begin(), all.end());
        feed.listeners_changed();
    }

    /// What it was told since this was last asked; forgotten here.
    std::vector<Heard> take() { return std::exchange(heard, {}); }

    /// ``events`` in a few words each: the event's name, then what it is
    /// about (the stacks as "main" and "lower").
    [[nodiscard]] Said said(const std::vector<Heard>& events) const
    {
        Said out;
        for (const auto& one : events) {
            std::string words(seventhslide::remote::event_name(one.event));
            for (const char* key : {"stack", "output", "side"}) {
                const auto it = one.data.find(key);
                if (it == one.data.end() || !it->is_string()) {
                    continue;
                }
                const auto& value = it->get_ref<const std::string&>();
                const bool named = value == main || value == lower;
                words += " " + (named ? std::string(value == main ? "main" : "lower") : value);
            }
            for (const char* key : {"blank", "frozen"}) {
                if (const auto it = one.data.find(key); it != one.data.end()) {
                    words += it->get<bool>() ? " on" : " off";
                }
            }
            out.push_back(std::move(words));
        }
        return out;
    }

    /// ``said`` of what it was told since this was last asked.
    [[nodiscard]] Said told() { return said(take()); }

    /// Run ``command`` as a client on ``view`` does; whether it was done.
    bool run(Command command, const nlohmann::json& args = nlohmann::json::object())
    {
        bridge.settle(view);
        const auto result = bridge.invoke(command, args, view);
        INFO(result.error);
        return result.ok;
    }

    /// The open service's items, by uid, in order.
    [[nodiscard]] std::vector<std::string> items()
    {
        bridge.settle(view);
        // Kept: a loop over a part of a temporary outlives it (C++20).
        const nlohmann::json rundown = bridge.section(Section::Rundown, view);
        std::vector<std::string> out;
        for (const auto& item : rundown["items"]) {
            out.push_back(item["id"].get<std::string>());
        }
        return out;
    }

    [[nodiscard]] QString q(const std::string& id) const { return QString::fromStdString(id); }
};

/// A library song, and another, in the service Sunday, open: the second
/// pinned to Lower thirds and linked to the first, so it plays with it.
/// Their items' uids.
std::vector<std::string> linked_rundown(Feed& fx)
{
    auto& facade = fx.facade;
    auto stored = demo_song();
    const auto hymn = facade.song_repo()->insert(stored);
    auto notice = demo_song();
    notice.title = "Notices";
    const auto notices = facade.song_repo()->insert(notice);
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    REQUIRE(add_song(*facade.library_show().rundown(), hymn));
    REQUIRE(add_song(*facade.library_show().rundown(), notices));
    const auto items = fx.items();
    REQUIRE(items.size() == 2);
    REQUIRE(fx.run(Command::RundownSetStack, {{"item", items[1]}, {"stack", fx.lower}}));
    REQUIRE(fx.run(Command::RundownLink, {{"items", {items[0], items[1]}}}));
    return items;
}

}  // namespace

TEST_CASE("Feed: nothing is raised until someone listens, and nothing from before",
          "[app][events]")
{
    Feed fx;
    auto& show = fx.facade.library_show();
    show.live()->play_song(song("Opening", 4), Land::Live, fx.main);
    REQUIRE(show.program()->nextSlide());
    CHECK(fx.heard.empty());

    // Listening now: what happened before is not told.
    fx.listen();
    CHECK(fx.heard.empty());
    REQUIRE(show.program()->nextSlide());
    CHECK(fx.told() == Said{"slide.changed main"});

    // No one listening again: nothing is told.
    fx.wanted.clear();
    fx.feed.listeners_changed();
    REQUIRE(show.program()->nextSlide());
    CHECK(fx.heard.empty());
}

TEST_CASE("Feed: the console's next slide is slide.changed, with its label", "[app][events]")
{
    Feed fx;
    auto& show = fx.facade.library_show();
    show.live()->play_song(demo_song(), Land::Live, fx.main);
    fx.listen();
    REQUIRE(show.program()->nextSlide());
    const auto heard = fx.take();
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].event == Event::SlideChanged);
    const int line = show.session().runtime({fx.main})->player().line_cursor();
    CHECK(line > 0);
    CHECK(heard[0].data
          == nlohmann::json{{"stack", fx.main}, {"line", line}, {"step", 0}, {"label", "v2"}});
}

TEST_CASE("Feed: a library song is item.live with no item; a rundown item names its item, and its "
          "Also play set goes live with it, again when it is played again, even where a member is "
          "already showing",
          "[app][events]")
{
    Feed fx;
    const auto items = linked_rundown(fx);
    fx.listen();

    auto stored = demo_song();
    const auto hymn = fx.facade.song_repo()->insert(stored);
    REQUIRE(fx.facade.library_show().live()->playSong(hymn, false, fx.q(fx.main)));
    auto heard = fx.take();
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].event == Event::ItemLive);
    CHECK(heard[0].data
          == nlohmann::json{
              {"stack", fx.main}, {"content", "song"}, {"title", "Test Song"}, {"item", nullptr}});

    // The row and its Also play set, each on its stack; played again, both
    // again, though the other row is showing.
    for (int time = 1; time <= 2; ++time) {
        INFO("played " << time);
        REQUIRE(fx.run(Command::RundownPlay, {{"item", items[0]}}));
        heard = fx.take();
        CHECK(fx.said(heard) == Said{"item.live main", "item.live lower"});
        REQUIRE(heard.size() == 2);
        CHECK(heard[0].data["item"] == items[0]);
        CHECK(heard[1].data["item"] == items[1]);
        CHECK(heard[1].data["title"] == "Notices");
    }
}

TEST_CASE("Feed: a rundown item played onto a stack with a Preview is item.cued, and at the take "
          "item.live, its companion already showing carrying on",
          "[app][events][preview]")
{
    Feed fx;
    const auto items = linked_rundown(fx);
    auto* stacks = fx.facade.library_show().stacks();
    REQUIRE(stacks->setStackPreview(fx.q(fx.main), true).isEmpty());
    fx.listen();

    // Cued, with its Also play set waiting for the take.
    REQUIRE(fx.run(Command::RundownPlay, {{"item", items[0]}}));
    auto heard = fx.take();
    CHECK(fx.said(heard) == Said{"item.cued main"});
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].data["item"] == items[0]);
    REQUIRE(stacks->transition(fx.q(fx.main)).isEmpty());
    CHECK(fx.told() == Said{"item.live main", "item.live lower"});

    // Again: what was live goes back to be cued, and the companion, already
    // showing, carries on.
    REQUIRE(fx.run(Command::RundownPlay, {{"item", items[0]}}));
    CHECK(fx.told() == Said{"item.cued main"});
    REQUIRE(stacks->transition(fx.q(fx.main)).isEmpty());
    CHECK(fx.told() == Said{"item.live main", "item.cued main"});
}

TEST_CASE("Feed: a take raises item.live and item.cued; a clear, stack.cleared and the stack's "
          "blank lifted",
          "[app][events][preview]")
{
    Feed fx;
    auto& show = fx.facade.library_show();
    auto* stacks = show.stacks();
    const QString main = fx.q(fx.main);
    REQUIRE(stacks->setStackPreview(main, true).isEmpty());
    fx.listen();

    show.live()->play_song(song("Opening", 2), Land::Cue, fx.main);
    CHECK(fx.told() == Said{"item.cued main"});
    REQUIRE(stacks->transition(main).isEmpty());
    CHECK(fx.told() == Said{"item.live main"});
    show.live()->play_song(song("Be Thou My Vision", 2), Land::Cue, fx.main);
    CHECK(fx.told() == Said{"item.cued main"});
    REQUIRE(stacks->transition(main).isEmpty());
    const auto heard = fx.take();
    CHECK(fx.said(heard) == Said{"item.live main", "item.cued main"});
    REQUIRE(heard.size() == 2);
    CHECK(heard[0].data["title"] == "Be Thou My Vision");
    CHECK(heard[1].data["title"] == "Opening");

    REQUIRE(stacks->toggleStackBlank(main));
    CHECK(fx.told() == Said{"stack.blanked main on"});
    REQUIRE(stacks->clearStack(main).isEmpty());
    CHECK(fx.told() == Said{"stack.cleared main program", "stack.blanked main off"});
    REQUIRE(stacks->clearPreview(main).isEmpty());
    CHECK(fx.told() == Said{"stack.cleared main preview"});
}

TEST_CASE("Feed: a stack's Preview switched off with something cued is stack.cleared on its "
          "preview side",
          "[app][events][preview]")
{
    Feed fx;
    auto& show = fx.facade.library_show();
    REQUIRE(show.stacks()->setStackPreview(fx.q(fx.main), true).isEmpty());
    show.live()->play_song(song("Opening", 2), Land::Cue, fx.main);
    fx.listen();
    REQUIRE(show.stacks()->setStackPreview(fx.q(fx.main), false).isEmpty());
    CHECK(fx.told() == Said{"stack.cleared main preview"});
}

TEST_CASE("Feed: blank and freeze of the show, an output and a stack", "[app][events]")
{
    Feed fx;
    auto stage = make_output("Stage");
    stage.exempt_from_global_blank = true;
    fx.facade.set_outputs({make_output("Main"), stage});
    auto& show = fx.facade.library_show();
    auto* live = show.live();
    show.live()->play_song(song("Opening", 2), Land::Live, fx.main);
    fx.listen();

    // The show's blank leaves the output exempt from it as it is.
    live->toggleGlobalBlank();
    CHECK(fx.told() == Said{"output.blanked out-Main on"});
    live->toggleGlobalFreeze();
    CHECK(fx.told() == Said{"output.frozen out-Main on", "output.frozen out-Stage on"});
    REQUIRE(live->toggleOutputBlank(QStringLiteral("out-Stage")));
    CHECK(fx.told() == Said{"output.blanked out-Stage on"});
    REQUIRE(show.stacks()->toggleStackBlank(fx.q(fx.main)));
    REQUIRE(show.stacks()->toggleStackFreeze(fx.q(fx.main)));
    CHECK(fx.told() == Said{"stack.blanked main on", "stack.frozen main on"});

    live->clearBlankFreeze();
    CHECK(fx.told()
          == Said{"stack.blanked main off", "stack.frozen main off", "output.blanked out-Main off",
                  "output.frozen out-Main off", "output.blanked out-Stage off",
                  "output.frozen out-Stage off"});
}

TEST_CASE("Feed: auto-advance steps are slide.changed", "[app][events][auto-advance]")
{
    Feed fx;
    auto& show = fx.facade.library_show();
    show.live()->play_song(song("Opening", 3), Land::Live, fx.main);
    fx.listen();
    REQUIRE(show.stacks()->setAutoAdvance(fx.q(fx.main), true, 1, false).isEmpty());
    REQUIRE(seventhslide::test::wait_until([&fx] { return !fx.heard.empty(); }));
    const auto& step = fx.heard.front();
    CHECK(step.event == Event::SlideChanged);
    CHECK(step.data["stack"] == fx.main);
    CHECK(step.data["line"] == 1);
}

TEST_CASE("Feed: a section played from its divider is item.live for each item it goes on to",
          "[app][events][sections]")
{
    Feed fx;
    auto& show = fx.facade.library_show();
    REQUIRE(fx.facade.library()->createService(QStringLiteral("Sunday")) > 0);
    REQUIRE(show.rundown()->addDivider(QStringLiteral("Before we start"), -1,
                                       {{QStringLiteral("advanceMs"), 1000}}));
    for (const char* title : {"Opening", "Closing"}) {
        auto stored = song(title, 1);
        REQUIRE(add_song(*show.rundown(), fx.facade.song_repo()->insert(stored)));
    }
    const auto items = fx.items();
    REQUIRE(items.size() == 3);
    const auto divider = show.session().service_items().front().item_id;
    REQUIRE(divider);
    fx.listen();

    REQUIRE(show.sections()->play(*divider).isEmpty());
    REQUIRE(seventhslide::test::wait_until([&fx] { return fx.heard.size() >= 2; }));
    const auto heard = fx.take();
    CHECK(fx.said(heard) == Said{"item.live main", "item.live main"});
    CHECK(heard[0].data["item"] == items[1]);
    CHECK(heard[1].data["item"] == items[2]);
}

TEST_CASE("Feed: a service opened, closed and edited, from the console, a command and a sync",
          "[app][events]")
{
    Feed fx;
    auto& facade = fx.facade;
    auto* rundown = facade.library_show().rundown();
    auto stored = demo_song();
    const auto hymn = facade.song_repo()->insert(stored);
    const auto evening = facade.library()->createService(QStringLiteral("Evening"));
    const auto sunday = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(evening > 0);
    REQUIRE(rundown->service_id() == sunday);
    const auto sunday_uid = record_uid(facade, "services", sunday);
    const auto evening_uid = record_uid(facade, "services", evening);
    fx.listen();

    // Edited on the console, by a command, and on another computer.
    const auto edited = [&fx, &sunday_uid] {
        const auto heard = fx.take();
        CHECK(fx.said(heard) == Said{"rundown.changed"});
        return heard.size() == 1 && heard[0].data == nlohmann::json{{"service", sunday_uid}};
    };
    REQUIRE(add_song(*rundown, hymn));
    CHECK(edited());
    REQUIRE(fx.run(Command::RundownAddDivider, {{"title", "Sermon"}}));
    CHECK(edited());
    (void)facade.service_repo()->add_item(sunday, seventhslide::model::k_item_type_divider,
                                          {{"title", "Offering"}});
    seventhslide::sync::Changed changed;
    changed.add_all("service_items");
    facade.reload_after_sync(changed);
    CHECK(edited());

    // Another opened by a command, none, and the first again on the console.
    const auto opened = [&fx](const nlohmann::json& service, const nlohmann::json& name) {
        const auto heard = fx.take();
        CHECK(fx.said(heard) == Said{"service.opened"});
        return heard.size() == 1
               && heard[0].data == nlohmann::json{{"service", service}, {"name", name}};
    };
    REQUIRE(fx.run(Command::ServiceOpen, {{"service", evening_uid}}));
    CHECK(opened(evening_uid, "Evening"));
    REQUIRE(fx.run(Command::ServiceClose));
    CHECK(opened(nullptr, nullptr));
    REQUIRE(rundown->openService(sunday));
    CHECK(opened(sunday_uid, "Sunday"));
}

TEST_CASE("Feed: the rundown read again unchanged is no rundown.changed", "[app][events]")
{
    Feed fx;
    auto& facade = fx.facade;
    auto& show = facade.library_show();
    auto stored = demo_song();
    const auto hymn = facade.song_repo()->insert(stored);
    const auto sunday = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(add_song(*show.rundown(), hymn));
    fx.listen();

    // The media files replaced: the rows read again are as they were.
    Q_EMIT facade.media()->filesReplaced();
    CHECK(fx.heard.empty());

    // A sync of rows that leaves the open service's as they were: it is
    // opened again, which clears the stacks, and that is all.
    show.live()->play_song(song("Opening", 2), Land::Live, fx.main);
    CHECK(fx.told() == Said{"item.live main"});
    seventhslide::sync::Changed changed;
    changed.add_all("service_items");
    facade.reload_after_sync(changed);
    CHECK(fx.told() == Said{"stack.cleared main program"});

    // The open service opened again by a command: the same.
    show.live()->play_song(song("Opening", 2), Land::Live, fx.main);
    CHECK(fx.told() == Said{"item.live main"});
    REQUIRE(fx.run(Command::ServiceOpen, {{"service", record_uid(facade, "services", sunday)}}));
    CHECK(fx.told() == Said{"stack.cleared main program"});
}

TEST_CASE("Feed: a command run on a remote's own tab is heard once the console has its focus back",
          "[app][events]")
{
    Feed fx;
    auto& show = fx.facade.library_show();
    show.live()->play_song(song("Opening", 3), Land::Live, fx.main);
    show.live()->play_song(song("Notices", 3), Land::Live, fx.lower);
    show.stacks()->setFocusedStackId(fx.q(fx.main));
    fx.listen();

    REQUIRE(fx.run(Command::SlideNext, {{"stack", fx.lower}}));
    const auto heard = fx.take();
    CHECK(fx.said(heard) == Said{"slide.changed lower"});
    REQUIRE(heard.size() == 1);
    CHECK(heard[0].data["line"] == 1);
    // Told once, with the console's focus back where it was.
    CHECK(heard[0].focus == fx.main);
}

TEST_CASE("Feed: the library closing is heard when it closes", "[app][events]")
{
    Feed fx;
    REQUIRE(fx.facade.library()->createService(QStringLiteral("Sunday")) > 0);
    fx.facade.library_show().live()->play_song(song("Opening", 2), Land::Live, fx.main);
    fx.listen();

    static_cast<seventhslide::app::ILibrarySwitcher&>(fx.facade).close_library();
    const auto heard = fx.take();
    CHECK(fx.said(heard) == Said{"service.opened", "stack.cleared main program"});
    REQUIRE_FALSE(heard.empty());
    CHECK(heard[0].data == nlohmann::json{{"service", nullptr}, {"name", nullptr}});
}
