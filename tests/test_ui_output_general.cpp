// The output editor's General tab: the canvas picked by name from its menu,
// or typed as a custom size.

#include <catch2/catch_test_macros.hpp>

#include "facade_helpers.hpp"
#include "operator_ui.hpp"
#include "facade_all.hpp"
#include "test_temp_dir.hpp"
#include "ui_test_helpers.hpp"

#include <QKeySequence>
#include <QList>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QVariant>

#include <string>
#include <utility>
#include <vector>

using seventhslide::test::DiskFacade;
using seventhslide::test::LibrariesFacade;
using seventhslide::test::OperatorUi;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::control_on_row;
using seventhslide::test::is_qml_type;
using seventhslide::test::laid_out;
using seventhslide::test::need_qml_object;
using seventhslide::test::new_stack;
using seventhslide::test::qml_object;
using seventhslide::test::scrolled_to;
using seventhslide::test::type_text;
using seventhslide::test::visible_button_under;
using seventhslide::test::visible_qml_items_of;
using seventhslide::test::visible_text_under;
using seventhslide::test::works_its_menu;

namespace {

/// Why a canvas larger than an output can have is refused.
const QString k_too_large = QStringLiteral("The canvas can be up to 7680 × 4320");

/// The output editor on its General tab.
struct GeneralTab {
    OperatorUi& ui;
    QObject* dialog = nullptr;
    QObject* state = nullptr;
    QQuickItem* panel = nullptr;
    /// The window's frame: its pages, its error and its Save.
    QObject* shell = nullptr;

    explicit GeneralTab(OperatorUi& operator_ui)
        : ui(operator_ui)
    {
        dialog = ui.find_component("OutputEditDialog");
        state = need_qml_object(dialog, "OutputEditState");
        panel = qobject_cast<QQuickItem*>(qml_object(dialog, "OutputGeneralPanel"));
        REQUIRE(panel != nullptr);
        open();
        shell = need_qml_object(dialog, "WindowShell");
    }

    void open() const
    {
        ui.open_output(QStringLiteral("Main"), QStringLiteral("general"));
        QTest::qWait(20);
    }

    /// The control on the form row labelled ``label``, of QML type ``type``.
    [[nodiscard]] QQuickItem* on_row(const char* label, const char* type) const
    {
        return control_on_row(panel, label, type);
    }
    [[nodiscard]] QQuickItem* canvas_field() const { return on_row("Canvas", "DropdownField"); }
    /// The Size row's two fields.
    [[nodiscard]] QList<QQuickItem*> size_fields() const
    {
        const auto fields =
            visible_qml_items_of(on_row("Size", "DialogField")->parentItem(), "DialogField");
        REQUIRE(fields.size() == 2);
        return fields;
    }
    /// What the Size row's fields show, as "WxH".
    [[nodiscard]] QString fields_show() const
    {
        const auto fields = size_fields();
        return fields.at(0)->property("text").toString() + QLatin1Char('x')
             + fields.at(1)->property("text").toString();
    }
    [[nodiscard]] QString field(const char* name) const
    {
        return canvas_field()->property(name).toString();
    }
    [[nodiscard]] QString canvas() const
    {
        return state->property("canvasW").toString() + QLatin1Char('x')
             + state->property("canvasH").toString();
    }

    void open_canvas_menu() const
    {
        click(ui.window(), centre_of(canvas_field()));
        REQUIRE(canvas_field()->property("open").toBool());
    }
    /// The open Canvas menu's rows: each its name, then its shape if it has
    /// one; the one checked has a * before it.
    [[nodiscard]] std::vector<std::pair<std::string, QQuickItem*>> canvas_rows() const
    {
        std::vector<std::pair<std::string, QQuickItem*>> rows;
        for (QQuickItem* row : visible_qml_items_of(ui.window()->contentItem(), "MenuItemRow")) {
            const QString shape = row->property("shortcut").toString();
            rows.emplace_back(((row->property("checked").toBool() ? QStringLiteral("*") : QString())
                               + row->property("label").toString()
                               + (shape.isEmpty() ? QString() : QLatin1Char(' ') + shape))
                                  .toStdString(),
                              row);
        }
        return rows;
    }
    /// The Canvas menu's rows, as it opens on the canvas there is.
    [[nodiscard]] std::vector<std::string> canvas_offers() const
    {
        open_canvas_menu();
        std::vector<std::string> offers;
        for (const auto& row : canvas_rows()) {
            offers.push_back(row.first);
        }
        QTest::keyClick(ui.window(), Qt::Key_Escape);
        CHECK_FALSE(canvas_field()->property("open").toBool());
        return offers;
    }

    /// Open the Canvas menu and pick ``name`` ("1080p Vertical").
    void pick(const std::string& name) const
    {
        open_canvas_menu();
        QQuickItem* item = nullptr;
        for (const auto& [said, row] : canvas_rows()) {
            if (said == name) {
                item = row;
            }
        }
        INFO(name);
        REQUIRE(item != nullptr);
        click(ui.window(), centre_of(item));
        CHECK_FALSE(canvas_field()->property("open").toBool());
    }

    /// Scroll the row labelled ``label`` into view and click its ToggleSwitch.
    void click_toggle(const char* label) const
    {
        click(ui.window(), centre_of(scrolled_to(on_row(label, "ToggleSwitch"), 12)));
    }

    /// Replace what the field at ``index`` on the Size row holds with ``text``,
    /// typed.
    void type_size(int index, const QString& text) const
    {
        type_in(size_fields().at(index), text);
    }

    void type_in(QQuickItem* field, const QString& text) const
    {
        REQUIRE(QMetaObject::invokeMethod(field, "focusInput"));
        QTest::keyClick(ui.window(), Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(ui.window(), Qt::Key_Backspace);
        type_text(ui.window(), text);
        QTest::qWait(10);
    }
};

}  // namespace

TEST_CASE("An output's General tab chooses whether Blank hides background themes",
          "[ui][output-edit][general]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    OperatorUi ui(facade);
    GeneralTab tab(ui);
    const auto kept = [&facade] {
        return facade.library_show().session().outputs().front().blank_backgrounds;
    };
    const auto shown = [&tab] {
        return tab.on_row("Blank hides background themes", "ToggleSwitch")->property("checked").toBool();
    };

    REQUIRE_FALSE(shown());
    tab.click_toggle("Blank hides background themes");
    CHECK(shown());
    CHECK_FALSE(kept());
    REQUIRE(QMetaObject::invokeMethod(tab.state, "saveGeneral"));
    CHECK(kept());
    tab.open();
    CHECK(shown());

    ui.check_no_warnings();
}

TEST_CASE("An output's General tab switches each content type on and off",
          "[ui][output-edit][general]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    OperatorUi ui(facade);
    GeneralTab tab(ui);
    const auto disabled = [&facade]() {
        return facade.library_show().session().outputs().front().disabled_content_types;
    };

    // Everything is on to begin with, and nothing is kept until Save.
    QQuickItem* videos = tab.on_row("Videos", "ToggleSwitch");
    CHECK(videos->property("checked").toBool());
    CHECK(tab.on_row("Songs", "ToggleSwitch")->property("checked").toBool());
    tab.click_toggle("Videos");
    CHECK_FALSE(videos->property("checked").toBool());
    CHECK(tab.on_row("Images", "ToggleSwitch")->property("checked").toBool());
    CHECK(disabled().empty());

    // Saved, the output has it, and it opens again as it was left.
    REQUIRE(QMetaObject::invokeMethod(tab.state, "saveGeneral"));
    CHECK_FALSE(tab.state->property("open").toBool());
    CHECK(disabled() == std::vector<std::string>{"video"});
    tab.open();
    videos = tab.on_row("Videos", "ToggleSwitch");
    CHECK_FALSE(videos->property("checked").toBool());

    // Switched back on, nothing is left out.
    tab.click_toggle("Videos");
    CHECK(videos->property("checked").toBool());
    REQUIRE(QMetaObject::invokeMethod(tab.state, "saveGeneral"));
    CHECK(disabled().empty());

    ui.check_no_warnings();
}

TEST_CASE("An output's General tab changes the stacks and content types the output was saved with",
          "[ui][output-edit][general]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    const auto main_stack =
        facade.library_show().stacks()->stacks().front().toMap().value(QStringLiteral("id")).toString();
    const auto lobby = new_stack(facade, "Lobby", "info");
    const auto titles = new_stack(facade, "Titles", "titles");
    REQUIRE_FALSE(facade.library_show().outputSettings()
                      ->updateOutputSettings(
                          QStringLiteral("Main"),
                          {{QStringLiteral("enabledStackIds"), QStringList{main_stack, lobby}},
                           {QStringLiteral("disabledContentTypes"), QStringList{QStringLiteral("video")}}})
                      .contains(QStringLiteral("error")));
    OperatorUi ui(facade);
    const GeneralTab tab(ui);
    const auto on = [&tab](const char* label) {
        return tab.on_row(label, "ToggleSwitch")->property("checked").toBool();
    };
    CHECK(on("Lobby"));
    CHECK_FALSE(on("Titles"));
    CHECK_FALSE(on("Videos"));

    // One left out beside it, then the first shown again.
    tab.click_toggle("Images");
    CHECK_FALSE(on("Images"));
    CHECK_FALSE(on("Videos"));
    tab.click_toggle("Videos");
    CHECK(on("Videos"));
    tab.click_toggle("Main");
    tab.click_toggle("Titles");
    CHECK_FALSE(on("Main"));
    CHECK(on("Lobby"));
    CHECK(on("Titles"));

    REQUIRE(QMetaObject::invokeMethod(tab.state, "saveGeneral"));
    const auto& output = facade.library_show().session().outputs().front();
    CHECK(output.disabled_content_types == std::vector<std::string>{"image"});
    CHECK(output.enabled_stack_ids == std::vector<std::string>{lobby.toStdString(), titles.toStdString()});

    ui.check_no_warnings();
}

TEST_CASE("An output's General tab has its short switches two across, its stacks in one list",
          "[ui][output-edit][general]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    OperatorUi ui(facade);
    const GeneralTab tab(ui);

    // The box the row labelled ``label`` is in, in the window.
    const auto box = [&tab](const char* label) {
        const QQuickItem* list = tab.on_row(label, "ToggleSwitch");
        while (list != nullptr && !is_qml_type(list, "GroupList")) {
            list = list->parentItem();
        }
        REQUIRE(list != nullptr);
        return list->mapRectToScene(list->boundingRect());
    };
    const auto side_by_side = [&box](const char* left, const char* right) {
        CHECK(box(right).left() - box(left).right() == 14);
        CHECK(box(right).top() == box(left).top());
    };
    side_by_side("Songs", "Bibles");
    CHECK(box("Browser") == box("Songs"));
    CHECK(box("Live") == box("Bibles"));
    side_by_side("Ignore global Blank", "Ignore global Freeze");
    CHECK(box("Blank hides background themes").top() - box("Ignore global Blank").bottom() == 14);

    // Together they are as wide as a list of full rows.
    const QRectF full = box("Fades apply to play/pause");
    CHECK(box("Songs").left() == full.left());
    CHECK(box("Bibles").right() == full.right());

    // The stacks are one list of full rows.
    auto* stacks = facade.library_show().stacks();
    REQUIRE(stacks->addStack(QStringLiteral("Titles"), QStringLiteral("titles")).isEmpty());
    laid_out(ui.window());
    CHECK(box("Titles") == box("Main"));
    CHECK(box("Main").left() == full.left());
    CHECK(box("Main").width() == full.width());

    ui.check_no_warnings();
}

TEST_CASE("An output's General tab sets how audio fades on it", "[ui][output-edit][general][audio]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    OperatorUi ui(facade);
    GeneralTab tab(ui);
    const auto fades = [&facade]() { return facade.library_show().session().outputs().front().audio_fades; };

    // All cuts to begin with, in seconds.
    CHECK(tab.on_row("Fade in", "NumberField")->property("text").toString() == QStringLiteral("0 s"));
    tab.type_in(tab.on_row("Fade out", "NumberField"), "1.2");
    tab.type_in(tab.on_row("Overlap", "NumberField"), "0.5");
    // An output sets every fade: emptied, one keeps the length it had.
    tab.type_in(tab.on_row("Fade in", "NumberField"), "0.4");
    tab.type_in(tab.on_row("Fade in", "NumberField"), "");
    CHECK_FALSE(tab.on_row("Fades apply to play/pause", "ToggleSwitch")->property("checked").toBool());
    tab.click_toggle("Fades apply to play/pause");
    CHECK(fades() == seventhslide::model::AudioFades{});

    // Saved, the output has them, and they open again as they were left.
    REQUIRE(QMetaObject::invokeMethod(tab.state, "saveGeneral"));
    CHECK(fades() == seventhslide::model::AudioFades{400, 1200, 500, true});
    tab.open();
    CHECK(tab.on_row("Fade out", "NumberField")->property("text").toString()
          == QStringLiteral("1.2 s"));
    CHECK(tab.on_row("Overlap", "NumberField")->property("text").toString()
          == QStringLiteral("0.5 s"));
    CHECK(tab.on_row("Fades apply to play/pause", "ToggleSwitch")->property("checked").toBool());

    ui.check_no_warnings();
}

TEST_CASE("An output's canvas is picked by name, or typed as a custom size",
          "[ui][output-edit][general]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    OperatorUi ui(facade);
    GeneralTab tab(ui);

    // A new output's canvas has a name, and its size is in the fields under it.
    CHECK(tab.field("text") == QStringLiteral("1080p 16:9"));
    CHECK(tab.field("detail").isEmpty());
    CHECK(tab.fields_show() == QStringLiteral("1920x1080"));

    // Its menu is short: the common sizes, each with its shape, and Custom….
    CHECK(tab.canvas_offers()
          == std::vector<std::string>{"4K 16:9", "*1080p 16:9", "720p 16:9", "WUXGA 16:10", "XGA 4:3",
                                      "1080p Vertical", "Custom…"});

    // Picked from it by name; the menu says names, the fields the size.
    CHECK(visible_text_under(ui.window()->contentItem(), QStringLiteral("1920 × 1080"))
          == nullptr);
    tab.pick("1080p Vertical");
    CHECK(tab.canvas() == QStringLiteral("1080x1920"));
    CHECK(tab.field("text") == QStringLiteral("1080p Vertical"));
    CHECK(tab.fields_show() == QStringLiteral("1080x1920"));

    // Custom… puts the keyboard in the width, the size kept until it is typed.
    tab.pick("Custom…");
    CHECK(tab.canvas() == QStringLiteral("1080x1920"));
    QQuickItem* typing = ui.window()->activeFocusItem();
    REQUIRE(typing != nullptr);
    CHECK(typing->inherits("QQuickTextInput"));
    CHECK(typing->property("text").toString() == QStringLiteral("1080"));

    // A size no preset has is Custom, its shape said beside it.
    tab.type_size(0, "2560");
    tab.type_size(1, "1080");
    CHECK(tab.canvas() == QStringLiteral("2560x1080"));
    CHECK(tab.field("text") == QStringLiteral("Custom"));
    CHECK(tab.field("detail") == QStringLiteral("2.37:1"));
    CHECK(tab.canvas_offers().back() == "*Custom…");

    // One with a name that the menu does not usually offer is offered while
    // it is the canvas's.
    REQUIRE(tab.state->setProperty("canvasH", QStringLiteral("1440")));
    CHECK(tab.field("text") == QStringLiteral("1440p 16:9"));
    CHECK(tab.canvas_offers().at(1) == "*1440p 16:9");
    REQUIRE(tab.state->setProperty("canvasH", QStringLiteral("1080")));

    // Its button turns it on its side.
    QQuickItem* swap = visible_button_under(tab.panel, QStringLiteral("canvasSwapSides"));
    REQUIRE(swap != nullptr);
    click(ui.window(), centre_of(swap));
    CHECK(tab.canvas() == QStringLiteral("1080x2560"));
    CHECK(tab.fields_show() == QStringLiteral("1080x2560"));
    CHECK(tab.field("detail") == QStringLiteral("0.42:1"));

    // Typed to a preset's size, it is named again.
    tab.type_size(1, "1920");
    CHECK(tab.field("text") == QStringLiteral("1080p Vertical"));
    CHECK(tab.field("detail").isEmpty());

    // A size an output cannot have says why under the fields, and Save says
    // the same and keeps the window open.
    tab.type_size(0, "9000");
    CHECK(visible_text_under(tab.panel, k_too_large) != nullptr);
    REQUIRE(QMetaObject::invokeMethod(tab.state, "saveGeneral"));
    CHECK(tab.state->property("errorText").toString() == k_too_large);
    CHECK(tab.state->property("open").toBool());
    tab.type_size(0, "");
    CHECK(visible_text_under(tab.panel, QStringLiteral("The canvas needs a width and a height"))
          != nullptr);

    // Saved, the output has it, and opens again as Custom.
    tab.type_size(0, "1366");
    tab.type_size(1, "768");
    CHECK(visible_text_under(tab.panel, k_too_large) == nullptr);
    REQUIRE(QMetaObject::invokeMethod(tab.state, "saveGeneral"));
    CHECK_FALSE(tab.state->property("open").toBool());
    CHECK(facade.library_show().session().outputs().front().canvas_width == 1366);
    CHECK(facade.library_show().session().outputs().front().canvas_height == 768);
    // Its text theme was carried onto the new canvas, and the window says so.
    QTest::qWait(20);
    const QString fitted = QStringLiteral("3 themes were fitted to 1366 × 768");
    CHECK(visible_text_under(ui.window()->contentItem(), fitted) != nullptr);
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    QTest::qWait(20);
    CHECK(visible_text_under(ui.window()->contentItem(), fitted) == nullptr);
    tab.open();
    CHECK(tab.field("text") == QStringLiteral("Custom"));
    CHECK(tab.field("detail") == QStringLiteral("1.78:1"));
    CHECK(tab.fields_show() == QStringLiteral("1366x768"));

    // A preset picked fills the fields.
    tab.pick("720p 16:9");
    CHECK(tab.canvas() == QStringLiteral("1280x720"));
    CHECK(tab.fields_show() == QStringLiteral("1280x720"));
    CHECK(tab.field("text") == QStringLiteral("720p 16:9"));

    ui.check_no_warnings();
}

TEST_CASE("The Canvas menu is worked by the mouse and from the keyboard", "[ui][output-edit][general]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    OperatorUi ui(facade);
    ui.window()->resize(1280, 900);  // room for the menu under its field
    const GeneralTab tab(ui);
    QQuickItem* field = tab.canvas_field();
    works_its_menu(ui.window(), field, [&] { return field->property("open").toBool(); });
    ui.check_no_warnings();
}

// One rule for every editor's error: it shows in the footer until an edit
// goes through.
TEST_CASE("The output editor's error stays until a General edit goes through",
          "[ui][output-edit][general]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    GeneralTab tab(ui);
    const auto error = [&] { return tab.state->property("errorText").toString(); };

    tab.type_size(0, "9000");
    REQUIRE(QMetaObject::invokeMethod(tab.state, "saveGeneral"));
    REQUIRE(error() == k_too_large);
    CHECK(tab.shell->property("errorText").toString() == k_too_large);

    // Refused again, or another page shown and General again: it stays.
    REQUIRE(QMetaObject::invokeMethod(tab.state, "saveGeneral"));
    CHECK(error() == k_too_large);
    for (const char* page : {"song", "general"}) {
        REQUIRE(QMetaObject::invokeMethod(tab.state, "switchTab",
                                          Q_ARG(QVariant, QString::fromLatin1(page))));
    }
    CHECK(error() == k_too_large);

    // A field changed is an edit: it goes.
    tab.type_size(0, "1920");
    CHECK(error().isEmpty());
    CHECK(tab.shell->property("errorText").toString().isEmpty());

    ui.check_no_warnings();
}

// General's Save is there only while a change to it is not saved yet.
TEST_CASE("The output editor's Save waits for a General change", "[ui][output-edit][general]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    GeneralTab tab(ui);
    const auto can_save = [&] { return tab.shell->property("acceptEnabled").toBool(); };
    CHECK_FALSE(can_save());

    const QString width = tab.size_fields().at(0)->property("text").toString();
    tab.type_size(0, "1280");
    CHECK(can_save());
    tab.type_size(0, width);
    CHECK_FALSE(can_save());

    ui.check_no_warnings();
}

// Ctrl+S (Command+S on macOS) is General's Save: with a change, typed in a
// field or not, it saves as Save does, or shows why not; with none, or on a
// page that keeps each change as it is made, it does nothing.
TEST_CASE("Ctrl+S in the output editor is General's Save", "[ui][output-edit][general]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    REQUIRE(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(window));
    GeneralTab tab(ui);
    QSignalSpy saves(tab.shell, SIGNAL(accepted()));
    const auto is_open = [&tab] { return tab.state->property("open").toBool(); };
    const auto save_key = [window] { QTest::keySequence(window, QKeySequence(QKeySequence::Save)); };

    SECTION("nothing to save")
    {
        REQUIRE_FALSE(tab.shell->property("acceptEnabled").toBool());
        save_key();
        CHECK(saves.isEmpty());
        CHECK(is_open());
    }
    SECTION("a size being typed")
    {
        tab.type_size(0, "1280");
        save_key();
        CHECK(saves.size() == 1);
        CHECK_FALSE(is_open());
        CHECK(facade.library_show().session().outputs().front().canvas_width == 1280);
    }
    SECTION("a size refused")
    {
        tab.type_size(0, "9000");
        save_key();
        CHECK(saves.size() == 1);
        CHECK(is_open());
        CHECK(tab.state->property("errorText").toString() == k_too_large);
        CHECK(tab.shell->property("errorText").toString() == k_too_large);
    }
    SECTION("a page that keeps each change")
    {
        tab.type_size(0, "1280");
        REQUIRE(QMetaObject::invokeMethod(tab.state, "switchTab",
                                          Q_ARG(QVariant, QStringLiteral("song"))));
        save_key();
        CHECK(saves.isEmpty());
        CHECK(is_open());
    }
    ui.check_no_warnings();
}

TEST_CASE("Each theme library's page in the output window has its own content's icon",
          "[ui][output-edit][themes]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    OperatorUi ui(facade);
    const GeneralTab tab(ui);

    std::vector<std::pair<std::string, std::string>> icons;
    for (const auto& page : tab.shell->property("pages").toList()) {
        const auto map = page.toMap();
        icons.emplace_back(map.value(QStringLiteral("id")).toString().toStdString(),
                           map.value(QStringLiteral("icon")).toString().toStdString());
    }
    // A text theme's library has the icon its content has in the library.
    CHECK(icons == std::vector<std::pair<std::string, std::string>>{
                       {"general", "settings"},
                       {"song", "tile/song"},
                       {"bible", "bible"},
                       {"media", "video"},
                       {"bg", "image"},
                       {"destinations", "display"}});
    ui.check_no_warnings();
}
