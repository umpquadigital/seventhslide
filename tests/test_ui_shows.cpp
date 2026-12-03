// The operator window over two shows: its panels work the show shown, and the
// app bar and the dialogs that edit outputs stay the library show's.

#include <catch2/catch_test_macros.hpp>

#include "facade_all.hpp"
#include "memory_show_setup.hpp"
#include "operator_ui.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/theme/theme_library.hpp>

#include <QQuickItem>
#include <QTest>
#include <QVariant>

#include <memory>

using seventhslide::app::SessionFacade;
using seventhslide::app::ShowConsole;
using seventhslide::test::OperatorUi;
using seventhslide::test::visible_text_under;
using namespace seventhslide::test::ui;

namespace {

ShowConsole* show_of(QObject* panel, const char* property = "show")
{
    return panel != nullptr ? panel->property(property).value<ShowConsole*>() : nullptr;
}

}  // namespace

TEST_CASE("The operator window's panels work the show shown, and come back to the library's",
          "[ui][shows]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    (void)build(facade, dir.path);
    OperatorUi ui(facade);
    QTest::qWait(50);
    auto* library = &facade.library_show();
    QObject* outputs = ui.find_component("OutputsPanel");
    QObject* service = ui.find_component("ServicePanel");
    QObject* controller = ui.find_component("ControllerColumn");
    QObject* bar = ui.find_component("AppBar");
    REQUIRE(outputs != nullptr);
    REQUIRE(service != nullptr);
    REQUIRE(controller != nullptr);
    REQUIRE(bar != nullptr);
    CHECK(show_of(outputs) == library);
    CHECK(service->property("servicesHere").toBool());
    CHECK(outputs->property("outputSettingsOffered").toBool());

    auto setup = std::make_unique<seventhslide::test::MemoryShowSetup>();
    setup->outputs = {seventhslide::theme::new_output("Lobby", {})};
    auto* other = facade.open_show(std::move(setup));
    REQUIRE(other != nullptr);
    QTest::qWait(50);

    CHECK(show_of(outputs) == other);
    CHECK(show_of(service) == other);
    CHECK(show_of(controller) == other);
    CHECK(show_of(bar, "libraryShow") == library);
    auto* outputs_item = qobject_cast<QQuickItem*>(outputs);
    REQUIRE(outputs_item != nullptr);
    CHECK(visible_text_under(outputs_item, QStringLiteral("Lobby")) != nullptr);
    // Services open in the library show alone; its outputs are the ones the
    // Output window edits.
    CHECK_FALSE(service->property("servicesHere").toBool());
    CHECK_FALSE(outputs->property("outputSettingsOffered").toBool());

    facade.close_show();
    QTest::qWait(50);
    CHECK(show_of(outputs) == library);
    CHECK(show_of(service) == library);
    CHECK(show_of(controller) == library);
    CHECK(service->property("servicesHere").toBool());
    CHECK(visible_text_under(outputs_item, QStringLiteral("Lobby")) == nullptr);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}
