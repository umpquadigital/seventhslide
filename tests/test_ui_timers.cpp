// The Timers panel, and Settings' and Service Settings' Timers pages, driven
// as the operator drives them.

#include <catch2/catch_test_macros.hpp>

#include "dock_layout.hpp"
#include "library_controller.hpp"
#include "operator_ui.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "timers_controller.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/freeform/doc_edit.hpp>

#include <QQuickItem>
#include <QQuickWindow>
#include <QString>
#include <QTest>
#include <QVariant>

#include <string>
#include <vector>

using seventhslide::app::SessionFacade;
using seventhslide::test::OperatorUi;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::visible_text_under;

namespace {

using seventhslide::test::wait_until;

/// The first item on screen under ``root`` called ``name``.
QQuickItem* named(QQuickItem* root, const char* name)
{
    for (QQuickItem* item : root->childItems()) {
        if (!item->isVisible()) {
            continue;
        }
        if (item->objectName() == QLatin1StringView(name)) {
            return item;
        }
        if (QQuickItem* found = named(item, name)) {
            return found;
        }
    }
    return nullptr;
}

void press(const OperatorUi& ui, const char* name)
{
    QQuickItem* item = named(ui.window()->contentItem(), name);
    INFO("button " << name);
    REQUIRE(item != nullptr);
    click(ui.window(), centre_of(item));
}

/// Type ``text`` where the keys are.
void keys(const OperatorUi& ui, const char* text)
{
    for (const char* c = text; *c != '\0'; ++c) {
        QTest::keyClick(ui.window(), *c);
    }
}

/// Type ``text`` over what the field ``name`` holds, and stay in it.
void start_typing(const OperatorUi& ui, const char* name, const char* text)
{
    QQuickItem* field = named(ui.window()->contentItem(), name);
    INFO("field " << name);
    REQUIRE(field != nullptr);
    REQUIRE(QMetaObject::invokeMethod(field, "focusInput"));
    REQUIRE(QMetaObject::invokeMethod(field, "selectAll"));
    keys(ui, text);
}

/// ``start_typing``, then Enter.
void type(const OperatorUi& ui, const char* name, const char* text)
{
    start_typing(ui, name, text);
    QTest::keyClick(ui.window(), Qt::Key_Return);
}

/// Click the button on screen labeled ``label``.
void press_label(const OperatorUi& ui, const char* label)
{
    QQuickItem* words = visible_text_under(ui.window()->contentItem(), QString::fromUtf8(label));
    INFO("button " << label);
    REQUIRE(words != nullptr);
    click(ui.window(), centre_of(words));
}

/// Open the name of the timer in row ``row``, and type ``text`` over it.
void start_renaming(const OperatorUi& ui, int row, const char* text)
{
    const auto rows = seventhslide::test::visible_qml_items_of(ui.window()->contentItem(), "TableRow");
    REQUIRE(row < static_cast<int>(rows.size()));
    QQuickItem* name = named(rows[static_cast<std::size_t>(row)], "timerName");
    REQUIRE(name != nullptr);
    QTest::mouseDClick(ui.window(), Qt::LeftButton, {}, centre_of(name));
    REQUIRE(name->property("open").toBool());
    keys(ui, text);
}

bool shows(const OperatorUi& ui, const char* text)
{
    return visible_text_under(ui.window()->contentItem(), QString::fromUtf8(text)) != nullptr;
}

/// Add a slide to the library whose clock follows a service's timer called
/// ``name``.
void add_clock_following(SessionFacade& facade, const char* name)
{
    auto slide = seventhslide::freeform::make_document(name, {"out-main"});
    seventhslide::freeform::Object clock;
    clock.type = seventhslide::freeform::ObjectType::Clock;
    clock.clock_mode = seventhslide::canvas::ClockMode::Timer;
    clock.clock_timer = {.follows = seventhslide::canvas::ClockFollows::Service, .name = name};
    slide.decks[0].slides[0].objects.push_back(clock);
    seventhslide::model::FreeformItem item;
    item.name = name;
    item.document = slide.to_json();
    (void)facade.freeform_repo()->create_item(item);
}

}  // namespace

TEST_CASE("The Timers panel is hidden until asked for, and works the timer picked", "[ui][timers]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    OperatorUi ui(facade);
    auto& timers = *facade.timers();
    const auto picked = [&] {
        return timers.globalList()->picked().value(QStringLiteral("name")).toString().toStdString();
    };
    ui.dock_layout()->reset();
    timers.setShownTab(QStringLiteral("service"));
    CHECK(named(ui.window()->contentItem(), "timerStart") == nullptr);
    CHECK_FALSE(timers.listed());

    // In the Audio Mixer's place, so there is room for its list.
    ui.dock_layout()->setShown(QStringLiteral("mixer"), false);
    ui.dock_layout()->setShown(QStringLiteral("timers"), true);
    REQUIRE(wait_until([&] { return timers.listed(); }));
    // It opens on the service's, and none is open.
    CHECK(shows(ui, "No service open"));
    CHECK_FALSE(named(ui.window()->contentItem(), "timerSettings")->isEnabled());
    QQuickItem* tab = visible_text_under(named(ui.window()->contentItem(), "timerTabs"), QStringLiteral("Global"));
    REQUIRE(tab != nullptr);
    click(ui.window(), centre_of(tab));
    CHECK(timers.shownTab() == QStringLiteral("global"));
    CHECK(shows(ui, "No timers yet"));
    CHECK_FALSE(named(ui.window()->contentItem(), "timerStart")->isEnabled());

    for (const char* name : {"Doors", "Break"}) {
        auto fields = timers.newFields();
        fields[QStringLiteral("name")] = QString::fromUtf8(name);
        REQUIRE(timers.keepTimer(fields).isEmpty());
    }
    REQUIRE(wait_until([&] { return shows(ui, "Break"); }));
    CHECK(picked() == "Doors");
    press(ui, "timerStart");
    CHECK(timers.globalList()->rows().front().running);
    press(ui, "timerStart");
    CHECK_FALSE(timers.globalList()->rows().front().running);
    press(ui, "timerReset");
    CHECK_FALSE(timers.globalList()->rows().front().started);

    // Another is worked once it is picked, or by a double click on its row.
    const auto rows = seventhslide::test::visible_qml_items_of(ui.window()->contentItem(), "TableRow");
    REQUIRE(rows.size() == 2);
    click(ui.window(), centre_of(rows[1]));
    CHECK(picked() == "Break");
    QTest::mouseDClick(ui.window(), Qt::LeftButton, {}, centre_of(rows[0]));
    CHECK(picked() == "Doors");
    CHECK(timers.globalList()->rows().front().running);

    // The gear opens where the global ones are set.
    press(ui, "timerSettings");
    CHECK(wait_until([&] { return named(ui.window()->contentItem(), "timerNew") != nullptr; }));
    REQUIRE(QMetaObject::invokeMethod(ui.find_component("AppSettingsDialog"), "close"));

    // Folded away, its times need not run.
    ui.dock_layout()->setCollapsed(QStringLiteral("timers"), true);
    CHECK(wait_until([&] { return !timers.listed(); }));
    ui.dock_layout()->reset();
    timers.setShownTab(QStringLiteral("service"));

    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings' Timers page keeps each change to a global timer as it is made", "[ui][timers][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    OperatorUi ui(facade);
    auto& timers = *facade.timers();
    const auto field = [&](int row, const char* key) {
        return timers.globalFields().at(row).toMap().value(QLatin1StringView(key)).toString().toStdString();
    };
    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(settings != nullptr);
    REQUIRE(QMetaObject::invokeMethod(settings, "openPage", Q_ARG(QVariant, QStringLiteral("timers"))));
    REQUIRE(wait_until([&] { return named(ui.window()->contentItem(), "timerNew") != nullptr; }));

    // New, with its name open to type over.
    press(ui, "timerNew");
    REQUIRE(timers.globalFields().size() == 1);
    keys(ui, "Doors");
    QTest::keyClick(ui.window(), Qt::Key_Return);
    CHECK(field(0, "name") == "Doors");
    type(ui, "timerLength", "10:30");
    CHECK(field(0, "lengthS") == "630");
    type(ui, "timerLength", "soon");
    CHECK(field(0, "lengthS") == "630");
    CHECK_FALSE(settings->property("errorText").toString().isEmpty());

    // A second one may not be called what the first is.
    press(ui, "timerNew");
    keys(ui, "doors");
    QTest::keyClick(ui.window(), Qt::Key_Return);
    CHECK(field(1, "name") == "Timer");
    CHECK_FALSE(settings->property("errorText").toString().isEmpty());
    press(ui, "timerMoveUp");
    CHECK(field(0, "name") == "Timer");

    // A time being typed is its own timer's, whichever button is pressed next.
    start_typing(ui, "timerLength", "7:00");
    press(ui, "timerMoveDown");
    CHECK(field(0, "name") == "Doors");
    CHECK(field(0, "lengthS") == "630");
    CHECK(field(1, "lengthS") == "420");
    press(ui, "timerMoveUp");

    // Deleting one here has no Cancel after it, so it asks.
    press(ui, "timerDelete");
    CHECK(timers.globalFields().size() == 2);
    QObject* ask = ui.window()->findChild<QObject*>(QStringLiteral("timerConfirm"));
    REQUIRE(ask != nullptr);
    REQUIRE(ask->property("open").toBool());
    REQUIRE(QMetaObject::invokeMethod(ask, "submit"));
    REQUIRE(timers.globalFields().size() == 1);
    CHECK(field(0, "name") == "Doors");
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Service Settings' Timers are kept on Save, and dropped on Cancel", "[ui][timers][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const qint64 service = facade.library()->createService(QStringLiteral("Sabbath"));
    REQUIRE(service > 0);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    const auto kept = [&](const char* key) {
        std::vector<std::string> out;
        for (const auto& fields : facade.timers()->fieldsOfService(service)) {
            out.push_back(fields.toMap().value(QLatin1StringView(key)).toString().toStdString());
        }
        return out;
    };
    using Values = std::vector<std::string>;
    const auto open = [&] {
        REQUIRE(QMetaObject::invokeMethod(settings, "openDialog", Q_ARG(QVariant, QStringLiteral("timers"))));
        REQUIRE(wait_until([&] { return named(ui.window()->contentItem(), "timerNew") != nullptr; }));
    };
    const auto add = [&](const char* name) {
        press(ui, "timerNew");
        keys(ui, name);
        QTest::keyClick(ui.window(), Qt::Key_Return);
        REQUIRE(wait_until([&] { return shows(ui, name); }));
    };
    open();
    add("Sermon");
    REQUIRE(QMetaObject::invokeMethod(settings, "close"));
    CHECK(kept("name").empty());

    open();
    add("Sermon");
    add("Prayer");
    press(ui, "timerMoveUp");
    // Saved with a time still being typed.
    start_typing(ui, "timerLength", "nonsense");
    press_label(ui, "Save");
    CHECK(settings->property("open").toBool());
    CHECK_FALSE(settings->property("errorText").toString().isEmpty());
    start_typing(ui, "timerLength", "12");
    press_label(ui, "Save");
    CHECK_FALSE(settings->property("open").toBool());
    CHECK(kept("name") == Values{"Prayer", "Sermon"});
    CHECK(kept("lengthS") == Values{"720", "300"});

    open();
    press(ui, "timerDelete");  // the first, asked about by no clock
    press_label(ui, "Save");
    CHECK(kept("name") == Values{"Sermon"});

    // Renamed from what a clock looks for, it asks, before it is saved too.
    add_clock_following(facade, "Sermon");
    const auto asked = [&] {
        for (QObject* one : ui.window()->findChildren<QObject*>(QStringLiteral("timerConfirm"))) {
            if (one->property("open").toBool()) {
                return one;
            }
        }
        return static_cast<QObject*>(nullptr);
    };
    open();
    start_renaming(ui, 0, "Message");
    press_label(ui, "Save");
    REQUIRE(asked() != nullptr);
    CHECK(settings->property("open").toBool());
    REQUIRE(QMetaObject::invokeMethod(asked(), "submit"));
    press_label(ui, "Save");
    CHECK_FALSE(settings->property("open").toBool());
    CHECK(kept("name") == Values{"Message"});

    // Canceled with a name open, it is dropped, and nothing is asked.
    add_clock_following(facade, "Message");
    open();
    start_renaming(ui, 0, "Homily");
    press_label(ui, "Cancel");
    CHECK_FALSE(settings->property("open").toBool());
    CHECK(asked() == nullptr);
    CHECK(kept("name") == Values{"Message"});
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}
