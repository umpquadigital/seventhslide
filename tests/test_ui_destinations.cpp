// The output editor's Destinations tab. Kinds this machine may not have (NDI,
// Blackmagic, a virtual camera) are given to the state as made-up rows, or to
// the host as records.

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include "destination_rows.hpp"
#include "facade_helpers.hpp"
#include "operator_ui.hpp"
#include "facade_all.hpp"
#include "output_host_test_helpers.hpp"
#include "row_values.hpp"
#include "sample_library.hpp"
#include "test_temp_dir.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/stream/stream_settings.hpp>

#include <QJSValue>
#include <QQmlEngine>
#include <QQuickItem>
#include <QRectF>
#include <QSignalSpy>
#include <QString>
#include <QTest>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <functional>
#include <source_location>
#include <string>

using seventhslide::test::InOwnFolder;
using seventhslide::test::LibrariesFacade;
using seventhslide::test::OperatorUi;
using seventhslide::test::activate;
using seventhslide::test::call;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::control_on_row;
using seventhslide::test::is_qml_type;
using seventhslide::test::laid_out;
using seventhslide::test::need;
using seventhslide::test::need_qml_object;
using seventhslide::test::open_on_first_display;
using seventhslide::test::output_id;
using seventhslide::test::qml_object;
using seventhslide::test::scrolled_to;
using seventhslide::test::type_text;
using seventhslide::test::values_of;
using seventhslide::test::visible_button_under;
using seventhslide::test::visible_qml_items_of;
using seventhslide::test::visible_text_under;
using seventhslide::test::works_its_menu;

namespace {

/// ``item``, or the nearest item round it, of QML type ``type``.
QQuickItem* enclosing(QQuickItem* item, const char* type)
{
    while (item != nullptr && !is_qml_type(item, type)) {
        item = item->parentItem();
    }
    INFO(type);
    REQUIRE(item != nullptr);
    return item;
}

/// The button ``label`` of ``confirm``, a confirmation that is open.
QQuickItem* confirm_button(QQuickItem* confirm, const QString& label)
{
    REQUIRE(confirm->property("open").toBool());
    return need(visible_text_under(confirm, label));
}

/// Click ``option`` in the menu open in ``window``.
void pick_option(QQuickWindow* window, const char* option)
{
    QQuickItem* row = visible_text_under(window->contentItem(), QString::fromUtf8(option));
    INFO("option " << option);
    REQUIRE(row != nullptr);
    click(window, centre_of(row));
}

/// The output editor on its Destinations tab, with the destinations state
/// cut loose from the session so a test can give it its own list.
struct DestinationsTab {
    QObject* dialog = nullptr;
    QObject* dests = nullptr;
    QQuickItem* panel = nullptr;

    explicit DestinationsTab(OperatorUi& ui)
    {
        dialog = ui.open_output(QStringLiteral("Main"), QStringLiteral("destinations"));
        QObject* state = need_qml_object(dialog, "OutputEditState");
        dests = need(state->property("destState").value<QObject*>());
        panel = need(qobject_cast<QQuickItem*>(qml_object(dialog, "DestinationsTable")));
        REQUIRE(dests->setProperty("shown", false));
        QTest::qWait(20);
    }

    void show(const QVariantList& list, const QString& selected)
    {
        close_menus();
        REQUIRE(dests->setProperty("destinations", list));
        REQUIRE(dests->setProperty("selectedDestId", selected));
        QTest::qWait(20);
    }

    /// Change destination ``id`` as the page does, by the editor's ``how``,
    /// which takes ``args`` after it: whether it was taken.
    bool change(const char* how, const QString& id, const QVariantList& args = {}) const
    {
        auto* engine = need(qmlEngine(dests));
        const auto change_by = engine->evaluate(
            QStringLiteral("(dests, how, id, args) => () => dests.editor[how](id, ...args)"));
        return call(dests, "change",
                    QVariant::fromValue(change_by.call({engine->newQObject(dests), QString::fromLatin1(how),
                                                        id, engine->toScriptValue(args)})))
            .toBool();
    }

    /// Add two displays, named so their rows can be told apart: their ids.
    [[nodiscard]] QStringList add_booth_and_stage() const
    {
        QStringList ids;
        for (const char* name : {"Booth", "Stage"}) {
            call(dests, "addDestination", QStringLiteral("display"));
            ids << text("selectedDestId");
            REQUIRE(change("setName", ids.back(), {QString::fromLatin1(name)}));
        }
        REQUIRE_FALSE(ids.contains(QString()));
        QTest::qWait(50);
        return ids;
    }

    /// Every target picker on the page, shown or not.
    [[nodiscard]] QList<QQuickItem*> pickers() const
    {
        QList<QQuickItem*> out;
        for (auto* item : panel->findChildren<QQuickItem*>()) {
            if (is_qml_type(item, "DestinationPicker")) {
                out.push_back(item);
            }
        }
        return out;
    }
    /// The picker showing that opens a ``kind`` menu, scrolled into view.
    [[nodiscard]] QQuickItem* picker(const char* kind) const
    {
        for (auto* item : pickers()) {
            if (item->isVisible() && item->property("menuKind").toString() == QLatin1String(kind)) {
                return scrolled_to(item, 12);
            }
        }
        INFO("picker " << kind);
        FAIL("no such picker showing");
        return nullptr;
    }
    /// The menu ``picker`` owns.
    [[nodiscard]] static QObject* menu_of(QQuickItem* picker)
    {
        return need_qml_object(picker, "AppMenu");
    }
    /// A picker's menu is showing.
    [[nodiscard]] bool menu_open() const
    {
        const auto all = pickers();
        return std::any_of(all.begin(), all.end(), [](QQuickItem* p) {
            return menu_of(p)->property("visible").toBool();
        });
    }
    void close_menus() const
    {
        for (auto* p : pickers()) {
            REQUIRE(QMetaObject::invokeMethod(menu_of(p), "close"));
        }
        QTest::qWait(20);
    }
    /// The control of QML type ``type`` on the row labeled ``label``, scrolled into view.
    [[nodiscard]] QQuickItem* control(const char* label, const char* type) const
    {
        // A row that came or went moves those under it.
        laid_out(panel->window());
        return scrolled_to(control_on_row(panel, label, type), 12);
    }
    /// Pick ``option`` from the dropdown on the row labeled ``label``.
    void pick(const char* label, const char* option) const
    {
        click(panel->window(), centre_of(control(label, "OptionField")));
        pick_option(panel->window(), option);
    }
    /// The state's property ``what``, as text.
    [[nodiscard]] QString text(const char* what) const
    {
        return dests->property(what).toString();
    }

    /// The host's record of a destination ``id`` of this output, off so that
    /// nothing opens, with the keys of ``more`` set over it.
    [[nodiscard]] nlohmann::json record(const char* id, const char* type,
                                        const nlohmann::json& more = nlohmann::json::object()) const
    {
        const QString output = text("outputId");
        REQUIRE_FALSE(output.isEmpty());
        nlohmann::json made{{"id", id},
                            {"output", output.toStdString()},
                            {"type", type},
                            {"name", id},
                            {"enabled", false}};
        made.update(more);
        return made;
    }
    /// Read the host's destinations again and select ``id``.
    void select(const char* id) const
    {
        call(dests, "loadDestinations");
        REQUIRE(dests->setProperty("selectedDestId", QString::fromLatin1(id)));
        QTest::qWait(20);
    }
    /// The size the Size menu gives Match output for destination ``id``.
    [[nodiscard]] QString full_size(const char* id) const
    {
        const QVariant dest = call(dests, "destinationById", QString::fromLatin1(id));
        const QVariantList choices = call(dests, "destSizeChoices", dest).toList();
        REQUIRE_FALSE(choices.isEmpty());
        return choices[0].toMap().value(QStringLiteral("note")).toString();
    }
    /// What the state reports of ``act``, which it does once: empty when all
    /// went well.
    [[nodiscard]] QString said(const std::function<void()>& act,
                               std::source_location at = std::source_location::current()) const
    {
        INFO("asked for at " << at.file_name() << ':' << at.line());
        const QSignalSpy reported(dests, SIGNAL(reported(QString)));
        act();
        REQUIRE(reported.count() == 1);
        return reported.front().front().toString();
    }
};

/// The app with a host for its outputs: it lists the monitors, and a
/// destination added needs it.
struct HostedFacade {
    InOwnFolder<LibrariesFacade> facade;
    seventhslide::render::OutputWindowHost host;

    HostedFacade() { facade.set_output_host(&host); }
};

/// Its window, with the output editor on its Destinations tab.
struct HostedDestinations : HostedFacade {
    OperatorUi ui{facade};
    DestinationsTab tab{ui};
};

QVariantMap fake(const char* type)
{
    const auto kind = seventhslide::render::destination_kind_from_name(QString::fromLatin1(type));
    REQUIRE(kind);
    QVariantMap row = seventhslide::app::destination_kind_row(*kind);
    row.insert({{QStringLiteral("id"), QStringLiteral("d1")},
                {QStringLiteral("name"), QStringLiteral("Booth")},
                {QStringLiteral("enabled"), true},
                {QStringLiteral("audioCapable"), seventhslide::render::destination_kind_carries_audio(*kind)},
                {QStringLiteral("screenLabel"), QStringLiteral("Screen One")},
                {QStringLiteral("targetKey"), QStringLiteral("dev")},
                {QStringLiteral("modeKey"), QStringLiteral("mode")},
                {QStringLiteral("modeName"), QStringLiteral("1080p59.94")}});
    return row;
}

}  // namespace

TEST_CASE_METHOD(HostedDestinations,
                 "Each destination kind shows its own pickers and opens its own menu",
                 "[ui][output-edit][destinations]")
{
    auto* w = ui.window();

    // Clicking a picker's value opens that picker's menu, for its destination
    // and checking its current target; clicking again closes it. The open
    // picker says so.
    const auto open_and_close = [&](const QString& value, const char* kind, const char* key) {
        QQuickItem* field = visible_text_under(tab.panel, value);
        INFO("picker showing " << value.toStdString());
        REQUIRE(field != nullptr);
        // The picker the value is shown in.
        QQuickItem* picker = enclosing(field, "DestinationPicker");
        CHECK_FALSE(picker->property("open").toBool());
        click(w, centre_of(field));
        REQUIRE(DestinationsTab::menu_of(picker)->property("visible").toBool());
        CHECK(picker->property("menuKind").toString() == QLatin1String(kind));
        CHECK(picker->property("currentKey").toString() == QLatin1String(key));
        CHECK(picker->property("destId").toString() == QStringLiteral("d1"));
        CHECK(picker->property("open").toBool());
        click(w, centre_of(field));
        CHECK_FALSE(tab.menu_open());
        CHECK_FALSE(picker->property("open").toBool());
    };
    const auto shown = [&](const char* text) {
        return visible_text_under(tab.panel, QString::fromLatin1(text)) != nullptr;
    };

    SECTION("display")
    {
        tab.show({fake("display")}, QStringLiteral("d1"));
        CHECK(shown("Monitor"));
        CHECK_FALSE(shown("Video mode"));
        open_and_close(QStringLiteral("Screen One"), "display", "dev");
    }

    SECTION("virtual camera")
    {
        tab.show({fake("vcam")}, QStringLiteral("d1"));
        CHECK(shown("Device"));
        CHECK_FALSE(shown("Monitor"));
        open_and_close(QStringLiteral("Screen One"), "vcam", "dev");
    }

    SECTION("Blackmagic: a device and a video mode")
    {
        tab.show({fake("bmd")}, QStringLiteral("d1"));
        CHECK(shown("Device"));
        CHECK(shown("Video mode"));
        // No card here, so the device reads as not connected.
        open_and_close(QStringLiteral("Not connected"), "bmd", "dev");
        open_and_close(QStringLiteral("1080p59.94"), "bmdmode", "mode");
    }

    SECTION("sound device: a device, its channels and a delay")
    {
        QVariantMap dest = fake("audio");
        dest.insert(QStringLiteral("sound"), QVariantMap{{QStringLiteral("first"), 0},
                                                         {QStringLiteral("channels"), 2},
                                                         {QStringLiteral("mono"), false},
                                                         {QStringLiteral("delayMs"), 0}});
        tab.show({dest}, QStringLiteral("d1"));
        CHECK(shown("Device"));
        CHECK(shown("Channels"));
        CHECK(shown("Mono"));
        CHECK(shown("Delay"));
        CHECK_FALSE(shown("Monitor"));
        CHECK_FALSE(shown("Video mode"));
        open_and_close(QStringLiteral("Screen One"), "sound", "dev");
    }

    SECTION("NDI has no picker")
    {
        tab.show({fake("ndi")}, QStringLiteral("d1"));
        CHECK_FALSE(shown("Monitor"));
        CHECK_FALSE(shown("Device"));
        CHECK_FALSE(shown("Video mode"));
        CHECK(shown("Source name"));
        CHECK(shown("Send audio"));
    }

    SECTION("Syphon has a name and a background, and nothing of the network or sound")
    {
        tab.show({fake("syphon")}, QStringLiteral("d1"));
        CHECK(shown("Source name"));
        CHECK(shown("Transparent background"));
        CHECK_FALSE(shown("Transport"));
        CHECK_FALSE(shown("Send audio"));
        CHECK_FALSE(shown("Device"));
    }

    SECTION("no row open: only the row shows")
    {
        tab.show({fake("display")}, QString());
        CHECK(shown("Booth"));
        CHECK_FALSE(shown("Monitor"));
    }
}

TEST_CASE_METHOD(HostedDestinations,
                 "The New menu offers each kind as this computer has it when the menu opens",
                 "[ui][output-edit][destinations]")
{
    // What was read as the editor opened, gone stale since: NDI as it is
    // not here now. (No test can install or remove a runtime.)
    const bool ndi_here = seventhslide::render::ndi_runtime_available();
    QVariantList stale;
    for (const auto& row : facade.library_show().destinations()->types()) {
        auto type = row.toMap();
        if (type.value(QStringLiteral("type")).toString() == QStringLiteral("ndi")) {
            type.insert(QStringLiteral("available"), !ndi_here);
        }
        stale.push_back(type);
    }
    REQUIRE(tab.dests->setProperty("destTypes", stale));
    REQUIRE(call(tab.dests, "destTypeAvailable", QStringLiteral("ndi")).toBool() == !ndi_here);

    QObject* button = need(tab.panel->findChild<QObject*>(QStringLiteral("destinationsNewButton")));
    REQUIRE(QMetaObject::invokeMethod(button, "clicked"));
    QTest::qWait(20);
    QObject* menu = need(tab.panel->findChild<QObject*>(QStringLiteral("destinationsNewMenu")));
    REQUIRE(menu->property("visible").toBool());
    auto* content = need(menu->property("contentItem").value<QQuickItem*>());
    const QQuickItem* ndi =
        enclosing(visible_text_under(content, QStringLiteral("NDI")), "MenuItemRow");
    CHECK(ndi->isEnabled() == ndi_here);
}

TEST_CASE_METHOD(HostedDestinations,
                 "The New menu and a destination's picker are worked by the mouse and from the keyboard",
                 "[ui][output-edit][destinations]")
{
    tab.show({fake("display")}, QStringLiteral("d1"));

    const auto* menu = need(tab.panel->findChild<QObject*>(QStringLiteral("destinationsNewMenu")));
    works_its_menu(ui.window(), visible_button_under(tab.panel, QStringLiteral("destinationsNewButton")),
                   [&] { return menu->property("visible").toBool(); });

    QQuickItem* picker = tab.picker("display");
    works_its_menu(ui.window(), picker, [&] { return picker->property("open").toBool(); });
}

TEST_CASE_METHOD(HostedDestinations,
                 "A refused change of a destination says why and changes nothing",
                 "[ui][output-edit][destinations]")
{
    // Every call names a destination the session does not have, so each is
    // refused. A reload would swap the fake list for the session's own.
    struct Row {
        const char* how;
        QVariantList args;
    };
    const Row rows[] = {
        {"setName", {QStringLiteral("X")}},
        {"setTarget", {QStringLiteral("k")}},
        {"setEnabled", {true}},
        {"setSourceName", {QStringLiteral("n")}},
        {"setAlpha", {true}},
        {"setBmdKeying", {QStringLiteral("external")}},
        {"setPremultiplied", {false}},
        {"setFormat", {720, true}},
        {"setIgnoreLive", {true}},
        {"setKeepAspect", {true}},
        {"setRotation", {90}},
        {"setAudio", {true}},
        {"setFrameRate", {25}},
        {"setPart", {QVariantMap{{QStringLiteral("shows"), QStringLiteral("grid")}}}},
        {"setStream", {QVariantMap{{QStringLiteral("port"), 9001}}}},
        {"setBmdMode", {QStringLiteral("k")}},
        {"setSoundDevice", {QStringLiteral("k")}},
        {"setSoundLayout", {QVariantMap{{QStringLiteral("delayMs"), 40}}}},
        {"remove", {}},
    };
    const QVariantList fake_list{fake("display")};
    for (const auto& row : rows) {
        INFO(row.how);
        tab.show(fake_list, QStringLiteral("d1"));
        bool taken = true;
        CHECK_FALSE(tab.said([&] { taken = tab.change(row.how, QStringLiteral("nope"), row.args); }).isEmpty());
        CHECK_FALSE(taken);
        CHECK(tab.dests->property("destinations").toList() == fake_list);
        CHECK(tab.text("selectedDestId") == QStringLiteral("d1"));
    }

    SECTION("accepted changes clear the error")
    {
        REQUIRE_FALSE(tab.dests->property("outputId").toString().isEmpty());
        const QSignalSpy reported(tab.dests, SIGNAL(reported(QString)));
        call(tab.dests, "addDestination", QStringLiteral("display"));
        const QString id = tab.text("selectedDestId");
        INFO("add reported: " << (reported.isEmpty() ? std::string("nothing")
                                  : reported.front().front().toString().toStdString()));
        REQUIRE_FALSE(id.isEmpty());

        QTest::qWait(20);
        click(ui.window(), centre_of(tab.picker("display")));
        REQUIRE(tab.menu_open());
        CHECK(tab.said([&] { tab.change("setName", id, {QStringLiteral("Stage")}); }).isEmpty());
        CHECK(tab.menu_open());  // a rename leaves the menu alone

        // Removing the destination the menu is open for closes it and drops
        // the selection.
        CHECK(tab.said([&] { tab.change("remove", id); }).isEmpty());
        CHECK_FALSE(tab.menu_open());
        CHECK(tab.text("selectedDestId") != id);
    }
}

TEST_CASE_METHOD(HostedDestinations,
                 "A destination's menu lists its kind's targets and picks one",
                 "[ui][output-edit][destinations]")
{
    call(tab.dests, "addDestination", QStringLiteral("display"));
    const QString id = tab.text("selectedDestId");
    REQUIRE_FALSE(id.isEmpty());
    const auto stage = facade.library_show().outputSettings()->createOutput(QStringLiteral("Stage"))
                           .value(QStringLiteral("id"));
    // The menu a click on the ``kind`` picker opens; its rows' area.
    QQuickItem* menu = nullptr;
    const auto open = [&](const char* kind) {
        QQuickItem* picker = tab.picker(kind);
        click(ui.window(), centre_of(picker));
        REQUIRE(tab.menu_open());
        menu = DestinationsTab::menu_of(picker)->property("contentItem").value<QQuickItem*>();
        REQUIRE(menu != nullptr);
        QTest::qWait(20);
    };
    // The menu item titled ``title``.
    const auto row = [&](const QString& title) {
        QQuickItem* item = visible_text_under(menu, title);
        INFO("menu row " << title.toStdString());
        REQUIRE(item != nullptr);
        return enclosing(item, "MenuItemRow");
    };

    SECTION("displays: the current one is checked, and a pick closes the menu")
    {
        const auto displays = facade.library_show().destinations()->displays();
        REQUIRE_FALSE(displays.isEmpty());
        const auto display = displays[0].toMap();
        const QString key = display.value(QStringLiteral("key")).toString();
        const QString title = display.value(QStringLiteral("label")).toString();
        REQUIRE_FALSE(title.isEmpty());

        // The session's destination, shown on no screen and then on this one.
        QVariantMap dest = fake("display");
        dest.insert(QStringLiteral("id"), id);
        dest.insert(QStringLiteral("targetKey"), QString());
        tab.show({dest}, id);
        open("display");
        CHECK_FALSE(row(title)->property("checked").toBool());
        dest.insert(QStringLiteral("targetKey"), key);
        tab.show({dest}, id);
        open("display");
        CHECK(row(title)->property("checked").toBool());

        // The menu's face is behind every row, not a sliver above them.
        const auto* face = need(DestinationsTab::menu_of(tab.picker("display"))
                                ->property("background").value<QQuickItem*>());
        const QRectF rowArea = row(title)->mapRectToItem(face, row(title)->boundingRect());
        CHECK(face->height() >= rowArea.bottom());
        CHECK(rowArea.top() >= 0);

        CHECK(tab.said([&] { click(ui.window(), centre_of(row(title))); }).isEmpty());
        CHECK_FALSE(tab.menu_open());
    }

    SECTION("cameras: named with the output that uses one; a refused pick keeps the menu")
    {
        tab.show({fake("vcam")}, QStringLiteral("d1"));
        open("vcam");
        // The machine may have a camera of its own (OBS's virtual camera, say).
        REQUIRE(tab.dests->setProperty("cameras", QVariantList{}));
        QTest::qWait(20);
        CHECK(visible_text_under(menu, QStringLiteral("No device found")) != nullptr);
        REQUIRE(tab.dests->setProperty(
            "cameras", QVariantList{QVariantMap{{QStringLiteral("key"), QStringLiteral("/dev/video9")},
                                                {QStringLiteral("label"), QStringLiteral("Loop")},
                                                {QStringLiteral("assignedOutput"), stage}}}));
        QTest::qWait(20);
        QQuickItem* loop = row(QStringLiteral("Loop (used by Stage)"));
        CHECK_FALSE(tab.said([&] { click(ui.window(), centre_of(loop)); }).isEmpty());  // not the session's
        CHECK(tab.menu_open());
    }

    SECTION("Blackmagic devices and modes")
    {
        tab.show({fake("bmd")}, QStringLiteral("d1"));
        open("bmd");
        CHECK(visible_text_under(menu, QStringLiteral("No Blackmagic device found")) != nullptr);
        REQUIRE(tab.dests->setProperty(
            "bmdDevices",
            QVariantList{QVariantMap{{QStringLiteral("key"), QStringLiteral("k1")},
                                     {QStringLiteral("label"), QStringLiteral("DeckLink Mini")},
                                     {QStringLiteral("assignedOutput"), stage}}}));
        QTest::qWait(20);
        CHECK(row(QStringLiteral("DeckLink Mini (used by Stage)")) != nullptr);
        tab.close_menus();

        open("bmdmode");
        CHECK(visible_text_under(menu, QStringLiteral("Choose a device first")) != nullptr);
        REQUIRE(tab.dests->setProperty(
            "bmdModes", QVariantList{QVariantMap{{QStringLiteral("key"), QStringLiteral("m1")},
                                                 {QStringLiteral("name"), QStringLiteral("1080p25")}}}));
        QTest::qWait(20);
        QQuickItem* mode = row(QStringLiteral("1080p25"));
        CHECK_FALSE(tab.said([&] { click(ui.window(), centre_of(mode)); }).isEmpty());  // not the session's
        CHECK(tab.menu_open());
    }

    // A pick taken reloads the destinations, not the menu's devices, and
    // closes the menu. (A virtual camera's pick cannot be taken here: the
    // host opens the device to see that it is one.)
    SECTION("a Blackmagic device taken closes the menu")
    {
        // The host's own card destination.
        host.replace_destinations(nlohmann::json::array({tab.record("b1", "bmd")}));
        tab.select("b1");
        open("bmd");
        // No card here, so one is listed as if found.
        REQUIRE(tab.dests->setProperty(
            "bmdDevices", QVariantList{QVariantMap{{QStringLiteral("key"), QStringLiteral("k1")},
                                                   {QStringLiteral("label"), QStringLiteral("DeckLink Mini")}}}));
        QTest::qWait(20);
        QQuickItem* picked = row(QStringLiteral("DeckLink Mini"));
        CHECK(tab.said([&] { click(ui.window(), centre_of(picked)); }).isEmpty());
        CHECK(host.registry().find(QStringLiteral("b1"))->target_key == QStringLiteral("k1"));
        CHECK(tab.dests->property("bmdDevices").toList().size() == 1);
        CHECK_FALSE(tab.menu_open());
        CHECK_FALSE(tab.picker("bmd")->property("open").toBool());
    }
}

TEST_CASE_METHOD(HostedFacade,
                 "An open display menu follows what uses a display, its check and the keys where they were",
                 "[ui][output-edit][destinations]")
{
    // Another output's window is on the display the menu lists first.
    const QString foldback = QStringLiteral("Foldback");
    REQUIRE_FALSE(facade.library_show().outputSettings()->createOutput(foldback).contains(QStringLiteral("error")));
    const QString user = open_on_first_display(host, output_id(facade, foldback));
    const auto display = seventhslide::app::display_rows(host).front().toMap();
    const QString title = display.value(QStringLiteral("label")).toString();
    OperatorUi ui(facade);
    DestinationsTab tab(ui);
    QVariantMap dest = fake("display");
    dest.insert(QStringLiteral("targetKey"), display.value(QStringLiteral("key")));
    tab.show({dest}, QStringLiteral("d1"));

    click(ui.window(), centre_of(tab.picker("display")));
    REQUIRE(tab.menu_open());
    QTest::keyClick(ui.window(), Qt::Key_Down);
    // The keys are on the display's row, checked and titled ``shown``.
    const auto on_row = [&](const QString& shown) {
        const QQuickItem* row = ui.window()->activeFocusItem();
        return row != nullptr && is_qml_type(row, "MenuItemRow")
               && row->property("label").toString() == shown && row->property("checked").toBool();
    };
    REQUIRE(QTest::qWaitFor([&] { return on_row(QStringLiteral("%1 (used by %2)").arg(title, foldback)); }));

    REQUIRE(facade.library_show().destinations()->setEnabled(user, false).isEmpty());
    CHECK(QTest::qWaitFor([&] { return on_row(title); }));
    CHECK(tab.menu_open());
}

TEST_CASE_METHOD(HostedFacade, "Of two outputs with one name, a display is used by the one that has it",
                 "[ui][output-edit][destinations]")
{
    auto outputs = facade.library_show().session().outputs();
    outputs.push_back(seventhslide::test::make_output("Main"));
    facade.set_outputs(outputs);
    OperatorUi ui(facade);
    const DestinationsTab tab(ui);
    const QString title =
        seventhslide::app::display_rows(host).front().toMap().value(QStringLiteral("label")).toString();
    host.replace_destinations(nlohmann::json::array(
        {tab.record("d1", "display", {{"key", seventhslide::test::first_display_key(host).toStdString()}})}));
    // With ``output`` on the display: what is said of "d1", and the display's row in its menu.
    const auto check = [&](const QString& output, const QString& said, const QString& row) {
        open_on_first_display(host, output);
        tab.select("d1");
        CHECK(visible_text_under(tab.panel, said) != nullptr);
        QQuickItem* picker = tab.picker("display");
        click(ui.window(), centre_of(picker));
        auto* menu = DestinationsTab::menu_of(picker)->property("contentItem").value<QQuickItem*>();
        CHECK(visible_text_under(menu, row) != nullptr);
        tab.close_menus();
    };
    check(QString::fromStdString(outputs.back().id), QStringLiteral("Used by Main"),
          QStringLiteral("%1 (used by Main)").arg(title));
    check(tab.text("outputId"), QStringLiteral("Used by another destination"), title);
}

TEST_CASE_METHOD(HostedDestinations, "Duplicate makes a copy of the destination selected, off, and selects it",
                 "[ui][output-edit][destinations]")
{
    QQuickItem* duplicate = need(visible_button_under(tab.panel, QStringLiteral("destinationDuplicate")));
    CHECK_FALSE(duplicate->isEnabled());
    host.replace_destinations(nlohmann::json::array(
        {tab.record("Wall 1", "ndi", {{"key", "Wall 1"}, {"enabled", true}, {"max_height", 720}}),
         tab.record("Foyer", "ndi", {{"key", "Foyer"}})}));
    tab.select("Wall 1");
    REQUIRE(duplicate->isEnabled());
    click(ui.window(), centre_of(duplicate));

    const auto rows = tab.dests->property("destinations").toList();
    CHECK(values_of(rows, "name")
          == QStringList{QStringLiteral("Wall 1"), QStringLiteral("Foyer"), QStringLiteral("Wall 2")});
    CHECK(rows[0].toMap().value(QStringLiteral("enabled")).toBool());
    const auto copy = rows.back().toMap();
    CHECK_FALSE(copy.value(QStringLiteral("enabled")).toBool());
    CHECK(copy.value(QStringLiteral("maxHeight")) == 720);
    CHECK(tab.text("selectedDestId") == copy.value(QStringLiteral("id")).toString());
}

// A destination's menu closes however the operator moves on, and its field
// says so: a click on it afterwards opens it again at once.
TEST_CASE_METHOD(HostedDestinations,
                 "A destination's menu closes with its page, another destination or a press elsewhere",
                 "[ui][output-edit][destinations]")
{
    auto* w = ui.window();
    QObject* state = need_qml_object(tab.dialog, "OutputEditState");

    QVariantMap second = fake("display");
    second.insert(QStringLiteral("id"), QStringLiteral("d2"));
    second.insert(QStringLiteral("name"), QStringLiteral("Stage"));
    tab.show({fake("display"), second}, QStringLiteral("d1"));

    // The Monitor field, and its menu, opened with a click.
    QQuickItem* picker = nullptr;
    QObject* menu = nullptr;
    const auto open = [&] {
        picker = tab.picker("display");
        menu = DestinationsTab::menu_of(picker);
        click(w, centre_of(picker));
        REQUIRE(menu->property("visible").toBool());
        REQUIRE(picker->property("open").toBool());
    };
    const auto closed = [&] {
        QTest::qWait(20);
        CHECK_FALSE(menu->property("visible").toBool());
        CHECK_FALSE(picker->property("open").toBool());
    };

    SECTION("another page")
    {
        open();
        call(state, "switchTab", QStringLiteral("general"));
        closed();
    }

    SECTION("another destination shown")
    {
        open();
        REQUIRE(tab.dests->setProperty("selectedDestId", QStringLiteral("d2")));
        closed();
    }

    SECTION("a press elsewhere, after which one click opens it again")
    {
        open();
        QQuickItem* label = need(visible_text_under(tab.panel, QStringLiteral("Monitor")));
        click(w, centre_of(label));
        closed();
        click(w, centre_of(picker));
        CHECK(menu->property("visible").toBool());
        CHECK(picker->property("open").toBool());
    }
}

TEST_CASE_METHOD(HostedDestinations,
                 "The destinations list selects one to show and switches each on or off",
                 "[ui][output-edit][destinations]")
{
    REQUIRE(tab.dests->setProperty("shown", true));

    const QStringList ids = tab.add_booth_and_stage();

    // Looked up once the list is laid out: it makes and lets go of rows then.
    const auto row_of = [&](const QString& title) -> QQuickItem* {
        seventhslide::test::laid_out(tab.panel->window());
        QStringList titles;
        for (auto* item : visible_qml_items_of(tab.panel, "PickRow")) {
            if (item->property("title").toString() == title) {
                return item;
            }
            titles << item->property("title").toString();
        }
        FAIL("no row " << title.toStdString() << " among " << titles.join(", ").toStdString());
        return nullptr;
    };
    const auto enabled = [&](const QString& id) {
        for (const auto& d : tab.dests->property("destinations").toList()) {
            if (d.toMap().value(QStringLiteral("id")).toString() == id) {
                return d.toMap().value(QStringLiteral("enabled")).toBool();
            }
        }
        FAIL("no destination " << id.toStdString());
        return false;
    };

    // A click on a row shows its settings.
    click(ui.window(), centre_of(row_of(QStringLiteral("Booth"))));
    CHECK(tab.text("selectedDestId") == ids[0]);
    click(ui.window(), centre_of(row_of(QStringLiteral("Stage"))));
    CHECK(tab.text("selectedDestId") == ids[1]);

    // The Booth row's switch: Booth changes, the selection stays on Stage.
    const bool was = enabled(ids[0]);
    QQuickItem* booth = row_of(QStringLiteral("Booth"));
    const auto toggles = visible_qml_items_of(booth, "ToggleSwitch");
    REQUIRE(toggles.size() == 1);
    QQuickItem* toggle = toggles.front();
    click(ui.window(), centre_of(toggle));
    CHECK(enabled(ids[0]) != was);
    CHECK(tab.text("selectedDestId") == ids[1]);

    // Removing the one selected shows the first that is left.
    CHECK(tab.change("remove", ids[1]));
    CHECK(tab.text("selectedDestId") == ids[0]);
    CHECK(tab.change("remove", ids[0]));
    CHECK(tab.text("selectedDestId").isEmpty());
}

TEST_CASE_METHOD(HostedDestinations,
                 "Up and Down over the destinations reorder the one selected",
                 "[ui][output-edit][destinations]")
{
    REQUIRE(tab.dests->setProperty("shown", true));

    const QStringList ids = tab.add_booth_and_stage();

    const auto order = [&] { return values_of(tab.dests->property("destinations").toList(), "id"); };
    const auto button = [&](const char* name) {
        QQuickItem* found = visible_button_under(tab.panel, QString::fromLatin1(name));
        INFO("button " << name);
        REQUIRE(found != nullptr);
        return found;
    };

    // Stage, the last added, is selected: it can go up, not down.
    REQUIRE(tab.text("selectedDestId") == ids[1]);
    CHECK(button("destinationMoveUp")->isEnabled());
    CHECK_FALSE(button("destinationMoveDown")->isEnabled());

    click(ui.window(), centre_of(button("destinationMoveUp")));
    CHECK(order() == QStringList{ids[1], ids[0]});
    CHECK(tab.text("selectedDestId") == ids[1]);
    CHECK_FALSE(button("destinationMoveUp")->isEnabled());
    CHECK(button("destinationMoveDown")->isEnabled());

    click(ui.window(), centre_of(button("destinationMoveDown")));
    CHECK(order() == QStringList{ids[0], ids[1]});
}

TEST_CASE_METHOD(HostedDestinations,
                 "A destination change reloads the list once, and a refusal only when the host changed",
                 "[ui][output-edit][destinations]")
{
    REQUIRE(tab.dests->setProperty("shown", true));
    QSignalSpy reloads(tab.dests, SIGNAL(destinationsChanged()));

    // Each call is accepted; the list it shows is read from the host once.
    call(tab.dests, "addDestination", QStringLiteral("display"));
    const QString first = tab.text("selectedDestId");
    REQUIRE_FALSE(first.isEmpty());
    CHECK(reloads.count() == 1);
    call(tab.dests, "addDestination", QStringLiteral("display"));
    const QString second = tab.text("selectedDestId");
    REQUIRE(second != first);

    const auto once = [&](const char* how, const QVariantList& args) {
        INFO(how);
        reloads.clear();
        CHECK(tab.said([&] { tab.change(how, second, args); }).isEmpty());
        CHECK(reloads.count() == 1);
    };
    once("setName", {QStringLiteral("Stage")});
    once("setEnabled", {false});
    once("move", {-1});
    once("setIgnoreLive", {true});
    once("remove", {});

    // A refusal that changed nothing reloads nothing.
    reloads.clear();
    CHECK_FALSE(tab.change("setName", QStringLiteral("nope"), {QStringLiteral("X")}));
    CHECK(reloads.count() == 0);

    // A pick refused once the host had changed the destination all the same
    // (a card that could not start is switched off) shows what the host has.
    host.replace_destinations(
        nlohmann::json::array({tab.record("b1", "bmd", {{"enabled", true}, {"ignore_live", true}})}));
    reloads.clear();
    bool taken = true;
    CHECK_FALSE(tab.said([&] {
                       taken = tab.change("setTarget", QStringLiteral("b1"), {QStringLiteral("k1")});
                   }).isEmpty());
    CHECK_FALSE(taken);
    CHECK(reloads.count() == 1);
    const auto card = tab.dests->property("destinations").toList().value(0).toMap();
    CHECK(card.value(QStringLiteral("id")) == QStringLiteral("b1"));
    CHECK(card.value(QStringLiteral("targetKey")) == QStringLiteral("k1"));
    CHECK_FALSE(card.value(QStringLiteral("enabled")).toBool());

    // An edit the session makes itself still reloads the list shown.
    reloads.clear();
    auto* editor = need(tab.dests->property("editor").value<QObject*>());
    REQUIRE(QMetaObject::invokeMethod(editor, "changed"));
    CHECK(reloads.count() == 1);
}

TEST_CASE_METHOD(HostedDestinations,
                 "Removing a destination asks first",
                 "[ui][output-edit][destinations]")
{
    REQUIRE(tab.dests->setProperty("shown", true));

    const QStringList ids = tab.add_booth_and_stage();

    const auto count = [&] { return tab.dests->property("destinations").toList().size(); };
    QQuickItem* remove = need(visible_button_under(tab.panel, QStringLiteral("destinationRemove")));
    auto* confirm = need(ui.window()->findChild<QQuickItem*>(QStringLiteral("destinationRemoveConfirm")));
    const auto press = [&](QQuickItem* item) {
        click(ui.window(), centre_of(item));
        QTest::qWait(20);
    };

    // Stage, the last added, is selected; Remove names it and waits.
    press(remove);
    REQUIRE(confirm->property("open").toBool());
    CHECK(confirm->property("blurb").toString().contains(QStringLiteral("Stage")));
    CHECK(count() == 2);

    press(confirm_button(confirm, QStringLiteral("Cancel")));
    CHECK_FALSE(confirm->property("open").toBool());
    CHECK(count() == 2);

    press(remove);
    press(confirm_button(confirm, QStringLiteral("Remove")));
    CHECK_FALSE(confirm->property("open").toBool());
    REQUIRE(count() == 1);
    CHECK(tab.dests->property("destinations").toList().front().toMap().value(QStringLiteral("id"))
          == ids[0]);
}

TEST_CASE_METHOD(HostedDestinations,
                 "A destination matches the output or is sent smaller or as sound alone",
                 "[ui][output-edit][destinations]")
{
    auto* w = ui.window();
    QObject* state = need_qml_object(tab.dialog, "OutputEditState");
    // The size General has, saved or not, is the one a destination matches.
    REQUIRE(state->setProperty("canvasW", QStringLiteral("1920")));
    REQUIRE(state->setProperty("canvasH", QStringLiteral("1080")));

    // The host's own destinations, off so nothing opens: an NDI source (no
    // runtime needed while it is off) with its sound off, a display and a
    // Blackmagic card.
    const nlohmann::json silent{{"key", "SeventhSlide Test"}, {"audio", false}};
    host.replace_destinations(nlohmann::json::array({tab.record("n1", "ndi", silent),
                                                     tab.record("d1", "display", silent),
                                                     tab.record("b1", "bmd", silent)}));
    const auto stored = [this](const char* id) { return *need(host.registry().find(QString::fromLatin1(id))); };
    tab.select("n1");

    const auto size_field = [&] { return tab.control("Size", "OptionField"); };
    const auto pick_size = [&](const char* choice) {
        click(w, centre_of(size_field()));
        CHECK(size_field()->property("open").toBool());
        pick_option(w, choice);
        CHECK_FALSE(size_field()->property("open").toBool());
    };
    // What the Size menu offers, each with its size.
    const auto offered = [&](const char* id) {
        QStringList choices;
        const QVariant dest = call(tab.dests, "destinationById", QString::fromLatin1(id));
        for (const auto& o : call(tab.dests, "destSizeChoices", dest).toList()) {
            const auto m = o.toMap();
            choices << (m.value(QStringLiteral("label")).toString() + QLatin1Char(' ')
                        + m.value(QStringLiteral("note")).toString()).trimmed();
        }
        return choices;
    };
    // The Size field's choice, and the size its menu gives it: the field has
    // the choice alone.
    const auto shows = [&](const char* choice, const char* pixels) {
        const QQuickItem* field = size_field();
        CHECK(field->property("text").toString() == QString::fromUtf8(choice));
        CHECK(field->property("detail").toString().isEmpty());
        const QByteArray selected = tab.text("selectedDestId").toUtf8();
        CHECK(offered(selected.constData()).contains(QStringLiteral("%1 %2").arg(
            QString::fromUtf8(choice), QString::fromUtf8(pixels)).trimmed()));
    };

    // It starts as the output is.
    CHECK(visible_text_under(tab.panel, QStringLiteral("Format")) != nullptr);
    shows("Match output", "1920 × 1080");

    // Turned on its side, its sizes are too.
    tab.pick("Rotation", "90° clockwise");
    CHECK(stored("n1").rotation == 90);
    shows("Match output", "1080 × 1920");
    CHECK(offered("n1").contains(QStringLiteral("720p 406 × 720")));
    tab.pick("Rotation", "None");
    CHECK(stored("n1").rotation == 0);

    // Its frame rate is its own even so: 30 until another is picked.
    const auto rate_shown = [&] { return tab.control("Frame rate", "OptionField")->property("text").toString(); };
    CHECK(rate_shown() == QStringLiteral("30 fps"));
    tab.pick("Frame rate", "60 fps");
    CHECK(rate_shown() == QStringLiteral("60 fps"));
    CHECK(stored("n1").frame_rate == 60);
    CHECK(stored("n1").max_height == 0);

    // Custom takes any other, typed: the field starts at the one it has.
    CHECK(visible_text_under(tab.panel, QStringLiteral("Custom rate")) == nullptr);
    tab.pick("Frame rate", "Custom…");
    CHECK(rate_shown() == QStringLiteral("Custom"));
    CHECK(stored("n1").frame_rate == 60);
    const auto enter_rate = [&](const char* text) {
        laid_out(w);
        auto* field = scrolled_to(tab.panel->findChild<QQuickItem*>(QStringLiteral("customFrameRate")), 12);
        click(w, centre_of(field));
        QTest::keySequence(w, QKeySequence::SelectAll);
        type_text(w, text);
        return field;
    };
    const auto type_rate = [&](const char* text) {
        const QQuickItem* field = enter_rate(text);
        QTest::keyClick(w, Qt::Key_Return);
        return field->property("text").toString();
    };
    CHECK(type_rate("29.97") == QStringLiteral("29.97 fps"));
    CHECK(stored("n1").frame_rate == 29.97);
    // Past either end is the end.
    CHECK(type_rate("500") == QStringLiteral("120 fps"));
    CHECK(stored("n1").frame_rate == 120);
    CHECK(type_rate("1") == QStringLiteral("5 fps"));
    CHECK(stored("n1").frame_rate == 5);
    CHECK(rate_shown() == QStringLiteral("Custom"));
    // Shown again, one not in the list is still Custom; one that is, is not.
    // One typed when another destination is picked goes to the one it was
    // typed for.
    enter_rate("48");
    QQuickItem* other = need(visible_text_under(tab.panel, QStringLiteral("d1")));
    click(w, centre_of(other));
    CHECK(tab.dests->property("selectedDestId") == QStringLiteral("d1"));
    CHECK(rate_shown() == QStringLiteral("30 fps"));
    CHECK(stored("d1").frame_rate == 30);
    CHECK(stored("n1").frame_rate == 48);
    click(w, centre_of(visible_text_under(tab.panel, QStringLiteral("n1"))));
    CHECK(rate_shown() == QStringLiteral("Custom"));
    tab.pick("Frame rate", "60 fps");
    CHECK(rate_shown() == QStringLiteral("60 fps"));
    CHECK(stored("n1").frame_rate == 60);
    CHECK(visible_text_under(tab.panel, QStringLiteral("Custom rate")) == nullptr);

    // The output's own size, then the usual heights under it, as wide as the
    // output's shape makes them, rounded to an even width; and an NDI source
    // can carry the sound alone.
    CHECK(offered("n1")
          == QStringList{QStringLiteral("Match output 1920 × 1080"), QStringLiteral("1080p 1920 × 1080"),
                         QStringLiteral("720p 1280 × 720"), QStringLiteral("540p 960 × 540"),
                         QStringLiteral("480p 854 × 480"), QStringLiteral("360p 640 × 360"),
                         QStringLiteral("Audio only")});
    click(w, centre_of(size_field()));
    CHECK(visible_text_under(w->contentItem(), QStringLiteral("854 × 480")) != nullptr);
    pick_option(w, "480p");
    shows("480p", "854 × 480");
    CHECK(stored("n1").max_height == 480);

    // A smaller canvas keeps the pick while it fits; under it, the pick is
    // the canvas's own size.
    REQUIRE(state->setProperty("canvasW", QStringLiteral("1280")));
    REQUIRE(state->setProperty("canvasH", QStringLiteral("720")));
    shows("480p", "854 × 480");
    REQUIRE(state->setProperty("canvasW", QStringLiteral("800")));
    REQUIRE(state->setProperty("canvasH", QStringLiteral("450")));
    shows("450p", "800 × 450");
    // With no width typed there is no size to say.
    REQUIRE(state->setProperty("canvasW", QString()));
    CHECK(size_field()->property("text").toString().isEmpty());
    REQUIRE(state->setProperty("canvasW", QStringLiteral("800")));

    // Sound alone has no frame rate, and its sound is on, and stays on while
    // it is.
    CHECK(tab.control("Send audio", "ToggleSwitch")->isEnabled());
    pick_size("Audio only");
    shows("Audio only", "");
    CHECK_FALSE(tab.control("Frame rate", "OptionField")->isEnabled());
    CHECK(rate_shown() == QStringLiteral("No video"));
    CHECK_FALSE(stored("n1").video);
    CHECK(stored("n1").audio);
    CHECK(tab.control("Send audio", "ToggleSwitch")->property("checked").toBool());
    CHECK_FALSE(tab.control("Send audio", "ToggleSwitch")->isEnabled());

    // A size again brings its picture back, and matching follows the output.
    pick_size("360p");
    shows("360p", "640 × 360");
    CHECK(rate_shown() == QStringLiteral("60 fps"));
    CHECK(stored("n1").max_height == 360);
    CHECK(stored("n1").video);
    pick_size("Audio only");
    pick_size("Match output");
    shows("Match output", "800 × 450");
    CHECK(stored("n1").max_height == 0);
    CHECK(stored("n1").video);

    // A display has a size of its own too (drawn smaller, filling its
    // screen), but only NDI carries sound alone.
    tab.select("d1");
    shows("Match output", "800 × 450");
    CHECK_FALSE(offered("d1").contains(QStringLiteral("Audio only")));
    pick_size("360p");
    CHECK(stored("d1").max_height == 360);

    // A Blackmagic card's video mode decides its size and frame rate: no
    // choice offered but of what it shows, and how it is turned.
    tab.select("b1");
    CHECK(visible_text_under(tab.panel, QStringLiteral("Shows")) != nullptr);
    tab.pick("Rotation", "90° counterclockwise");
    CHECK(stored("b1").rotation == 270);
    CHECK(visible_text_under(tab.panel, QStringLiteral("Size")) == nullptr);
    CHECK(visible_text_under(tab.panel, QStringLiteral("Frame rate")) == nullptr);
}

TEST_CASE_METHOD(HostedDestinations,
                 "An SRT destination's Stream settings go to its host",
                 "[ui][output-edit][destinations][srt]")
{
    auto* w = ui.window();

    // The host's own SRT destination, off: no stream starts.
    host.replace_destinations(nlohmann::json::array({tab.record("s1", "srt")}));
    tab.select("s1");
    const auto stored = [this] { return host.registry().find(QStringLiteral("s1"))->stream; };

    // Waiting for a receiver: a port, no address.
    CHECK(visible_text_under(tab.panel, QStringLiteral("Stream")) != nullptr);
    CHECK(visible_text_under(tab.panel, QStringLiteral("Port")) != nullptr);
    CHECK(visible_text_under(tab.panel, QStringLiteral("Address")) == nullptr);
    CHECK(visible_text_under(tab.panel, QStringLiteral("Passphrase")) == nullptr);
    // It is sized and carries sound, as the other network destinations do.
    CHECK(visible_text_under(tab.panel, QStringLiteral("Format")) != nullptr);
    CHECK(visible_text_under(tab.panel, QStringLiteral("Send audio")) != nullptr);

    // Sending to a receiver asks for its address.
    tab.pick("Connection", "Send to a receiver");
    CHECK(stored().mode == seventhslide::stream::SrtMode::Caller);
    CHECK(visible_text_under(tab.panel, QStringLiteral("Address")) != nullptr);

    tab.pick("Quality", "Reliable");
    CHECK(stored().preset == seventhslide::stream::StreamPreset::Reliable);
    tab.pick("Bitrate", "8.0 Mb/s");
    CHECK(stored().bitrate_kbps == 8000);

    // A wrong port is refused, and said why.
    CHECK_FALSE(tab.said([&] {
                       tab.change("setStream", QStringLiteral("s1"),
                                  {QVariantMap{{QStringLiteral("port"), 0}}});
                   }).isEmpty());
    CHECK(stored().port == 9000);

    // Encryption asks for a passphrase, and is on only once one is given.
    click(w, centre_of(tab.control("Encryption", "ToggleSwitch")));
    CHECK(visible_text_under(tab.panel, QStringLiteral("Passphrase")) != nullptr);
    CHECK(stored().passphrase.empty());
    CHECK(tab.change("setStream", QStringLiteral("s1"),
                     {QVariantMap{{QStringLiteral("passphrase"), QStringLiteral("a long passphrase")}}}));
    CHECK(stored().passphrase == "a long passphrase");
    // Off again takes it away.
    click(w, centre_of(tab.control("Encryption", "ToggleSwitch")));
    CHECK(stored().passphrase.empty());
    CHECK(visible_text_under(tab.panel, QStringLiteral("Passphrase")) == nullptr);
}

TEST_CASE_METHOD(HostedDestinations,
                 "An RTMP destination's server and stream key go to its host",
                 "[ui][output-edit][destinations][rtmp]")
{
    auto* w = ui.window();
    activate(w);
    host.replace_destinations(nlohmann::json::array({tab.record("r1", "rtmp")}));
    tab.select("r1");
    const auto stored = [this] { return host.registry().find(QStringLiteral("r1"))->stream; };
    for (const char* srt : {"Connection", "Port", "Quality", "Video", "Encryption"}) {
        INFO(srt);
        CHECK(visible_text_under(tab.panel, QString::fromLatin1(srt)) == nullptr);
    }

    const auto enter = [&](const char* label, const char* text) {
        click(w, centre_of(scrolled_to(control_on_row(tab.panel, label, "DialogField"), 12)));
        type_text(w, QString::fromLatin1(text));
        QTest::keyClick(w, Qt::Key_Return);
    };
    enter("Server", "rtmps://live.example.com/app");
    CHECK(stored().server == "rtmps://live.example.com/app");
    enter("Stream key", "abcd-efgh");
    CHECK(stored().stream_key == "abcd-efgh");
    tab.pick("Bitrate", "8.0 Mb/s");
    CHECK(stored().bitrate_kbps == 8000);
}

TEST_CASE_METHOD(HostedDestinations,
                 "A recording destination's file settings go to its host",
                 "[ui][output-edit][destinations][record]")
{
    auto* w = ui.window();
    activate(w);
    host.replace_destinations(nlohmann::json::array(
        {tab.record("m1", "record", {{"stream", {{"folder", "/recordings"}, {"file_name", "Sunday"}}}})}));
    tab.select("m1");
    const auto stored = [this] { return host.registry().find(QStringLiteral("m1"))->stream; };
    CHECK(visible_text_under(tab.panel, QStringLiteral("Recording")) != nullptr);
    CHECK(visible_text_under(tab.panel, QDir::toNativeSeparators(QStringLiteral("/recordings"))) != nullptr);
    CHECK(visible_text_under(tab.panel, QStringLiteral("Server")) == nullptr);
    CHECK(visible_text_under(tab.panel, QStringLiteral("Quality")) == nullptr);

    click(w, centre_of(scrolled_to(control_on_row(tab.panel, "File name", "DialogField"), 12)));
    QTest::keyClick(w, Qt::Key_A, Qt::ControlModifier);
    type_text(w, QStringLiteral("Evening"));
    QTest::keyClick(w, Qt::Key_Return);
    CHECK(stored().file_name == "Evening");
    tab.pick("File type", "MKV");
    CHECK(stored().format == seventhslide::stream::RecordingFormat::Mkv);
}

TEST_CASE_METHOD(HostedDestinations,
                 "The Output window stays open for a passphrase or a port it refuses",
                 "[ui][output-edit][destinations][srt]")
{
    auto* w = ui.window();
    activate(w);
    host.replace_destinations(nlohmann::json::array({tab.record("s1", "srt")}));
    tab.select("s1");
    auto* dialog = need(qobject_cast<QQuickItem*>(tab.dialog));
    const auto is_open = [&] { return dialog->property("open").toBool(); };
    const auto stored = [this] { return host.registry().find(QStringLiteral("s1"))->stream; };
    const auto error = [&] {
        return need_qml_object(dialog, "OutputEditState")->property("errorText").toString().toStdString();
    };
    const auto press = [&](const char* label) {
        click(w, centre_of(need(visible_text_under(dialog, QString::fromLatin1(label)))));
    };
    const auto encrypt = [&] {
        click(w, centre_of(scrolled_to(control_on_row(tab.panel, "Encryption", "ToggleSwitch"), 12)));
    };
    const auto type_in = [&](const char* label, const char* text) {
        click(w, centre_of(scrolled_to(control_on_row(tab.panel, label, "DialogField"), 12)));
        QTest::keyClick(w, Qt::Key_A, Qt::ControlModifier);
        type_text(w, QString::fromLatin1(text));
    };
    const std::string too_short = "A passphrase must be 10 to 79 characters long.";

    SECTION("a passphrase too short, then one long enough")
    {
        encrypt();
        type_in("Passphrase", "short");
        QTest::keyClick(w, Qt::Key_Escape);
        REQUIRE(is_open());
        CHECK(error() == too_short);
        type_in("Passphrase", "a long passphrase");
        QTest::keyClick(w, Qt::Key_Escape);
        CHECK_FALSE(is_open());
        CHECK(stored().passphrase == "a long passphrase");
    }
    SECTION("no passphrase, until encryption is off again")
    {
        encrypt();
        press("Close");
        REQUIRE(is_open());
        CHECK(error() == too_short);
        // Nor is the page left.
        press("General");
        CHECK(tab.panel->isVisible());
        CHECK(error() == too_short);
        type_in("Passphrase", "a long passphrase");
        encrypt();
        press("Close");
        CHECK_FALSE(is_open());
        CHECK(stored().passphrase.empty());
    }
    SECTION("no passphrase, as the destination is switched on in the list")
    {
        encrypt();
        auto* in_list = control_on_row(tab.panel, "s1", "ToggleSwitch");
        click(w, centre_of(in_list));
        CHECK(error() == too_short);
        type_in("Passphrase", "short");
        click(w, centre_of(in_list));
        CHECK(control_on_row(tab.panel, "Passphrase", "DialogField")->property("inputFocused").toBool());
        in_list->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(w, Qt::Key_Space);
        CHECK(in_list->hasActiveFocus());
        CHECK_FALSE(host.registry().find(QStringLiteral("s1"))->enabled);
        CHECK(error() == too_short);
    }
    SECTION("no passphrase, as the destination is duplicated")
    {
        auto* duplicate = need(visible_button_under(tab.panel, QStringLiteral("destinationDuplicate")));
        encrypt();
        click(w, centre_of(duplicate));
        CHECK(error() == too_short);
        CHECK(host.registry().all().size() == 1);
        type_in("Passphrase", "a long passphrase");
        click(w, centre_of(duplicate));
        CHECK(stored().passphrase == "a long passphrase");
        REQUIRE(host.registry().all().size() == 2);
        CHECK(host.registry().all().back().stream.passphrase == "a long passphrase");
    }
    SECTION("a port out of range, as the destination is duplicated")
    {
        type_in("Port", "0");
        click(w, centre_of(need(visible_button_under(tab.panel, QStringLiteral("destinationDuplicate")))));
        CHECK_FALSE(error().empty());
        CHECK(host.registry().all().size() == 1);
    }
    SECTION("no passphrase, with a row, Close and a page pressed by key")
    {
        encrypt();
        const auto press_by_key = [&](QQuickItem* control) {
            control->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(w, Qt::Key_Space);
            CHECK(control->hasActiveFocus());
            CHECK(error() == too_short);
        };
        auto* row = enclosing(need(visible_text_under(tab.panel, QStringLiteral("s1"))), "PickRow");
        press_by_key(need(row->property("rowKeys").value<QQuickItem*>()));
        for (const char* label : {"Close", "General"}) {
            INFO(label);
            auto* control = need(visible_text_under(dialog, QString::fromLatin1(label)));
            while (!control->activeFocusOnTab()) {
                control = need(control->parentItem());
            }
            press_by_key(control);
        }
        CHECK(tab.panel->isVisible());
    }
    SECTION("a port out of range, told once")
    {
        type_in("Port", "0");
        press("Close");
        REQUIRE(is_open());
        CHECK_FALSE(error().empty());
        press("Close");
        CHECK_FALSE(is_open());
        CHECK(stored().port == 9000);
    }
}

TEST_CASE("An NDI source picks this computer's transport, Automatic or TCP",
          "[ui][output-edit][destinations][ndi]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    OperatorUi ui(facade);
    DestinationsTab tab(ui);
    auto* w = ui.window();
    tab.show({fake("ndi")}, QStringLiteral("d1"));

    const auto transport_field = [&] { return control_on_row(tab.panel, "Transport", "OptionField"); };
    CHECK(facade.ndiTransport() == QStringLiteral("auto"));
    CHECK(transport_field()->property("text").toString() == QStringLiteral("Automatic"));

    // Picked from its menu: kept as this computer's, in machine.json.
    click(w, centre_of(transport_field()));
    for (const auto& label : {QStringLiteral("Reliable UDP"), QStringLiteral("UDP"),
                              QStringLiteral("Single TCP")}) {
        CHECK(visible_text_under(w->contentItem(), label) != nullptr);
    }
    pick_option(w, "Multi-TCP");
    CHECK_FALSE(transport_field()->property("open").toBool());
    CHECK(facade.ndiTransport() == QStringLiteral("multi_tcp"));
    CHECK(transport_field()->property("text").toString() == QStringLiteral("Multi-TCP"));
    {
        const LibrariesFacade again(dir.path / "data");
        CHECK(again.ndiTransport() == QStringLiteral("multi_tcp"));
    }

    // A runtime this process already loaded keeps what it loaded with, and
    // the panel says the change waits for a restart; with none loaded yet it
    // takes the change as it loads.
    const auto restart = QStringLiteral("Restart SeventhSlide to change the transport.");
    CHECK(facade.ndiTransportPending() == seventhslide::render::ndi_runtime_available());
    CHECK((visible_text_under(tab.panel, restart) != nullptr) == facade.ndiTransportPending());

    // Back to Automatic, as every other test here expects the runtime to load.
    call(tab.dests, "setNdiTransport", QStringLiteral("auto"));
    CHECK(facade.ndiTransport() == QStringLiteral("auto"));
    CHECK_FALSE(facade.ndiTransportPending());
    CHECK(visible_text_under(tab.panel, restart) == nullptr);
}

TEST_CASE("The bar's Live sends the enabled destinations and asks before stopping them",
          "[ui][destinations][live]")
{
    InOwnFolder<LibrariesFacade> facade;
    // As the app starts.
    seventhslide::render::OutputWindowHost host;
    host.set_live(false);
    facade.set_output_host(&host);
    facade.enable_audience_outputs();
    OperatorUi ui(facade);
    QTest::qWait(50);

    const QString out = seventhslide::test::first_output_id(facade);
    const QString dest = host.add_destination(out, QStringLiteral("display"));
    REQUIRE(host.set_destination_target(dest, seventhslide::test::first_display_key(host)));
    REQUIRE(host.set_destination_enabled(dest, true));
    CHECK_FALSE(host.is_open(out));

    auto* live = need(ui.window()->findChild<QQuickItem*>(QStringLiteral("liveButton")));
    auto* confirm = need(ui.window()->findChild<QQuickItem*>(QStringLiteral("liveOffConfirm")));
    const auto press = [&](QQuickItem* item) {
        click(ui.window(), centre_of(item));
        QTest::qWait(20);
    };

    // On: what is enabled opens.
    press(live);
    CHECK(facade.library_show().destinations()->liveOn());
    CHECK(host.is_open(out));

    // Off while it sends asks first; Cancel leaves it on.
    press(live);
    CHECK(host.live());
    press(confirm_button(confirm, QStringLiteral("Cancel")));
    CHECK_FALSE(confirm->property("open").toBool());
    CHECK(host.is_open(out));

    // Turn off stops it, and it stays enabled.
    press(live);
    press(confirm_button(confirm, QStringLiteral("Turn off")));
    CHECK_FALSE(facade.library_show().destinations()->liveOn());
    CHECK_FALSE(host.is_open(out));
    CHECK(host.registry().find(dest)->enabled);

    // With nothing sending, off does not ask.
    REQUIRE(host.set_destination_enabled(dest, false));
    press(live);
    CHECK(host.live());
    press(live);
    CHECK_FALSE(host.live());
    CHECK_FALSE(confirm->property("open").toBool());
}

TEST_CASE_METHOD(HostedDestinations,
                 "A destination's Ignore Live and a window's Lock aspect ratio are switched on its host",
                 "[ui][destinations][live][window]")
{
    host.replace_destinations(nlohmann::json::array(
        {tab.record("w1", "window", {{"keep_aspect", true}}), tab.record("d1", "display")}));
    tab.select("w1");
    const auto stored = [this] { return *host.registry().find(QStringLiteral("w1")); };
    const auto flip = [&](const char* label) {
        QQuickItem* toggle = tab.control(label, "ToggleSwitch");
        click(ui.window(), centre_of(toggle));
        return toggle->property("checked").toBool();
    };
    CHECK(flip("Ignore Live"));
    CHECK(stored().ignore_live);
    CHECK_FALSE(flip("Ignore Live"));
    CHECK_FALSE(stored().ignore_live);
    CHECK_FALSE(flip("Lock aspect ratio"));
    CHECK_FALSE(stored().keep_aspect);
    CHECK(flip("Lock aspect ratio"));
    CHECK(stored().keep_aspect);

    tab.select("d1");
    CHECK(visible_text_under(tab.panel, QStringLiteral("Ignore Live")) != nullptr);
    // Not a display's to have.
    CHECK(visible_text_under(tab.panel, QStringLiteral("Lock aspect ratio")) == nullptr);
}

namespace {

/// The Format group's rows for the part of the output a destination shows.
struct PartRows {
    DestinationsTab& tab;
    seventhslide::render::OutputWindowHost& host;

    [[nodiscard]] QQuickItem* item(const char* name) const
    {
        laid_out(tab.panel->window());
        return need(tab.panel->findChild<QQuickItem*>(QString::fromLatin1(name)));
    }
    [[nodiscard]] QQuickItem* map() const { return scrolled_to(item("partMap"), 12); }
    /// The number field for ``key`` of the part.
    [[nodiscard]] QQuickItem* field(const char* key) const
    {
        return item(("part-" + std::string(key)).c_str());
    }
    [[nodiscard]] QString shown(const char* key) const { return field(key)->property("text").toString(); }
    /// Type ``text`` into it, and Enter unless ``enter`` is false.
    void type(const char* key, const char* text, bool enter = true) const
    {
        auto* w = tab.panel->window();
        click(w, centre_of(scrolled_to(field(key), 12)));
        QTest::keySequence(w, QKeySequence::SelectAll);
        type_text(w, QString::fromLatin1(text));
        if (enter) {
            QTest::keyClick(w, Qt::Key_Return);
        }
    }
    /// Click the square numbered ``n``.
    void click_square(int n) const
    {
        click(tab.panel->window(), centre_of(need(visible_text_under(map(), QString::number(n)))));
    }
    [[nodiscard]] bool has(const char* label) const
    {
        laid_out(tab.panel->window());
        return visible_text_under(tab.panel, QString::fromUtf8(label)) != nullptr;
    }
    [[nodiscard]] seventhslide::render::OutputPart stored(const char* id) const
    {
        return need(host.registry().find(QString::fromLatin1(id)))->part;
    }
};

}  // namespace

TEST_CASE_METHOD(HostedDestinations, "A destination shows a square of a grid of its own, picked by its number",
                 "[ui][output-edit][destinations]")
{
    auto* w = ui.window();
    activate(w);
    QObject* state = need_qml_object(tab.dialog, "OutputEditState");
    REQUIRE(state->setProperty("canvasW", QStringLiteral("1920")));
    REQUIRE(state->setProperty("canvasH", QStringLiteral("1080")));
    host.replace_destinations(nlohmann::json::array(
        {tab.record("n1", "ndi"), tab.record("n2", "ndi"), tab.record("a1", "audio")}));
    tab.select("n1");
    const PartRows part{tab, host};
    const auto grid = [&] { return part.stored("n1").grid; };

    // All of the output, with nothing more to set.
    CHECK_FALSE(part.has("Grid"));
    CHECK_FALSE(part.item("partMap")->isVisible());

    // A grid's rows and its map, all of the map in view.
    tab.pick("Shows", "Part of a grid");
    laid_out(w);
    CHECK(part.stored("n1").view().region == seventhslide::render::CanvasRegion{.right = 0.5, .bottom = 0.5});
    auto* map = part.item("partMap");
    CHECK(seventhslide::test::in_view(map, map->mapToScene(QPointF(4, 4)).toPoint()));
    CHECK(seventhslide::test::in_view(map, map->mapToScene(QPointF(4, map->height() - 1)).toPoint()));
    part.type("columns", "5");
    part.type("rows", "5");
    part.click_square(14);
    CHECK(grid().column == 3);
    CHECK(grid().row == 2);
    CHECK(tab.full_size("n1") == QStringLiteral("384 × 216"));
    CHECK_FALSE(map->hasActiveFocus());
    // The other's is as it was.
    CHECK(part.stored("n2") == seventhslide::render::OutputPart{});

    // A number typed is taken by a click on the map. One that makes another
    // grid takes the click with it: the square pressed is not there now.
    part.type("columns", "4", false);
    part.click_square(1);
    CHECK(grid().columns == 4);
    CHECK(grid().column == 3);
    CHECK(grid().row == 2);
    part.type("overlapX", "96", false);
    part.click_square(6);
    CHECK(grid().overlap_x == 0.05);
    CHECK(grid().column == 1);
    CHECK(grid().row == 1);
    CHECK(part.shown("overlapX") == QStringLiteral("96 px"));

    // Overlapping, they fade over it unless told not to.
    CHECK(part.stored("n1").view().blend.left == 0.05);
    click(w, centre_of(tab.control("Soft edges", "ToggleSwitch")));
    CHECK(part.stored("n1").view().blend.none());
    // No wider than a square has room for; a grid one across has none.
    part.type("overlapX", "5000");
    CHECK(part.shown("overlapX") == QStringLiteral("384 px"));
    part.type("rows", "1");
    CHECK(part.field("overlapX")->isVisible());
    CHECK_FALSE(part.field("overlapY")->isVisible());
    part.type("columns", "1");
    CHECK_FALSE(part.has("Overlap"));
    CHECK_FALSE(part.has("Soft edges"));

    // The largest grid is still numbered, and one larger is not to be had.
    part.type("columns", "40");
    part.type("rows", "16");
    CHECK(grid().columns == 16);
    part.click_square(256);
    CHECK(grid().column == 15);
    CHECK(grid().row == 15);

    // Put by and back, it is as it was.
    tab.pick("Shows", "All of the output");
    CHECK(part.stored("n1").view().whole());
    CHECK_FALSE(part.has("Grid"));
    tab.pick("Shows", "Part of a grid");
    CHECK(grid().column == 15);
    CHECK(grid().columns == 16);

    // A sound device shows nothing, and sound alone has nothing to show.
    tab.select("a1");
    CHECK_FALSE(part.has("Shows"));
    tab.select("n1");
    CHECK(part.has("Shows"));
    tab.pick("Size", "Audio only");
    CHECK_FALSE(part.has("Shows"));
}

TEST_CASE_METHOD(HostedDestinations, "The map's square is moved with the arrow keys",
                 "[ui][output-edit][destinations][keyboard]")
{
    auto* w = ui.window();
    activate(w);
    host.replace_destinations(nlohmann::json::array(
        {tab.record("d1", "display", {{"shows", "grid"}}), tab.record("d2", "display")}));
    tab.select("d1");
    const PartRows part{tab, host};
    const auto at = [&] {
        const auto grid = part.stored("d1").grid;
        return QPoint(grid.column, grid.row);
    };
    // Tab from the field before it.
    click(w, centre_of(scrolled_to(part.field("overlapY"), 12)));
    QTest::keyClick(w, Qt::Key_Tab);
    REQUIRE(part.item("partMap")->hasActiveFocus());
    QTest::keyClick(w, Qt::Key_Right);
    CHECK(at() == QPoint(1, 0));
    QTest::keyClick(w, Qt::Key_Right);  // already at the edge
    QTest::keyClick(w, Qt::Key_Down);
    CHECK(at() == QPoint(1, 1));
    QTest::keyClick(w, Qt::Key_Left);
    QTest::keyClick(w, Qt::Key_Up);
    CHECK(at() == QPoint(0, 0));
    CHECK(part.item("partMap")->hasActiveFocus());

    // Hidden, for a destination that shows all of its output, it moves nothing.
    const auto whole = part.stored("d2");
    click(w, centre_of(need(visible_text_under(tab.panel, QStringLiteral("d2")))));
    REQUIRE_FALSE(part.has("Grid"));
    QTest::keyClick(w, Qt::Key_Right);
    CHECK(part.stored("d2") == whole);
}

TEST_CASE_METHOD(HostedDestinations, "A destination shows a part placed by hand, in the output's pixels",
                 "[ui][output-edit][destinations]")
{
    activate(ui.window());
    QObject* state = need_qml_object(tab.dialog, "OutputEditState");
    REQUIRE(state->setProperty("canvasW", QStringLiteral("2000")));
    REQUIRE(state->setProperty("canvasH", QStringLiteral("1000")));
    host.replace_destinations(nlohmann::json::array({tab.record("d1", "display")}));
    tab.select("d1");
    const PartRows part{tab, host};
    using seventhslide::render::CanvasRegion;
    const auto region = [&] { return part.stored("d1").view().region; };

    tab.pick("Shows", "Custom part");
    CHECK(part.shown("width") == QStringLiteral("2000 px"));
    CHECK(part.field("x")->property("accessibleName").toString() == QStringLiteral("Starts at across"));
    // One as wide as the output, moved, is cut at its edge.
    part.type("x", "800");
    CHECK(part.shown("width") == QStringLiteral("1200 px"));
    part.type("width", "500");
    part.type("x", "1000");
    CHECK(region() == CanvasRegion{.left = 0.5, .right = 0.75});
    part.type("softTop", "100");
    CHECK(part.stored("d1").view().blend.top == 0.1);
    // Past the edge, it stops there.
    part.type("x", "1900");
    CHECK(part.shown("x") == QStringLiteral("1500 px"));
    // All of the output by hand is still by hand.
    part.type("width", "2000");
    CHECK(part.has("Starts at"));
    CHECK(tab.control("Shows", "OptionField")->property("text").toString() == QStringLiteral("Custom part"));

    // While the output has no size, in percent of it.
    REQUIRE(state->setProperty("canvasW", QString()));
    CHECK(part.shown("softTop") == QStringLiteral("10 %"));
    part.type("height", "33.5");
    CHECK(region() == CanvasRegion{.bottom = 0.335});
}

// A display is drawn at its monitor's pixels.
TEST_CASE_METHOD(HostedDestinations, "A display's sizes are its output's, whatever part it shows",
                 "[ui][output-edit][destinations]")
{
    QObject* state = need_qml_object(tab.dialog, "OutputEditState");
    REQUIRE(state->setProperty("canvasW", QStringLiteral("3840")));
    REQUIRE(state->setProperty("canvasH", QStringLiteral("1080")));
    host.replace_destinations(nlohmann::json::array(
        {tab.record("d1", "display", {{"shows", "grid"}, {"grid", {{"columns", 2}, {"rows", 1}}}})}));
    tab.select("d1");
    CHECK(tab.full_size("d1") == QStringLiteral("3840 × 1080"));
    tab.pick("Rotation", "90° clockwise");
    CHECK(tab.full_size("d1") == QStringLiteral("1080 × 3840"));
}

TEST_CASE_METHOD(HostedDestinations,
                 "The New menu says why an installed Desktop Video cannot be used",
                 "[ui][output-edit][destinations]")
{
    if (call(tab.dests, "destTypeAvailable", QStringLiteral("bmd")).toBool()) {
        SKIP("this machine has a usable Desktop Video");
    }
    const auto reason = [&] { return call(tab.panel, "unavailableReason", QStringLiteral("bmd")).toString(); };

    REQUIRE(tab.dests->setProperty(
        "bmdRuntime", QVariantMap{{QStringLiteral("installed"), false},
                                  {QStringLiteral("message"), QStringLiteral("Blackmagic driver not found.")}}));
    CHECK(reason() == QStringLiteral("Install Blackmagic Desktop Video to use a DeckLink card."));

    const QString too_old = QStringLiteral("Desktop Video 15.3.1 is installed, but SeventhSlide needs "
                                           "version 16.0 or later.");
    REQUIRE(tab.dests->setProperty("bmdRuntime",
                                   QVariantMap{{QStringLiteral("installed"), true},
                                               {QStringLiteral("message"), too_old}}));
    CHECK(reason() == too_old);

    // In the menu the reason is the row's tip, though the row is off.
    QObject* button = need(tab.panel->findChild<QObject*>(QStringLiteral("destinationsNewButton")));
    REQUIRE(QMetaObject::invokeMethod(button, "clicked"));
    laid_out(ui.window());
    // Opening it reads the drivers again, so the reason is what it is now.
    const QString why = reason();
    QQuickItem* row =
        enclosing(visible_text_under(ui.window()->contentItem(), QStringLiteral("Blackmagic")), "MenuItemRow");
    CHECK_FALSE(row->isEnabled());
    CHECK(visible_text_under(ui.window()->contentItem(), why) == nullptr);
    QTest::mouseMove(ui.window(), centre_of(row));
    CHECK(QTest::qWaitFor(
        [&] { return visible_text_under(ui.window()->contentItem(), why) != nullptr; }, 5000));
}
