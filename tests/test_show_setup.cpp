// A show's setup (IShowSetup) is where the controllers that edit it keep it:
// its stacks and its outputs reach the setup they are given, and nothing
// else, and one that refuses to keep them leaves everything as it was.

#include <catch2/catch_test_macros.hpp>

#include "advance_timer.hpp"
#include "memory_show_setup.hpp"
#include "open_library.hpp"
#include "output_settings_controller.hpp"
#include "preview_resources.hpp"
#include "stack_controller.hpp"
#include "theme_controller.hpp"
#include "test_qt_app.hpp"

#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <QVariantMap>

#include <algorithm>
#include <string>

using seventhslide::app::OpenLibrary;
using seventhslide::app::OutputSettingsController;
using seventhslide::app::StackController;
using seventhslide::app::ThemeController;
using seventhslide::model::StackDef;
using seventhslide::test::MemoryShowSetup;

namespace {

/// Whether ``defs`` has a stack named ``name``.
template <typename Defs>
bool has_stack_named(const Defs& defs, const std::string& name)
{
    return std::ranges::any_of(defs, [&](const auto& def) { return def.name == name; });
}

}  // namespace

TEST_CASE("Stacks are kept by the show's setup, and the session plays them",
          "[app][stacks][setup]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::layout::ApproxTextMeasurer measurer;
    seventhslide::session::Session session(measurer);
    MemoryShowSetup setup;
    OpenLibrary library;
    seventhslide::app::AdvanceTimer advance(session);
    StackController stacks(session, setup, advance, library);
    stacks.apply_settings();

    REQUIRE(stacks.addStack(QStringLiteral("Lobby")).isEmpty());
    CHECK(setup.stacks_saved == 1);
    REQUIRE(has_stack_named(setup.kept_stacks.defs, "Lobby"));
    CHECK(has_stack_named(session.stack_defs(), "Lobby"));
    const auto id = QString::fromStdString(
        std::ranges::find(setup.kept_stacks.defs, "Lobby", &StackDef::name)->id);

    SECTION("a setup that refuses to keep them leaves them as they were")
    {
        setup.refuse = true;
        CHECK_FALSE(stacks.renameStack(id, QStringLiteral("Foyer")).isEmpty());
        CHECK(setup.stacks_saved == 1);
        CHECK(has_stack_named(setup.kept_stacks.defs, "Lobby"));
        CHECK(has_stack_named(session.stack_defs(), "Lobby"));
        CHECK_FALSE(has_stack_named(session.stack_defs(), "Foyer"));
    }

    SECTION("a content type's stack is the setup's too")
    {
        const auto before = setup.stacks_saved;
        REQUIRE(stacks.setStackTypeDefault(QStringLiteral("image"), id).isEmpty());
        CHECK(setup.stacks_saved == before + 1);
        CHECK(setup.kept_stacks.type_defaults.for_type("image") == id.toStdString());
        CHECK(stacks.stackTypeDefaults().value(QStringLiteral("image")).toString() == id);
    }
}

TEST_CASE("Outputs are kept by the show's setup, a new canvas with what is laid out for it",
          "[app][outputs][setup]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::layout::ApproxTextMeasurer measurer;
    seventhslide::session::Session session(measurer);
    MemoryShowSetup setup;
    OpenLibrary library;
    OutputSettingsController outputs(session, setup, library);
    session.set_outputs({seventhslide::theme::new_output("Main", {})});

    const auto created = outputs.createOutput(QStringLiteral("Side"));
    REQUIRE_FALSE(created.contains(QStringLiteral("error")));
    CHECK(setup.outputs_saved == 1);
    REQUIRE(setup.outputs.size() == 2);
    CHECK(setup.outputs.back().name == "Side");
    CHECK(setup.fitted.empty());

    // A new name keeps the outputs alone; a new canvas carries what the show
    // keeps laid out for that output with them.
    REQUIRE_FALSE(outputs.updateOutputSettings(QStringLiteral("Side"),
                                               {{QStringLiteral("name"), QStringLiteral("Stage")}})
                      .contains(QStringLiteral("error")));
    CHECK(setup.outputs.back().name == "Stage");
    CHECK(setup.fitted.empty());
    REQUIRE_FALSE(outputs.updateOutputSettings(QStringLiteral("Stage"),
                                               {{QStringLiteral("canvasWidth"), 1080},
                                                {QStringLiteral("canvasHeight"), 1920}})
                      .contains(QStringLiteral("error")));
    REQUIRE(setup.fitted.size() == 1);
    CHECK(setup.fitted.front().output_id == setup.outputs.back().id);
    CHECK(setup.fitted.front().canvas.width == 1080);
    CHECK(setup.fitted.front().canvas.height == 1920);
    CHECK(seventhslide::model::output_canvas(setup.outputs.back()).width == 1080);

    SECTION("a setup that refuses to keep a new one or a new order says why, and the show does not take it")
    {
        setup.refuse = true;
        const auto refused = outputs.createOutput(QStringLiteral("Lobby"));
        CHECK(refused.contains(QStringLiteral("error")));
        CHECK(setup.outputs.size() == 2);
        CHECK(session.outputs().size() == 2);
        CHECK_FALSE(outputs.reorderOutputs({QStringLiteral("Stage"), QStringLiteral("Main")}).isEmpty());
        CHECK(session.outputs().front().name == "Main");
    }
}

TEST_CASE("Themes are kept with the outputs by the show's setup", "[app][themes][setup]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::app::PreviewResources previews;
    seventhslide::session::Session session(previews.measurer());
    MemoryShowSetup setup;
    OpenLibrary library;
    ThemeController themes(session, setup, library, previews, QStringLiteral("show"));
    session.set_outputs({seventhslide::theme::new_output("Main", {})});

    const auto created = themes.create(QStringLiteral("Main"), QStringLiteral("song"),
                                       QStringLiteral("Evening"));
    REQUIRE_FALSE(created.contains(QStringLiteral("error")));
    const auto id = created.value(QStringLiteral("id")).toString().toStdString();
    CHECK(setup.outputs_saved == 1);
    REQUIRE(setup.outputs.size() == 1);
    CHECK(std::ranges::any_of(setup.outputs.front().song_themes,
                              [&](const auto& theme) { return theme.id == id; }));

    SECTION("a setup that refuses to keep it says why, and the output does not take it")
    {
        setup.refuse = true;
        const auto refused = themes.create(QStringLiteral("Main"), QStringLiteral("song"),
                                           QStringLiteral("Morning"));
        CHECK(refused.contains(QStringLiteral("error")));
        CHECK(session.outputs().front().song_themes.size()
              == setup.outputs.front().song_themes.size());
    }

    SECTION("a setup that refuses to keep a default says why, and the output keeps the one it had")
    {
        const auto main = QStringLiteral("Main");
        const auto before = themes.categoryDefaults(main);
        setup.refuse = true;
        CHECK_FALSE(themes.setDefault(main, QStringLiteral("song"), QStringLiteral("theme"),
                                      QString::fromStdString(id)).isEmpty());
        CHECK(themes.categoryDefaults(main) == before);
    }
}
