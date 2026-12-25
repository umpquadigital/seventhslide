// What is open in the operator window while a sync takes its record out of
// the library and brings it back under another id: it stays open, and saves
// to the record it was opened on.

#include <catch2/catch_test_macros.hpp>

#include "facade_all.hpp"
#include "facade_helpers.hpp"
#include "library_controller.hpp"
#include "operator_ui.hpp"
#include "refusals.hpp"
#include "returned_records.hpp"
#include "rundown_adds.hpp"
#include "slide_edit_session.hpp"
#include "test_temp_dir.hpp"
#include "ui_test_helpers.hpp"
#include "web_library_controller.hpp"

#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/model/content.hpp>

#include <QObject>
#include <QString>
#include <QVariant>

using namespace seventhslide::test::rundown_adds;

using seventhslide::test::after_sync;
using seventhslide::test::bring_back;
using seventhslide::test::call;
using seventhslide::test::DiskFacade;
using seventhslide::test::insert_song;
using seventhslide::test::k_returned_by;
using seventhslide::test::need_qml_object;
using seventhslide::test::OperatorUi;
using seventhslide::test::take_records;

namespace {

/// A library of its own, open.
struct LibraryOpen {
    seventhslide::test::TempDir dir;
    DiskFacade facade{dir.path};

    [[nodiscard]] seventhslide::db::Database& db() { return *facade.open_library().database(); }
};

}  // namespace

TEST_CASE_METHOD(LibraryOpen, "The rundown open is found again when its service comes back", "[app][library][sync]")
{
    const auto service = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service > 0);
    auto& rundown = *facade.library_show().rundown();
    REQUIRE(rundown.serviceId() == service);

    const auto taken = take_records(db(), {{"services", service}});
    SECTION("in the sync that took it") {}
    SECTION("in a later one")
    {
        after_sync(facade, {"services", "service_items"});
    }
    bring_back(db(), taken);
    after_sync(facade, {"services", "service_items"});
    CHECK(rundown.serviceId() == service + k_returned_by);
    REQUIRE(rundown.addDivider(QStringLiteral("Welcome")));
    CHECK(facade.service_repo()->list_items(service + k_returned_by).size() == 1);
}

TEST_CASE_METHOD(LibraryOpen, "What is live from the rundown stays when a sync changes its service",
                 "[app][library][sync]")
{
    const auto song = insert_song(facade, "Doxology", "---[Verse:1]---\nPraise God\nPraise Him\n");
    const auto service = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service > 0);
    auto& show = facade.library_show();
    auto& rundown = *show.rundown();
    REQUIRE(add_song(rundown, song));
    const auto live_item = facade.service_repo()->list_items(service).front().item_id.value();
    REQUIRE(show.live()->selectServiceItem(0, true));
    REQUIRE(show.program()->jumpToLine(1));

    auto& services = *facade.service_repo();
    int row = 0;  // the live song's now; -1 for none
    int rows = 1;
    SECTION("a row added above it, and the service renamed")
    {
        (void)services.add_item(service, seventhslide::model::k_item_type_divider, {{"title", "Welcome"}}, 0);
        services.rename_service(service, "Sunday morning");
        after_sync(facade, {"services", "service_items"});
        CHECK(rundown.name() == QStringLiteral("Sunday morning"));
        row = 1;
        rows = 2;
    }
    SECTION("its own row deleted")
    {
        REQUIRE(services.remove_item(live_item));
        after_sync(facade, {"service_items"});
        row = -1;
        rows = 0;
    }
    SECTION("the service deleted")
    {
        (void)take_records(db(), {{"services", service}});
        after_sync(facade, {"services", "service_items"});
    }
    SECTION("the service taken out and brought back under another id")
    {
        const auto taken = take_records(db(), {{"services", service}, {"service_items", live_item}});
        bring_back(db(), taken);
        after_sync(facade, {"services", "service_items"});
        CHECK(rundown.serviceId() == service + k_returned_by);
        row = -1;
    }
    CHECK(show.live()->current_title() == QStringLiteral("Doxology"));
    CHECK(show.program()->lineCursor() == 1);
    CHECK(show.live()->service_item_index() == row);
    CHECK(rundown.items()->rowCount() == rows);
}

TEST_CASE_METHOD(LibraryOpen, "The folder shown is found again when it comes back", "[app][library][sync]")
{
    auto& web = *facade.webLibrary();
    const auto folder = web.createFolder(QStringLiteral("Sites"));
    REQUIRE(folder > 0);
    web.setFolder(folder);
    const auto taken = take_records(db(), {{"web_folders", folder}});
    SECTION("in the sync that took it")
    {
        bring_back(db(), taken);
        after_sync(facade, {"web_folders"});
        CHECK(web.folderId() == folder + k_returned_by);
    }
    SECTION("gone, the top is shown")
    {
        after_sync(facade, {"web_folders"});
        CHECK(web.folderId() == -1);
    }
}

TEST_CASE_METHOD(LibraryOpen, "The Freeform editor saves to its item when it comes back", "[app][freeform][sync]")
{
    const auto item = facade.freeformLibrary()->createFreeform(QStringLiteral("Welcome"));
    REQUIRE(item > 0);
    auto& edit = *facade.slideEdit();
    REQUIRE(edit.openFreeform(item));
    REQUIRE(edit.setName(QStringLiteral("Welcome home")).isEmpty());

    const auto taken = take_records(db(), {{"freeform_items", item}});
    after_sync(facade, {"freeform_items"});
    CHECK(edit.save() == seventhslide::app::refusal::freeform_gone());
    bring_back(db(), taken);
    after_sync(facade, {"freeform_items"});
    CHECK(edit.save().isEmpty());
    const auto saved = facade.freeform_repo()->get_item(item + k_returned_by);
    REQUIRE(saved.has_value());
    CHECK(saved->name == "Welcome home");
}

TEST_CASE_METHOD(LibraryOpen, "The song editor saves to its song or rundown row when it comes back",
                 "[ui][song-edit][sync]")
{
    const auto song = insert_song(facade, "Amazing Grace", "---[Verse:1]---\nA line\n");
    facade.library()->refresh_songs();
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("SongEditDialog");

    SECTION("a song of the library")
    {
        const auto editor = ui.open_song(song);
        REQUIRE(editor.state->setProperty("titleText", QStringLiteral("Amazing Grace!")));
        const auto taken = take_records(db(), {{"songs", song}});
        after_sync(facade, {"songs"});
        // Gone, it is not made anew: the edit waits in the editor.
        call(dialog, "save");
        CHECK(editor.state->property("open").toBool());
        CHECK(facade.song_repo()->list_ids().empty());
        bring_back(db(), taken);
        after_sync(facade, {"songs"});
        call(dialog, "save");
        CHECK_FALSE(editor.state->property("open").toBool());
        const auto saved = facade.song_repo()->get(song + k_returned_by);
        REQUIRE(saved.has_value());
        CHECK(saved->title == "Amazing Grace!");
    }
    SECTION("a row of the rundown")
    {
        const auto service = facade.library()->createService(QStringLiteral("Sunday"));
        REQUIRE(service > 0);
        REQUIRE(add_song(*facade.library_show().rundown(), static_cast<qint64>(song)));
        const auto row = facade.service_repo()->list_items(service).front().item_id;
        REQUIRE(row.has_value());
        call(dialog, "openItem", QVariant::fromValue<qint64>(*row));
        QObject* state = need_qml_object(dialog, "SongEditState");
        REQUIRE(state->setProperty("titleText", QStringLiteral("Amazing Grace!")));
        bring_back(db(), take_records(db(), {{"service_items", *row}}));
        after_sync(facade, {"service_items"});
        call(dialog, "save");
        CHECK_FALSE(state->property("open").toBool());
        const auto saved = facade.service_repo()->get_item(*row + k_returned_by);
        REQUIRE(saved.has_value());
        CHECK(saved->title() == "Amazing Grace!");
    }
    ui.check_no_warnings();
}

TEST_CASE_METHOD(LibraryOpen, "An audio item's window saves to its row when it comes back", "[ui][audio][sync]")
{
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Audio, "bed.wav", "bed.wav");
    const auto service = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service > 0);
    REQUIRE(add_audio(*facade.library_show().rundown(), QStringLiteral("bed.wav")));
    const auto row = facade.service_repo()->list_items(service).front().item_id;
    REQUIRE(row.has_value());
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("ServicePanel");
    call(panel->property("itemSelection").value<QObject*>(), "selectOnly", QVariant::fromValue<qint64>(*row));
    call(panel, "toolEditItem");
    QObject* dialog = OperatorUi::component_under(panel, "AudioFileDialog");
    REQUIRE(dialog != nullptr);
    REQUIRE(dialog->property("open").toBool());
    REQUIRE(dialog->setProperty("stem", QStringLiteral("Walk in")));

    bring_back(db(), take_records(db(), {{"service_items", *row}}));
    after_sync(facade, {"service_items"});
    call(dialog, "submit");
    const auto saved = facade.service_repo()->get_item(*row + k_returned_by);
    REQUIRE(saved.has_value());
    CHECK(saved->title() == "Walk in.wav");
    ui.check_no_warnings();
}

TEST_CASE_METHOD(LibraryOpen, "Service Settings saves to its service when it comes back", "[ui][services][sync]")
{
    const auto service = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service > 0);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    call(settings, "openFor", QVariant::fromValue<qint64>(service), false);
    QObject* general = need_qml_object(settings, "ServiceGeneralState");
    REQUIRE(general->setProperty("draftName", QStringLiteral("Sunday morning")));

    bring_back(db(), take_records(db(), {{"services", service}}));
    after_sync(facade, {"services"});
    call(settings, "save");
    CHECK_FALSE(settings->property("open").toBool());
    CHECK(facade.library()->serviceDetails(service + k_returned_by).value(QStringLiteral("name"))
          == QStringLiteral("Sunday morning"));
    ui.check_no_warnings();
}

TEST_CASE_METHOD(LibraryOpen, "The web page window saves to its page when it comes back", "[ui][web][sync]")
{
    auto& web = *facade.webLibrary();
    const auto made = web.savePage(-1, {{QStringLiteral("name"), QStringLiteral("Weather")},
                                        {QStringLiteral("url"), QStringLiteral("https://example.org/weather")}});
    REQUIRE(made.contains(QStringLiteral("id")));
    const auto page = made.value(QStringLiteral("id")).toLongLong();

    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    call(panel, "selectTab", 6);
    auto* tab = panel->property("activeTab").value<QObject*>();
    REQUIRE(tab != nullptr);
    QObject* dialog = OperatorUi::component_under(tab, "WebPageDialog");
    REQUIRE(dialog != nullptr);
    call(dialog, "openFor", web.page(page));
    REQUIRE(dialog->setProperty("name", QStringLiteral("Forecast")));

    const auto taken = take_records(db(), {{"web_pages", page}});
    SECTION("back under another id")
    {
        bring_back(db(), taken);
        after_sync(facade, {"web_pages"});
        call(dialog, "submit");
        CHECK(web.page(page + k_returned_by).value(QStringLiteral("name")) == QStringLiteral("Forecast"));
    }
    SECTION("gone, no other is made")
    {
        after_sync(facade, {"web_pages"});
        call(dialog, "submit");
        CHECK(web.browser()->rowCount() == 0);
    }
    ui.check_no_warnings();
}
