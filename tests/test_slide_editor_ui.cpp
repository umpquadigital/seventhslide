#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "canvas_test_helpers.hpp"
#include "facade_all.hpp"
#include "facade_helpers.hpp"
#include "file_test_helpers.hpp"
#include "font_controller.hpp"
#include "font_fixtures.hpp"
#include "font_store.hpp"
#include "freeform_test_helpers.hpp"
#include "image_providers.hpp"
#include "pixel_compare.hpp"
#include "row_values.hpp"
#include "test_qml.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "text_edit_tools.hpp"
#include "timers_controller.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/canvas/object.hpp>
#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/theme/show_values.hpp>

#include <QAccessible>
#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QStringList>
#include <QTest>
#include <QUrl>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using Catch::Matchers::WithinAbs;
namespace canvas = seventhslide::canvas;
using seventhslide::test::accessible_name;
using seventhslide::test::activate;
using seventhslide::test::call;
using seventhslide::test::first_output_id;
using seventhslide::test::insert_song;
using seventhslide::test::is_qml_type;
using seventhslide::test::made_row;
using seventhslide::test::map_with;
using seventhslide::test::need;
using seventhslide::test::need_qml_object;
using seventhslide::test::newest_freeform;
using seventhslide::test::qml_object;
using seventhslide::test::values_of;
using seventhslide::test::visible_qml_items_of;

namespace {

struct EditorWindow {
    seventhslide::test::InOwnFolder<seventhslide::test::LibrariesFacade> facade;
    seventhslide::test::QmlScene scene;
    QQuickWindow* window = nullptr;
    QQuickItem* dialog = nullptr;
    /// The window's view-model (SlideEditState).
    QObject* state = nullptr;

    /// What the window warns of, from its first moment to its last, is added
    /// to ``warnings`` when given.
    explicit EditorWindow(QStringList* warnings = nullptr)
    {
        if (warnings != nullptr) {
            QObject::connect(&scene.engine(), &QQmlEngine::warnings, [warnings](const QList<QQmlError>& errors) {
                for (const auto& e : errors) {
                    *warnings << e.toString();
                }
            });
        }
        seventhslide::app::add_image_providers(scene.engine(), facade);
        window = scene.create_window(
            "import QtQuick\nimport SeventhSlide\n"
            "Window {\n id: win; width: 1400; height: 900; visible: true\n"
            " required property SessionFacade facade\n"
            " property alias dialog: dialog\n "
            "SlideEditorWindow { id: dialog; session: win.facade; show: win.facade.libraryShow }\n}\n",
            {{QStringLiteral("facade"), QVariant::fromValue<seventhslide::app::SessionFacade*>(&facade)}});
        dialog = need(window->property("dialog").value<QQuickItem*>());
        state = need_qml_object(dialog, "SlideEditState");
    }

    [[nodiscard]] seventhslide::app::SlideEditSession* edit() { return facade.slideEdit(); }
    [[nodiscard]] seventhslide::app::SlideObjectsSession* objects() { return edit()->objects(); }
    [[nodiscard]] QVariantMap selection() { return objects()->selection(); }
    /// The selected object's ``key``.
    [[nodiscard]] QVariant sel(const char* key) { return selection().value(QLatin1StringView(key)); }
    /// The open item's fields by name, in order.
    [[nodiscard]] std::vector<std::string> field_names()
    {
        std::vector<std::string> names;
        for (const auto& row : edit()->freeform_editor().field_rows()) {
            names.push_back(row.name);
        }
        return names;
    }

    [[nodiscard]] QObject* control(const char* name) const
    {
        QObject* found = dialog->findChild<QObject*>(QString::fromLatin1(name));
        if (found == nullptr) {
            // A ribbon tab is made the first time it shows: show each once.
            const auto was = state->property("ribbonTab");
            for (const char* tab : {"home", "insert", "slide", "transitions", "animations", "cues"}) {
                state->setProperty("ribbonTab", QString::fromLatin1(tab));
            }
            state->setProperty("ribbonTab", was);
            found = dialog->findChild<QObject*>(QString::fromLatin1(name));
        }
        INFO("control " << name);
        REQUIRE(found != nullptr);
        return found;
    }
    /// A NumberField's commit, as typing a number and Enter.
    void commit(const char* name, double n)
    {
        REQUIRE(QMetaObject::invokeMethod(control(name), "commit", Q_ARG(double, n)));
    }
    /// A RibbonDropdown's pick.
    void pick(const char* name, const QVariant& value)
    {
        REQUIRE(QMetaObject::invokeMethod(control(name), "picked", Q_ARG(QVariant, value)));
    }
    /// A RibbonStrip's button.
    void strip(const char* name, const char* id)
    {
        REQUIRE(QMetaObject::invokeMethod(control(name), "clicked", Q_ARG(QString, QString::fromLatin1(id))));
    }
    /// A RibbonSwatch's colour.
    void swatch(const char* name, const char* value)
    {
        REQUIRE(QMetaObject::invokeMethod(control(name), "edited", Q_ARG(QString, QString::fromLatin1(value))));
    }
    /// A ToggleSwitch's flip.
    void toggle(const char* name)
    {
        REQUIRE(QMetaObject::invokeMethod(control(name), "toggled"));
    }
    /// ``control`` as the item it is.
    [[nodiscard]] QQuickItem* item(const char* name) const
    {
        auto* found = qobject_cast<QQuickItem*>(control(name));
        INFO("control " << name);
        REQUIRE(found != nullptr);
        return found;
    }
    [[nodiscard]] QVariant shown(const char* name) const
    {
        return control(name)->property("value");
    }
    [[nodiscard]] bool visible(const char* name) const
    {
        return item(name)->isVisible();
    }
    /// A button's click.
    void press(const char* name)
    {
        REQUIRE(QMetaObject::invokeMethod(control(name), "clicked"));
    }

    /// Add a text box of ``words`` to the slide, and select it: its id.
    QString add_text(const QString& words)
    {
        return seventhslide::test::add_text(*objects(), words);
    }
    /// Open the selected box to type into, as a double-click on it does: its text field.
    QQuickItem* begin_typing()
    {
        call(state, "beginTextEdit", selection());
        QTest::qWait(50);  // the stage's edit loads the words and takes the caret
        REQUIRE(state->property("textEditing").toBool());
        return item("stageTextEdit");
    }
    /// Close the box typed into, its words kept or not.
    void end_typing(bool save)
    {
        call(state, "endTextEdit", save);
    }
    /// The file ``filename``, once in the library, for a ``use`` such as "fill" or "video".
    void imported(const char* use, const QString& filename)
    {
        const QVariantMap pending{{QStringLiteral("use"), QString::fromLatin1(use)},
                                  {QStringLiteral("objectId"), sel("id")}};
        call(state, "useImportedMedia", pending, filename);
    }
    /// The object ``id`` on the slide, which must have it.
    [[nodiscard]] QVariantMap canvas_object(const QString& id)
    {
        const auto object = map_with(objects()->canvasObjects(), "id", id);
        INFO("object " << id.toStdString());
        REQUIRE_FALSE(object.isEmpty());
        return object;
    }
    /// Whether the ribbon shows ``key`` ("bold") as on.
    [[nodiscard]] bool flag_shown(const char* key) const
    {
        return call(state, "flagOn", QString::fromLatin1(key)).toBool();
    }

    /// Whether the ribbon shows superscript as on.
    [[nodiscard]] bool super_shown() const
    {
        return call(state, "superOn").toBool();
    }

    /// Where ``x``, ``y`` of a 1920-wide slide is in the window.
    [[nodiscard]] QPoint stage_at(double x, double y) const
    {
        const auto* stage = need(qobject_cast<QQuickItem*>(qml_object(dialog, "CanvasStage")));
        return stage->mapToScene(QPointF(x, y) * stage->width() / 1920.0).toPoint();
    }
    /// Wait until the window is on screen: the window.
    QQuickWindow* exposed() const
    {
        REQUIRE(QTest::qWaitForWindowExposed(window));
        return window;
    }
    /// Whether the editor draws an item of class ``type`` that ``is`` holds
    /// for: a delegate's child, so found through the visual tree.
    [[nodiscard]] bool drawn(const char* type, const std::function<bool(const QQuickItem*)>& is) const
    {
        return std::ranges::any_of(seventhslide::test::visible_items_of(dialog, type), is);
    }

    qint64 open_freeform(const char* name)
    {
        const auto id = facade.freeformLibrary()->createFreeform(QString::fromLatin1(name));
        REQUIRE(id > 0);
        REQUIRE(edit()->openFreeform(id));
        REQUIRE(dialog->property("visible").toBool());
        return id;
    }
    /// Open ``doc``, its one deck the primary output's, with its box "t1"
    /// selected.
    void open_document(seventhslide::freeform::Document doc)
    {
        doc.decks.front().output_id = facade.library_show().session().primary_output()->id;
        seventhslide::model::FreeformItem item;
        item.name = "Linked";
        item.document = doc.to_json();
        REQUIRE(edit()->openFreeform(facade.freeform_repo()->create_item(item)));
        objects()->selectObject(QStringLiteral("t1"));
    }
    /// Open the first theme of ``kind``, and select its ``box`` when one is
    /// named.
    void open_theme(const char* kind, const char* box = nullptr)
    {
        const auto themes = facade.library_show().themes()->list(first_output_id(facade), QString::fromLatin1(kind));
        REQUIRE(!themes.isEmpty());
        REQUIRE(edit()->openTheme(nullptr, first_output_id(facade), QString::fromLatin1(kind),
                                  themes.front().toMap().value(QStringLiteral("id")).toString()));
        REQUIRE(dialog->property("visible").toBool());
        if (box != nullptr) {
            objects()->selectObject(QString::fromLatin1(box));
            INFO("box " << box);
            REQUIRE(state->property("hasSel").toBool());
        }
    }
};

/// What a screen reader calls the text input of ``field``.
QString told(const QObject* field)
{
    const auto parts = field->findChildren<QQuickItem*>();
    const auto input = std::ranges::find_if(parts, [](const QQuickItem* part) { return part->inherits("QQuickTextInput"); });
    REQUIRE((input != parts.end()));
    return accessible_name(*input);
}

}  // namespace

TEST_CASE("The ribbon and sidebar edit a Freeform text box", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Card");
    w.add_text(QStringLiteral("Welcome"));
    REQUIRE(w.state->property("hasSel").toBool());

    w.commit("side_x", 300);
    w.commit("side_width", 640);
    w.commit("ribbonFontSize", 60);
    w.strip("ribbonTypeStrip", "bold");
    w.strip("ribbonAlignStrip", "left");
    w.commit("sideLineGap", 7);
    w.commit("sideOpacity", 50);

    const QVariantMap sel = w.selection();
    CHECK(sel.value(QStringLiteral("x")).toDouble() == 300);
    CHECK(sel.value(QStringLiteral("width")).toDouble() == 640);
    CHECK(sel.value(QStringLiteral("font_size")).toInt() == 60);
    CHECK(sel.value(QStringLiteral("bold")).toBool());
    CHECK(sel.value(QStringLiteral("align")).toString() == QStringLiteral("left"));
    CHECK(sel.value(QStringLiteral("line_gap")).toInt() == 7);
    CHECK_THAT(sel.value(QStringLiteral("opacity")).toDouble(), WithinAbs(0.5, 1e-9));

    // The controls read the same values back.
    CHECK(w.shown("side_x").toDouble() == 300);
    CHECK(w.shown("ribbonFontSize").toInt() == 60);
    CHECK(w.shown("sideOpacity").toInt() == 50);
}

TEST_CASE("Text styles go to the typed range or the whole text or the object", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Card");
    w.add_text(QStringLiteral("Welcome"));

    // The stage's text editor, driven the way the stage drives it.
    const auto edit = [&w](int start, int end) {
        call(w.state, "beginTextEdit", w.selection());
        REQUIRE(w.state->property("textEditing").toBool());
        REQUIRE(w.state->setProperty("editSelStart", start));
        REQUIRE(w.state->setProperty("editSelEnd", end));
    };
    const auto style_at = [&w](int offset) { return call(w.state, "styleAtOffset", offset).toMap(); };
    const auto on = [&style_at](int offset, const char* key) {
        return style_at(offset).value(QString::fromLatin1(key)).toBool();
    };

    SECTION("nothing typed in: the object")
    {
        w.strip("ribbonTypeStrip", "italic");
        CHECK(w.sel("italic").toBool());
        CHECK(w.flag_shown("italic"));
        w.strip("ribbonTypeStrip", "italic");  // a toggle
        CHECK_FALSE(w.sel("italic").toBool());
        CHECK_FALSE(w.flag_shown("italic"));

        w.strip("ribbonTypeStrip", "super");
        edit(0, 0);
        CHECK(style_at(3).value(QStringLiteral("baselineRise")).toInt() > 0);
        w.end_typing(false);
    }

    SECTION("a caret: the whole text")
    {
        edit(2, 2);
        w.strip("ribbonTypeStrip", "bold");
        CHECK(w.flag_shown("bold"));
        CHECK(on(1, "bold"));
        CHECK(on(6, "bold"));
        w.swatch("ribbonFontColor", "#ff0000");
        CHECK(style_at(6).value(QStringLiteral("color")).toString() == QStringLiteral("#ff0000"));
        w.end_typing(true);
        edit(0, 0);
        CHECK(on(1, "bold"));
        CHECK(on(6, "bold"));
        CHECK(style_at(6).value(QStringLiteral("color")).toString() == QStringLiteral("#ff0000"));
        w.end_typing(false);
    }

    SECTION("a range: just that range")
    {
        edit(0, 3);
        w.strip("ribbonTypeStrip", "underline");
        CHECK(w.flag_shown("underline"));
        CHECK(on(1, "underline"));
        CHECK_FALSE(on(5, "underline"));
        w.pick("ribbonFontFamily", QStringLiteral("Liberation Serif"));
        CHECK(style_at(1).value(QStringLiteral("family")).toString()
              == QStringLiteral("Liberation Serif"));
        CHECK(style_at(5).value(QStringLiteral("family")).toString()
              != QStringLiteral("Liberation Serif"));
        w.strip("ribbonTypeStrip", "super");
        CHECK(style_at(5).value(QStringLiteral("baselineRise")).toInt() == 0);
        w.end_typing(true);

        // Saved as runs: the object as a whole is not underlined.
        CHECK_FALSE(w.sel("underline").toBool());
        edit(0, 0);
        CHECK(on(1, "underline"));
        CHECK_FALSE(on(5, "underline"));
        w.end_typing(false);
    }

    SECTION("a font searched for: the range selected on the slide, which keeps the keys")
    {
        seventhslide::app::FontStore store(*w.facade.open_library().database(), w.facade.media_root());
        for (const char* file : {"SSFixturePlain-Regular.ttf", "SSFixtureSans-Regular.ttf",
                                 "SSFixtureWide-Regular.ttf"}) {
            REQUIRE(store.import_file(seventhslide::test::fixture_font(file)).error.empty());
        }
        w.facade.fonts()->library_fonts_changed();
        activate(w.window);
        edit(0, 0);
        auto* words = w.item("stageTextEdit");
        REQUIRE(QTest::qWaitFor([words] { return words->hasActiveFocus(); }, 5000));
        CHECK(accessible_name(words) == QStringLiteral("Text box"));
        REQUIRE(QMetaObject::invokeMethod(words, "select", Q_ARG(int, 0), Q_ARG(int, 3)));
        const auto selected = [words] {
            return words->hasActiveFocus() && words->property("selectedText").toString() == QStringLiteral("Wel");
        };
        REQUIRE(selected());

        auto* font = w.control("ribbonFontFamily");
        REQUIRE(QMetaObject::invokeMethod(font, "clicked"));
        REQUIRE(font->property("open").toBool());
        seventhslide::test::type_text(w.window, QStringLiteral("wide"));
        CHECK(font->property("search").toString() == QStringLiteral("wide"));
        // Picked as Return is let go: held, it would type over the words.
        QTest::keyPress(w.window, Qt::Key_Return);
        CHECK(font->property("open").toBool());
        QTest::keyRelease(w.window, Qt::Key_Return);
        CHECK_FALSE(font->property("open").toBool());
        const auto family = [&style_at](int offset) {
            return style_at(offset).value(QStringLiteral("family")).toString();
        };
        CHECK(family(1) == QStringLiteral("SSFixture Wide"));
        CHECK(family(5) != QStringLiteral("SSFixture Wide"));
        CHECK(QTest::qWaitFor(selected, 5000));
        w.end_typing(false);

        // Left open, the menu goes with the window.
        REQUIRE(QMetaObject::invokeMethod(font, "clicked"));
        REQUIRE(font->property("open").toBool());
        w.edit()->cancel();
        QTest::qWait(0);
        CHECK_FALSE(font->property("open").toBool());
    }
}

TEST_CASE("The sidebar rounds a shape's corners", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Card");
    REQUIRE(w.objects()
                ->insert(QStringLiteral("shape"), {{QStringLiteral("shapeKind"), QStringLiteral("rounded_rect")}})
                .isEmpty());
    REQUIRE(w.state->property("selType").toString() == QStringLiteral("shape"));

    w.commit("sideShapeCorner", 0.3);
    CHECK_THAT(w.sel("shape_corner").toDouble(), WithinAbs(0.3, 1e-9));
}

TEST_CASE("The sidebar gives a text box a fill and a line", "[ui][slide-editor][fill][line]")
{
    EditorWindow w;
    w.open_freeform("Card");
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    REQUIRE(w.state->property("selType").toString() == QStringLiteral("text"));

    // A new text box has neither, and says so.
    CHECK(w.visible("sideFillSection"));
    CHECK(w.visible("sideLineSection"));
    CHECK(w.shown("sideFillKind").toString() == QStringLiteral("none"));
    CHECK(w.shown("sideLineDash").toString() == QStringLiteral("solid"));

    CHECK(need_qml_object(w.control("sideFillKind"), "SegmentedControl")->property("accessibleName").toString()
          == QStringLiteral("Fill"));

    w.pick("sideFillKind", QStringLiteral("solid"));
    CHECK(accessible_name(need_qml_object(w.control("sideFill"), "AppButton")) == QStringLiteral("Fill color"));
    w.swatch("sideFill", "#1a2b3c");
    w.swatch("sideStroke", "#ffffff");
    w.commit("sideStrokeWidth", 3);
    w.pick("sideLineDash", QStringLiteral("dash"));

    const QVariantMap sel = w.selection();
    CHECK(sel.value(QStringLiteral("fill_kind")).toString() == QStringLiteral("solid"));
    CHECK(sel.value(QStringLiteral("fill")).toString() == QStringLiteral("#1a2b3c"));
    CHECK(sel.value(QStringLiteral("stroke")).toString() == QStringLiteral("#ffffff"));
    CHECK_THAT(sel.value(QStringLiteral("stroke_width")).toDouble(), WithinAbs(3.0, 1e-9));
    CHECK(sel.value(QStringLiteral("line_dash")).toString() == QStringLiteral("dash"));
    CHECK(w.shown("sideFillKind").toString() == QStringLiteral("solid"));
    CHECK(w.shown("sideLineDash").toString() == QStringLiteral("dash"));

    // Off again: the colour is kept for when it comes back.
    w.pick("sideFillKind", QStringLiteral("none"));
    CHECK(w.sel("fill_kind").toString() == QStringLiteral("none"));
    CHECK(w.sel("fill").toString() == QStringLiteral("#1a2b3c"));

    // The stage draws the frame the output paints: the text box's own shape
    // item.
    CHECK(w.drawn("seventhslide::app::FreeformShapeItem", [](const QQuickItem* item) {
        const auto value = item->property("object");
        const auto object = value.value<canvas::Object>();
        return object.line.color == "#ffffff" && object.line.dash == canvas::LineDash::Dash
               && object.fill.kind == canvas::FillKind::None;
    }));
}

TEST_CASE("The sidebar sets the case a text box's words show in", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Card");
    // Text options starts folded.
    REQUIRE(w.state->setProperty("sectionClosed", QVariantMap{}));
    w.add_text(QStringLiteral("Welcome"));
    CHECK(w.visible("sideTextCase"));
    CHECK(w.shown("sideTextCase").toString() == QStringLiteral("none"));

    w.pick("sideTextCase", QStringLiteral("upper"));

    CHECK(w.sel("text_case").toString() == QStringLiteral("upper"));
    CHECK(w.shown("sideTextCase").toString() == QStringLiteral("upper"));

    // A clock has the control too.
    REQUIRE(w.objects()->insert(QStringLiteral("clock")).isEmpty());
    CHECK(w.visible("sideTextCase"));
    w.pick("sideTextCase", QStringLiteral("lower"));
    CHECK(w.sel("text_case").toString() == QStringLiteral("lower"));
}

TEST_CASE("The sidebar has a text box scroll", "[ui][slide-editor][scroll]")
{
    EditorWindow w;
    w.open_freeform("Card");
    REQUIRE(w.state->setProperty("sectionClosed", QVariantMap{}));
    REQUIRE(w.objects()->insert(QStringLiteral("clock")).isEmpty());
    CHECK_FALSE(w.visible("sideScroll"));
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    REQUIRE(w.visible("sideScroll"));
    CHECK_FALSE(w.visible("sideScrollSpeed"));
    CHECK(w.visible("sideShrinkToFit"));

    w.toggle("sideScroll");
    CHECK(w.sel("scroll").toBool());
    CHECK(w.shown("sideScrollDirection").toString() == QStringLiteral("left"));
    CHECK(w.visible("sideScrollSpeed"));
    CHECK(w.visible("sideScrollSeparator"));
    CHECK(w.visible("sideScrollDistance"));
    // Nothing is fitted to a box the words go through.
    CHECK_FALSE(w.visible("sideShrinkToFit"));

    w.pick("sideScrollDirection", QStringLiteral("up"));
    CHECK_FALSE(w.visible("sideScrollSeparator"));
    w.pick("sideScrollStart", QStringLiteral("inside"));
    CHECK(w.sel("scroll_start").toString() == QStringLiteral("inside"));
    w.toggle("sideScrollRepeat");
    CHECK_FALSE(w.sel("scroll_repeat").toBool());
    CHECK_FALSE(w.visible("sideScrollDistance"));
}

TEST_CASE("The sidebar links a text box to a text file or a feed", "[ui][slide-editor][text-link]")
{
    EditorWindow w;
    const auto id = w.open_freeform("Card");
    REQUIRE(w.state->setProperty("sectionClosed", QVariantMap{}));
    w.add_text(QStringLiteral("Sample"));
    REQUIRE(w.visible("sideLinkSource"));
    CHECK_FALSE(w.visible("sideLinkFile"));
    CHECK_FALSE(w.visible("sideLinkUrl"));

    w.pick("sideLinkSource", QStringLiteral("feed"));
    CHECK(w.visible("sideLinkUrl"));
    CHECK(w.visible("sideLinkItems"));
    CHECK(w.visible("sideLinkDescriptions"));
    CHECK(w.visible("sideLinkSeconds"));
    REQUIRE(QMetaObject::invokeMethod(w.control("sideLinkUrl"), "committed",
                                      Q_ARG(QString, QStringLiteral("example.org/feed"))));
    CHECK(w.sel("text_link_url").toString() == QStringLiteral("example.org/feed"));

    w.pick("sideLinkSource", QStringLiteral("file"));
    CHECK_FALSE(w.visible("sideLinkUrl"));
    CHECK_FALSE(w.visible("sideLinkSeconds"));
    CHECK(w.visible("sideLinkFile"));
    seventhslide::test::TempDir tmp;
    const auto news = tmp.path / "news.txt";
    seventhslide::test::write_file(news, "Soup on Friday\n");
    REQUIRE(w.objects()->linkToFile(QUrl::fromLocalFile(QString::fromStdString(news.string()))).isEmpty());

    // Played, it shows the file's words; the stage shows its own.
    REQUIRE(w.edit()->save().isEmpty());
    w.objects()->clearSelection();
    REQUIRE(w.facade.library_show().live()->playFreeform(id, true));
    auto& session = w.facade.library_show().session();
    const auto shows = [&] {
        for (const auto& frame : session.scene_frames()) {
            for (const auto& object : frame.objects) {
                if (object.text) {
                    return seventhslide::model::plain_text_lines(object.text->lines);
                }
            }
        }
        return std::string();
    };
    CHECK(seventhslide::test::wait_until([&] { return shows() == "Soup on Friday"; }));
    seventhslide::test::write_file(news, "Soup is off\n");
    CHECK(seventhslide::test::wait_until([&] { return shows() == "Soup is off"; }));
}

TEST_CASE("The sidebar has a clock count down to the service, and to a timer", "[ui][slide-editor][timers]")
{
    EditorWindow w;
    w.facade.library()->createService(QStringLiteral("Sabbath"));
    seventhslide::model::Timer doors{.name = "Doors", .length_s = 600};
    (void)seventhslide::db::TimerRepository(*w.facade.open_library().database()).create(doors);
    w.facade.timers()->refresh();
    w.open_freeform("Card");
    REQUIRE(w.state->setProperty("sectionClosed", QVariantMap{}));
    REQUIRE(w.objects()->insert(QStringLiteral("clock")).isEmpty());
    CHECK(w.shown("sideClockMode").toString() == QStringLiteral("wall_clock"));
    CHECK(w.visible("sideClock24h"));
    CHECK_FALSE(w.visible("sideClockTimer"));

    w.pick("sideClockMode", QStringLiteral("timer"));
    CHECK_FALSE(w.visible("sideClock24h"));
    CHECK(w.visible("sideClockTimer"));
    CHECK(w.shown("sideClockTimer").toString() == QStringLiteral("service_start"));
    CHECK(w.visible("sideClockAtEnd"));
    CHECK(w.shown("sideClockAtEnd").toString() == QStringLiteral("stop"));
    w.pick("sideClockAtEnd", QStringLiteral("keep_counting"));
    CHECK(w.sel("clock_at_end").toString() == QStringLiteral("keep_counting"));
    w.swatch("sideClockOverColor", "#0000ff");
    CHECK(w.sel("clock_over_color").toString() == QStringLiteral("#0000ff"));

    // What it does at the end is the clock's, whichever timer it follows.
    w.pick("sideClockTimer", QStringLiteral("library/Doors"));
    CHECK(w.sel("clock_follows").toString() == QStringLiteral("library"));
    CHECK(w.sel("clock_timer_name").toString() == QStringLiteral("Doors"));
    CHECK(w.shown("sideClockTimer").toString() == QStringLiteral("library/Doors"));
    CHECK(w.visible("sideClockAtEnd"));
    CHECK(w.visible("sideClockOverColor"));
    CHECK(w.objects()->clockText(w.objects()->selectedIds().front()) == QStringLiteral("10:00"));
}

TEST_CASE("The sidebar gives a text box its effects, and the stage draws them as the output does",
          "[ui][slide-editor][effects]")
{
    EditorWindow w;
    w.open_freeform("Card");
    w.add_text(QStringLiteral("Welcome"));
    CHECK(w.visible("sideEffectsSection"));

    // A frame to put the shadow and glow round.
    w.pick("sideFillKind", QStringLiteral("solid"));
    w.toggle("sideShadowOn");
    w.commit("sideShadowBlur", 12);
    w.commit("sideShadowAngle", 90);
    w.toggle("sideGlowOn");
    w.swatch("sideGlowColor", "#00ff00");
    w.commit("sideSoftEdge", 4);
    w.commit("sideTextOutlineWidth", 2);
    w.swatch("sideTextOutlineColor", "#000000");
    w.toggle("sideTextShadowOn");
    w.commit("sideTextShadowDistance", 5);

    const QVariantMap sel = w.selection();
    CHECK(sel.value(QStringLiteral("shadow_on")).toBool());
    CHECK(sel.value(QStringLiteral("shadow_blur")).toDouble() == 12);
    CHECK(sel.value(QStringLiteral("shadow_angle")).toDouble() == 90);
    CHECK(sel.value(QStringLiteral("glow_on")).toBool());
    CHECK(sel.value(QStringLiteral("glow_color")).toString() == QStringLiteral("#00ff00"));
    CHECK(sel.value(QStringLiteral("soft_edge")).toDouble() == 4);
    CHECK(sel.value(QStringLiteral("text_outline_width")).toDouble() == 2);
    CHECK(sel.value(QStringLiteral("text_shadow_on")).toBool());
    CHECK(sel.value(QStringLiteral("text_shadow_distance")).toDouble() == 5);
    CHECK(sel.value(QStringLiteral("effects_reach")).toDouble() > 0);
    CHECK(w.shown("sideShadowBlur").toDouble() == 12);

    // Words with effects are drawn by the output's painter on the stage, with
    // the effects handed over whole.
    CHECK(w.drawn("seventhslide::app::OverlayTextItem", [](const QQuickItem* item) {
        const auto object = item->property("object").toMap().value(QStringLiteral("canvas_object"));
        return object.value<canvas::Object>().effects.text_shadow.on && item->property("padding").toDouble() > 0;
    }));
    // And the shape item behind them takes the frame's effects.
    CHECK(w.drawn("seventhslide::app::FreeformShapeItem", [](const QQuickItem* item) {
        const auto object = item->property("object");
        return object.value<canvas::Object>().effects.glow.on;
    }));
}

TEST_CASE("The ribbon and sidebar set a text box's paragraphs, drawn as the output draws them",
          "[ui][slide-editor][paragraph]")
{
    EditorWindow w;
    w.open_freeform("Card");
    w.add_text(QStringLiteral("One\nTwo"));

    w.pick("ribbonBullets", QStringLiteral("number"));
    w.commit("sideSpaceBefore", 8);
    w.commit("sideSpaceAfter", 4);
    w.commit("sideIndent", 24);
    w.toggle("sideShrinkToFit");
    w.toggle("sideGrowToFit");
    w.commit("side_margin_left", 10);
    w.commit("side_margin_bottom", 6);

    const QVariantMap sel = w.selection();
    CHECK(sel.value(QStringLiteral("bullets")).toString() == QStringLiteral("number"));
    CHECK(sel.value(QStringLiteral("space_before")).toDouble() == 8);
    CHECK(sel.value(QStringLiteral("space_after")).toDouble() == 4);
    CHECK(sel.value(QStringLiteral("indent")).toDouble() == 24);
    CHECK(sel.value(QStringLiteral("shrink_to_fit")).toBool());
    CHECK(sel.value(QStringLiteral("grow_to_fit")).toBool());
    CHECK(sel.value(QStringLiteral("margin_left")).toDouble() == 10);
    CHECK(sel.value(QStringLiteral("margin_bottom")).toDouble() == 6);
    CHECK(sel.value(QStringLiteral("paragraph_set")).toBool());

    // The strip's lit item, clicked again, takes the bullets off.
    w.pick("ribbonBullets", QStringLiteral("number"));
    CHECK(w.sel("bullets").toString() == QStringLiteral("none"));

    CHECK(w.drawn("seventhslide::app::OverlayTextItem", [](const QQuickItem* item) {
        const auto object = item->property("object").toMap().value(QStringLiteral("canvas_object"));
        return object.value<canvas::Object>().paragraph.indent == 24;
    }));
}

TEST_CASE("The sidebar crops, recolours and fades a picture, and fills a shape with one",
          "[ui][slide-editor][picture]")
{
    EditorWindow w;
    w.open_freeform("Card");
    REQUIRE(w.objects()->insert(QStringLiteral("image"), {{QStringLiteral("filename"), QStringLiteral("sunrise.png")}}).isEmpty());
    REQUIRE(w.state->property("selType").toString() == QStringLiteral("image"));

    w.commit("side_crop_left", 25);
    w.commit("side_crop_bottom", 10);
    w.pick("sideRecolor", QStringLiteral("tint"));
    w.swatch("sideTint", "#ffcc00");
    w.commit("sidePictureTransparency", 40);
    CHECK(w.visible("side_crop_left"));
    QVariantMap sel = w.selection();
    CHECK_THAT(sel.value(QStringLiteral("crop_left")).toDouble(), WithinAbs(0.25, 1e-9));
    CHECK_THAT(sel.value(QStringLiteral("crop_bottom")).toDouble(), WithinAbs(0.10, 1e-9));
    CHECK(sel.value(QStringLiteral("recolor")).toString() == QStringLiteral("tint"));
    CHECK(sel.value(QStringLiteral("tint")).toString() == QStringLiteral("#ffcc00"));
    CHECK_THAT(sel.value(QStringLiteral("picture_transparency")).toDouble(), WithinAbs(0.4, 1e-9));
    CHECK(w.shown("side_crop_left").toInt() == 25);
    CHECK(w.shown("sidePictureTransparency").toInt() == 40);
    // The stage's picture item carries the adjustments whole.
    CHECK(w.drawn("seventhslide::app::FreeformPictureItem", [](const QQuickItem* item) {
        const auto object = item->property("object");
        return object.value<canvas::Object>().picture.recolor == canvas::Recolor::Tint;
    }));

    // A shape filled with a picture: a file chosen for a fill, once in the
    // library, sets it.
    REQUIRE(w.objects()->insert(QStringLiteral("shape"), {{QStringLiteral("shapeKind"), QStringLiteral("ellipse")}}).isEmpty());
    w.imported("fill", QStringLiteral("ocean.png"));
    w.pick("sideFillPictureFit", QStringLiteral("contain"));
    sel = w.selection();
    CHECK(sel.value(QStringLiteral("fill_kind")).toString() == QStringLiteral("picture"));
    CHECK(sel.value(QStringLiteral("fill_picture_file")).toString() == QStringLiteral("ocean.png"));
    CHECK(sel.value(QStringLiteral("fill_picture_fit")).toString() == QStringLiteral("contain"));
    CHECK(w.shown("sideFillKind").toString() == QStringLiteral("picture"));

    // A colour instead lets the picture go: Picture again asks for one, and
    // undo brings the picture back.
    QSignalSpy asked(w.state, SIGNAL(mediaFileAsked(QString)));
    w.pick("sideFillKind", QStringLiteral("solid"));
    sel = w.selection();
    CHECK(sel.value(QStringLiteral("fill_kind")).toString() == QStringLiteral("solid"));
    CHECK(sel.value(QStringLiteral("fill_picture_file")).toString().isEmpty());
    w.pick("sideFillKind", QStringLiteral("picture"));
    REQUIRE(asked.count() == 1);
    CHECK(asked.at(0).at(0).toString() == QStringLiteral("fill"));
    REQUIRE(QMetaObject::invokeMethod(w.control("mediaFileDialog"), "close"));
    CHECK(w.sel("fill_kind").toString() == QStringLiteral("solid"));
    REQUIRE(w.objects()->undo().isEmpty());
    sel = w.selection();
    CHECK(sel.value(QStringLiteral("fill_kind")).toString() == QStringLiteral("picture"));
    CHECK(sel.value(QStringLiteral("fill_picture_file")).toString() == QStringLiteral("ocean.png"));
    CHECK(w.shown("sideFillKind").toString() == QStringLiteral("picture"));
}

TEST_CASE("The sidebar names a fill's picture and a video's poster by their titles",
          "[ui][slide-editor][import]")
{
    EditorWindow w;
    w.open_freeform("Names");
    // An item's own files are stored under names of their own.
    const QString owner(32, QLatin1Char('a'));
    const auto own = [&owner](const char* name) {
        return QStringLiteral("/static/freeform_media/%1/%2").arg(owner, QString::fromLatin1(name));
    };
    const auto shows = [&](const char* text) {
        QTest::qWait(0);
        return seventhslide::test::visible_text_under(w.dialog, QString::fromLatin1(text)) != nullptr;
    };

    REQUIRE(w.objects()->insert(QStringLiteral("shape"), {{QStringLiteral("shapeKind"), QStringLiteral("ellipse")}}).isEmpty());
    w.imported("fill", own("1a2b3c4d-Ocean.png"));
    REQUIRE(w.sel("fill_picture_file").toString() == own("1a2b3c4d-Ocean.png"));
    CHECK(shows("Ocean.png"));

    REQUIRE(w.objects()->insert(QStringLiteral("video"), {{QStringLiteral("filename"), QStringLiteral("a.mp4")}}).isEmpty());
    w.imported("poster", own("5e6f7a8b-Still.png"));
    REQUIRE(w.sel("video_poster").toString() == own("5e6f7a8b-Still.png"));
    CHECK(shows("Still.png"));
}

// The sidebar's Change… and Choose… ask for a file from disk, not the
// library; once imported it lands on the object it was chosen for. A
// Freeform picture's Change… changes that picture, adding none.
TEST_CASE("The sidebar's file buttons ask for a file that lands on the selection",
          "[ui][slide-editor][import]")
{
    EditorWindow w;
    w.open_freeform("Files");
    QSignalSpy asked(w.state, SIGNAL(mediaFileAsked(QString)));
    const auto click = [&](const char* name) {
        w.press(name);
        REQUIRE(QMetaObject::invokeMethod(w.control("mediaFileDialog"), "close"));
        REQUIRE_FALSE(asked.isEmpty());
        return asked.takeLast().at(0).toString();
    };
    const auto count = [&] { return w.objects()->canvasObjects().size(); };

    REQUIRE(w.objects()->insert(QStringLiteral("image"), {{QStringLiteral("filename"), QStringLiteral("a.png")}}).isEmpty());
    QTest::qWait(0);
    const auto pictures = count();
    CHECK(click("sidePictureChange") == QStringLiteral("element"));
    w.imported("element", QStringLiteral("b.png"));
    CHECK(w.sel("filename").toString() == QStringLiteral("b.png"));
    CHECK(count() == pictures);

    REQUIRE(w.objects()->insert(QStringLiteral("video"), {{QStringLiteral("filename"), QStringLiteral("a.mp4")}}).isEmpty());
    QTest::qWait(0);
    CHECK(click("sideVideoChange") == QStringLiteral("video_file"));
    w.imported("video_file", QStringLiteral("b.mp4"));
    CHECK(w.sel("filename").toString() == QStringLiteral("b.mp4"));
    CHECK(click("sideVideoPoster") == QStringLiteral("poster"));
    w.imported("poster", QStringLiteral("still.png"));
    CHECK(w.sel("video_poster").toString() == QStringLiteral("still.png"));
    const auto video = w.sel("id").toString();
    CHECK(click("ribbonBackgroundPicture") == QStringLiteral("background_image"));
    CHECK(click("ribbonBackgroundVideo") == QStringLiteral("background_video"));
    for (const char* kind : {"image", "video"}) {
        call(w.state, "applySlideBgKind", QString::fromLatin1(kind));
        REQUIRE(QMetaObject::invokeMethod(w.control("mediaFileDialog"), "close"));
        CHECK(asked.takeLast().at(0).toString() == QStringLiteral("background_%1").arg(QString::fromLatin1(kind)));
    }

    // A file landing while a box is typed in waits for the typing to end,
    // then goes onto its object; the box stays selected. A background is set
    // at once.
    QVariantMap pending{{QStringLiteral("use"), QStringLiteral("poster")},
                        {QStringLiteral("objectId"), video},
                        {QStringLiteral("slideId"), w.edit()->slides()->property("currentId")}};
    call(w.state, "insert", QStringLiteral("text"), QVariant());
    REQUIRE(w.state->property("textEditing").toBool());
    const auto box = w.sel("id").toString();
    const auto deliver = [&](const QString& filename) {
        call(w.state->property("imports").value<QObject*>(), "deliver", pending, filename);
    };
    deliver(QStringLiteral("later.png"));
    pending.insert(QStringLiteral("use"), QStringLiteral("background_image"));
    deliver(QStringLiteral("back.png"));
    CHECK(w.edit()->slides()->background().value(QStringLiteral("image")).toString()
          == QStringLiteral("back.png"));
    CHECK(w.state->property("textEditing").toBool());
    CHECK(w.sel("id").toString() == box);
    w.end_typing(true);
    CHECK(w.sel("id").toString() == box);
    w.objects()->selectObject(video);
    CHECK(w.sel("video_poster").toString() == QStringLiteral("later.png"));
}

TEST_CASE("A picture not here is held a place on the stage, saying how far it has come",
          "[ui][slide-editor][picture][sync]")
{
    EditorWindow w;
    w.open_freeform("Card");
    REQUIRE(w.objects()->insert(QStringLiteral("image"), {{QStringLiteral("filename"), QStringLiteral("late.png")}}).isEmpty());
    QTest::qWait(20);
    const auto holders = [&] { return visible_qml_items_of(w.dialog, "PicturePlaceholder"); };
    REQUIRE(holders().size() == 1);
    CHECK(seventhslide::test::visible_text_under(holders().front(), QStringLiteral("Picture missing")) != nullptr);

    using seventhslide::app::FileArrival;
    w.facade.media()->set_arrivals({{"images/late.png", {FileArrival::State::Downloading, 1, 4}}});
    QTest::qWait(20);
    REQUIRE(holders().size() == 1);
    CHECK(seventhslide::test::visible_text_under(holders().front(), QStringLiteral("Downloading 25%")) != nullptr);
    CHECK(seventhslide::test::visible_text_under(holders().front(), QStringLiteral("Picture missing")) == nullptr);

    // Come: the picture in its place.
    seventhslide::test::save_picture(w.facade.media_root() / "images" / "late.png", {16, 9}, Qt::red);
    w.facade.media_arrived({"images/late.png"});
    QTest::qWait(20);
    CHECK(holders().isEmpty());
}

TEST_CASE("The stage reads a slide's picture at the size it shows, off the window's thread",
          "[ui][slide-editor][picture]")
{
    EditorWindow w;
    w.open_freeform("Card");
    const auto images = w.facade.media_root() / "images";
    // Larger than this window's stage shows them at one pixel a point at any
    // zoom here (754 x 424 at 1, 1508 x 848 at 2), and no larger: each read
    // decodes the whole file, and the sorter's thumbnail reads it again.
    constexpr int k_width = 2400;
    constexpr int k_height = 1800;
    for (const auto& [file, colour] : {std::pair{"big.png", Qt::blue}, std::pair{"other.png", Qt::green}}) {
        seventhslide::test::save_picture(images / file, {k_width, k_height}, colour);
    }
    w.facade.media_arrived({"images/big.png", "images/other.png"});

    constexpr int k_ready = 1;  // Image.Ready
    constexpr int k_loading = 2;
    auto* picture = need(w.dialog->findChild<QQuickItem*>(QStringLiteral("stageBackgroundImage")));
    const auto status = [&] { return picture->property("status").toInt(); };
    const auto source = [&] { return picture->property("source").toUrl().toString(); };
    // ``file`` read, and if not, what it was given and how far it got (0
    // none, 2 loading, 3 an error), for the check after to say. Qt reads on
    // one thread of the lowest priority, the sorter's thumbnails too, and
    // Windows gives that thread little time while other tests run beside
    // this one: a read there has not finished in ten seconds.
    const auto ready = [&](const char* file) {
        QElapsedTimer waited;
        waited.start();
        const bool read = QTest::qWaitFor(
            [&] { return status() == k_ready && source().contains(QLatin1String(file)); }, 30000);
        UNSCOPED_INFO("picture status " << status() << ", source '" << source().toStdString() << "', "
                      << picture->width() << "x" << picture->height() << ", after "
                      << waited.elapsed() << " ms");
        return read;
    };
    REQUIRE(w.edit()->slides()->setBackground(QStringLiteral("image"), QStringLiteral("big.png")).isEmpty());
    CHECK(picture->property("asynchronous").toBool());
    REQUIRE(ready("big.png"));
    CHECK(picture->isVisible());
    // Read to cover the stage, not at its own size.
    const qreal dpr = picture->window()->devicePixelRatio();
    CHECK(picture->implicitWidth() <= std::ceil(picture->width() * dpr) + 1);
    CHECK(picture->implicitHeight() < k_height);

    // Zoomed, it is read again at the new size, and shows meanwhile.
    w.state->setProperty("zoom", 2.0);
    CHECK(status() == k_loading);
    CHECK(picture->isVisible());
    REQUIRE(ready("big.png"));
    CHECK(picture->implicitWidth() > std::ceil(picture->width() * dpr / 2) + 1);

    // Another slide's picture: none shows until it is read.
    REQUIRE(w.edit()->slides()->insert().isEmpty());
    REQUIRE(w.edit()->slides()->setBackground(QStringLiteral("image"), QStringLiteral("other.png")).isEmpty());
    REQUIRE(ready("other.png"));
    w.state->setProperty("zoom", 1.5);
    REQUIRE(ready("other.png"));
    w.edit()->slides()->select(0);
    CHECK(status() == k_loading);
    CHECK_FALSE(picture->isVisible());
    REQUIRE(ready("big.png"));
    CHECK(picture->isVisible());
}

TEST_CASE("The sidebar's Notes tab writes the slide's speaker notes as they are typed",
          "[ui][slide-editor][notes]")
{
    EditorWindow w;
    w.open_freeform("Card");
    CHECK(w.visible("sideTabs"));
    w.state->setProperty("sidebarTab", QStringLiteral("notes"));
    CHECK(w.visible("sideNotesPane"));

    // The well's edge is the only one: the area fills it and draws none.
    auto* notes = w.item("sideNotes");
    const auto* well = w.item("sideNotesPane");
    CHECK(QTest::qWaitFor([&] {
        const QRectF at = notes->mapRectToItem(well, notes->boundingRect());
        return at.left() == 1 && at.bottom() == well->height() - 1;
    }));
    for (const auto* child : notes->childItems()) {
        CHECK_FALSE((child->inherits("QQuickRectangle") && child->isVisible()));
    }

    REQUIRE(QMetaObject::invokeMethod(notes, "forceActiveFocus"));
    QObject* typing = nullptr;
    for (auto* child : notes->findChildren<QObject*>()) {
        if (child->inherits("QQuickTextEdit")) {
            typing = child;
        }
    }
    REQUIRE(typing != nullptr);
    CHECK(accessible_name(typing) == QStringLiteral("Speaker notes for this slide"));
    typing->setProperty("text", QStringLiteral("Pause here for the offering."));
    CHECK(w.edit()->slides()->property("notes").toString()
          == QStringLiteral("Pause here for the offering."));
    // Another slide shows its own (none); back again, the words are there.
    REQUIRE(w.edit()->slides()->insert().isEmpty());
    CHECK(notes->property("text").toString().isEmpty());
    w.edit()->slides()->select(0);
    CHECK(notes->property("text").toString() == QStringLiteral("Pause here for the offering."));

    // A theme has no notes, so no tabs.
    EditorWindow t;
    t.open_theme("song");
    CHECK_FALSE(t.visible("sideTabs"));
}

TEST_CASE("The sidebar's tabs keep its full width while Properties scrolls", "[ui][slide-editor][layout]")
{
    EditorWindow w;
    w.open_freeform("Card");
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    // Every section open: taller than the sidebar.
    REQUIRE(w.state->setProperty("sectionClosed", QVariantMap{}));
    auto* sidebar = w.item("slideSidebar");
    auto* tabs = w.item("sideTabs");
    auto* properties = w.item("sideProperties");
    auto* section = w.item("sideFillSection");
    // The scroll bar has taken its room from the sections.
    REQUIRE(QTest::qWaitFor([&] {
        return properties->height() > 0
               && properties->property("contentHeight").toDouble() > properties->height()
               && section->width() > 0 && section->width() < properties->width();
    }));
    CHECK(tabs->width() == sidebar->width());
}

TEST_CASE("A theme's boxes take a fill too; its media areas do not", "[ui][slide-editor][fill]")
{
    EditorWindow w;
    w.open_theme("song", "te_lyrics");
    // The lyrics box is a text box: a band behind the words is a fill.
    REQUIRE(w.state->property("selBinding").toString() == QStringLiteral("lyrics"));
    CHECK(w.visible("sideFillSection"));
    CHECK(w.visible("sideLineSection"));
    w.pick("sideFillKind", QStringLiteral("solid"));
    w.swatch("sideFill", "#80000000");
    CHECK(w.sel("fill").toString() == QStringLiteral("#80000000"));
    CHECK(w.sel("fill_kind").toString() == QStringLiteral("solid"));

    // A picture area shows a picture, not a frame. A media theme opens on it.
    w.open_theme("media", "te_image_area");
    CHECK_FALSE(w.visible("sideFillSection"));
}

TEST_CASE("A lyrics box's active line and other lines take types of their own", "[ui][slide-editor][lines]")
{
    EditorWindow w;
    w.open_theme("song", "te_lyrics");
    REQUIRE(w.state->property("selBinding").toString() == QStringLiteral("lyrics"));

    // The sections are there once lines follow.
    w.edit()->theme()->setSetting(QStringLiteral("follow_lines"), 0);
    CHECK_FALSE(w.visible("sideActiveLineSection"));
    w.edit()->theme()->setSetting(QStringLiteral("follow_lines"), 2);
    CHECK(w.visible("sideActiveLineSection"));
    CHECK(w.visible("sideOtherLinesSection"));
    // With the active lines alone, there are no other lines to style.
    w.toggle("sideActiveLinesOnly");
    CHECK(w.edit()->theme()->settings().value(QStringLiteral("active_lines_only")).toBool());
    CHECK_FALSE(w.visible("sideOtherLinesSection"));
    w.toggle("sideActiveLinesOnly");
    CHECK(w.visible("sideOtherLinesSection"));

    // Until a line has a type of its own, the controls show the box's; the
    // other lines start dimmed.
    CHECK(w.shown("sideActiveSize").toInt() == w.sel("font_size").toInt());
    CHECK(w.shown("sideActiveColor").toString() == w.sel("font_color").toString());
    CHECK(w.shown("sideOthersFont").toString().isEmpty());
    CHECK(w.shown("sideOthersColor").toString() == QStringLiteral("#888888"));

    w.pick("sideActiveFont", QStringLiteral("Liberation Serif"));
    w.commit("sideActiveSize", 64);
    w.strip("sideActiveStyle", "bold");
    w.strip("sideOthersStyle", "italic");
    w.swatch("sideOthersColor", "#777777");
    CHECK(w.sel("active_line_family").toString() == QStringLiteral("Liberation Serif"));
    CHECK(w.sel("active_line_size").toInt() == 64);
    CHECK(w.sel("active_line_bold").toBool());
    CHECK(w.sel("active_line_italic").isNull());
    CHECK(w.sel("other_lines_italic").toBool());
    CHECK(w.sel("other_lines_color").toString() == QStringLiteral("#777777"));
    CHECK(w.sel("other_lines_size").toInt() == 0);
    CHECK(w.shown("sideActiveSize").toInt() == 64);
    CHECK(w.shown("sideOthersSize").toInt() == w.sel("font_size").toInt());

    // Same as box hands the family back; a second press turns the flag off.
    w.pick("sideActiveFont", QStringLiteral(""));
    CHECK(w.sel("active_line_family").toString().isEmpty());
    w.strip("sideActiveStyle", "bold");
    CHECK(w.sel("active_line_bold").toBool() == false);
    CHECK_FALSE(w.sel("active_line_bold").isNull());
}

TEST_CASE("A text theme is designed per content type", "[ui][slide-editor][contexts]")
{
    EditorWindow w;
    w.open_theme("media");
    const auto transitions = [&w] {
        return w.edit()->theme()->settings().value(QStringLiteral("transitions")).toMap();
    };
    const auto type_of = [&](const char* ctx) {
        return transitions().value(QString::fromLatin1(ctx)).toMap().value(QStringLiteral("type")).toString();
    };

    // The slide change set in the Video context is the Video context's alone.
    w.edit()->setContext(QStringLiteral("video"));
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("transitions")));
    w.pick("ribbonSlideChange", QStringLiteral("fade_through_black"));
    w.commit("ribbonSlideChangeMs", 900);
    CHECK(type_of("video") == QStringLiteral("fade_through_black"));
    CHECK(transitions().value(QStringLiteral("video")).toMap().value(QStringLiteral("ms")).toInt() == 900);
    CHECK(type_of("image") == QStringLiteral("cut"));
    // A moving one comes from a side.
    CHECK_FALSE(w.control("ribbonSlideChangeDirection")->property("enabled").toBool());
    w.pick("ribbonSlideChange", QStringLiteral("push"));
    CHECK(w.control("ribbonSlideChangeDirection")->property("enabled").toBool());
    w.pick("ribbonSlideChangeDirection", QStringLiteral("up"));
    CHECK(transitions().value(QStringLiteral("video")).toMap().value(QStringLiteral("direction")).toString()
          == QStringLiteral("up"));
    CHECK(type_of("video") == QStringLiteral("push"));
    w.pick("ribbonSlideChange", QStringLiteral("fade_through_black"));

    // A picture area goes only where pictures play.
    CHECK_FALSE(values_of(w.edit()->theme()->insertKinds(), "id").contains(QStringLiteral("image_area")));

    // Saved and opened again, each context keeps its own.
    REQUIRE(w.edit()->save().isEmpty());
    w.open_theme("media");
    CHECK(type_of("video") == QStringLiteral("fade_through_black"));
    CHECK(type_of("image") == QStringLiteral("cut"));

    // A title slide changes as a song slide does.
    w.open_theme("song");
    w.edit()->setContext(QStringLiteral("titles"));
    CHECK_FALSE(w.control("ribbonSlideChange")->property("enabled").toBool());
}

TEST_CASE("A background theme's Slide tab chooses whether Blank hides it", "[ui][slide-editor]")
{
    EditorWindow w;
    const auto blanks = [&w] {
        return w.edit()->theme()->settings().value(QStringLiteral("background_blanks")).toBool();
    };

    w.open_theme("bg");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("slide")));
    REQUIRE(w.visible("ribbonBgBlanks"));
    REQUIRE_FALSE(blanks());
    w.pick("ribbonBgBlanks", true);
    CHECK(blanks());
    CHECK(w.shown("ribbonBgBlanks").toBool());
    REQUIRE(w.edit()->save().isEmpty());
    w.open_theme("bg");
    CHECK(blanks());
    w.pick("ribbonBgBlanks", false);
    CHECK_FALSE(blanks());

    // A text theme has no background to blank.
    w.open_theme("song");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("slide")));
    CHECK_FALSE(w.visible("ribbonBgBlanks"));
}

TEST_CASE("A background theme's Transitions tab has no object's fade", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_theme("bg");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("transitions")));
    REQUIRE(w.visible("ribbonBgFade"));
    CHECK_FALSE(w.visible("ribbonObjectTransition"));

    w.open_theme("song");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("transitions")));
    CHECK(w.visible("ribbonObjectTransition"));
    CHECK_FALSE(w.visible("ribbonBgFade"));
}

TEST_CASE("A song theme's title slides are chosen in one edit", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_theme("song");
    const auto kept = [&w](const char* key) {
        return w.edit()->theme()->settings().value(QString::fromLatin1(key)).toBool();
    };
    const auto shown = [&w] { return w.shown("ribbonTitleSlides").toString(); };
    w.pick("ribbonTitleSlides", QStringLiteral("none"));
    CHECK_FALSE(kept("show_title_slides"));
    CHECK(shown() == QStringLiteral("none"));
    w.pick("ribbonTitleSlides", QStringLiteral("lines"));
    CHECK(kept("show_title_slides"));
    CHECK(kept("title_slide_show_lines"));
    CHECK(shown() == QStringLiteral("lines"));
    w.pick("ribbonTitleSlides", QStringLiteral("title"));
    CHECK(kept("show_title_slides"));
    CHECK_FALSE(kept("title_slide_show_lines"));
    CHECK(shown() == QStringLiteral("title"));
    // One step back each.
    w.edit()->undo();
    CHECK(shown() == QStringLiteral("lines"));
    w.edit()->undo();
    CHECK(shown() == QStringLiteral("none"));
}

TEST_CASE("How a video background loops is chosen on the Transitions tab", "[ui][slide-editor]")
{
    EditorWindow w;
    SECTION("a background theme's")
    {
        w.open_theme("bg");
        REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("transitions")));
        const auto fade_ms = [&w] {
            return w.edit()->theme()->settings().value(QStringLiteral("background_video_loop_fade")).toInt();
        };
        // Only a video loops.
        w.edit()->theme()->setSetting(QStringLiteral("background_type"), QStringLiteral("color"));
        CHECK_FALSE(w.visible("ribbonBgLoop"));
        w.edit()->theme()->setSetting(QStringLiteral("background_type"), QStringLiteral("video"));
        REQUIRE(w.visible("ribbonBgLoop"));
        CHECK(w.shown("ribbonBgLoop").toString() == QStringLiteral("cut"));
        CHECK_FALSE(w.visible("ribbonBgLoopMs"));

        w.pick("ribbonBgLoop", QStringLiteral("fade"));
        CHECK(fade_ms() > 0);
        CHECK(w.shown("ribbonBgLoop").toString() == QStringLiteral("fade"));
        REQUIRE(w.visible("ribbonBgLoopMs"));
        w.commit("ribbonBgLoopMs", 1500);
        CHECK(fade_ms() == 1500);
        REQUIRE(w.edit()->save().isEmpty());
        w.open_theme("bg");
        CHECK(fade_ms() == 1500);
        w.pick("ribbonBgLoop", QStringLiteral("cut"));
        CHECK(fade_ms() == 0);
    }
    SECTION("a Freeform slide's")
    {
        w.open_freeform("Loop");
        REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("transitions")));
        auto* slides = w.edit()->slides();
        const auto fade_ms = [&] {
            return slides->background().value(QStringLiteral("video_loop_fade_ms")).toInt();
        };
        CHECK_FALSE(w.visible("ribbonBackgroundLoop"));
        CHECK_FALSE(slides->setBackgroundLoopFade(1000).isEmpty());
        REQUIRE(slides->setBackground(QStringLiteral("video"), QStringLiteral("dusk.mp4")).isEmpty());
        REQUIRE(w.visible("ribbonBackgroundLoop"));
        CHECK(w.shown("ribbonBackgroundLoop").toString() == QStringLiteral("cut"));
        CHECK_FALSE(w.visible("ribbonBackgroundLoopMs"));

        w.pick("ribbonBackgroundLoop", QStringLiteral("fade"));
        CHECK(fade_ms() > 0);
        REQUIRE(w.visible("ribbonBackgroundLoopMs"));
        w.commit("ribbonBackgroundLoopMs", 1500);
        CHECK(fade_ms() == 1500);
        w.pick("ribbonBackgroundLoop", QStringLiteral("cut"));
        CHECK(fade_ms() == 0);
        CHECK(slides->background().value(QStringLiteral("video")).toString() == QStringLiteral("dusk.mp4"));
    }
}

TEST_CASE("A screen reader hears which of the ribbon's tabs is open, and can open another", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Card");
    const auto tab = [&w](const char* name) {
        return need(QAccessible::queryAccessibleInterface(
            seventhslide::test::visible_named(w.dialog, QString::fromLatin1(name))));
    };
    const auto open = [](QAccessibleInterface* told) { return told->state().selected != 0; };
    auto* home = tab("slideEditorTab_home");
    auto* insert = tab("slideEditorTab_insert");
    CHECK(insert->role() == QAccessible::PageTab);
    CHECK(insert->text(QAccessible::Name) == QStringLiteral("Insert"));
    CHECK(open(home));
    CHECK_FALSE(open(insert));
    REQUIRE(insert->actionInterface() != nullptr);
    insert->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
    CHECK(w.state->property("ribbonTab").toString() == QStringLiteral("insert"));
    CHECK_FALSE(open(home));
    CHECK(open(insert));
}

TEST_CASE("A screen reader hears what the slide editor's fields are", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Card");
    CHECK(told(w.control("slideEditorName")) == QStringLiteral("Name"));

    REQUIRE(w.objects()->insert(QStringLiteral("table")).isEmpty());
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("table_columns"), 2).isEmpty());
    QStringList cells;
    for (QQuickItem* cell : w.item("sideTableCells")->childItems()) {
        if (cell->property("index").isValid()) {
            cells << told(cell);
        }
    }
    REQUIRE(cells.size() == 6);
    CHECK(cells.at(2) == QStringLiteral("Row 2, column 1"));
    CHECK(told(w.control("side_x")) == QStringLiteral("Position X"));
    CHECK(told(w.control("sideOpacity")) == QStringLiteral("Opacity"));
    CHECK(told(w.control("side_margin_top")) == QStringLiteral("Margins T"));
    CHECK(told(w.control("side_crop_bottom")) == QStringLiteral("Crop B"));
    CHECK(told(w.control("ribbonCueVerse")) == QStringLiteral("Verse"));
    CHECK(told(w.control("ribbonFontSize")) == QStringLiteral("Size"));
    CHECK(told(w.control("ribbonCaretChord")) == QStringLiteral("Chord"));

    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("transitions")));
    QStringList lengths;
    for (const auto* field : need_qml_object(w.dialog, "RibbonTransitions")->findChildren<QQuickItem*>()) {
        if (is_qml_type(field, "DurationField")) {
            lengths << told(field);
        }
    }
    lengths.sort();
    // A Freeform slide's and a background theme's, then the slide's and an object's own.
    const auto background = QStringLiteral("Background duration");
    const auto own = QStringLiteral("Duration");
    const auto loop = QStringLiteral("Video loop duration");
    CHECK(lengths == QStringList{background, background, own, own, loop, loop});

    REQUIRE(w.edit()->fields()->add(QStringLiteral("speaker")).isEmpty());
    REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
    auto* row = seventhslide::test::row_of(w.item("fieldsList"), 0);
    CHECK(told(row->findChild<QObject*>(QStringLiteral("fieldName"))) == QStringLiteral("Name"));
    CHECK(told(row->findChild<QObject*>(QStringLiteral("fieldValue"))) == QStringLiteral("speaker, value"));
}

// An indicator's own words say what is on: it has no weight, slant or underline.
TEST_CASE("Bold, italic and underline are for what paints them", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Card");
    auto* strip = w.item("ribbonTypeStrip");
    for (const char* type : {"text", "clock", "table"}) {
        INFO(type);
        REQUIRE(w.objects()->insert(QString::fromLatin1(type)).isEmpty());
        CHECK(strip->isEnabled());
    }
    REQUIRE(w.objects()->insert(QStringLiteral("indicator")).isEmpty());
    CHECK_FALSE(strip->isEnabled());
}

TEST_CASE("The ribbon's tabs and the sidebar's panes come and go without a warning", "[ui][slide-editor]")
{
    QStringList warnings;
    for (const char* theme : {"", "song", "bible", "bg"}) {
        CAPTURE(theme);
        EditorWindow w(&warnings);
        if (*theme != '\0') {
            w.open_theme(theme);
        } else {
            w.open_freeform("Card");
        }
        for (const char* tab : {"home", "insert", "slide", "transitions", "animations", "cues"}) {
            REQUIRE(w.state->setProperty("ribbonTab", QString::fromLatin1(tab)));
        }
        for (const char* pane : {"build", "notes", "properties"}) {
            REQUIRE(w.state->setProperty("sidebarTab", QString::fromLatin1(pane)));
        }
    }
    INFO(warnings.join(QStringLiteral("\n")).toStdString());
    CHECK(warnings.isEmpty());
}

TEST_CASE("The Insert tab adds a box for the stage message", "[ui][slide-editor][message]")
{
    EditorWindow w;
    const auto insert = [&w] {
        w.state->setProperty("ribbonTab", QStringLiteral("insert"));
        w.press("ribbonInsertMessage");
        CHECK(w.sel("type").toString() == QStringLiteral("text"));
        CHECK(w.sel("text").toString() == QStringLiteral("{alert-message}"));
        // It is not opened for typing, and one undo takes it back.
        CHECK_FALSE(w.state->property("textEditing").toBool());
        const auto count = w.objects()->canvasObjects().size();
        w.edit()->undo();
        CHECK(w.objects()->canvasObjects().size() == count - 1);
    };
    w.open_theme("song");
    insert();
    w.open_freeform("Card");
    insert();
}

TEST_CASE("The ribbon and sidebar edit a theme element", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_theme("song", "te_lyrics");
    REQUIRE(w.state->property("selBinding").toString() == QStringLiteral("lyrics"));

    // The ribbon styles the box, though it has no words until a song fills it.
    for (const char* flag : {"bold", "italic", "underline"}) {
        w.strip("ribbonTypeStrip", flag);
    }
    CHECK(w.sel("bold").toBool());
    CHECK(w.sel("italic").toBool());
    CHECK(w.sel("underline").toBool());
    w.strip("ribbonTypeStrip", "bold");  // a toggle
    CHECK_FALSE(w.sel("bold").toBool());
    CHECK(w.sel("italic").toBool());

    // The element's own fields, by the names the sections write them with.
    w.pick("sideRule", QStringLiteral("first"));
    w.toggle("sideShowChords");
    w.pick("sideChordShapes", QStringLiteral("capo"));
    CHECK(w.sel("rule").toString() == QStringLiteral("first"));
    CHECK(w.sel("show_chords").toBool());
    CHECK(w.sel("chord_shapes").toString() == QStringLiteral("capo"));

    // A theme-wide setting, from the Lines section.
    w.commit("sideFollowLines", 2);
    CHECK(w.edit()->theme()->settings().value(QStringLiteral("follow_lines")).toInt() == 2);
    CHECK(w.edit()->property("dirty").toBool());
}

TEST_CASE("A lyrics or passage box's slides break to fit, by count or as another output's",
          "[ui][slide-editor][slide_breaks]")
{
    EditorWindow w;
    const auto choices = [&w](const char* name) {
        return values_of(w.control(name)->property("options").toList(), "value");
    };
    const auto setting = [&w](const char* key) {
        return w.edit()->theme()->settings().value(QString::fromLatin1(key));
    };
    const QString fit = QStringLiteral("fit");
    const QString fixed = QStringLiteral("fixed");
    const QString output = QStringLiteral("output");
    w.open_theme("song", "te_lyrics");
    CHECK(w.shown("sideSongBreaks").toString() == fit);
    CHECK(w.visible("sideFluid"));
    CHECK_FALSE(w.visible("sideFollowLines"));
    CHECK_FALSE(w.visible("sideSongBreaksOutput"));
    CHECK(choices("sideSongBreaks") == QStringList{fit, fixed});  // no other output

    auto* outputs = w.facade.library_show().outputSettings();
    QStringList ids;
    for (const auto& name : {QStringLiteral("Stage"), QStringLiteral("Band")}) {
        ids.push_back(outputs->createOutput(name).value(QStringLiteral("id")).toString());
        REQUIRE_FALSE(ids.back().isEmpty());
    }
    CHECK(choices("sideSongBreaks") == QStringList{fit, fixed, output});

    w.pick("sideSongBreaks", fixed);
    CHECK(w.visible("sideFollowLines"));
    CHECK(w.visible("sideActiveLinesOnly"));
    CHECK(w.visible("sideNoMixedTops"));
    CHECK(setting("follow_lines").toInt() == 2);
    // Picked again, it keeps its count.
    w.commit("sideFollowLines", 3);
    w.pick("sideSongBreaks", fixed);
    CHECK(setting("follow_lines").toInt() == 3);

    w.pick("sideSongBreaks", output);
    CHECK(w.visible("sideSongBreaksOutput"));
    CHECK_FALSE(w.visible("sideFollowLines"));
    CHECK_FALSE(w.visible("sideNoMixedTops"));
    CHECK(w.visible("sideFluid"));  // the gap between verses needs it
    CHECK(choices("sideSongBreaksOutput") == ids);
    CHECK(setting("slide_breaks_from").toString() == ids[0]);
    CHECK(setting("follow_lines").toInt() == 0);
    // One step to undo.
    REQUIRE(w.edit()->undo().isEmpty());
    CHECK(w.shown("sideSongBreaks").toString() == fixed);
    CHECK(setting("follow_lines").toInt() == 3);
    REQUIRE(w.edit()->redo().isEmpty());

    w.pick("sideSongBreaksOutput", ids[1]);
    REQUIRE(w.edit()->save().isEmpty());
    const auto& main = w.facade.library_show().session().outputs().front();
    CHECK(main.song_themes.front().style.value("slide_breaks_from", "") == ids[1].toStdString());

    // An output that is gone is still shown as followed, to pick another.
    w.open_theme("song", "te_lyrics");
    CHECK(w.shown("sideSongBreaksOutput").toString() == ids[1]);
    w.edit()->theme()->setSetting(QStringLiteral("slide_breaks_from"), QStringLiteral("out-gone"));
    CHECK(w.shown("sideSongBreaks").toString() == output);
    CHECK(choices("sideSongBreaksOutput") == QStringList{QStringLiteral("out-gone")} + ids);
    w.pick("sideSongBreaks", fit);
    CHECK(setting("slide_breaks_from").toString().isEmpty());
    CHECK(choices("sideSongBreaksOutput") == ids);

    // Each theme's own; a passage has no lines to count.
    w.open_theme("bible", "te_bible_text");
    REQUIRE(w.state->property("selBinding").toString() == QStringLiteral("bible_text"));
    CHECK(w.shown("sideBibleBreaks").toString() == fit);
    CHECK(choices("sideBibleBreaks") == QStringList{fit, output});
    w.pick("sideBibleBreaks", output);
    CHECK(w.visible("sideBibleBreaksOutput"));
    CHECK(w.shown("sideBibleBreaksOutput").toString() == ids[0]);
}

TEST_CASE("Insert places an upcoming lines box, set in its sidebar section", "[ui][slide-editor][upcoming]")
{
    EditorWindow w;
    w.open_theme("song");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("insert")));
    REQUIRE(w.visible("ribbonInsertUpcoming"));
    w.press("ribbonInsertUpcoming");
    REQUIRE(w.state->property("selBinding").toString() == QStringLiteral("upcoming"));
    CHECK(w.sel("next_shows").toString() == QStringLiteral("next_slide"));
    // The line count shows only for a box showing lines.
    CHECK_FALSE(w.visible("sideUpcomingCount"));
    w.pick("sideUpcomingShows", QStringLiteral("next_lines"));
    CHECK(w.visible("sideUpcomingCount"));
    w.commit("sideUpcomingCount", 3);
    CHECK(w.sel("next_shows").toString() == QStringLiteral("next_lines"));
    CHECK(w.sel("next_count").toInt() == 3);

    // In a Bible design it counts verses.
    w.open_theme("bible");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("insert")));
    REQUIRE(w.visible("ribbonInsertUpcoming"));
    w.press("ribbonInsertUpcoming");
    REQUIRE(w.state->property("selBinding").toString() == QStringLiteral("upcoming"));
    const auto options = w.control("sideUpcomingShows")->property("options").toList();
    REQUIRE(options.size() == 2);
    CHECK(options[1].toMap().value(QStringLiteral("label")).toString() == QStringLiteral("Next verses"));
    w.pick("sideUpcomingShows", QStringLiteral("next_lines"));
    CHECK(w.visible("sideUpcomingCount"));
}

TEST_CASE("The sidebar sets the conditions a theme's element shows on", "[ui][slide-editor][conditions]")
{
    EditorWindow w;
    w.open_theme("song");
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    w.exposed();
    const auto stored = [&w] { return w.sel("conditions").toMap(); };
    const auto listed = [&](int at) { return stored().value(QStringLiteral("list")).toList().value(at).toMap(); };
    const auto count = [&] { return stored().value(QStringLiteral("list")).toList().size(); };
    /// The control ``name`` of condition ``at``.
    const auto part = [&](int at, const char* name) {
        QCoreApplication::processEvents();
        const auto rows = visible_qml_items_of(w.dialog, "SidebarConditionRow");
        INFO("condition " << at << ", " << name);
        REQUIRE(at < rows.size());
        return need(rows.at(at)->findChild<QQuickItem*>(QString::fromLatin1(name)));
    };
    const auto pick = [](QObject* field, const char* value) {
        REQUIRE(QMetaObject::invokeMethod(field, "picked", Q_ARG(QVariant, QString::fromLatin1(value))));
    };

    const auto selected = [&](int at) {
        return visible_qml_items_of(w.dialog, "SidebarConditionRow").at(at)->property("selected").toBool();
    };
    // With none, there is only adding one.
    CHECK_FALSE(w.item("sideConditionRemove")->isEnabled());

    // One added is picked, its values open: searched by typing, Return picks.
    w.press("sideConditionAdd");
    REQUIRE(count() == 1);
    REQUIRE(QTest::qWaitFor([&] { return part(0, "sideConditionValue")->property("open").toBool(); }));
    for (const char c : std::string("verse num")) {
        QTest::keyClick(w.window, c);
    }
    QTest::keyClick(w.window, Qt::Key_Return);
    REQUIRE(count() == 1);
    CHECK(listed(0) == QVariantMap{{"value", "current-verse-num"}, {"compare", "is"}, {"to", "1"}});
    CHECK_FALSE(w.item("sideConditionsAny")->isEnabled());

    REQUIRE(QMetaObject::invokeMethod(part(0, "sideConditionNumber"), "commit", Q_ARG(double, 2)));
    pick(part(0, "sideConditionCompare"), "more");
    CHECK(listed(0) == QVariantMap{{"value", "current-verse-num"}, {"compare", "more"}, {"to", "2"}});
    // Nothing to compare with: no field for it.
    pick(part(0, "sideConditionCompare"), "empty");
    CHECK_FALSE(part(0, "sideConditionNumber")->isVisible());
    CHECK_FALSE(part(0, "sideConditionText")->isVisible());

    // A second, and whether either is enough.
    w.press("sideConditionAdd");
    REQUIRE(count() == 2);
    CHECK(selected(1));
    REQUIRE(QTest::qWaitFor([&] { return part(1, "sideConditionValue")->property("open").toBool(); }));
    QTest::keyClick(w.window, Qt::Key_Escape);
    pick(part(1, "sideConditionValue"), "current-verse-type");
    CHECK(part(1, "sideConditionChoice")->property("options").toList().size() == 8);
    pick(part(1, "sideConditionChoice"), "Chorus");
    CHECK(listed(1).value("to").toString() == QStringLiteral("Chorus"));
    CHECK_FALSE(stored().value(QStringLiteral("any")).toBool());
    REQUIRE(QMetaObject::invokeMethod(w.control("sideConditionsAny"), "chosen", Q_ARG(int, 1)));
    CHECK(stored().value(QStringLiteral("any")).toBool());

    // Another value starts its condition again.
    pick(part(0, "sideConditionValue"), "song-title");
    CHECK(listed(0) == QVariantMap{{"value", "song-title"}, {"compare", "not_empty"}, {"to", ""}});
    pick(part(0, "sideConditionCompare"), "contains");
    // The keys in a condition's field pick it, and so does a press in it.
    auto* text = part(0, "sideConditionText");
    REQUIRE(QMetaObject::invokeMethod(text, "focusInput"));
    for (const char c : std::string("hope")) {
        QTest::keyClick(w.window, c);
    }
    CHECK(selected(0));
    auto* second = visible_qml_items_of(w.dialog, "SidebarConditionRow").at(1);
    seventhslide::test::click(w.window, seventhslide::test::point_in(second, [](QSizeF size) {
        return QPointF(2, size.height() - 2);
    }));
    CHECK(selected(1));
    CHECK_FALSE(selected(0));
    // What is typed stays with its condition as the other is removed.
    w.press("sideConditionRemove");
    REQUIRE(count() == 1);
    CHECK(selected(0));
    CHECK(listed(0) == QVariantMap{{"value", "song-title"}, {"compare", "contains"}, {"to", "hope"}});

    // One undo step each.
    REQUIRE(w.edit()->undo().isEmpty());
    CHECK(count() == 2);
    REQUIRE(w.edit()->redo().isEmpty());

    w.press("sideConditionRemove");
    CHECK(count() == 0);
    CHECK_FALSE(w.item("sideConditionRemove")->isEnabled());
}

TEST_CASE("A song theme's copyright notices show on the song's copyright setting", "[ui][slide-editor][conditions]")
{
    EditorWindow w;
    w.open_theme("song");
    for (const auto& [ctx, notice] : {std::pair{"song", "te_copyright"}, std::pair{"titles", "te_title_copyright"}}) {
        INFO("context " << ctx);
        w.edit()->setContext(QString::fromLatin1(ctx));
        w.objects()->selectObject(QString::fromLatin1(notice));
        QCoreApplication::processEvents();
        const auto rows = visible_qml_items_of(w.dialog, "SidebarConditionRow");
        REQUIRE(rows.size() == 1);
        CHECK(rows[0]->findChild<QObject*>(QStringLiteral("sideConditionValue"))->property("text").toString()
              == QStringLiteral("Copyright on screen"));
    }
}

TEST_CASE("Conditions that cannot be read are said to be, and can be removed", "[ui][slide-editor][conditions]")
{
    EditorWindow w;
    const auto theme = seventhslide::test::make_theme(
        *w.facade.library_show().themes(), QStringLiteral("song"), QStringLiteral("Damaged"),
        {{QStringLiteral("elements"),
          QVariantMap{{QStringLiteral("song"),
                       QVariantList{QVariantMap{{QStringLiteral("id"), QStringLiteral("te9")},
                                                {QStringLiteral("type"), QStringLiteral("text")},
                                                {QStringLiteral("text"), QStringLiteral("Notice")},
                                                {QStringLiteral("w"), 400},
                                                {QStringLiteral("h"), 100},
                                                {QStringLiteral("conditions"), QStringLiteral("damaged")}}}}}}});
    REQUIRE(w.edit()->openTheme(nullptr, first_output_id(w.facade), QStringLiteral("song"), theme));
    w.objects()->selectObject(QStringLiteral("te9"));
    QCoreApplication::processEvents();
    const auto rows = visible_qml_items_of(w.dialog, "SidebarConditionRow");
    REQUIRE(rows.size() == 1);
    CHECK(rows[0]->findChild<QObject*>(QStringLiteral("sideConditionValue"))->property("text").toString()
          == QStringLiteral("Unreadable condition"));
    CHECK_FALSE(w.item("sideConditionAdd")->isEnabled());
    w.press("sideConditionRemove");
    CHECK(w.sel("conditions").toMap().value(QStringLiteral("list")).toList().isEmpty());
}

TEST_CASE("A theme's own elements can ignore Blank", "[ui][slide-editor]")
{
    EditorWindow w;
    const auto ignores = [&w] {
        return w.sel("ignore_blank").toBool();
    };
    for (const auto& [kind, body] : {std::pair{"song", "te_lyrics"}, std::pair{"bible", "te_bible_text"}}) {
        INFO("theme " << kind);
        w.open_theme(kind);
        REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
        REQUIRE(w.visible("sideIgnoreBlank"));
        REQUIRE_FALSE(ignores());
        w.toggle("sideIgnoreBlank");
        CHECK(ignores());
        CHECK(w.control("sideIgnoreBlank")->property("checked").toBool());

        // What plays always goes.
        w.objects()->selectObject(QString::fromLatin1(body));
        REQUIRE(w.state->property("hasSel").toBool());
        CHECK_FALSE(w.visible("sideIgnoreBlank"));
        REQUIRE(w.edit()->save().isEmpty());
    }

    // A Freeform slide is not a theme.
    w.open_freeform("Card");
    REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
    CHECK_FALSE(w.visible("sideIgnoreBlank"));
}

TEST_CASE("The sidebar sets a Freeform indicator's label gap", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Card");
    auto* cues = w.edit()->cues();
    // Two labelled cues, so the indicator shows two labels with a gap between.
    REQUIRE(cues->setLineControl(true).isEmpty());
    cues->select(0);
    REQUIRE(cues->setVerse(QStringLiteral("Verse"), 1).isEmpty());
    REQUIRE(cues->insert(QStringLiteral("Chorus line")).isEmpty());
    cues->select(1);
    REQUIRE(cues->setVerse(QStringLiteral("Chorus"), 1).isEmpty());
    REQUIRE(w.objects()->insert(QStringLiteral("indicator")).isEmpty());
    REQUIRE(w.state->property("selType").toString() == QStringLiteral("indicator"));
    CHECK_THAT(w.shown("sideIndicatorGap").toDouble(), WithinAbs(1.0, 1e-9));

    w.commit("sideIndicatorGap", 0.6);

    CHECK_THAT(w.sel("indicator_gap").toDouble(), WithinAbs(0.6, 1e-9));
    CHECK_THAT(w.shown("sideIndicatorGap").toDouble(), WithinAbs(0.6, 1e-9));
    // The stage draws the new gap: a 60% space between the labels.
    const auto objects = w.objects()->canvasObjects();
    REQUIRE(objects.size() == 1);
    const auto text = objects.front().toMap().value(QStringLiteral("text")).toString();
    CHECK(text.contains(QStringLiteral("C1")));
    CHECK(text.contains(QStringLiteral("<size=60> </size>")));
}

TEST_CASE("The sidebar sets which verses an indicator shows and how", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_theme("song");
    // Text options starts folded.
    REQUIRE(w.state->setProperty("sectionClosed", QVariantMap{}));
    call(w.state, "insert", QStringLiteral("indicator"), QString());
    CHECK(w.shown("sideIndicatorShows").toString() == QStringLiteral("all"));
    CHECK(w.visible("sideIndicatorGap"));
    // A theme set to All verses has no use for it.
    QObject* fallback = w.control("sideIndicatorFallback");
    CHECK_FALSE(fallback->property("visible").toBool());

    w.pick("sideIndicatorShows", QStringLiteral("next"));
    CHECK(fallback->property("visible").toBool());
    w.pick("sideIndicatorLabel", QStringLiteral("name"));
    CHECK(w.sel("indicator_shows").toString() == QStringLiteral("next"));
    CHECK(w.sel("indicator_label").toString() == QStringLiteral("name"));
    // One verse has no gap to set.
    CHECK_FALSE(w.visible("sideIndicatorGap"));

    w.pick("sideIndicatorShows", QStringLiteral("slide_number"));
    CHECK_FALSE(w.visible("sideIndicatorLabel"));
    CHECK_FALSE(fallback->property("visible").toBool());
}

TEST_CASE("The Fields window types a token at the caret and makes a field of a selection",
          "[ui][slide-editor][fields]")
{
    EditorWindow w;
    w.open_freeform("Card");
    w.add_text(QStringLiteral("Welcome"));
    REQUIRE(w.edit()->fields()->add(QStringLiteral("speaker")).isEmpty());
    REQUIRE(w.edit()->fields()->set(QStringLiteral("speaker"), QStringLiteral("Dan")).isEmpty());

    // Typing into the box, the caret at its end; the window opens over it.
    auto* text_edit = w.begin_typing();
    REQUIRE(text_edit->setProperty("cursorPosition", 7));
    REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
    QObject* fields = need_qml_object(w.dialog, "FieldsWindow");
    REQUIRE(fields->property("open").toBool());
    REQUIRE(w.state->property("textEditing").toBool());

    // The row's + puts the token at the caret; the box is still being edited.
    auto* list = w.item("fieldsList");
    REQUIRE(list->property("count").toInt() == 1);
    QQuickItem* row = seventhslide::test::row_of(list, 0);
    CHECK(row->property("uses").toInt() == 0);
    QObject* plus = row->findChild<QObject*>(QStringLiteral("fieldInsert"));
    REQUIRE(plus->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(plus, "clicked"));
    CHECK(w.state->property("textEditDraft").toString() == QStringLiteral("Welcome{speaker}"));
    // The split arrow's other form hides the line when the field is empty.
    call(fields, "insertToken", QStringLiteral("speaker"), true);
    CHECK(w.state->property("textEditDraft").toString() == QStringLiteral("Welcome{speaker}{-speaker}"));

    // The Verse menu inserts at the caret too, and adds no field.
    CHECK(w.control("fieldsVerse")->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(w.control("fieldsNextVerseHidden"), "triggered"));
    CHECK(w.state->property("textEditDraft").toString()
          == QStringLiteral("Welcome{speaker}{-speaker}{-next-verse}"));

    // So does the organization's name, in either form.
    QObject* organization = w.control("fieldsOrganization");
    REQUIRE(QMetaObject::invokeMethod(organization, "menuClicked"));
    CHECK(organization->property("menuOpen").toBool());
    REQUIRE(QMetaObject::invokeMethod(w.control("fieldsInsertHidden"), "triggered"));
    CHECK_FALSE(organization->property("menuOpen").toBool());
    w.press("fieldsOrganization");
    CHECK(w.state->property("textEditDraft").toString()
          == QStringLiteral("Welcome{speaker}{-speaker}{-next-verse}{-organization-name}{organization-name}"));

    // From selection: the words selected become a field, their token in their place.
    REQUIRE(QMetaObject::invokeMethod(text_edit, "select", Q_ARG(int, 0), Q_ARG(int, 7)));
    REQUIRE(w.control("fieldsFromSelection")->property("enabled").toBool());
    w.press("fieldsFromSelection");
    CHECK(w.field_names() == std::vector<std::string>{"field-1", "speaker"});
    CHECK(w.edit()->fields()->list()->rowCount() == 2);
    CHECK(w.state->property("textEditDraft").toString()
          == QStringLiteral("{field-1}{speaker}{-speaker}{-next-verse}{-organization-name}{organization-name}"));
    CHECK(fields->property("selectedName").toString() == QStringLiteral("field-1"));

    // Saved, the box keeps the tokens and the field has the words.
    w.end_typing(true);
    CHECK(w.sel("text").toString()
          == QStringLiteral("{field-1}{speaker}{-speaker}{-next-verse}{-organization-name}{organization-name}"));
    CHECK(w.edit()->fields()->usage(QStringLiteral("speaker")) == 2);
    CHECK(w.edit()->fields()->usage(QStringLiteral("field-1")) == 1);
    // Each row of the window counts its own.
    const auto uses = [list](const char* name) {
        for (int i = 0; i < list->property("count").toInt(); ++i) {
            const QQuickItem* item = made_row(list, i);
            if (item != nullptr && item->property("name").toString() == QLatin1String(name)) {
                return item->property("uses").toInt();
            }
        }
        return -1;
    };
    CHECK(QTest::qWaitFor([&] { return uses("speaker") == 2 && uses("field-1") == 1; }, 5000));
    CHECK(w.edit()->freeform_editor().document().fields.at("field-1") == "Welcome");
}

TEST_CASE("Words drawn again while they are typed into leave the caret where it was",
          "[ui][slide-editor][fields]")
{
    EditorWindow w;
    w.open_freeform("Card");
    w.add_text(QStringLiteral("Welcome"));
    for (const char* name : {"date", "speaker"}) {
        REQUIRE(w.edit()->fields()->add(QString::fromLatin1(name)).isEmpty());
    }
    auto* words = w.begin_typing();
    REQUIRE(words->setProperty("cursorPosition", 3));
    REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
    auto* list = w.item("fieldsList");
    const auto draft = [&] { return w.state->property("textEditDraft").toString(); };
    const auto in_row = [&](int row, const char* name) {
        return need(seventhslide::test::row_of(list, row)->findChild<QObject*>(QString::fromLatin1(name)));
    };
    const auto rename = [&](int row, const char* to) {
        REQUIRE(QMetaObject::invokeMethod(in_row(row, "fieldName"), "committed", Q_ARG(QString, QString::fromLatin1(to))));
        QCoreApplication::processEvents();
    };

    SECTION("a name refused")
    {
        rename(1, "date");
        CHECK(w.field_names() == std::vector<std::string>{"date", "speaker"});
        CHECK(words->property("cursorPosition").toInt() == 3);
        REQUIRE(QMetaObject::invokeMethod(in_row(1, "fieldInsert"), "clicked"));
        CHECK(draft() == QStringLiteral("Wel{speaker}come"));
    }
    SECTION("a new field, then its name")
    {
        w.press("fieldsNew");
        QCoreApplication::processEvents();
        CHECK(words->property("cursorPosition").toInt() == 3);
        rename(1, "guest");
        CHECK(w.field_names() == std::vector<std::string>{"date", "guest", "speaker"});
        CHECK(words->property("cursorPosition").toInt() == 3);
        REQUIRE(QMetaObject::invokeMethod(in_row(1, "fieldInsert"), "clicked"));
        CHECK(draft() == QStringLiteral("Wel{guest}come"));
    }
    SECTION("a field named afresh, or gone, on both sides of the caret")
    {
        REQUIRE(QMetaObject::invokeMethod(in_row(1, "fieldInsert"), "clicked"));
        REQUIRE(words->setProperty("cursorPosition", 0));
        REQUIRE(QMetaObject::invokeMethod(in_row(1, "fieldInsert"), "clicked"));
        REQUIRE(draft() == QStringLiteral("{speaker}Wel{speaker}come"));
        REQUIRE(words->setProperty("cursorPosition", 11));
        SECTION("named afresh")
        {
            rename(1, "who");
            REQUIRE(draft() == QStringLiteral("{who}Wel{who}come"));
            CHECK(words->property("cursorPosition").toInt() == 7);
        }
        SECTION("gone")
        {
            w.dialog->forceActiveFocus();
            need_qml_object(w.dialog, "FieldsWindow")->setProperty("selectedName", QStringLiteral("speaker"));
            w.press("fieldsDelete");
            QCoreApplication::processEvents();
            REQUIRE(draft() == QStringLiteral("Welcome"));
            CHECK(words->property("cursorPosition").toInt() == 2);
        }
    }
    SECTION("a field selected at the end, then gone")
    {
        REQUIRE(words->setProperty("cursorPosition", 7));
        REQUIRE(QMetaObject::invokeMethod(in_row(1, "fieldInsert"), "clicked"));
        REQUIRE(draft() == QStringLiteral("Welcome{speaker}"));
        REQUIRE(QMetaObject::invokeMethod(words, "select", Q_ARG(int, 7), Q_ARG(int, 16)));
        need_qml_object(w.dialog, "FieldsWindow")->setProperty("selectedName", QStringLiteral("speaker"));
        w.press("fieldsDelete");
        QCoreApplication::processEvents();
        REQUIRE(draft() == QStringLiteral("Welcome"));
        CHECK(w.state->property("editSelStart").toInt() == 7);
        CHECK(w.state->property("editSelEnd").toInt() == 7);
    }
    SECTION("a field named afresh before the words selected")
    {
        REQUIRE(words->setProperty("cursorPosition", 0));
        REQUIRE(QMetaObject::invokeMethod(in_row(1, "fieldInsert"), "clicked"));
        REQUIRE(draft() == QStringLiteral("{speaker}Welcome"));
        REQUIRE(QMetaObject::invokeMethod(words, "select", Q_ARG(int, 9), Q_ARG(int, 12)));
        REQUIRE(words->property("selectedText").toString() == QStringLiteral("Wel"));
        rename(1, "who");
        REQUIRE(draft() == QStringLiteral("{who}Welcome"));
        CHECK(words->property("selectedText").toString() == QStringLiteral("Wel"));
        CHECK(w.state->property("editSelStart").toInt() == 5);
        CHECK(w.state->property("editSelEnd").toInt() == 8);
    }
    SECTION("a style on all the words")
    {
        w.strip("ribbonTypeStrip", "bold");
        QCoreApplication::processEvents();
        CHECK(words->property("cursorPosition").toInt() == 3);
        CHECK(w.state->property("editSelStart").toInt() == 3);
    }
    SECTION("words selected, and let go again")
    {
        w.exposed()->requestActivate();
        // The card takes the focus as it opens.
        QCoreApplication::processEvents();
        words->forceActiveFocus();
        REQUIRE(QTest::qWaitFor([&] { return words->hasActiveFocus(); }, 5000));
        REQUIRE(QMetaObject::invokeMethod(words, "select", Q_ARG(int, 0), Q_ARG(int, 3)));
        REQUIRE(words->setProperty("cursorPosition", 5));
        w.dialog->forceActiveFocus();
        rename(1, "guest");
        CHECK(words->property("cursorPosition").toInt() == 5);
        CHECK(words->property("selectedText").toString().isEmpty());
        CHECK(w.state->property("editSelEnd").toInt() == 5);
    }
    SECTION("words made a field")
    {
        REQUIRE(QMetaObject::invokeMethod(words, "select", Q_ARG(int, 0), Q_ARG(int, 7)));
        w.dialog->forceActiveFocus();
        w.press("fieldsFromSelection");
        QCoreApplication::processEvents();
        REQUIRE(draft() == QStringLiteral("{field-1}"));
        CHECK(words->property("selectedText").toString().isEmpty());
        REQUIRE(QMetaObject::invokeMethod(in_row(0, "fieldInsert"), "clicked"));
        CHECK(draft() == QStringLiteral("{field-1}{date}"));
    }
}

TEST_CASE("The Fields window's menus are worked while a box is typed into", "[ui][slide-editor][fields]")
{
    EditorWindow w;
    auto* quick = w.exposed();
    activate(quick);
    w.open_freeform("Card");
    w.add_text(QStringLiteral("Welcome"));
    for (const char* name : {"date", "speaker"}) {
        REQUIRE(w.edit()->fields()->add(QString::fromLatin1(name)).isEmpty());
    }
    auto* words = w.begin_typing();
    REQUIRE(words->setProperty("cursorPosition", 7));
    REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
    seventhslide::test::laid_out(quick);
    const auto draft = [&] { return w.state->property("textEditDraft").toString(); };
    const auto menu_row = [&](const char* label) {
        auto* row = seventhslide::test::visible_text_under(quick->contentItem(), QString::fromLatin1(label));
        INFO("menu row " << label);
        REQUIRE(row != nullptr);
        return row;
    };

    // Verse: a token picked goes in at the caret, and the box has the keys again.
    words->forceActiveFocus();
    auto* verse = w.item("fieldsVerse");
    const auto verse_open = [&] { return verse->property("menuOpen").toBool(); };
    seventhslide::test::click(quick, seventhslide::test::centre_of(verse));
    CHECK(verse_open());
    seventhslide::test::click(quick, seventhslide::test::centre_of(
                                         menu_row("next-verse, hiding the line on the last verse")));
    CHECK_FALSE(verse_open());
    CHECK(words->hasActiveFocus());
    CHECK(draft() == QStringLiteral("Welcome{-next-verse}"));
    seventhslide::test::works_its_menu(quick, verse, verse_open);

    // One Insert menu for all the rows: a row's own arrow closes it, another's
    // moves it there (one above it: the menu covers those below).
    auto* list = w.item("fieldsList");
    const auto plus = [&](int row) {
        return seventhslide::test::row_of(list, row)->findChild<QQuickItem*>(QStringLiteral("fieldInsert"));
    };
    const auto press_arrow = [&](int row) {
        seventhslide::test::click(quick, seventhslide::test::point_in(plus(row), [](QSizeF size) {
                                      return QPointF(size.width() - 4, size.height() / 2);
                                  }));
    };
    const auto open_on = [&](int row) { return plus(row)->property("menuOpen").toBool(); };
    press_arrow(1);
    CHECK(open_on(1));
    press_arrow(1);
    CHECK_FALSE(open_on(1));
    press_arrow(1);
    press_arrow(0);
    CHECK_FALSE(open_on(1));
    CHECK(open_on(0));
    seventhslide::test::click(quick, seventhslide::test::centre_of(
                                         menu_row("Insert, hiding the line when empty")));
    CHECK_FALSE(open_on(0));
    CHECK(draft() == QStringLiteral("Welcome{-next-verse}{-date}"));
}

TEST_CASE("A theme's Fields window lists the service's tokens, read-only", "[ui][slide-editor][fields]")
{
    EditorWindow w;
    seventhslide::model::Song song;
    song.title = "Hymn";
    song.songbooks = {{"<b>Hymnal", "1", {}}};
    REQUIRE(w.facade.song_repo()->insert(song) > 0);
    w.facade.refresh_library();
    w.open_theme("song");
    CHECK_FALSE(w.visible("slideEditorFields"));
    REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
    QObject* fields = need_qml_object(w.dialog, "FieldsWindow");
    REQUIRE(fields->property("open").toBool());
    REQUIRE(fields->property("tokensOnly").toBool());
    CHECK_FALSE(w.visible("fieldsNew"));

    auto* list = w.item("fieldsList");
    // One row per built-in token, and per token of a songbook.
    const auto names = seventhslide::theme::token_names(seventhslide::theme::ElementContext::Song, {"<b>Hymnal"});
    REQUIRE(list->property("count").toInt() == static_cast<int>(names.size()));
    const auto* row = seventhslide::test::row_of(list, 0);
    CHECK(row->findChild<QObject*>(QStringLiteral("tokenName"))->property("text").toString() == QStringLiteral("song-title"));
    CHECK_FALSE(row->findChild<QObject*>(QStringLiteral("fieldName"))->property("visible").toBool());
    QObject* plus = row->findChild<QObject*>(QStringLiteral("fieldInsert"));
    CHECK_FALSE(plus->property("enabled").toBool());

    // Typing into a static box of the theme, the + puts the token at the caret.
    REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));  // closes nothing; the window stays
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    w.begin_typing();
    REQUIRE(plus->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(plus, "clicked"));
    CHECK(w.state->property("textEditDraft").toString().contains(QStringLiteral("{song-title}")));

    // A songbook's token shows the book's name as it is written.
    const auto book = std::ranges::find_if(
        names, [](const std::string& name) { return name.find("<b>Hymnal") != std::string::npos; });
    REQUIRE(book != names.end());
    const auto index = static_cast<int>(book - names.begin());
    REQUIRE(QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, index), Q_ARG(int, 0)));
    CHECK(seventhslide::test::marks_as_written(seventhslide::test::row_of(list, index))
          == QStringList{QString::fromStdString(*book)});
}

TEST_CASE("The Fields window adds and deletes fields", "[ui][slide-editor][fields]")
{
    EditorWindow w;
    w.open_freeform("Card");
    REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
    QObject* fields = need_qml_object(w.dialog, "FieldsWindow");
    REQUIRE(fields->property("open").toBool());

    w.press("fieldsNew");
    QTest::qWait(50);  // the list makes its row
    CHECK(w.field_names() == std::vector<std::string>{"field-1"});
    CHECK(fields->property("selectedName").toString() == QStringLiteral("field-1"));
    REQUIRE(w.control("slideEditorFields")->property("label").toString() == QStringLiteral("Fields · 1"));

    // The row: its name and value fields, and its + greyed while no box is
    // being typed into. (A list's rows are reached by index, not as children.)
    auto* list = w.item("fieldsList");
    REQUIRE(list->property("count").toInt() == 1);
    QQuickItem* row = seventhslide::test::row_of(list, 0);
    CHECK(row->findChild<QObject*>(QStringLiteral("fieldName"))->property("text").toString() == QStringLiteral("field-1"));
    CHECK_FALSE(row->findChild<QObject*>(QStringLiteral("fieldInsert"))->property("enabled").toBool());
    CHECK_FALSE(w.control("fieldsFromSelection")->property("enabled").toBool());

    w.press("fieldsDelete");
    CHECK(w.field_names().empty());
    CHECK(fields->property("selectedName").toString().isEmpty());
}

TEST_CASE("A Freeform slide comes in by its gallery choice, from its side", "[ui][slide-editor][transition]")
{
    EditorWindow w;
    w.open_freeform("Card");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("transitions")));
    const auto bg = [&w](const char* key) {
        return w.edit()->slides()->background().value(QString::fromLatin1(key)).toString();
    };
    CHECK(bg("slide_transition_type") == QStringLiteral("cut"));
    w.pick("ribbonSlideChange", QStringLiteral("wipe"));
    w.pick("ribbonSlideChangeDirection", QStringLiteral("left"));
    w.commit("ribbonSlideChangeMs", 750);
    CHECK(bg("slide_transition_type") == QStringLiteral("wipe"));
    CHECK(bg("slide_transition_direction") == QStringLiteral("left"));
    CHECK(w.edit()->slides()->background().value(QStringLiteral("slide_transition_ms")).toInt() == 750);
}

TEST_CASE("The Animations tab and the Build pane make a slide's builds", "[ui][slide-editor][builds]")
{
    EditorWindow w;
    w.open_freeform("Card");
    const auto first = w.add_text(QStringLiteral("Welcome"));
    REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
    const auto second = w.sel("id").toString();
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("animations")));
    auto* anims = w.edit()->animations();
    const auto list = [anims] { return anims->list(); };
    const auto entry = [&](int i, const char* key) {
        return list().at(i).toMap().value(QString::fromLatin1(key));
    };

    // The gallery's pick on an object with none adds one, on a click.
    w.pick("ribbonAnimationEffect", QStringLiteral("fly_in"));
    REQUIRE(list().size() == 1);
    CHECK(entry(0, "objectId").toString() == second);
    CHECK(entry(0, "effect").toString() == QStringLiteral("fly_in"));
    CHECK(entry(0, "step").toInt() == 1);
    CHECK(w.control("ribbonAnimationDirection")->property("enabled").toBool());
    // The tab edits it.
    w.pick("ribbonAnimationDirection", QStringLiteral("up"));
    w.commit("ribbonAnimationMs", 900);
    w.commit("ribbonAnimationDelay", 200);
    CHECK(entry(0, "direction").toString() == QStringLiteral("up"));
    CHECK(entry(0, "durationMs").toInt() == 900);
    CHECK(entry(0, "delayMs").toInt() == 200);
    // Another pick changes its effect.
    w.pick("ribbonAnimationEffect", QStringLiteral("zoom"));
    REQUIRE(list().size() == 1);
    CHECK(entry(0, "effect").toString() == QStringLiteral("zoom"));
    CHECK_FALSE(w.control("ribbonAnimationDirection")->property("enabled").toBool());

    // The gallery shows one kind at a time: the current one's, or the one
    // switched to.
    const auto shown = [&] {
        return w.control("ribbonAnimationEffect")->property("options").toList().size();
    };
    // In, Show, Out.
    const auto kind = [&](int index) {
        REQUIRE(QMetaObject::invokeMethod(w.control("ribbonAnimationKind"), "chosen", Q_ARG(int, index)));
        CHECK(w.control("ribbonAnimationKind")->property("current").toInt() == index);
    };
    CHECK(shown() == 6);
    kind(1);
    CHECK(shown() == 2);
    kind(2);
    CHECK(shown() == 6);
    CHECK(w.control("ribbonAnimationEffect")->property("options").toList().front().toMap()
              .value(QStringLiteral("value")).toString() == QStringLiteral("disappear"));

    // The words come in after it, by the pane's order.
    w.objects()->selectObject(first);
    w.pick("ribbonAnimationEffect", QStringLiteral("fade"));
    REQUIRE(list().size() == 2);
    w.pick("ribbonAnimationStart", QStringLiteral("after_previous"));
    CHECK(entry(1, "trigger").toString() == QStringLiteral("after_previous"));
    CHECK(entry(1, "step").toInt() == 1);
    // Each is called by its object's kind and number, and its effect.
    CHECK(entry(0, "name").toString() == QStringLiteral("Shape 1"));
    CHECK(entry(0, "label").toString() == QStringLiteral("Zoom in"));
    CHECK(entry(1, "name").toString() == QStringLiteral("Text box 1"));
    CHECK(entry(1, "label").toString() == QStringLiteral("Fade in"));

    // An effect of another kind is one more build, picked; of its own kind,
    // the same one changed.
    w.pick("ribbonAnimationEffect", QStringLiteral("fade_out"));
    REQUIRE(list().size() == 3);
    CHECK(entry(2, "objectId").toString() == first);
    CHECK(w.state->property("currentAnimation").toMap().value(QStringLiteral("effect")).toString()
          == QStringLiteral("fade_out"));
    w.pick("ribbonAnimationEffect", QStringLiteral("wipe_out"));
    REQUIRE(list().size() == 3);
    CHECK(entry(1, "effect").toString() == QStringLiteral("fade"));
    CHECK(entry(2, "effect").toString() == QStringLiteral("wipe_out"));

    // The Build tab, which the Animations tab brought up, lists them; picking
    // one selects its object.
    CHECK(w.state->property("sidebarTab").toString() == QStringLiteral("build"));
    CHECK(w.visible("sideBuildPane"));
    call(w.state, "selectAnimation", list().at(0));
    CHECK(w.sel("id").toString() == second);
    // Reordered by the pane's drag: the words first, and the pick goes
    // with the one picked.
    auto* drag = need(w.state->property("buildDrag").value<QObject*>());
    REQUIRE(QMetaObject::invokeMethod(drag, "moved", Q_ARG(int, 1), Q_ARG(int, 0)));
    CHECK(entry(0, "objectId").toString() == first);
    const auto current = w.state->property("currentAnimation").toMap();
    CHECK(current.value(QStringLiteral("objectId")).toString() == second);
    CHECK(current.value(QStringLiteral("order")).toInt() == 2);

    // And by its arrows, no further than the ends.
    const auto press = [&](const char* button) {
        REQUIRE(w.control(button)->property("enabled").toBool());
        w.press(button);
    };
    press("sideBuildUp");
    CHECK(entry(0, "objectId").toString() == second);
    CHECK_FALSE(w.control("sideBuildUp")->property("enabled").toBool());
    press("sideBuildDown");
    press("sideBuildDown");
    CHECK(entry(2, "objectId").toString() == second);
    CHECK_FALSE(w.control("sideBuildDown")->property("enabled").toBool());

    // Played over the stage, and stopped.
    press("sideBuildPlay");
    CHECK(anims->playing());
    QTest::qWait(50);
    CHECK(w.visible("stageBuildPreview"));
    press("sideBuildPlay");
    CHECK_FALSE(anims->playing());

    // Removed.
    press("sideBuildRemove");
    REQUIRE(list().size() == 2);
    CHECK(entry(0, "objectId").toString() == first);
    CHECK(entry(1, "objectId").toString() == first);

    // Another tab has Properties back, and leaves Notes be.
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("home")));
    CHECK(w.state->property("sidebarTab").toString() == QStringLiteral("properties"));
    REQUIRE(w.state->setProperty("sidebarTab", QStringLiteral("notes")));
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("insert")));
    CHECK(w.state->property("sidebarTab").toString() == QStringLiteral("notes"));
}

TEST_CASE("A build dragged in the Build pane lands beside the row the pointer is on",
          "[ui][slide-editor][builds]")
{
    EditorWindow w;
    w.open_freeform("Card");
    constexpr int k_builds = 6;
    for (int i = 0; i < k_builds; ++i) {
        REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
        w.pick("ribbonAnimationEffect", QStringLiteral("fade"));
    }
    const auto id_at = [&](int i) {
        return w.edit()->animations()->list().at(i).toMap().value(QStringLiteral("objectId")).toString();
    };
    const QString first = id_at(0);
    const QString second = id_at(1);
    REQUIRE(w.state->setProperty("sidebarTab", QStringLiteral("build")));
    auto* list = w.item("sideBuildList");
    auto* drag = need(w.state->property("buildDrag").value<QObject*>());
    const auto row = [&](int i) { return made_row(list, i); };
    REQUIRE(QTest::qWaitFor([&] { return row(k_builds - 1) != nullptr; }));
    /// ``part`` of the way down row ``i``, in the window.
    const auto at = [&](int i, double part) {
        QQuickItem* item = need(row(i));
        return item->mapToScene(QPointF(item->width() / 2, item->height() * part)).toPoint();
    };

    QTest::mousePress(w.window, Qt::LeftButton, {}, at(0, 0.5));
    for (int i = 1; i < k_builds; ++i) {
        INFO("row " << i);
        QTest::mouseMove(w.window, at(i, 0.25));
        CHECK(drag->property("insertBefore").toInt() == i);
        QTest::mouseMove(w.window, at(i, 0.75));
        CHECK(drag->property("insertBefore").toInt() == i + 1);
    }
    QTest::mouseRelease(w.window, Qt::LeftButton, {}, at(k_builds - 1, 0.75));
    CHECK(id_at(0) == second);
    CHECK(id_at(k_builds - 1) == first);
}

TEST_CASE("The build picked stays the one edited, in a group and as it is moved", "[ui][slide-editor][builds]")
{
    EditorWindow w;
    w.open_freeform("Card");
    auto* anims = w.edit()->animations();
    const auto entry = [&](int i, const char* key) {
        return anims->list().at(i).toMap().value(QString::fromLatin1(key)).toString();
    };
    const auto picked = [&] { return w.state->property("currentAnimation").toMap().value(QStringLiteral("index")); };
    const auto press = [&](const char* button) {
        REQUIRE(w.control(button)->property("enabled").toBool());
        w.press(button);
    };
    const auto insert = [&] {
        REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
        return w.sel("id").toString();
    };
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("animations")));

    SECTION("Two objects at once: trying effects of a kind adds none")
    {
        const QString a = insert();
        const QString b = insert();
        w.objects()->selectIds({a, b});
        w.pick("ribbonAnimationEffect", QStringLiteral("fade"));
        w.pick("ribbonAnimationEffect", QStringLiteral("fade_out"));
        REQUIRE(anims->list().size() == 4);
        w.pick("ribbonAnimationEffect", QStringLiteral("fly_out"));
        w.pick("ribbonAnimationEffect", QStringLiteral("wipe_out"));
        REQUIRE(anims->list().size() == 4);
        CHECK(entry(3, "effect") == QStringLiteral("wipe_out"));
    }
    SECTION("A row of a grouped object is its own")
    {
        const QString a = insert();
        const QString b = insert();
        w.objects()->selectIds({a, b});
        w.pick("ribbonAnimationEffect", QStringLiteral("fade"));
        REQUIRE(w.objects()->group().isEmpty());
        for (int i : {1, 0}) {
            INFO("row " << i);
            call(w.state, "selectAnimation", anims->list().at(i));
            CHECK(picked().toInt() == i);
        }
        call(w.state, "selectAnimation", anims->list().at(1));
        const QString kept = entry(0, "objectId");
        press("sideBuildRemove");
        REQUIRE(anims->list().size() == 1);
        CHECK(entry(0, "objectId") == kept);
    }
    SECTION("Moved with no row clicked, and after another's object is gone")
    {
        const QString gone = insert();
        w.pick("ribbonAnimationEffect", QStringLiteral("fade"));
        const QString moved = insert();
        w.pick("ribbonAnimationEffect", QStringLiteral("fly_in"));
        w.pick("ribbonAnimationEffect", QStringLiteral("fly_out"));
        insert();
        w.pick("ribbonAnimationEffect", QStringLiteral("zoom"));
        w.objects()->selectObject(gone);
        REQUIRE(w.objects()->deleteSelected().isEmpty());
        REQUIRE(w.state->setProperty("selectedAnimation", QVariant()));
        w.objects()->selectObject(moved);
        REQUIRE(anims->list().size() == 3);
        CHECK(picked().toInt() == 0);
        press("sideBuildDown");
        press("sideBuildDown");
        CHECK(picked().toInt() == 2);
        CHECK(entry(2, "effect") == QStringLiteral("fly_in"));
        CHECK(entry(0, "effect") == QStringLiteral("fly_out"));
    }
}

// The length is written as its field is left, by when another build may be the
// one the tab edits.
TEST_CASE("A length being typed stays on its build, whatever is done next", "[ui][slide-editor][builds]")
{
    EditorWindow w;
    w.open_freeform("Card");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("animations")));
    auto* anims = w.edit()->animations();
    // The first shape comes in and goes out, both in half a second; the second
    // comes in between.
    REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
    const auto first = w.sel("id").toString();
    w.pick("ribbonAnimationEffect", QStringLiteral("fade"));
    REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
    w.pick("ribbonAnimationEffect", QStringLiteral("zoom"));
    w.commit("ribbonAnimationMs", 900);
    w.objects()->selectObject(first);
    w.pick("ribbonAnimationEffect", QStringLiteral("fade_out"));
    const auto lengths = [&] {
        QStringList all;
        for (const auto& build : anims->list()) {
            all << build.toMap().value(QStringLiteral("effect")).toString() + QLatin1Char(' ')
                       + build.toMap().value(QStringLiteral("durationMs")).toString();
        }
        return all.join(QStringLiteral(", ")).toStdString();
    };
    REQUIRE(lengths() == "fade 500, zoom 900, fade_out 500");

    auto* quick = w.exposed();
    activate(quick);
    auto* list = w.item("sideBuildList");
    /// Pick build ``row`` and type a length of two seconds, not left yet.
    const auto type_on = [&](int row) {
        call(w.state, "selectAnimation", anims->list().at(row));
        call(w.control("ribbonAnimationMs"), "focusInput");
        QTest::keyClick(quick, Qt::Key_A, Qt::ControlModifier);
        seventhslide::test::type_text(quick, QStringLiteral("2"));
    };
    // The editor has the keys after it, for Escape and Delete.
    const auto press_on = [&](QQuickItem* item) {
        QTest::mouseClick(quick, Qt::LeftButton, {}, seventhslide::test::centre_of(need(item)));
        CHECK(quick->activeFocusItem() == w.dialog);
    };
    const auto picked = [&] {
        return w.state->property("currentAnimation").toMap().value(QStringLiteral("effect")).toString();
    };

    SECTION("one as long picked")
    {
        type_on(0);
        press_on(seventhslide::test::row_of(list, 2));
        CHECK(lengths() == "fade 2000, zoom 900, fade_out 500");
        CHECK(picked() == QStringLiteral("fade_out"));
    }
    SECTION("one of another length picked")
    {
        type_on(0);
        press_on(seventhslide::test::row_of(list, 1));
        CHECK(lengths() == "fade 2000, zoom 900, fade_out 500");
        CHECK(picked() == QStringLiteral("zoom"));
    }
    SECTION("an effect of another kind added")
    {
        type_on(0);
        REQUIRE(QMetaObject::invokeMethod(w.control("ribbonAnimationKind"), "chosen", Q_ARG(int, 1)));
        seventhslide::test::laid_out(quick);
        press_on(seventhslide::test::visible_named(w.dialog, QStringLiteral("ribbonAnimationEffect_pulse")));
        CHECK(lengths() == "fade 2000, zoom 900, fade_out 500, pulse 500");
        CHECK(picked() == QStringLiteral("pulse"));
    }
    SECTION("moved past one of its object's")
    {
        w.commit("ribbonAnimationMs", 700);
        type_on(2);
        press_on(w.item("sideBuildUp"));
        CHECK(lengths() == "fade 500, fade_out 2000, zoom 900");
        CHECK(picked() == QStringLiteral("fade_out"));
    }
    SECTION("removed")
    {
        type_on(0);
        press_on(w.item("sideBuildRemove"));
        CHECK(lengths() == "zoom 900, fade_out 500");
    }
    SECTION("a row picked from the keyboard keeps the keys")
    {
        call(w.state, "selectAnimation", anims->list().at(0));
        auto* row = seventhslide::test::row_of(list, 1);
        auto* keys = need(row->property("rowKeys").value<QQuickItem*>());
        keys->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(quick, Qt::Key_Space);
        CHECK(picked() == QStringLiteral("zoom"));
        CHECK(keys->hasActiveFocus());
    }
}

// These take no keys as they are pressed: a number being typed is written where
// it belongs first, and words typed on the slide go on.
TEST_CASE("What is typed stays with what it was typed for as another is added or undone", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Card");
    const auto box = w.add_text(QStringLiteral("Welcome"));
    auto* quick = w.exposed();
    activate(quick);
    const auto press_on = [&](QQuickItem* item) {
        QTest::mouseClick(quick, Qt::LeftButton, {}, seventhslide::test::centre_of(need(item)));
    };
    const auto press_hint = [&](const char* hint) {
        for (QQuickItem* button : visible_qml_items_of(w.dialog, "AppButton")) {
            if (button->property("hint").toString() == QLatin1String(hint)) {
                press_on(button);
                return;
            }
        }
        FAIL("no button " << hint);
    };

    SECTION("a number, and a shape")
    {
        REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("insert")));
        REQUIRE(w.state->setProperty("sectionClosed", QVariantMap{}));
        seventhslide::test::laid_out(quick);
        const double full = w.sel("opacity").toDouble();
        call(w.control("sideOpacity"), "focusInput");
        QTest::keyClick(quick, Qt::Key_A, Qt::ControlModifier);
        seventhslide::test::type_text(quick, QStringLiteral("50"));
        press_on(visible_qml_items_of(w.item("ribbonInsertShape"), "Glyph").front());
        REQUIRE(w.sel("type").toString() == QStringLiteral("shape"));
        CHECK(quick->activeFocusItem() == w.dialog);
        CHECK_THAT(w.sel("opacity").toDouble(), WithinAbs(full, 1e-9));
        CHECK_THAT(w.canvas_object(box).value(QStringLiteral("opacity")).toDouble(), WithinAbs(0.5, 1e-9));
    }
    SECTION("a cue's number, and the cue undone")
    {
        auto* cues = w.edit()->cues();
        REQUIRE(cues->setLineControl(true).isEmpty());
        cues->select(0);
        REQUIRE(cues->setVerse(QStringLiteral("Verse"), 1).isEmpty());
        REQUIRE(cues->insert(QStringLiteral("two")).isEmpty());
        cues->select(0);
        REQUIRE(cues->insert(QStringLiteral("one more")).isEmpty());
        REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("cues")));
        call(w.control("ribbonCueNumber"), "focusInput");
        QTest::keyClick(quick, Qt::Key_A, Qt::ControlModifier);
        seventhslide::test::type_text(quick, QStringLiteral("7"));
        const auto codes = [&] { return values_of(cues->rows(), "code"); };
        // The number is the last thing done, and goes first.
        press_hint("Undo");
        CHECK(codes() == QStringList{"V1", "V1", "V1"});
        press_hint("Undo");
        CHECK(codes() == QStringList{"V1", "V1"});
        CHECK(quick->activeFocusItem() == w.dialog);
    }
    SECTION("the size of a word, and the typing ended")
    {
        // An edit to redo.
        REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("opacity"), 0.5).isEmpty());
        REQUIRE(w.edit()->undo().isEmpty());
        const double size = w.sel("font_size").toDouble();
        REQUIRE(size != 33);
        auto* words = w.begin_typing();
        REQUIRE(QMetaObject::invokeMethod(words, "select", Q_ARG(int, 0), Q_ARG(int, 3)));
        REQUIRE(w.state->property("rangeOpen").toBool());
        call(w.control("ribbonFontSize"), "focusInput");
        QTest::keyClick(quick, Qt::Key_A, Qt::ControlModifier);
        seventhslide::test::type_text(quick, QStringLiteral("33"));

        SECTION("by Undo, and done again")
        {
            press_hint("Undo");
            CHECK(w.edit()->canRedo());
            press_hint("Redo");
        }
        SECTION("by Redo")
        {
            press_hint("Redo");
        }
        SECTION("by a line to draw")
        {
            REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("insert")));
            seventhslide::test::laid_out(quick);
            press_on(visible_qml_items_of(w.item("ribbonInsertShape"), "Glyph").at(5));
            REQUIRE(w.state->property("drawTool").toString() == QStringLiteral("line"));
        }
        CHECK_FALSE(w.state->property("textEditing").toBool());
        CHECK_THAT(w.sel("font_size").toDouble(), WithinAbs(size, 1e-9));
        call(w.state, "beginTextEdit", w.selection());
        const auto size_at = [&](int at) {
            return call(w.state, "styleAtOffset", at).toMap().value(QStringLiteral("size")).toDouble();
        };
        CHECK_THAT(size_at(1), WithinAbs(33, 0.5));
        CHECK_THAT(size_at(5), WithinAbs(size, 0.5));
    }
    SECTION("words, and an effect")
    {
        auto* words = w.begin_typing();
        REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("animations")));
        seventhslide::test::laid_out(quick);
        REQUIRE(seventhslide::test::wait_until([&] { return words->hasActiveFocus(); }));
        press_on(seventhslide::test::visible_named(w.dialog, QStringLiteral("ribbonAnimationEffect_fade")));
        CHECK(w.edit()->animations()->list().size() == 1);
        CHECK(w.state->property("textEditing").toBool());
        CHECK(words->hasActiveFocus());
    }
}

TEST_CASE("Each build is a row of its click's number, its object and its effect",
          "[ui][slide-editor][builds]")
{
    EditorWindow w;
    w.open_freeform("Card");
    for (const char* trigger : {"with_previous", "on_click", "after_previous", "on_click"}) {
        REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
        w.pick("ribbonAnimationEffect", QStringLiteral("fade"));
        w.pick("ribbonAnimationStart", QString::fromLatin1(trigger));
    }
    REQUIRE(w.state->setProperty("sidebarTab", QStringLiteral("build")));
    auto* list = w.item("sideBuildList");
    const auto row = [&](int i) { return made_row(list, i); };
    REQUIRE(QTest::qWaitFor([&] { return row(3) != nullptr && row(3)->width() > 0; }));
    /// The text ``words`` shown in row ``i``.
    const auto text_in = [&](int i, const QString& words) {
        for (auto* item : row(i)->findChildren<QQuickItem*>()) {
            if (item->property("text").toString() == words && item->isVisible()) {
                return item;
            }
        }
        return static_cast<QQuickItem*>(nullptr);
    };
    // The first plays with the slide, before any click.
    const QStringList clicks{QStringLiteral("–"), QStringLiteral("#1"), QStringLiteral("#1"), QStringLiteral("#2")};
    const QList<bool> dimmed{true, false, true, false};
    for (int i = 0; i < 4; ++i) {
        INFO("row " << i);
        CHECK(row(i)->height() == 32);
        auto* click = need(text_in(i, clicks.at(i)));
        auto* name = need(text_in(i, QStringLiteral("Shape %1").arg(i + 1)));
        auto* effect = need(text_in(i, QStringLiteral("Fade in")));
        CHECK((click->opacity() < 1) == dimmed.at(i));
        CHECK_FALSE(name->property("truncated").toBool());
        CHECK_FALSE(effect->property("truncated").toBool());
        CHECK(name->mapToItem(row(i), QPointF(name->width(), 0)).x() < effect->mapToItem(row(i), QPointF()).x());
    }
}

TEST_CASE("The Build pane's list stays where it is scrolled as its builds change",
          "[ui][slide-editor][builds]")
{
    EditorWindow w;
    w.open_freeform("Card");
    constexpr int k_builds = 30;
    for (int i = 0; i < k_builds; ++i) {
        REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
        w.pick("ribbonAnimationEffect", QStringLiteral("fade"));
    }
    REQUIRE(w.state->setProperty("sidebarTab", QStringLiteral("build")));
    auto* list = w.item("sideBuildList");
    auto* drag = need(w.state->property("buildDrag").value<QObject*>());
    REQUIRE(QTest::qWaitFor([&] {
        return list->height() > 0 && list->property("contentHeight").toDouble() > list->height() + 300;
    }));
    REQUIRE(list->setProperty("contentY", 200));
    const auto scrolled = [&] { return list->property("contentY").toDouble(); };

    w.commit("ribbonAnimationMs", 900);
    CHECK(scrolled() == 200);

    // Undone with a row held: the drag ends with the row it held.
    const QPoint from = list->mapToScene(QPointF(list->width() / 2, 100)).toPoint();
    QTest::mousePress(w.window, Qt::LeftButton, {}, from);
    QTest::mouseMove(w.window, from + QPoint(0, 60));
    REQUIRE(drag->property("active").toBool());
    REQUIRE(w.edit()->undo().isEmpty());
    QTest::mouseRelease(w.window, Qt::LeftButton, {}, from + QPoint(0, 60));
    CHECK_FALSE(drag->property("active").toBool());
    CHECK(scrolled() == 200);
}

TEST_CASE("Insert Video places a video object, set in its sidebar section", "[ui][slide-editor][video]")
{
    EditorWindow w;
    w.open_freeform("Clip");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("insert")));
    QSignalSpy asked(w.state, SIGNAL(mediaFileAsked(QString)));
    REQUIRE(w.visible("ribbonInsertVideo"));
    w.press("ribbonInsertVideo");
    REQUIRE(QMetaObject::invokeMethod(w.control("mediaFileDialog"), "close"));
    REQUIRE(asked.size() == 1);
    CHECK(asked.at(0).at(0).toString() == QStringLiteral("video"));
    w.imported("video", QStringLiteral("clip.mp4"));
    const auto sel = w.selection();
    REQUIRE(sel.value(QStringLiteral("type")).toString() == QStringLiteral("video"));
    CHECK(sel.value(QStringLiteral("filename")).toString() == QStringLiteral("clip.mp4"));
    CHECK(sel.value(QStringLiteral("video_start")).toString() == QStringLiteral("on_show"));

    w.pick("sideVideoStart", QStringLiteral("on_click"));
    w.toggle("sideVideoLoop");
    w.toggle("sideVideoMute");
    w.pick("sideVideoFit", QStringLiteral("cover"));
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("video_poster"), QStringLiteral("still.png"))
                .isEmpty());
    const auto set = w.selection();
    CHECK(set.value(QStringLiteral("video_start")).toString() == QStringLiteral("on_click"));
    CHECK(set.value(QStringLiteral("video_loop")).toBool());
    CHECK(set.value(QStringLiteral("video_mute")).toBool());
    CHECK(set.value(QStringLiteral("object_fit")).toString() == QStringLiteral("cover"));
    CHECK(set.value(QStringLiteral("video_poster")).toString() == QStringLiteral("still.png"));
}

TEST_CASE("Draw makes a line, or a shape point by point", "[ui][slide-editor][drawn]")
{
    EditorWindow w;
    w.open_freeform("Lines");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("insert")));
    // The shape palette ends in the drawing tools (a Freeform's; a theme has none).
    const auto cells = w.control("ribbonInsertShape")->property("cells").toList();
    REQUIRE(values_of(cells, "id").contains(QStringLiteral("draw:polyline")));
    call(w.state, "startDrawing", QStringLiteral("line"));
    CHECK(w.visible("stageDraw"));
    // A line by its two ends: a box round them, at least 8 px tall.
    const QVariantList ends{QVariantList{100, 100}, QVariantList{500, 100}};
    call(w.state, "finishDrawing", ends, false);
    CHECK(w.state->property("drawTool").toString().isEmpty());
    auto sel = w.selection();
    REQUIRE(sel.value(QStringLiteral("shape_kind")).toString() == QStringLiteral("drawn"));
    CHECK_FALSE(sel.value(QStringLiteral("shape_closed")).toBool());
    CHECK(sel.value(QStringLiteral("x")).toDouble() == 100);
    CHECK(sel.value(QStringLiteral("width")).toDouble() == 400);
    CHECK(sel.value(QStringLiteral("height")).toDouble() == 8);
    CHECK_FALSE(w.visible("sideFillSection"));
    w.pick("sideLineEnd", QStringLiteral("arrow"));
    CHECK(w.sel("line_end").toString() == QStringLiteral("arrow"));

    // A curve, joined up: it fills.
    call(w.state, "startDrawing", QStringLiteral("curve"));
    const QVariantList loop{QVariantList{600, 200}, QVariantList{800, 300}, QVariantList{700, 450}};
    call(w.state, "finishDrawing", loop, true);
    sel = w.selection();
    CHECK(sel.value(QStringLiteral("shape_closed")).toBool());
    const auto path = sel.value(QStringLiteral("shape_path")).toList();
    REQUIRE(path.size() == 3);
    CHECK(path.front().toList().at(2).toInt() == 1);
    CHECK(w.visible("sideFillSection"));
    // Unjoined again.
    w.toggle("sideShapeClosed");
    CHECK_FALSE(w.sel("shape_closed").toBool());

    // A click or two in one place draws nothing.
    call(w.state, "startDrawing", QStringLiteral("polyline"));
    const QVariantList dot{QVariantList{50, 50}, QVariantList{50.5, 50.5}};
    call(w.state, "finishDrawing", dot, false);
    CHECK_FALSE(w.state->property("errorText").toString().isEmpty());
}

// A click puts a point, Enter ends the shape, a click on its first point closes
// it, and Escape drops what was put.
TEST_CASE("A shape is drawn by clicks on the stage", "[ui][slide-editor][drawn]")
{
    EditorWindow w;
    w.open_freeform("Lines");
    auto* quick = w.exposed();
    const auto click_at = [&](double x, double y) {
        QTest::mouseClick(quick, Qt::LeftButton, {}, w.stage_at(x, y));
    };
    const auto start = [&](const QString& tool) {
        call(w.state, "startDrawing", tool);
        REQUIRE(w.visible("stageDraw"));
    };
    const auto count = [&] { return w.objects()->canvasObjects().size(); };
    const auto drawn = count();

    start(QStringLiteral("polyline"));
    click_at(400, 300);
    click_at(900, 300);
    click_at(900, 700);
    QTest::keyClick(quick, Qt::Key_Return);
    CHECK_FALSE(w.visible("stageDraw"));
    REQUIRE(count() == drawn + 1);
    CHECK(w.sel("shape_path").toList().size() == 3);
    CHECK_FALSE(w.sel("shape_closed").toBool());

    start(QStringLiteral("polyline"));
    click_at(400, 300);
    click_at(900, 300);
    QTest::keyClick(quick, Qt::Key_Escape);
    CHECK_FALSE(w.visible("stageDraw"));
    // Nothing of it is left for the next: one point alone draws nothing.
    start(QStringLiteral("polyline"));
    click_at(900, 700);
    QTest::keyClick(quick, Qt::Key_Return);
    CHECK_FALSE(w.visible("stageDraw"));
    CHECK(count() == drawn + 1);

    start(QStringLiteral("curve"));
    click_at(400, 300);
    click_at(900, 300);
    click_at(900, 700);
    click_at(400, 300);
    REQUIRE(count() == drawn + 2);
    CHECK(w.sel("shape_path").toList().size() == 3);
    CHECK(w.sel("shape_closed").toBool());
}

TEST_CASE("Insert Table places a table, its cells written in the sidebar", "[ui][slide-editor][table]")
{
    EditorWindow w;
    w.open_freeform("Rota");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("insert")));
    w.press("ribbonInsertTable");
    auto sel = w.selection();
    REQUIRE(sel.value(QStringLiteral("type")).toString() == QStringLiteral("table"));
    CHECK(sel.value(QStringLiteral("table_rows")).toInt() == 3);
    CHECK(sel.value(QStringLiteral("table_cells")).toList().size() == 9);
    w.commit("side_table_columns", 2);
    w.toggle("sideTableBanding");
    sel = w.selection();
    CHECK(sel.value(QStringLiteral("table_columns")).toInt() == 2);
    CHECK(sel.value(QStringLiteral("table_banding")).toBool());
    // A cell, as its field commits it.
    auto* grid = w.item("sideTableCells");
    QQuickItem* first = nullptr;
    for (QQuickItem* item : grid->childItems()) {
        if (item->property("index").isValid() && item->property("index").toInt() == 0) {
            first = item;
        }
    }
    REQUIRE(first != nullptr);
    REQUIRE(QMetaObject::invokeMethod(first, "committed", Q_ARG(QString, QStringLiteral("Reader"))));
    CHECK(w.sel("table_cells").toList().front().toString()
          == QStringLiteral("Reader"));
    // A commit keeps the fields: the one clicked next is still there.
    CHECK(grid->childItems().contains(first));
}

TEST_CASE("A text box sets its words in columns", "[ui][slide-editor][columns]")
{
    EditorWindow w;
    w.open_freeform("Notes");
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    w.commit("sideColumns", 2);
    w.commit("sideColumnGap", 30);
    // Text options starts folded.
    REQUIRE(w.state->setProperty("sectionClosed", QVariantMap{}));
    const auto sel = w.selection();
    CHECK(sel.value(QStringLiteral("columns")).toInt() == 2);
    CHECK(sel.value(QStringLiteral("column_gap")).toDouble() == 30);
    CHECK(w.visible("sideColumnGap"));
}

TEST_CASE("A drawing in progress goes with its slide", "[ui][slide-editor][drawn]")
{
    EditorWindow w;
    w.open_freeform("Lines");
    REQUIRE(w.edit()->slides()->insert().isEmpty());
    call(w.state, "startDrawing", QStringLiteral("polyline"));
    CHECK(w.state->property("drawTool").toString() == QStringLiteral("polyline"));
    w.edit()->slides()->select(0);
    CHECK(w.state->property("drawTool").toString().isEmpty());
}

TEST_CASE("While text is open, alignment and spacing are the caret's paragraph's", "[ui][slide-editor][paragraph]")
{
    EditorWindow w;
    w.open_freeform("Words");
    w.add_text(QStringLiteral("One\nTwo"));
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("font_size"), 40).isEmpty());
    call(w.state, "beginTextEdit", w.selection());
    REQUIRE(w.state->property("textEditing").toBool());
    // The caret in the second line.
    REQUIRE(w.state->setProperty("editSelStart", 5));
    REQUIRE(w.state->setProperty("editSelEnd", 5));
    w.strip("ribbonAlignStrip", "right");
    w.commit("sideSpaceBefore", 20);
    CHECK(call(w.state, "paragraphValue", QStringLiteral("align")).toString() == QStringLiteral("right"));
    w.end_typing(true);
    CHECK(w.sel("text").toString()
          == QStringLiteral("One\n<p=align:right,before:50>Two"));
    // Closed, the same control is the box's, and takes it off the paragraph.
    w.strip("ribbonAlignStrip", "center");
    const auto sel = w.selection();
    CHECK(sel.value(QStringLiteral("align")).toString() == QStringLiteral("center"));
    CHECK(sel.value(QStringLiteral("text")).toString() == QStringLiteral("One\n<p=before:50>Two"));
}

TEST_CASE("The editor keeps to its size, its sorter wider for cues", "[ui][slide-editor][layout]")
{
    EditorWindow w;
    w.open_freeform("Size");
    QTest::qWait(0);
    // A window larger than the editor's most: it stops there, as tall as a
    // 16:9 slide needs with the sidebar shut, and that is its size either way.
    auto* box = w.item("slideEditorBox");
    CHECK(box->width() == 1320);
    CHECK(box->height() < 880);
    const double tall = box->height();
    auto* stage = w.item("slideStage");
    const double inset = stage->property("inset").toDouble();
    const double shown_scale = w.state->property("stageScale").toDouble();
    w.state->setProperty("sidebarOpen", false);
    QTest::qWait(0);
    CHECK(box->height() == tall);
    CHECK(w.state->property("stageScale").toDouble() > shown_scale);
    const double slide_h = w.state->property("stageScale").toDouble() * 1080;
    CHECK(stage->height() - slide_h <= 2 * inset + 2);
    w.state->setProperty("sidebarOpen", true);
    QTest::qWait(0);
    CHECK(box->height() == tall);
    auto* sorter = w.item("slideSorter");
    CHECK(sorter->width() == 196);
    REQUIRE(w.edit()->cues()->setLineControl(true).isEmpty());
    // The row lays out on the window's next frame (its polish), not at once.
    (void)QTest::qWaitFor([&] { return sorter->width() == 280; }, 1000);
    CHECK(sorter->width() == 280);
}

// Each menu keeps whether it is open, and one open when the window goes goes with it.
TEST_CASE("A ribbon menu is its own and closes with the window", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Menu");
    REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
    QTest::qWait(0);
    for (const char* name : {"ribbonAlign", "slideEditorOutput"}) {
        INFO(name);
        auto* control = w.control(name);
        QObject* menu = need_qml_object(control, "AppMenu");
        call(menu, "openAt");
        QTest::qWait(0);
        REQUIRE(menu->property("visible").toBool());
        w.edit()->cancel();
        QTest::qWait(0);
        CHECK_FALSE(w.dialog->property("visible").toBool());
        CHECK_FALSE(menu->property("visible").toBool());
        w.open_freeform("Again");
        REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
        QTest::qWait(0);
        CHECK_FALSE(menu->property("visible").toBool());
    }
}

TEST_CASE("A Home menu closes when one of its items is picked", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Arrange");
    REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
    QTest::qWait(0);
    for (const char* name : {"ribbonAlign", "ribbonOrder", "ribbonGroup", "ribbonRotate"}) {
        INFO(name);
        auto* control = w.control(name);
        QObject* menu = need_qml_object(control, "AppMenu");
        call(menu, "openAt");
        QTest::qWait(0);
        REQUIRE(menu->property("visible").toBool());
        REQUIRE(QMetaObject::invokeMethod(need_qml_object(control, "MenuItemRow"), "triggered"));
        QTest::qWait(0);
        CHECK_FALSE(menu->property("visible").toBool());
    }
}

TEST_CASE("Clicking a slide in the sorter shows it on the stage", "[ui][slide-editor][sorter]")
{
    EditorWindow w;
    w.open_freeform("Slides");
    REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
    REQUIRE(w.edit()->slides()->insert().isEmpty());
    REQUIRE(w.edit()->slides()->property("index").toInt() == 1);
    QTest::qWait(0);
    const auto shown = [&] { return w.state->property("canvasObjects").toList().size(); };
    CHECK(shown() == 0);
    // A real click on the first thumbnail.
    auto* sorter = w.item("slideSorter");
    auto* quick = w.exposed();
    const QPointF at = sorter->mapToScene(QPointF(sorter->width() / 2, 40));
    QTest::mouseClick(quick, Qt::LeftButton, Qt::NoModifier, at.toPoint());
    QTest::qWait(0);
    CHECK(w.edit()->slides()->property("index").toInt() == 0);
    CHECK(shown() == 1);
}

// The sorter finds the row under the pointer by the rows it shows: scrolled
// to the end of a long deck under line control, a click on a cue picks that
// cue, and one on the gap below a cue's row picks it too.
TEST_CASE("A click in a long scrolled sorter picks the cue under it", "[ui][slide-editor][sorter]")
{
    EditorWindow w;
    QString lyrics;
    QString order;
    for (int v = 1; v <= 60; ++v) {
        lyrics += QStringLiteral("[V%1]\nLine %1\n\n").arg(v);
        order += QStringLiteral("v%1 ").arg(v);
    }
    const auto song_id = insert_song(w.facade, "Long", lyrics.toStdString(), order.trimmed().toStdString());
    REQUIRE(w.facade.saveSongAsFreeform(static_cast<qint64>(song_id), QStringLiteral("Long")).isEmpty());
    REQUIRE(w.edit()->openFreeform(newest_freeform(w.facade)));
    REQUIRE(w.edit()->cues()->lineControl());
    auto* quick = w.exposed();

    QObject* rows = w.edit()->slides()->list();
    auto* pane = w.item("slideSorter");
    QQuickItem* sorter = seventhslide::test::list_view_of(pane, rows);
    const int count = sorter->property("count").toInt();
    REQUIRE(count > 100);
    REQUIRE(QMetaObject::invokeMethod(sorter, "positionViewAtEnd"));
    seventhslide::test::laid_out(quick);
    REQUIRE(sorter->property("contentY").toReal() > 1000);

    // The last two cues on screen, from the bottom up.
    std::vector<QQuickItem*> cues;
    for (int i = count - 1; i >= 0 && cues.size() < 2; --i) {
        QQuickItem* row = seventhslide::test::row_of(sorter, i);
        if (row->property("kind").toString() == QStringLiteral("cue")) {
            cues.push_back(row);
        }
    }
    REQUIRE(cues.size() == 2);
    const int last_cue = cues[0]->property("cueIndex").toInt();
    const int before_last = cues[1]->property("cueIndex").toInt();
    REQUIRE(last_cue > 50);
    REQUIRE(before_last == last_cue - 1);

    seventhslide::test::click(quick, seventhslide::test::centre_of(cues[1]));
    CHECK(w.edit()->cues()->index() == before_last);
    seventhslide::test::click(quick, seventhslide::test::centre_of(cues[0]));
    CHECK(w.edit()->cues()->index() == last_cue);
    // The gap just below a cue's row is that row's.
    seventhslide::test::click(quick, seventhslide::test::point_in(cues[1], [](QSizeF size) {
                                  return QPointF(size.width() / 2, size.height() + 1);
                              }));
    CHECK(w.edit()->cues()->index() == before_last);
}

// Rows of two heights, scrolled far: the list guesses where the rows it has not
// made are, so its first row is no longer at 0.
TEST_CASE("The sorter stays where it is scrolled, and knows the nearest cue", "[ui][slide-editor][sorter]")
{
    EditorWindow w;
    QQuickWindow* quick = nullptr;
    QQuickItem* pane = nullptr;
    QQuickItem* sorter = nullptr;
    // ``cues`` under the slides they are given.
    const auto open = [&](const std::vector<int>& slides) {
        w.open_document(seventhslide::test::linked_doc(std::vector<std::string>(slides.size(), "Words"), slides));
        quick = w.exposed();
        pane = w.item("slideSorter");
        sorter = seventhslide::test::list_view_of(pane, w.edit()->slides()->list());
    };
    const auto show_row = [&](int row) {
        seventhslide::test::laid_out(quick);
        REQUIRE(QMetaObject::invokeMethod(sorter, "positionViewAtIndex", Q_ARG(int, row), Q_ARG(int, 1)));
        return seventhslide::test::row_of(sorter, row);
    };
    const auto number = [&](const char* name) { return sorter->property(name).toDouble(); };

    SECTION("a drop leaves the rows where they were")
    {
        // A cue, 40 slides, then two slides of 45 cues: each cue's row is before
        // its slide's.
        std::vector<int> slides(91, 40);
        slides.front() = 0;
        std::fill(slides.begin() + 46, slides.end(), 41);
        open(slides);
        REQUIRE(number("count") == 133);
        QQuickItem* slide = show_row(86);
        REQUIRE(slide->property("kind").toString() == QStringLiteral("slide"));
        REQUIRE(number("contentY") > number("contentHeight") - sorter->height());
        const auto place = [&] { return seventhslide::test::row_of(sorter, 84)->y() - number("contentY"); };
        const double before = place();
        const QPoint from = seventhslide::test::centre_of(slide);
        const QPoint to = seventhslide::test::centre_of(seventhslide::test::row_of(sorter, 89));
        seventhslide::test::drag(quick, from, to);
        seventhslide::test::laid_out(quick);
        REQUIRE(seventhslide::test::row_of(sorter, 86)->property("cueIndex").toInt() == 46);
        CHECK(std::abs(place() - before) <= 1);
    }
    SECTION("the nearest cue, though no row made is one")
    {
        // 40 cues, their slide, 40 slides with none, then a cue and its slide.
        std::vector<int> slides(41, 0);
        slides.back() = 41;
        open(slides);
        REQUIRE(number("count") == 83);
        const auto nearest = [&](int row) {
            QQuickItem* slide = show_row(row);
            REQUIRE(slide->property("kind").toString() == QStringLiteral("slide"));
            return call(pane, "sorterLastCueAt", slide->y() + slide->height() / 2).toInt();
        };
        CHECK(nearest(57) == 39);
        CHECK(nearest(65) == 40);
        show_row(82);
        CHECK(nearest(57) == 39);
        CHECK(nearest(65) == 40);
    }
}

TEST_CASE("A tag typed in a cue or a table's cell is shown, not read", "[ui][slide-editor][sorter][table]")
{
    EditorWindow w;
    const seventhslide::test::TempDir dir;
    seventhslide::test::save_picture(dir.path / "p.png", {40, 30}, Qt::red);
    const QString typed = QStringLiteral("<img src=\"%1\">").arg(seventhslide::test::url_of(dir.path / "p.png"));
    const auto check_shown_in = [](QQuickItem* under) {
        REQUIRE(under != nullptr);
        auto found = seventhslide::test::visible_items_of(under, "QQuickText");
        found.removeIf([](const QQuickItem* item) {
            return !item->property("text").toString().contains(QStringLiteral("img"));
        });
        REQUIRE(found.size() == 1);
        CHECK(found.front()->property("textFormat").toInt() != Qt::AutoText);
        // A picture alone has no words, so the line is no wider than it.
        CHECK(found.front()->property("contentWidth").toDouble() > 60);
    };
    SECTION("a cue")
    {
        w.open_document(seventhslide::test::linked_doc({typed.toStdString()}, {0}));
        seventhslide::test::laid_out(w.exposed());
        check_shown_in(w.item("slideSorter"));
    }
    SECTION("a cell")
    {
        w.open_freeform("Rota");
        REQUIRE(w.objects()->insert(QStringLiteral("table")).isEmpty());
        REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("table_cells"), QVariantList{typed}).isEmpty());
        auto* quick = w.exposed();
        seventhslide::test::laid_out(quick);
        check_shown_in(seventhslide::test::visible_named(quick->contentItem(), QStringLiteral("stageTable")));
    }
}

// The pointer finds the boxes the stage draws: a click on one picks it, in a
// deck just made and in one opened from the library.
TEST_CASE("A click on a box on the stage picks it", "[ui][slide-editor]")
{
    EditorWindow w;
    const auto id = w.open_freeform("Click");
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    const auto box = w.sel("id").toString();
    REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(box, 400, 300, 800, 300)).isEmpty());
    auto* quick = w.exposed();
    const auto click_box = [&] {
        w.objects()->clearSelection();
        QTest::qWait(0);
        QTest::mouseClick(quick, Qt::LeftButton, Qt::NoModifier, w.stage_at(800, 450));
        QTest::qWait(0);
        return w.sel("id").toString();
    };
    CHECK(click_box() == box);
    REQUIRE(w.edit()->save().isEmpty());
    w.edit()->cancel();
    QTest::qWait(0);
    REQUIRE(w.edit()->openFreeform(id));
    QTest::qWait(0);
    CHECK(click_box() == box);
}

// One box selected shows its handles and that it can be moved; several have one
// set of handles round them all, and a drag of its corner resizes each. With
// Shift the press there is for the box under it.
TEST_CASE("The stage's handles are the one box's, or go round several", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Handles");
    const auto shape = [&](double x, double y) {
        REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
        const auto id = w.sel("id").toString();
        REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(id, x, y, 200, 100)).isEmpty());
        return id;
    };
    const QString first = shape(400, 300);
    const QString second = shape(700, 500);
    auto* quick = w.exposed();
    const auto number = [&](const QString& id, const char* key) {
        return w.canvas_object(id).value(QLatin1StringView(key)).toDouble();
    };
    const auto cursor_over = [&](double x, double y) {
        QTest::mouseMove(quick, w.stage_at(x, y));
        QTest::qWait(0);
        return quick->cursor().shape();
    };

    w.objects()->selectObject(first);
    CHECK(cursor_over(500, 350) == Qt::SizeAllCursor);
    CHECK(cursor_over(598, 398) == Qt::SizeFDiagCursor);
    REQUIRE(w.objects()->setLocked(true).isEmpty());
    CHECK(cursor_over(500, 350) == Qt::ForbiddenCursor);
    CHECK(cursor_over(598, 398) == Qt::ForbiddenCursor);
    REQUIRE(w.objects()->setLocked(false).isEmpty());

    w.objects()->selectIds({first, second});
    CHECK(cursor_over(500, 350) == Qt::ArrowCursor);
    CHECK(cursor_over(895, 595) == Qt::SizeFDiagCursor);
    seventhslide::test::drag(quick, w.stage_at(895, 595), w.stage_at(1095, 795));
    const double width = number(second, "width");
    CHECK(number(first, "x") == 400);
    CHECK(number(first, "y") == 300);
    CHECK(number(first, "width") > 200);
    CHECK(number(second, "x") > 700);
    CHECK(width > 200);

    const QPoint corner = w.stage_at(number(second, "x") + width - 5,
                                     number(second, "y") + number(second, "height") - 5);
    QTest::mouseClick(quick, Qt::LeftButton, Qt::ShiftModifier, corner);
    QTest::qWait(0);
    CHECK(w.objects()->selectedIds() == QStringList{first});
    CHECK(number(second, "width") == width);
}

TEST_CASE("A flipped box dragged on the stage stays flipped", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Flip");
    const auto box = w.add_text(QStringLiteral("Words"));
    REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(box, 400, 300, 800, 300)).isEmpty());
    REQUIRE(w.objects()->flip(seventhslide::app::CanvasFlipQml::Horizontal).isEmpty());
    REQUIRE(w.objects()->flip(seventhslide::app::CanvasFlipQml::Vertical).isEmpty());
    auto* quick = w.exposed();
    const QPoint from = w.stage_at(800, 450);
    seventhslide::test::drag(quick, from, from + QPoint(80, 0));
    const auto moved = w.canvas_object(box);
    CHECK(moved.value(QStringLiteral("x")).toDouble() > 400);
    CHECK(moved.value(QStringLiteral("flip_h")).toBool());
    CHECK(moved.value(QStringLiteral("flip_v")).toBool());
}

TEST_CASE("A double-click opens a box's words, but not on its handles nor while they are typed in",
          "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Double click");
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    const auto id = w.sel("id").toString();
    REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(id, 400, 300, 800, 300)).isEmpty());
    auto* quick = w.exposed();
    const auto typing = [&] { return w.state->property("textEditing").toBool(); };
    const auto double_click = [&](double x, double y) {
        QTest::mouseDClick(quick, Qt::LeftButton, Qt::NoModifier, w.stage_at(x, y));
        QTest::qWait(0);
    };

    // Just inside the box, at each handle.
    for (const QPointF at : std::initializer_list<QPointF>{{404, 304}, {800, 304}, {1196, 304}, {1196, 450},
                                                           {1196, 596}, {800, 596}, {404, 596}, {404, 450}}) {
        CAPTURE(at.x(), at.y());
        double_click(at.x(), at.y());
        REQUIRE_FALSE(typing());
    }
    double_click(800, 450);
    CHECK(typing());
    w.end_typing(false);

    // On its side it reaches above where it was and below: there it opens too.
    REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(id, 400, 300, 800, 300, 90)).isEmpty());
    double_click(740, 150);
    REQUIRE(typing());
    w.end_typing(false);

    // Typed in, the words stay whatever lies over the box there.
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    const auto over = w.sel("id").toString();
    REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(over, 660, 110, 160, 80)).isEmpty());
    double_click(740, 760);
    REQUIRE(w.state->property("textEditId").toString() == id);
    auto* words = w.control("stageTextEdit");
    REQUIRE(QTest::qWaitFor([&] { return words->property("activeFocus").toBool(); }, 5000));
    QTest::keyClick(quick, Qt::Key_H);
    QTest::qWait(0);
    const auto draft = w.state->property("textEditDraft").toString();
    REQUIRE_FALSE(draft.isEmpty());
    double_click(740, 150);
    CHECK(w.state->property("textEditId").toString() == id);
    CHECK(w.state->property("textEditDraft").toString() == draft);
}

TEST_CASE("A turned box is typed in as it is turned", "[ui][slide-editor][rotation]")
{
    EditorWindow w;
    w.open_freeform("Typed turned");
    const auto id = w.add_text(QStringLiteral("Words"));
    REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(id, 800, 400, 300, 200, 30)).isEmpty());
    w.objects()->selectObject(id);
    call(w.state, "beginTextEdit", w.selection());
    auto* typed = w.item("stageTextEdit");
    CHECK(typed->rotation() == 30);
    // In Qt's own text; level, in the app's.
    CHECK(typed->property("renderType").toInt() == static_cast<int>(QQuickWindow::QtTextRendering));
    w.end_typing(true);
    REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(id, 800, 400, 300, 200, 0)).isEmpty());
    call(w.state, "beginTextEdit", w.selection());
    CHECK(typed->property("renderType").toInt() == static_cast<int>(QQuickWindow::textRenderType()));
}

TEST_CASE("Dragging the turn handle turns what is selected", "[ui][slide-editor][rotation]")
{
    EditorWindow w;
    const auto pull = [&](QPoint from, QPoint to, Qt::KeyboardModifiers held = {}) {
        auto* quick = w.exposed();
        QTest::mousePress(quick, Qt::LeftButton, held, from);
        for (int i = 1; i <= 8; ++i) {
            // QTest::mouseMove holds no keys.
            const QPointF at = from + (to - from) * i / 8;
            QMouseEvent move(QEvent::MouseMove, at, quick->mapToGlobal(at), Qt::NoButton, Qt::LeftButton, held);
            QCoreApplication::sendEvent(quick, &move);
        }
    };
    const auto handle = [&] {
        const auto* shown = w.item("stageTurnHandle");
        return shown->mapToScene(QPointF(shown->width() / 2, shown->height() / 2)).toPoint();
    };

    SECTION("a slide's box")
    {
        w.open_freeform("Turn");
        const auto id = w.add_text(QStringLiteral("Words"));
        REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(id, 800, 400, 300, 200)).isEmpty());
        w.objects()->selectObject(id);
        QTest::qWait(0);
        REQUIRE(w.item("stageTurnHandle")->isVisible());
        CHECK(handle().y() < w.stage_at(950, 400).y());

        // From over its middle to its right, near enough: a quarter turn.
        const QPoint right = w.stage_at(1400, 505);
        pull(handle(), right);
        CHECK(w.item("stageTurnAngle")->isVisible());
        CHECK_FALSE(w.item("stageTurnHandle")->isVisible());
        QTest::mouseRelease(w.window, Qt::LeftButton, {}, right);
        QTest::qWait(0);
        CHECK(w.sel("rotation").toDouble() == 90);
        CHECK(w.sel("x").toDouble() == 800);
        CHECK_FALSE(w.item("stageTurnAngle")->isVisible());
        // The handle went round with it.
        CHECK(handle().x() > w.stage_at(1050, 500).x());

        // Nothing to turn it by while it is typed in; one step of undo.
        call(w.state, "beginTextEdit", w.selection());
        CHECK_FALSE(w.item("stageTurnHandle")->isVisible());
        w.end_typing(true);
        REQUIRE(w.objects()->undo().isEmpty());
        CHECK(w.canvas_object(id).value(QStringLiteral("rotation")).toDouble() == 0);

        // A locked one has nothing to turn it by.
        w.objects()->selectObject(id);
        REQUIRE(w.objects()->setLocked(true).isEmpty());
        QTest::qWait(0);
        CHECK_FALSE(w.item("stageTurnHandle")->isVisible());
    }
    SECTION("several, as one")
    {
        w.open_freeform("Turn");
        const auto a = w.add_text(QStringLiteral("One"));
        const auto b = w.add_text(QStringLiteral("Two"));
        REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(a, 600, 400, 200, 200)).isEmpty());
        REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(b, 1000, 400, 200, 200)).isEmpty());
        w.objects()->selectIds({a, b});
        QTest::qWait(0);
        // Held to steps from over their middle, (900, 500), to 50 degrees on.
        const QPoint to = w.stage_at(900 + 306, 500 - 257);
        pull(handle(), to, Qt::ShiftModifier);
        QTest::mouseRelease(w.window, Qt::LeftButton, Qt::ShiftModifier, to);
        QTest::qWait(0);
        const auto now = [&](const QString& id, const char* key) {
            return w.canvas_object(id).value(QLatin1StringView(key)).toDouble();
        };
        CHECK(now(a, "rotation") == 45);
        CHECK(now(b, "rotation") == 45);
        CHECK(now(b, "y") > now(a, "y") + 200);
    }
    SECTION("a theme's lyrics")
    {
        w.open_theme("song");
        const QString box = QStringLiteral("te_lyrics");
        REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(box, 400, 300, 800, 300)).isEmpty());
        w.objects()->selectObject(box);
        QTest::qWait(0);
        const QPoint right = w.stage_at(1500, 450);
        pull(handle(), right);
        QTest::mouseRelease(w.window, Qt::LeftButton, {}, right);
        QTest::qWait(0);
        CHECK(w.sel("rotation").toDouble() == 90);
    }
}

TEST_CASE("A theme's box moves with the pointer while it is dragged", "[ui][slide-editor][theme]")
{
    // The stage shows a theme as one picture of the whole design; a move
    // lifts the box out of it into a layer of its own that follows the
    // pointer, so its words go with the outline, not only on the drop.
    EditorWindow w;
    w.open_theme("song");
    const QString box = QStringLiteral("te_lyrics");
    REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(box, 400, 300, 800, 300)).isEmpty());
    w.objects()->selectObject(box);
    auto* quick = w.exposed();
    const auto lifted_layer = [&]() -> QQuickItem* {
        for (auto* image : seventhslide::test::visible_items_of(quick->contentItem(), "QQuickImage")) {
            if (image->property("source").toString().contains(QStringLiteral("layer=lifted"))) {
                return image;
            }
        }
        return nullptr;
    };
    const QPoint from = w.stage_at(800, 450);
    QTest::mousePress(quick, Qt::LeftButton, {}, from);
    for (int i = 1; i <= 8; ++i) {
        QTest::mouseMove(quick, from + QPoint(10 * i, 0));
    }
    CHECK(QTest::qWaitFor([&] { return w.state->property("draftLifted").toBool(); }));
    QQuickItem* layer = need(lifted_layer());
    CHECK(layer->x() > 40);
    // The theme itself is edited on the drop, and the whole draft shown.
    CHECK(w.sel("x").toInt() == 400);
    QTest::mouseRelease(quick, Qt::LeftButton, {}, from + QPoint(80, 0));
    QTest::qWait(0);
    CHECK_FALSE(w.state->property("draftLifted").toBool());
    CHECK(lifted_layer() == nullptr);
    CHECK(w.sel("x").toInt() > 400);
}

// The words typed are kept first, for Undo to bring back with the box; a
// picture that waited for the typing to end lands after it, and stays.
TEST_CASE("The ribbon's Delete takes the box typed in and ends the typing", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Delete typed in");
    const auto box = w.add_text(QStringLiteral("Words"));
    call(w.state, "beginTextEdit", w.selection());
    REQUIRE(w.state->setProperty("textEditDraft", QStringLiteral("More words")));

    SECTION("undone, it is back as it was typed")
    {
        CHECK(w.item("ribbonDelete")->isEnabled());
        w.press("ribbonDelete");
        CHECK_FALSE(w.state->property("textEditing").toBool());
        CHECK(w.objects()->canvasObjects().isEmpty());
        CHECK_FALSE(w.item("ribbonDelete")->isEnabled());
        CHECK(w.state->property("errorText").toString().isEmpty());
        REQUIRE(w.objects()->undo().isEmpty());
        CHECK(w.canvas_object(box).value(QStringLiteral("text")).toString() == QStringLiteral("More words"));
    }
    SECTION("a locked box stays, and is still typed in")
    {
        REQUIRE(w.objects()->setLocked(true).isEmpty());
        w.press("ribbonDelete");
        CHECK(w.objects()->canvasObjects().size() == 1);
        CHECK(w.state->property("textEditing").toBool());
        CHECK_FALSE(w.state->property("errorText").toString().isEmpty());
    }
    SECTION("with a picture waiting")
    {
        const QVariantMap entry{{QStringLiteral("use"), QStringLiteral("object")},
                                {QStringLiteral("slideId"), w.edit()->slides()->currentId()},
                                {QStringLiteral("objectId"), QString()}};
        call(w.state->property("imports").value<QObject*>(), "deliver", entry, QStringLiteral("late.png"));
        w.press("ribbonDelete");
        CHECK_FALSE(w.state->property("textEditing").toBool());
        REQUIRE(w.objects()->canvasObjects().size() == 1);
        CHECK(w.objects()->canvasObjects().front().toMap().value(QStringLiteral("type")).toString()
              == QStringLiteral("image"));
    }
}

TEST_CASE("Cancel asks before throwing away unsaved work", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Cancel");
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    QObject* confirm = w.control("slideEditorDiscardConfirm");
    w.press("slideEditorCancel");
    QTest::qWait(0);
    CHECK(confirm->property("open").toBool());
    CHECK(w.edit()->property("active").toBool());
    REQUIRE(confirm->setProperty("open", false));

    // Nothing to lose: it closes at once.
    REQUIRE(w.edit()->save().isEmpty());
    w.open_freeform("Clean");
    w.press("slideEditorCancel");
    QTest::qWait(0);
    CHECK_FALSE(confirm->property("open").toBool());
    CHECK_FALSE(w.edit()->property("active").toBool());
}

// Ctrl+S (Command+S on macOS) is the slide editor's Save: with something to
// save, words being typed included, it saves as Save does; with nothing, or
// with the keys in a card over the editor, it does nothing.
TEST_CASE("Ctrl+S in the slide editor is its Save", "[ui][slide-editor]")
{
    EditorWindow w;
    auto* quick = w.exposed();
    activate(quick);
    const auto id = w.open_freeform("Keys");
    const auto active = [&w] { return w.edit()->property("active").toBool(); };
    const auto save_key = [quick] { QTest::keySequence(quick, QKeySequence(QKeySequence::Save)); };
    // What was saved, opened again.
    const auto saved_objects = [&w, id] {
        REQUIRE(w.edit()->openFreeform(id));
        return w.objects()->canvasObjects();
    };

    SECTION("nothing to save")
    {
        REQUIRE_FALSE(w.state->property("editorDirty").toBool());
        save_key();
        CHECK(active());
    }
    SECTION("an edit")
    {
        REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
        save_key();
        CHECK_FALSE(active());
        CHECK(saved_objects().size() == 1);
    }
    SECTION("words being typed")
    {
        REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
        call(w.state, "beginTextEdit", w.selection());
        auto* text_edit = w.item("stageTextEdit");
        REQUIRE(QTest::qWaitFor([&] { return text_edit->hasActiveFocus(); }, 5000));
        seventhslide::test::type_text(quick, QStringLiteral("hi"));
        save_key();
        CHECK_FALSE(active());
        const auto objects = saved_objects();
        REQUIRE(objects.size() == 1);
        CHECK(objects.front().toMap().value(QStringLiteral("text")).toString() == QStringLiteral("hi"));
    }
    SECTION("the keys in the Fields card")
    {
        REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
        REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
        // The card takes the keys once it shows.
        REQUIRE(QTest::qWaitFor(
            [&] {
                const QQuickItem* item = quick->activeFocusItem();
                while (item != nullptr && item != w.dialog) {
                    item = item->parentItem();
                }
                return quick->activeFocusItem() != nullptr && item == nullptr;
            },
            5000));
        save_key();
        CHECK(active());
        CHECK(w.state->property("editorDirty").toBool());
    }
    SECTION("the keys in the theme picker over it")
    {
        REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
        REQUIRE(QMetaObject::invokeMethod(w.state, "slideThemeAsked"));
        QObject* picker = need_qml_object(w.dialog, "ThemePickerDialog");
        REQUIRE(picker->property("open").toBool());
        save_key();
        CHECK(active());
        CHECK(picker->property("open").toBool());
    }
}

TEST_CASE("Picking a text colour gives the keys back to the words", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Colour");
    w.exposed();
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    auto* text_edit = w.begin_typing();
    REQUIRE(text_edit->hasActiveFocus());
    QObject* swatch = w.control("ribbonFontColor");
    call(swatch, "openPicker");
    QTest::qWait(50);
    QObject* sheet = nullptr;
    for (QObject* o : swatch->findChildren<QObject*>()) {
        if (o->property("hue").isValid() && o->property("open").toBool()) {
            sheet = o;
        }
    }
    REQUIRE(sheet != nullptr);
    CHECK_FALSE(text_edit->hasActiveFocus());
    REQUIRE(sheet->setProperty("open", false));
    QTest::qWait(0);
    CHECK(text_edit->hasActiveFocus());

    // A hex value typed there, and its Enter, change the color and no word.
    const QString words = w.state->property("textEditDraft").toString();
    call(swatch, "openPicker");
    const QQuickItem* hex = seventhslide::test::text_input_in(sheet);
    REQUIRE(seventhslide::test::wait_until([&] { return hex->hasActiveFocus(); }));
    seventhslide::test::type_text(text_edit->window(), QStringLiteral("#12ab9f"));
    QTest::keyClick(text_edit->window(), Qt::Key_Return);
    CHECK(swatch->property("value").toString() == QStringLiteral("#12ab9f"));
    CHECK(w.state->property("textEditDraft").toString() == words);
    CHECK(text_edit->hasActiveFocus());
}

// Ctrl+B, Ctrl+I and Ctrl+U in a text box's words are the ribbon's B, I and U.
TEST_CASE("The style keys style a text box's words", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Keys");
    auto* quick = w.exposed();
    w.add_text(QStringLiteral("Welcome"));
    call(w.state, "beginTextEdit", w.selection());
    auto* text_edit = w.item("stageTextEdit");
    REQUIRE(QTest::qWaitFor([&] { return text_edit->hasActiveFocus(); }, 5000));
    REQUIRE_FALSE(w.flag_shown("bold"));
    QTest::keyClick(quick, Qt::Key_B, Qt::ControlModifier);
    CHECK(w.flag_shown("bold"));
    QTest::keyClick(quick, Qt::Key_U, Qt::ControlModifier);
    CHECK(w.flag_shown("underline"));
    QTest::keyClick(quick, Qt::Key_B, Qt::ControlModifier);
    CHECK_FALSE(w.flag_shown("bold"));
    // Styling keeps the words.
    CHECK(w.state->property("textEditDraft").toString() == QStringLiteral("Welcome"));
}

TEST_CASE("A theme edit's refusal stays in the slide editor's footer until one goes through",
          "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_theme("song");
    const auto error = [&] { return w.state->property("errorText").toString(); };
    const QString refused = QStringLiteral("The theme could not be changed.");
    REQUIRE(QMetaObject::invokeMethod(w.edit(), "errorOccurred", Q_ARG(QString, refused)));
    REQUIRE(error() == refused);
    CHECK(w.control("slideEditorStatus")->property("text").toString() == refused);

    for (const int lines : {0, 2}) {
        call(w.state, "setSetting", QStringLiteral("follow_lines"), lines);
    }
    CHECK(error().isEmpty());

    // Tags set to what they are change nothing, and are not refused.
    REQUIRE(QMetaObject::invokeMethod(w.edit(), "errorOccurred", Q_ARG(QString, refused)));
    REQUIRE(error() == refused);
    call(w.state, "setTags", w.edit()->theme()->tags());
    CHECK(error().isEmpty());
}

TEST_CASE("A refused key stays in the slide editor's footer until an edit goes through",
          "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Refusals");
    auto* quick = w.exposed();
    w.dialog->forceActiveFocus();
    QObject* footer = w.control("slideEditorStatus");
    const auto error = [&] { return w.state->property("errorText").toString(); };

    // Nothing to undo: it says so.
    QTest::keyClick(quick, Qt::Key_Z, Qt::ControlModifier);
    const QString nothing = QStringLiteral("nothing to undo");
    REQUIRE(error() == nothing);
    CHECK(footer->property("text").toString() == nothing);

    // A copy is no edit: the error stays, though the copy is news.
    REQUIRE(w.objects()->insert(QStringLiteral("shape"), {{QStringLiteral("shapeKind"), QStringLiteral("ellipse")}}).isEmpty());
    QTest::keyClick(quick, Qt::Key_C, Qt::ControlModifier);
    CHECK(w.state->property("statusMessage").toString() == QStringLiteral("Copied to clipboard"));
    CHECK(error() == nothing);
    CHECK(footer->property("text").toString() == nothing);

    // A nudge with the arrows is an edit: it goes.
    QTest::keyClick(quick, Qt::Key_Right);
    CHECK(error().isEmpty());
}

TEST_CASE("A tag typed and not yet added is saved with its theme", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_theme("song");
    auto* quick = w.exposed();
    auto* save = w.item("slideEditorSave");
    REQUIRE_FALSE(save->isEnabled());
    call(w.control("slideEditorTags"), "focusInput");
    seventhslide::test::type_text(quick, QStringLiteral("hymn"));
    REQUIRE(save->isEnabled());
    w.press("slideEditorSave");
    REQUIRE_FALSE(w.dialog->property("visible").toBool());
    const auto themes = w.facade.library_show().themes()->list(first_output_id(w.facade), QStringLiteral("song"));
    CHECK(themes.front().toMap().value(QStringLiteral("tags")).toStringList().contains(QStringLiteral("hymn")));
}

TEST_CASE("A value typed and not yet left is saved with its slide, or asked about", "[ui][slide-editor]")
{
    EditorWindow w;
    const auto id = w.open_freeform("Rota");
    REQUIRE(w.objects()->insert(QStringLiteral("table")).isEmpty());
    const auto table = w.sel("id").toString();
    REQUIRE(w.edit()->save().isEmpty());
    const auto reopen = [&] {
        REQUIRE(w.edit()->openFreeform(id));
        w.objects()->selectObject(table);
    };
    reopen();
    REQUIRE(w.state->setProperty("sectionClosed", QVariantMap{}));
    auto* quick = w.exposed();
    activate(quick);
    auto* save = w.item("slideEditorSave");
    REQUIRE_FALSE(save->isEnabled());

    // A number in the sidebar, or a cell of the table.
    const bool number = GENERATE(true, false);
    CAPTURE(number);
    const char* key = number ? "table_columns" : "table_cells";
    const QString typed = number ? QStringLiteral("5") : QStringLiteral("r");
    const QString before = number ? QStringLiteral("3") : QString();
    QObject* field = nullptr;
    if (number) {
        field = w.control("side_table_columns");
    } else {
        for (QQuickItem* cell : w.item("sideTableCells")->childItems()) {
            if (cell->property("index").isValid() && cell->property("index").toInt() == 0) {
                field = cell;
            }
        }
    }
    REQUIRE(field != nullptr);
    const auto kept = [&] {
        const auto value = w.sel(key);
        return value.typeId() == QMetaType::QVariantList ? value.toList().front().toString() : value.toString();
    };
    REQUIRE(kept() == before);
    const auto type_over = [&](const QString& text) {
        QTest::keyClick(quick, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(quick, Qt::Key_Backspace);
        seventhslide::test::type_text(quick, text);
    };
    call(field, "focusInput");
    CHECK_FALSE(save->isEnabled());
    type_over(typed);
    REQUIRE(save->isEnabled());
    // Typing alone writes nothing to undo.
    CHECK_FALSE(w.edit()->canUndo());
    type_over(before);
    CHECK_FALSE(save->isEnabled());
    type_over(typed);
    REQUIRE(save->isEnabled());

    SECTION("by the button")
    {
        w.press("slideEditorSave");
        REQUIRE_FALSE(w.dialog->property("visible").toBool());
        reopen();
        CHECK(kept() == typed);
    }
    SECTION("by the key")
    {
        QTest::keySequence(quick, QKeySequence(QKeySequence::Save));
        REQUIRE_FALSE(w.dialog->property("visible").toBool());
        reopen();
        CHECK(kept() == typed);
    }
    SECTION("closing asks first")
    {
        w.press("slideEditorCancel");
        CHECK(w.dialog->property("visible").toBool());
        CHECK(w.control("slideEditorDiscardConfirm")->property("open").toBool());
        // What was typed is one step.
        CHECK(kept() == typed);
        REQUIRE(w.edit()->undo().isEmpty());
        CHECK(kept() == before);
        CHECK_FALSE(w.edit()->canUndo());
    }
}

// What is typed in the title bar's name field gives way to the document's own
// name when the field is left with one that is refused, or when that name changes.
TEST_CASE("The slide editor's name field shows the document's name", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Welcome");
    auto* quick = w.exposed();
    activate(quick);
    QObject* field = w.control("slideEditorName");
    call(field, "focusInput");
    call(field, "selectAll");
    const QQuickItem* const input = quick->activeFocusItem();
    REQUIRE(input != nullptr);
    REQUIRE(input->inherits("QQuickTextInput"));
    const auto shown = [input] { return input->property("text").toString(); };
    REQUIRE(shown() == QStringLiteral("Welcome"));

    SECTION("an empty name is refused, and the name is back once the field is left")
    {
        QTest::keyClick(quick, Qt::Key_Backspace);
        REQUIRE(shown().isEmpty());
        w.dialog->forceActiveFocus();
        CHECK_FALSE(w.state->property("errorText").toString().isEmpty());
        CHECK(shown() == QStringLiteral("Welcome"));
    }
    SECTION("undoing a rename shows the name it was, whatever is half typed")
    {
        seventhslide::test::type_text(quick, QStringLiteral("hymn"));
        QTest::keyClick(quick, Qt::Key_Return);
        REQUIRE(w.edit()->property("name").toString() == QStringLiteral("hymn"));
        QTest::keyClick(quick, Qt::Key_S);
        REQUIRE(shown() == QStringLiteral("hymns"));
        REQUIRE(w.edit()->undo().isEmpty());
        CHECK(shown() == QStringLiteral("Welcome"));
    }
    SECTION("saved with the caret still in the field, the name typed is kept")
    {
        seventhslide::test::type_text(quick, QStringLiteral("hymn"));
        auto* save = w.item("slideEditorSave");
        REQUIRE(save->isEnabled());
        SECTION("by the key") { QTest::keyClick(quick, Qt::Key_S, Qt::ControlModifier); }
        SECTION("by the button") { w.press("slideEditorSave"); }
        REQUIRE_FALSE(w.dialog->property("visible").toBool());
        CHECK(w.facade.freeform_repo()->list_items().front().name == "hymn");
    }
    SECTION("saved with the field empty, it says why and shows the name it keeps")
    {
        const bool edited = GENERATE(false, true);
        if (edited) {
            REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
        }
        QTest::keyClick(quick, Qt::Key_Backspace);
        REQUIRE(shown().isEmpty());
        SECTION("by the key") { QTest::keySequence(quick, QKeySequence(QKeySequence::Save)); }
        SECTION("by the button") { w.press("slideEditorSave"); }
        REQUIRE(w.dialog->property("visible").toBool());
        CHECK(shown() == QStringLiteral("Welcome"));
        CHECK(w.control("slideEditorStatus")->property("text").toString() == QStringLiteral("Type a name."));
        // Another edit waits, to be saved under the name shown.
        CHECK(w.item("slideEditorSave")->isEnabled() == edited);
        if (edited) {
            w.press("slideEditorSave");
            CHECK_FALSE(w.dialog->property("visible").toBool());
            CHECK(w.facade.freeform_repo()->list_items().front().name == "Welcome");
        }
    }
    SECTION("left as it was, it is no edit")
    {
        REQUIRE(w.edit()->setName(QStringLiteral("hymn")).isEmpty());
        REQUIRE(w.edit()->undo().isEmpty());
        w.dialog->forceActiveFocus();
        CHECK_FALSE(w.edit()->canUndo());
        CHECK(w.edit()->canRedo());
    }
    SECTION("the name typed is not lost unasked")
    {
        seventhslide::test::type_text(quick, QStringLiteral("hymn"));
        QTest::keyClick(quick, Qt::Key_Escape);
        CHECK(w.dialog->property("visible").toBool());
        CHECK(w.control("slideEditorDiscardConfirm")->property("open").toBool());
    }
    SECTION("the next document's name shows, though the caret was left in the field")
    {
        w.edit()->cancel();
        w.open_freeform("Offering");
        CHECK(shown() == QStringLiteral("Offering"));
        CHECK(w.state->property("errorText").toString().isEmpty());
        CHECK(w.edit()->property("name").toString() == QStringLiteral("Offering"));
    }
}

TEST_CASE("The Fields window's error stays until a field edit goes through",
          "[ui][slide-editor][fields]")
{
    EditorWindow w;
    w.open_freeform("Fields");
    REQUIRE(w.edit()->fields()->add(QStringLiteral("speaker")).isEmpty());
    REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
    QObject* fields = need_qml_object(w.dialog, "FieldsWindow");
    const auto error = [&] { return fields->property("errorText").toString(); };

    // A second field of the same name is refused.
    CHECK_FALSE(call(fields, "report", w.edit()->fields()->add(QStringLiteral("speaker"))).toBool());
    const QString why = error();
    REQUIRE_FALSE(why.isEmpty());

    // The row's value committed as it was is no edit; changed, it is.
    auto* list = w.item("fieldsList");
    QQuickItem* row = seventhslide::test::row_of(list, 0);
    QObject* value = need(row->findChild<QObject*>(QStringLiteral("fieldValue")));
    REQUIRE(QMetaObject::invokeMethod(value, "committed", Q_ARG(QString, QString())));
    CHECK(error() == why);
    REQUIRE(QMetaObject::invokeMethod(value, "committed", Q_ARG(QString, QStringLiteral("Dan"))));
    CHECK(error().isEmpty());
    CHECK(w.edit()->freeform_editor().document().fields.at("speaker") == "Dan");
}

// A name is written as its field is left: before the card closes, or its
// refusal would be told on a card out of sight.
TEST_CASE("The Fields card stays open for a name it refuses, however it is closed", "[ui][slide-editor][fields]")
{
    EditorWindow w;
    w.open_freeform("Fields");
    REQUIRE(w.edit()->fields()->add(QStringLiteral("speaker")).isEmpty());
    REQUIRE(w.edit()->fields()->add(QStringLiteral("title")).isEmpty());
    // With a box open on the slide, it has the keys back as the card closes.
    const bool typing = GENERATE(false, true);
    CAPTURE(typing);
    w.add_text(QStringLiteral("{speaker}"));
    if (typing) {
        w.begin_typing();
    }
    auto* quick = w.exposed();
    activate(quick);
    REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
    QObject* fields = need_qml_object(w.dialog, "FieldsWindow");
    auto* card = need(qobject_cast<QQuickItem*>(need_qml_object(fields, "AppDialog")));
    const auto error = [&] { return fields->property("errorText").toString(); };
    const auto is_open = [&] { return fields->property("open").toBool(); };
    auto* list = w.item("fieldsList");
    REQUIRE(seventhslide::test::wait_until([&] { return made_row(list, 1) != nullptr; }));
    /// Type ``text`` over the name "speaker".
    const auto type_name = [&](const char* text) {
        auto* row = seventhslide::test::row_of(list, 0);
        REQUIRE(row->property("name").toString() == QStringLiteral("speaker"));
        call(need(row->findChild<QObject*>(QStringLiteral("fieldName"))), "focusInput");
        QTest::keyClick(quick, Qt::Key_A, Qt::ControlModifier);
        seventhslide::test::type_text(quick, QString::fromLatin1(text));
    };
    const std::string way = GENERATE("Close", "Escape", "a click outside");
    CAPTURE(way);
    const auto close = [&] {
        if (way == "Close") {
            for (QQuickItem* button : visible_qml_items_of(card, "AppButton")) {
                if (button->property("label").toString() == QStringLiteral("Close")) {
                    QTest::mouseClick(quick, Qt::LeftButton, {}, seventhslide::test::centre_of(button));
                    return;
                }
            }
            FAIL("no Close button");
        } else if (way == "Escape") {
            QTest::keyClick(quick, Qt::Key_Escape);
        } else {
            // On the scrim, beside the card.
            QTest::mouseClick(quick, Qt::LeftButton, {}, QPoint(10, 10));
        }
    };

    SECTION("a name another field has")
    {
        type_name("title");
        close();
        REQUIRE(is_open());
        CHECK_FALSE(error().isEmpty());
        CHECK(card->hasActiveFocus());
        CHECK(w.field_names() == std::vector<std::string>{"speaker", "title"});
        // Told once: with nothing typed since, it closes.
        close();
        CHECK_FALSE(is_open());
    }
    SECTION("a free name")
    {
        type_name("preacher");
        close();
        CHECK_FALSE(is_open());
        CHECK(w.field_names() == std::vector<std::string>{"preacher", "title"});
        if (typing) {
            CHECK(w.state->property("textEditDraft").toString() == QStringLiteral("{preacher}"));
        }
    }
    SECTION("nothing typed, an older refusal showing")
    {
        CHECK_FALSE(call(fields, "report", w.edit()->fields()->add(QStringLiteral("speaker"))).toBool());
        REQUIRE_FALSE(error().isEmpty());
        close();
        CHECK_FALSE(is_open());
    }
    auto* keys = typing ? w.item("stageTextEdit") : w.dialog;
    CHECK(seventhslide::test::wait_until([&] { return quick->activeFocusItem() == keys; }));
}

TEST_CASE("A cue just inserted takes what is typed", "[ui][slide-editor][cues]")
{
    EditorWindow w;
    w.open_freeform("Cues");
    auto* quick = w.exposed();
    REQUIRE(w.edit()->cues()->setLineControl(true).isEmpty());
    // A line for the slide, with no words standing in for it.
    CHECK(w.edit()->cues()->current().value(QStringLiteral("text")).toString().isEmpty());
    w.press("ribbonInsertCue");
    QTest::qWait(50);
    REQUIRE(w.state->property("cueInlineRenameIndex").toInt() == 1);
    seventhslide::test::type_text(quick, QStringLiteral("hi"));
    QTest::keyClick(quick, Qt::Key_Return);
    QTest::qWait(0);
    CHECK(w.edit()->cues()->current().value(QStringLiteral("text")).toString() == QStringLiteral("hi"));
}

// A cue being renamed is a text field under the pointer: the I-beam, not the
// pointing hand the sorter shows over a cue otherwise.
TEST_CASE("A cue being renamed shows the I-beam", "[ui][slide-editor][cues]")
{
    EditorWindow w;
    w.open_freeform("Cues");
    auto* quick = w.exposed();
    REQUIRE(w.edit()->cues()->setLineControl(true).isEmpty());
    w.press("ribbonInsertCue");
    QTest::qWait(50);
    REQUIRE(w.state->property("cueInlineRenameIndex").toInt() == 1);
    QQuickItem* rename = need(quick->activeFocusItem());
    REQUIRE(rename->inherits("QQuickTextInput"));
    CHECK(accessible_name(rename) == QStringLiteral("Words"));
    // The sorter learns the row under the pointer on a move: two, so the
    // second lands on a row it already knows.
    const QPoint at = seventhslide::test::centre_of(rename);
    QTest::mouseMove(quick, at + QPoint(1, 0));
    QTest::mouseMove(quick, at);
    QTest::qWait(10);
    CHECK(quick->cursor().shape() == Qt::IBeamCursor);

    // Done renaming: the cue is a cue again.
    QTest::keyClick(quick, Qt::Key_Return);
    QTest::mouseMove(quick, at + QPoint(1, 0));
    QTest::qWait(10);
    CHECK(quick->cursor().shape() == Qt::PointingHandCursor);
}

TEST_CASE("The ribbon has only the tabs with something on them", "[ui][slide-editor][theme]")
{
    EditorWindow w;
    const auto tabs = [&] {
        return values_of(w.dialog->property("tabs").toList(), "id").join(QLatin1Char(' '));
    };
    w.open_freeform("Tabs");
    CHECK(tabs() == QStringLiteral("home insert slide transitions animations cues"));
    w.open_theme("song");
    CHECK(tabs() == QStringLiteral("home insert slide transitions"));
    w.edit()->setContext(QStringLiteral("titles"));
    CHECK(tabs() == QStringLiteral("home insert slide transitions"));
    for (const char* kind : {"bible", "media"}) {
        INFO(kind);
        w.open_theme(kind);
        CHECK(tabs() == QStringLiteral("home insert transitions"));
    }
    // A background theme is a fill: it opens on it.
    w.edit()->cancel();
    w.open_theme("bg");
    CHECK(tabs() == QStringLiteral("slide transitions"));
    CHECK(w.state->property("ribbonTab").toString() == QStringLiteral("slide"));
}

TEST_CASE("Typing into a new box does not borrow the last box's type", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Typing");
    auto* quick = w.exposed();
    w.add_text(QStringLiteral("Loud"));
    auto* text_edit = w.begin_typing();
    // Coloured and italic from the ribbon, the words selected; then the caret after them.
    REQUIRE(QMetaObject::invokeMethod(text_edit, "select", Q_ARG(int, 0), Q_ARG(int, 4)));
    QTest::qWait(0);
    const QVariantMap red{{QStringLiteral("color"), QStringLiteral("#ff0000")}, {QStringLiteral("italic"), true}};
    call(w.state, "applySelectionFormat", red);
    REQUIRE(w.flag_shown("italic"));
    QTest::qWait(50);
    REQUIRE(text_edit->setProperty("cursorPosition", 4));
    w.end_typing(true);
    QTest::qWait(0);

    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    w.begin_typing();
    // Nothing the operator typed yet, so nothing for Ctrl+Z to bring back.
    CHECK_FALSE(text_edit->property("canUndo").toBool());
    QTest::keyClick(quick, Qt::Key_X);
    QTest::qWait(0);
    const QString draft = w.state->property("textEditDraft").toString();
    INFO(QByteArray(draft.toUtf8()).toHex().toStdString());
    CHECK(draft.endsWith(QStringLiteral("x")));
    QString html;
    REQUIRE(QMetaObject::invokeMethod(text_edit, "getFormattedText", Q_RETURN_ARG(QString, html), Q_ARG(int, 0),
                                      Q_ARG(int, 1)));
    INFO(html.toStdString());
    CHECK_FALSE(html.contains(QStringLiteral("#ff0000")));
    CHECK_FALSE(html.contains(QStringLiteral("italic")));
    const auto second = w.sel("id").toString();
    w.end_typing(true);
    QTest::qWait(0);
    CHECK(w.canvas_object(second).value(QStringLiteral("text")).toString() == QStringLiteral("x"));
}

// The words on the stage are the HTML of what the box holds, its bold, italic
// and underline each where they belong.
TEST_CASE("A box on the stage shows its words in its own type", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Flags");
    const auto shown = [&w](const QString& id) {
        const QString html = call(w.state, "objectRichHtml", w.canvas_object(id), 1.0).toString();
        REQUIRE(html.contains(QStringLiteral("Welcome")));
        return html;
    };
    const auto id = w.add_text(QStringLiteral("Welcome"));
    for (const char* flag : {"none", "bold", "italic", "underline"}) {
        INFO(flag);
        const QString on = QString::fromLatin1(flag);
        REQUIRE(w.objects()
                    ->setText(id, QStringLiteral("Welcome"), on == QStringLiteral("bold"),
                              on == QStringLiteral("italic"), on == QStringLiteral("underline"))
                    .isEmpty());
        const QString html = shown(id);
        CHECK(html.contains(QStringLiteral("font-weight:700")) == (on == QStringLiteral("bold")));
        CHECK(html.contains(QStringLiteral("font-style:italic")) == (on == QStringLiteral("italic")));
        CHECK(html.contains(QStringLiteral("text-decoration:underline")) == (on == QStringLiteral("underline")));
        // Opened, the text typed into is the same.
        call(w.state, "beginTextEdit", w.canvas_object(id));
        const QVariant open_html =
            call(w.state, "objectRichHtml", w.canvas_object(id), w.state->property("stageScale"));
        CHECK(w.state->property("editHtml").toString() == open_html.toString());
        w.end_typing(false);
    }
    // Words styled one by one are not the box's to style.
    REQUIRE(w.objects()->setText(id, QStringLiteral("<i>Welcome</i> all"), true, false, false).isEmpty());
    CHECK_FALSE(shown(id).contains(QStringLiteral("font-weight:700")));
    CHECK(shown(id).contains(QStringLiteral("font-style:italic")));
}

TEST_CASE("Lines pasted into an open text box keep its type and go in one undo", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Paste");
    w.exposed();
    const QString before = QStringLiteral("Sing <color=#ff0000>loud</color>");
    const auto id = w.add_text(before);
    call(w.state, "beginTextEdit", w.selection());
    auto* text_edit = w.item("stageTextEdit");
    REQUIRE(QTest::qWaitFor([&] { return text_edit->hasActiveFocus(); }, 5000));

    // Three lines, one of them empty and one ending in spaces.
    QGuiApplication::clipboard()->setText(QStringLiteral("first  \n\nlast "));
    REQUIRE(text_edit->setProperty("cursorPosition", 5));
    REQUIRE(QMetaObject::invokeMethod(text_edit, "paste"));
    const QString words = QStringLiteral("Sing first  \n\nlast loud");
    CHECK(w.state->property("textEditDraft").toString() == words);
    CHECK(text_edit->property("cursorPosition").toInt() == 19);

    // A style on some of them leaves the words and the selection.
    REQUIRE(QMetaObject::invokeMethod(text_edit, "select", Q_ARG(int, 0), Q_ARG(int, 4)));
    w.strip("ribbonTypeStrip", "underline");
    CHECK(QTest::qWaitFor([&] {
        return text_edit->property("selectionStart").toInt() == 0 && text_edit->property("selectionEnd").toInt() == 4;
    }, 5000));
    CHECK(w.state->property("textEditDraft").toString() == words);
    seventhslide::app::TextEditTools tools;
    CHECK(tools.plainText(text_edit) == words);

    w.end_typing(true);
    CHECK(w.canvas_object(id).value(QStringLiteral("text")).toString()
          == QStringLiteral("<u>Sing</u> <color=#ff0000>first  </color>\n\n"
                            "last <color=#ff0000>loud</color>"));
    REQUIRE(w.edit()->undo().isEmpty());
    CHECK(w.canvas_object(id).value(QStringLiteral("text")).toString() == before);
}

TEST_CASE("Chords stay over their words as an open box's words are styled", "[ui][slide-editor][chords]")
{
    EditorWindow w;
    w.open_document(seventhslide::test::linked_doc({"Gr\u00fc\u00dfe [G]grace", "How [D]sweet the [C]sound"}, {0, 0}));
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("show_chords"), true).isEmpty());
    const auto places = [&w] {
        QStringList named;
        for (const auto& place : call(w.state, "editChordPlaces").toList()) {
            const auto m = place.toMap();
            named.push_back(m.value(QStringLiteral("chord")).toString()
                            + QString::number(m.value(QStringLiteral("pos")).toInt()));
        }
        return named;
    };
    const QStringList over{QStringLiteral("G6"), QStringLiteral("D16"), QStringLiteral("C26")};
    const auto open_box = [&w] {
        call(w.state, "beginTextEdit", w.selection());
        REQUIRE(w.state->property("textEditDraft").toString().startsWith(
            QStringLiteral("Gr\u00fc\u00dfe grace\nHow sweet the sound")));
    };
    open_box();
    CHECK(places() == over);
    REQUIRE(w.state->setProperty("editSelStart", 2));
    REQUIRE(w.state->setProperty("editSelEnd", 8));
    w.strip("ribbonTypeStrip", "bold");
    CHECK(places() == over);
    w.end_typing(true);

    // And once kept and opened again.
    open_box();
    CHECK(places() == over);
    CHECK(w.state->property("editHtml").toString().contains(QStringLiteral("font-weight:700")));
}

// Escape ends the typing and keeps it, in a Freeform item as in a theme, as
// a click elsewhere does.
TEST_CASE("Escape in a text box keeps what was typed", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Escape");
    auto* quick = w.exposed();
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    const auto id = w.sel("id").toString();
    w.begin_typing();
    seventhslide::test::type_text(quick, QStringLiteral("hi"));
    QTest::qWait(0);
    QTest::keyClick(quick, Qt::Key_Escape);
    QTest::qWait(0);
    CHECK_FALSE(w.state->property("textEditing").toBool());
    // The editor is still open: Escape ended the typing, not the window.
    CHECK(w.dialog->property("visible").toBool());
    CHECK(w.canvas_object(id).value(QStringLiteral("text")).toString() == QStringLiteral("hi"));
}

TEST_CASE("The slide buttons are on the Slide tab, for a Freeform item only", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Slides");
    CHECK(w.visible("ribbonDelete"));
    CHECK_FALSE(w.visible("ribbonDeleteSlide"));
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("slide")));
    CHECK_FALSE(w.visible("ribbonDelete"));
    CHECK(w.visible("ribbonDeleteSlide"));
    // A theme has no slides to add or delete.
    w.open_theme("song");
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("slide")));
    CHECK(w.visible("ribbonTitleSlides"));
    CHECK_FALSE(w.visible("ribbonDeleteSlide"));
}

TEST_CASE("The ribbon's slide buttons keep what was typed", "[ui][slide-editor]")
{
    for (const char* button : {"ribbonNewSlide", "ribbonDuplicateSlide", "ribbonDeleteSlide"}) {
        INFO(button);
        EditorWindow w;
        w.open_freeform("Slides");
        REQUIRE(w.edit()->slides()->insert().isEmpty());
        w.edit()->slides()->select(0);
        REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
        call(w.state, "beginTextEdit", w.selection());
        REQUIRE(w.state->setProperty("textEditDraft", QStringLiteral("hi")));
        w.press(button);
        CHECK_FALSE(w.state->property("textEditing").toBool());
        if (QByteArrayView(button) == "ribbonDeleteSlide") {
            REQUIRE(w.edit()->undo().isEmpty());
        }
        w.edit()->slides()->select(0);
        REQUIRE(w.objects()->canvasObjects().size() == 1);
        CHECK(w.objects()->canvasObjects().front().toMap().value(QStringLiteral("text")).toString()
              == QStringLiteral("hi"));
    }
}

// Group stands for all that arranges: each ends the typing the same way.
TEST_CASE("Arranging keeps what was being typed", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Arrange");
    const auto one = w.add_text(QStringLiteral("One"));
    const auto two = w.add_text(QStringLiteral("Two"));
    w.objects()->selectIds({one, two});
    REQUIRE(w.objects()->group().isEmpty());
    REQUIRE(w.objects()->canUngroup());
    call(w.state, "beginTextEdit", w.canvas_object(two));
    REQUIRE(w.state->setProperty("textEditDraft", QStringLiteral("Typed")));
    REQUIRE(w.state->property("textEditing").toBool());
    CHECK(w.control("ribbonGroup")->property("label").toString() == QStringLiteral("Ungroup"));

    w.press("ribbonGroup");
    CHECK_FALSE(w.state->property("textEditing").toBool());
    CHECK(w.canvas_object(two).value(QStringLiteral("text")).toString() == QStringLiteral("Typed"));
    CHECK(w.canvas_object(one).value(QStringLiteral("text")).toString() == QStringLiteral("One"));
    w.objects()->selectObject(two);
    CHECK(w.objects()->selectedIds() == QStringList{two});
}

// The stage puts a box's words where its vertical alignment says, as the
// output does: top, middle or bottom of a box taller than they are.
TEST_CASE("The stage puts a box's words at its vertical alignment", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Valign");
    const auto box = w.add_text(QStringLiteral("One line"));
    REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(box, 200, 100, 1200, 800)).isEmpty());
    auto* quick = w.exposed();
    // Where the drawn words start, as a share of the box's height: the first
    // row of the box with a light pixel in it (the slide is black).
    const auto first_line_at = [&] {
        QTest::qWait(50);
        for (const auto* item : visible_qml_items_of(quick->contentItem(), "StageBox")) {
            const QImage shot = quick->grabWindow();
            const qreal dpr = shot.devicePixelRatio();
            const QRectF r = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
            const int x0 = int(r.left() * dpr) + 3;
            const int x1 = int(r.right() * dpr) - 3;
            const int y0 = int(r.top() * dpr) + 3;
            const int y1 = int(r.bottom() * dpr) - 3;
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    if (qGray(shot.pixel(x, y)) > 128) {
                        return (y / dpr - r.top()) / r.height();
                    }
                }
            }
            FAIL("no words drawn");
        }
        FAIL("no stage box");
        return -1.0;
    };
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("valign"), QStringLiteral("top")).isEmpty());
    w.objects()->clearSelection();
    CHECK(first_line_at() < 0.1);
    w.objects()->selectObject(box, false);
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("valign"), QStringLiteral("bottom")).isEmpty());
    w.objects()->clearSelection();
    CHECK(first_line_at() > 0.8);
    w.objects()->selectObject(box, false);
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("valign"), QStringLiteral("middle")).isEmpty());
    w.objects()->clearSelection();
    const double middle = first_line_at();
    CHECK(middle > 0.35);
    CHECK(middle < 0.55);
}

// What the editor costs per thing done, QML and a frame included: each step
// is the edit, the events it posts, and a grab of the window (its sync and
// render). Run with "[.bench]".
TEST_CASE("bench: slide editor", "[.bench]")
{
    EditorWindow w;
    const auto id = w.open_freeform("Bench");
    auto* quick = w.exposed();
    const auto settle = [&] {
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        (void)quick->grabWindow();
    };
    const auto time = [&](const char* what, int n, const auto& step) {
        settle();
        QElapsedTimer t;
        t.start();
        for (int i = 0; i < n; ++i) {
            step(i);
            settle();
        }
        std::printf("  %-52s %8.2f ms\n", what, static_cast<double>(t.nsecsElapsed()) / 1e6 / n);
    };

    // A service deck: 40 slides, each four text boxes and two shapes.
    constexpr int k_slides = 40;
    auto* slides = w.edit()->slides();
    for (int s = 0; s < k_slides; ++s) {
        if (s > 0) {
            REQUIRE(slides->insert().isEmpty());
        }
        for (int b = 0; b < 4; ++b) {
            REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
            REQUIRE(w.objects()
                        ->setText(w.sel("id").toString(),
                                  QStringLiteral("**Point %1** of slide %2\nA _second_ line\nA third")
                                      .arg(b)
                                      .arg(s),
                                  false, false, false)
                        .isEmpty());
            REQUIRE(w.objects()->setGeometries(seventhslide::test::geometry(
                        w.sel("id").toString(), 80, 60 + b * 240, 1200, 200))
                        .isEmpty());
        }
        for (int k = 0; k < 2; ++k) {
            REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
        }
    }
    REQUIRE(w.edit()->save().isEmpty());
    std::printf("\nslide editor, %d slides x 6 objects\n", k_slides);

    time("open the deck", 3, [&](int) { REQUIRE(w.edit()->openFreeform(id)); });

    slides->select(k_slides / 2);
    settle();
    const auto objects = w.objects()->canvasObjects();
    REQUIRE(objects.size() == 6);
    const auto box = objects.back().toMap().value(QStringLiteral("id")).toString();
    const auto text_box = map_with(objects, "type", QStringLiteral("text")).value(QStringLiteral("id")).toString();
    w.objects()->selectObject(text_box);

    time("a frame with nothing changed", 20, [&](int) {});
    time("pick another slide", 20, [&](int i) { slides->select((k_slides / 2 + 1 + i) % k_slides); });
    slides->select(k_slides / 2);
    w.objects()->selectObject(text_box);
    time("select another object", 20,
         [&](int i) { w.objects()->selectObject(i % 2 ? text_box : box); });
    REQUIRE(w.state->setProperty("sidebarOpen", false));
    time("select another object, the sidebar shut", 20,
         [&](int i) { w.objects()->selectObject(i % 2 ? text_box : box); });
    REQUIRE(w.state->setProperty("sidebarOpen", true));
    w.objects()->selectObject(text_box);
    time("change the box's colour", 20, [&](int i) {
        REQUIRE(w.objects()
                    ->setSelectedProperty(QStringLiteral("font_color"),
                                          i % 2 ? QStringLiteral("#ff0000") : QStringLiteral("#00ff00"))
                    .isEmpty());
    });
    time("move a box (one geometry edit)", 40, [&](int i) {
        if (i == 0) {
            w.objects()->beginGesture();
        }
        REQUIRE(w.objects()
                    ->setGeometries(seventhslide::test::geometry(text_box, 80 + i, 300, 1200, 200))
                    .isEmpty());
    });
    time("  and the gesture's end", 1, [&](int) { w.objects()->endGesture(); });
    time("switch ribbon tab", 20, [&](int i) {
        static const char* tabs[] = {"insert", "slide", "transitions", "animations", "home"};
        REQUIRE(w.state->setProperty("ribbonTab", QString::fromLatin1(tabs[i % 5])));
    });
    call(w.state, "beginTextEdit", w.selection());
    time("move the caret while typing", 40, [&](int i) {
        REQUIRE(w.state->setProperty("editSelStart", i % 20));
        REQUIRE(w.state->setProperty("editSelEnd", i % 20));
    });
    w.end_typing(false);

    w.open_theme("song");
    settle();
    w.objects()->selectObject(
        w.objects()->canvasObjects().front().toMap().value(QStringLiteral("id")).toString());
    time("text theme: change the font size", 20, [&](int i) {
        REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("font_size"), 60 + (i % 2) * 4).isEmpty());
    });
}

// A box that shows the slide's lines is drawn by the output's own painter,
// which finds a library font by the library's name for it. Qt may know the
// file by another ("EB Garamond" for "EB Garamond 08"): handed that, the
// painter found nothing and drew in the stand-in until the box was opened.
TEST_CASE("A box showing the slide's lines draws in its library font", "[ui][slide-editor][fonts]")
{
    EditorWindow w;
    w.facade.fonts()->set_may_reload([] { return true; });
    seventhslide::app::FontStore store(*w.facade.open_library().database(), w.facade.media_root());
    REQUIRE(store.import_file(seventhslide::test::fixture_font("SSFixtureSansSemibold-Regular.ttf"))
                .error.empty());
    w.facade.fonts()->library_fonts_changed();
    const auto family = QString::fromUtf8(seventhslide::test::k_fixture_semibold.data(),
                                          static_cast<qsizetype>(seventhslide::test::k_fixture_semibold.size()));
    // The case at hand: Qt names the file otherwise.
    REQUIRE(w.facade.fonts()->painted(family) != family);

    w.open_document(seventhslide::test::linked_doc({"A line of words"}, {0}));
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("font_family"), family).isEmpty());
    auto* quick = w.exposed();
    QTest::qWait(50);

    QStringList drawn;
    for (const QQuickItem* words : seventhslide::test::visible_items_of(
             quick->contentItem(), "seventhslide::app::OverlayTextItem")) {
        drawn << words->property("object").toMap().value(QStringLiteral("font_family")).toString();
    }
    CHECK(drawn == QStringList{family});
}

// Open, a box that shows the slide's lines spaces them as the output does:
// room over each for chord names only when the box shows chords.
TEST_CASE("An open box showing the slide's lines keeps their spacing", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_document(seventhslide::test::linked_doc({"First line", "Second line"}, {0, 0}));
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("font_size"), 64).isEmpty());
    w.exposed();

    // Top padding, and the step from the first line to the second.
    const auto open_box = [&] {
        auto* text_edit = w.begin_typing();
        REQUIRE(w.state->property("textEditDraft").toString().startsWith(QStringLiteral("First line\nSecond line")));
        QRectF first;
        QRectF second;
        REQUIRE(QMetaObject::invokeMethod(text_edit, "positionToRectangle", Q_RETURN_ARG(QRectF, first),
                                          Q_ARG(int, 0)));
        REQUIRE(QMetaObject::invokeMethod(text_edit, "positionToRectangle", Q_RETURN_ARG(QRectF, second),
                                          Q_ARG(int, 11)));
        const double top = text_edit->property("topPadding").toDouble();
        w.end_typing(false);
        QTest::qWait(0);
        return std::pair{top, second.y() - first.y()};
    };

    const auto [plain_top, plain_step] = open_box();
    const auto box = w.selection();
    const int px = std::max(8, static_cast<int>(std::lround(box.value(QStringLiteral("font_size")).toDouble()
                                                            * w.state->property("stageScale").toDouble())));
    CHECK(plain_top == 0);
    CHECK_THAT(plain_step, WithinAbs(std::ceil(px * box.value(QStringLiteral("line_height")).toDouble()), 1.0));

    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("show_chords"), true).isEmpty());
    const auto [chord_top, chord_step] = open_box();
    CHECK(chord_top > 0);
    CHECK(chord_step > plain_step);
}

// One picker has the cue's label, whatever its kind, and with a cue of the same
// label before it, whether it is that one's repeat.
TEST_CASE("The ribbon sets a cue's label, its repeat and its Bible verse", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Labels");
    auto* cues = w.edit()->cues();
    REQUIRE(cues->setLineControl(true).isEmpty());
    cues->select(0);
    REQUIRE(cues->setVerse(QStringLiteral("Chorus"), 2).isEmpty());
    REQUIRE(cues->insert(QStringLiteral("Sung again")).isEmpty());
    w.exposed();
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("cues")));
    auto* picker = need_qml_object(w.control("ribbonCueLabel"), "OptionField");
    const auto shown = [&] { return picker->property("text").toString().toStdString(); };
    const auto cue = [&](const char* key) { return cues->current().value(QString::fromLatin1(key)); };

    CHECK(shown() == "Chorus");
    CHECK(cue("verse_number").toInt() == 2);
    auto* repeat = w.control("ribbonCueNewSection");
    REQUIRE(QMetaObject::invokeMethod(repeat, "clicked"));
    CHECK(cue("section_start").toBool());
    CHECK(repeat->property("toggled").toBool());
    CHECK(shown() == "Chorus");
    REQUIRE(QMetaObject::invokeMethod(repeat, "clicked"));
    CHECK_FALSE(cue("section_start").toBool());

    // Nothing before the first cue for it to repeat.
    CHECK(repeat->property("enabled").toBool());
    cues->select(0);
    CHECK_FALSE(repeat->property("enabled").toBool());
    cues->select(1);

    CHECK(w.visible("ribbonCueNumber"));
    CHECK_FALSE(w.visible("ribbonCueChapter"));
    w.pick("ribbonCueLabel", QStringLiteral("bible"));
    CHECK(shown() == "Bible verse");
    CHECK_FALSE(w.visible("ribbonCueNumber"));
    w.commit("ribbonCueChapter", 3);
    w.commit("ribbonCueVerse", 16);
    CHECK(cue("chapter").toInt() == 3);
    CHECK(cue("verse").toInt() == 16);
    w.pick("ribbonCueLabel", QString());
    CHECK(cue("chapter").toInt() == 0);
    CHECK_FALSE(w.visible("ribbonCueNumber"));
    CHECK_FALSE(w.visible("ribbonCueChapter"));
}

// What a text box shows of its cues is the box's, in the sidebar: nothing
// without line control, and only the first switch until the box shows cues.
TEST_CASE("The sidebar has what a text box shows of its cues", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Cues");
    REQUIRE(w.state->setProperty("sectionClosed", QVariantMap{}));
    auto* cues = w.edit()->cues();
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    w.exposed();
    const auto toggle = [&](const char* name) {
        REQUIRE(w.visible(name));
        w.toggle(name);
        QTest::qWait(0);
    };
    CHECK_FALSE(w.visible("sideShowsCues"));

    REQUIRE(cues->setLineControl(true).isEmpty());
    cues->select(0);
    REQUIRE(cues->setScripture(3, 16).isEmpty());
    REQUIRE(cues->rename(QStringLiteral("For God so loved")).isEmpty());
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    QTest::qWait(0);
    CHECK_FALSE(w.visible("sideShowUpcoming"));
    CHECK_FALSE(w.visible("sideCueChords"));
    CHECK_FALSE(w.visible("sideCueShowRef"));
    toggle("sideScroll");
    toggle("sideShowsCues");
    CHECK(w.sel("cue_linked").toBool());
    // Its cues' lines do not scroll, on the stage as on the output.
    CHECK_FALSE(w.visible("sideScroll"));
    CHECK_FALSE(w.canvas_object(w.sel("id").toString())
                    .value(QStringLiteral("canvas_object"))
                    .value<canvas::Object>()
                    .scroll.on);

    CHECK_FALSE(w.visible("sideUpcomingColor"));
    toggle("sideShowUpcoming");
    CHECK(w.sel("show_upcoming").toBool());
    CHECK(w.visible("sideUpcomingColor"));
    CHECK(w.visible("sideUpcomingSize"));
    CHECK(w.visible("sideUpcomingStyle"));
    CHECK_FALSE(w.visible("sideChordSize"));
    toggle("sideCueChords");
    CHECK(w.sel("show_chords").toBool());
    CHECK(w.visible("sideChordSize"));

    // The picked cue's verse, by its number; a cue with none has no switch.
    CHECK(w.control("sideCueShowRef")->property("accessibleName").toString() == QStringLiteral("Show number 3:16"));
    CHECK(cues->current().value(QStringLiteral("show_ref")).toBool());
    toggle("sideCueShowRef");
    CHECK_FALSE(cues->current().value(QStringLiteral("show_ref")).toBool());
    CHECK(w.objects()->selectedIds().size() == 1);
    REQUIRE(cues->setVerse(QStringLiteral("Verse"), 1).isEmpty());
    QTest::qWait(0);
    CHECK_FALSE(w.visible("sideCueShowRef"));

    toggle("sideShowsCues");
    CHECK_FALSE(w.sel("cue_linked").toBool());
    CHECK_FALSE(w.visible("sideShowUpcoming"));
}

TEST_CASE("The ribbon sets the chord of the words highlighted", "[ui][slide-editor][chords]")
{
    EditorWindow w;
    w.open_document(seventhslide::test::linked_doc({"[G]Amazing grace"}, {0}));
    auto* cues = w.edit()->cues();
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("show_chords"), true).isEmpty());
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("cues")));
    auto* quick = w.exposed();
    auto* chord = w.item("ribbonCaretChord");
    CHECK_FALSE(chord->isEnabled());

    call(w.state, "beginTextEdit", w.selection());
    auto* words = w.control("stageTextEdit");
    REQUIRE(seventhslide::test::wait_until([&] { return quick->activeFocusItem() == words; }));
    CHECK(chord->isEnabled());
    REQUIRE(QMetaObject::invokeMethod(words, "select", Q_ARG(int, 8), Q_ARG(int, 13)));
    CHECK(chord->property("text").toString().isEmpty());
    call(chord, "focusInput");
    QTest::keyClick(quick, 'C');
    QTest::keyClick(quick, Qt::Key_Return);
    CHECK(chord->property("text").toString() == QStringLiteral("C"));
    w.end_typing(true);
    CHECK(cues->current().value(QStringLiteral("text")).toString() == QStringLiteral("[G]Amazing [C]grace"));

    // The cue list changes the words alone, the chords kept on theirs.
    call(w.state, "beginCueInlineRename", 0);
    CHECK(w.state->property("cueInlineRenameDraft").toString() == QStringLiteral("Amazing grace"));
    w.state->setProperty("cueInlineRenameDraft", QStringLiteral("Such amazing grace"));
    call(w.state, "commitCueInlineRename");
    CHECK(cues->current().value(QStringLiteral("text")).toString() == QStringLiteral("[G]Such amazing [C]grace"));
}

// Of two chords in one word, the nearer one is the caret's: emptying the field
// takes that one alone, and leaving the field after Enter takes no other.
TEST_CASE("The ribbon's chord field sets the caret's chord once", "[ui][slide-editor][chords]")
{
    EditorWindow w;
    w.open_document(seventhslide::test::linked_doc({"[G]Ama[G]zing"}, {0}));
    auto* cues = w.edit()->cues();
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("show_chords"), true).isEmpty());
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("cues")));
    auto* quick = w.exposed();
    auto* chord = w.item("ribbonCaretChord");

    call(w.state, "beginTextEdit", w.selection());
    auto* words = w.control("stageTextEdit");
    REQUIRE(seventhslide::test::wait_until([&] { return quick->activeFocusItem() == words; }));
    REQUIRE(QMetaObject::invokeMethod(words, "select", Q_ARG(int, 5), Q_ARG(int, 5)));
    REQUIRE(chord->property("text").toString() == QStringLiteral("G"));
    call(chord, "focusInput");
    call(chord, "selectAll");
    QTest::keyClick(quick, Qt::Key_Backspace);
    QTest::keyClick(quick, Qt::Key_Return);
    CHECK(chord->property("text").toString() == QStringLiteral("G"));
    REQUIRE(QMetaObject::invokeMethod(words, "forceActiveFocus"));
    w.end_typing(true);
    CHECK(cues->current().value(QStringLiteral("text")).toString() == QStringLiteral("[G]Amazing"));
}

// Its own lines take the box's bold beside the lines to come, which are styled,
// and are the cues' own words still.
TEST_CASE("A bold linked box opened and closed as it was is no edit", "[ui][slide-editor][chords]")
{
    EditorWindow w;
    auto doc = seventhslide::test::linked_doc({"Amazing grace", "How sweet"}, {0, 1});
    auto& box = doc.decks.front().slides.front().objects.front();
    box.bold = true;
    box.show_upcoming = true;
    w.open_document(doc);
    call(w.state, "beginTextEdit", w.selection());
    REQUIRE(w.state->property("editUpcoming").toInt() == 1);
    CHECK(w.flag_shown("bold"));
    // The line to come takes it too.
    w.state->setProperty("editSelStart", 18);
    w.state->setProperty("editSelEnd", 18);
    REQUIRE(w.state->property("textEditDraft").toString() == QStringLiteral("Amazing grace\nHow sweet"));
    CHECK(w.flag_shown("bold"));
    w.end_typing(true);
    CHECK(w.state->property("errorText").toString().isEmpty());
    CHECK_FALSE(w.edit()->canUndo());
}

// Superscript on a whole linked box styles the slide's own lines, one that
// starts with chords alone among them, and leaves the words and chords alone.
TEST_CASE("Superscript takes a linked box whose line starts with chords alone", "[ui][slide-editor][chords]")
{
    EditorWindow w;
    auto doc = seventhslide::test::linked_doc({"Amaz", "[ G ]", "ing", "Next"}, {0, 0, 0, 1});
    auto& deck = doc.decks.front();
    deck.cue_flow = {{.id = "c3", .runs_on = true, .in_word = true}};
    deck.slides.front().objects.front().show_upcoming = true;
    w.open_document(doc);
    REQUIRE(w.edit()->cues()->linkedEditInfo().value(QStringLiteral("upcoming")).toInt() == 1);

    w.strip("ribbonTypeStrip", "super");
    const auto* box = need(w.edit()->freeform_editor().selected_item());
    CHECK(box->cue_overlays.size() == 2);
    CHECK(box->cue_overlays.contains("c1"));
    CHECK(box->cue_overlays.contains("c3"));
    CHECK(w.edit()->freeform_editor().document().cues == doc.cues);
}

// A linked box shows its cues' characters: a key that would change one never
// reaches it, and only its line breaks are the box's own.
TEST_CASE("A linked box takes the keys that move and break its lines, and none that change them", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_document(seventhslide::test::linked_doc({"Amazing\ngrace"}, {0}));
    auto* quick = w.exposed();
    auto* words = w.begin_typing();
    REQUIRE(seventhslide::test::wait_until([&] {
        return quick->activeFocusItem() == words && !w.state->property("editHtmlSuppress").toBool();
    }));
    const auto draft = [&] { return w.state->property("textEditDraft").toString(); };
    const auto reloads = [&] { return w.state->property("editHtmlRev").toInt(); };
    const QString both = QStringLiteral("Amazing\ngrace");
    REQUIRE(draft() == both);

    // The text put back after a key would count one more here: the key is stopped before.
    const int before = reloads();
    const auto stopped = [&](Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QTest::keyClick(quick, key, modifiers);
        INFO("key " << static_cast<int>(key) << ", modifiers " << modifiers.toInt());
        CHECK(draft() == both);
        CHECK(reloads() == before);
    };
    REQUIRE(words->setProperty("cursorPosition", 3));
    stopped(Qt::Key_X);
    stopped(Qt::Key_Space);
    stopped(Qt::Key_Backspace);
    stopped(Qt::Key_Delete);
    stopped(Qt::Key_H, Qt::MetaModifier);
    REQUIRE(words->setProperty("cursorPosition", 8));
    stopped(Qt::Key_Backspace, Qt::AltModifier);
    REQUIRE(QMetaObject::invokeMethod(words, "select", Q_ARG(int, 5), Q_ARG(int, 9)));
    stopped(Qt::Key_X, Qt::ControlModifier);
    stopped(Qt::Key_Backspace);

    QTest::keyClick(quick, Qt::Key_A, Qt::ControlModifier);
    CHECK(words->property("selectedText").toString().size() == both.size());
    REQUIRE(words->setProperty("cursorPosition", 3));
    QTest::keyClick(quick, Qt::Key_Left, Qt::ControlModifier);
    CHECK(words->property("cursorPosition").toInt() == 0);
    // A line break goes and comes back.
    REQUIRE(words->setProperty("cursorPosition", 8));
    QTest::keyClick(quick, Qt::Key_Backspace);
    CHECK(draft() == QStringLiteral("Amazinggrace"));
    QTest::keyClick(quick, Qt::Key_Return);
    CHECK(draft() == both);
    REQUIRE(words->setProperty("cursorPosition", 7));
    QTest::keyClick(quick, Qt::Key_Delete);
    CHECK(draft() == QStringLiteral("Amazinggrace"));
    CHECK(reloads() == before);

    // What a paste puts in is taken out again, the caret back where it was.
    REQUIRE(words->setProperty("cursorPosition", 3));
    REQUIRE(QMetaObject::invokeMethod(words, "insert", Q_ARG(int, 3), Q_ARG(QString, QStringLiteral("xyz"))));
    QCoreApplication::processEvents();
    CHECK(words->property("length").toInt() == 12);
    CHECK(words->property("cursorPosition").toInt() == 3);
}

// The ribbon's button lights for the box as a whole, as B, I and U do: when every
// word is superscript. A press then takes it off again.
TEST_CASE("Superscript goes on and off a box whose text is not open", "[ui][slide-editor]")
{
    EditorWindow w;
    const auto on_and_off = [&w] {
        for (const bool on : {true, false}) {
            w.strip("ribbonTypeStrip", "super");
            QCoreApplication::processEvents();
            CHECK(w.super_shown() == on);
        }
    };

    SECTION("a Freeform text box")
    {
        w.open_freeform("Card");
        const auto box = w.add_text(QStringLiteral("Welcome\n\nhome"));
        const auto lit = [&w] {
            return w.control("ribbonTypeStrip")->property("items").toList().at(3).toMap().value(QStringLiteral("on")).toBool();
        };
        CHECK_FALSE(lit());
        w.strip("ribbonTypeStrip", "super");
        CHECK(lit());
        w.strip("ribbonTypeStrip", "super");
        CHECK_FALSE(lit());
        CHECK(w.canvas_object(box).value(QStringLiteral("text")).toString() == QStringLiteral("Welcome\n\nhome"));

        // One word is not the box.
        REQUIRE(w.objects()->setText(box, QStringLiteral("<sup>1</sup> In the beginning"), false, false, false)
                    .isEmpty());
        CHECK_FALSE(w.super_shown());
        // Nor is a box with no words.
        REQUIRE(w.objects()->setText(box, QString(), false, false, false).isEmpty());
        CHECK_FALSE(w.super_shown());
        w.objects()->clearSelection();
        CHECK_FALSE(w.super_shown());
    }
    SECTION("a theme's text box")
    {
        w.open_theme("song");
        w.add_text(QStringLiteral("Welcome"));
        on_and_off();
        CHECK(w.selection().value(QStringLiteral("text")).toString() == QStringLiteral("Welcome"));
    }
    SECTION("a linked box: its slide's own cues, not the lines still to come")
    {
        auto doc = seventhslide::test::linked_doc({"Amazing", "grace", "How sweet", "Next"}, {0, 0, 0, 1});
        doc.decks.front().cue_flow = {{.id = "c2", .runs_on = true}};
        doc.decks.front().slides.front().objects.front().show_upcoming = true;
        w.open_document(doc);
        CHECK_FALSE(w.super_shown());
        on_and_off();
        const auto* box = need(w.edit()->freeform_editor().selected_item());
        CHECK(box->cue_overlays.empty());

        // A verse number is superscript from the start, and is not the box.
        for (int verse = 16; auto& cue : doc.cues) {
            cue.chapter = 3;
            cue.verse = verse++;
            cue.show_ref = true;
        }
        w.open_document(doc);
        CHECK_FALSE(w.super_shown());

        // Taken off again, it leaves the number as the box draws it: with the
        // box's text closed, and open with the caret in a number, in the
        // words, or with both selected.
        const auto overlays = [&w] { return w.edit()->freeform_editor().selected_item()->cue_overlays; };
        const auto select = [&w](int from, int to) {
            auto* words = w.begin_typing();
            REQUIRE(QMetaObject::invokeMethod(words, "select", Q_ARG(int, from), Q_ARG(int, to)));
        };
        for (const char* look : {"", "<rise=20>0</rise>"}) {
            INFO("look " << look);
            doc.decks.front().slides.front().objects.front().verse_ref_look = look;
            w.open_document(doc);
            on_and_off();
            CHECK(overlays().empty());
            for (const auto& [from, to] : {std::pair{0, 0}, std::pair{8, 8}, std::pair{15, 15},
                                           std::pair{0, 10}, std::pair{8, 20}}) {
                INFO("from " << from << " to " << to);
                select(from, to);
                CHECK_FALSE(w.super_shown());
                on_and_off();
                w.end_typing(true);
                CHECK(overlays().empty());
            }
        }
        // The number selected by itself, or with the space after it, is lowered.
        for (const int to : {4, 5}) {
            INFO("to " << to);
            w.open_document(doc);
            select(0, to);
            CHECK(w.super_shown());
            w.strip("ribbonTypeStrip", "super");
            w.end_typing(true);
            CHECK(overlays().size() == 1);
        }
        // Verses with no words are their numbers, which it lowers.
        for (auto& cue : doc.cues) {
            cue.text.clear();
        }
        w.open_document(doc);
        CHECK(w.super_shown());
        w.strip("ribbonTypeStrip", "super");
        QCoreApplication::processEvents();
        CHECK_FALSE(w.super_shown());
    }
}

// Typing ended after the cues or the selection change is refused, as its lines
// are not theirs: it ends first, whatever changes them.
TEST_CASE("What changes a linked box's cues keeps the styling typed into it", "[ui][slide-editor]")
{
    EditorWindow w;
    auto doc = seventhslide::test::linked_doc({"For God so loved", "the {who}", "Next"}, {0, 0, 1});
    doc.fields["who"] = "world";
    doc.cues.front().chapter = 3;
    doc.cues.front().verse = 16;
    doc.cues.front().show_ref = true;
    w.open_document(std::move(doc));
    REQUIRE(w.objects()->insert(QStringLiteral("shape")).isEmpty());
    REQUIRE(w.edit()->animations()->add(QStringLiteral("fade")).isEmpty());
    w.objects()->selectObject(QStringLiteral("t1"));
    auto* cues = w.edit()->cues();
    call(w.state, "beginTextEdit", w.selection());
    REQUIRE(w.state->property("textEditId").toString() == QStringLiteral("t1"));
    w.strip("ribbonTypeStrip", "bold");

    std::string second = "<b>the {who}</b>";
    SECTION("the cue deleted")
    {
        REQUIRE(QMetaObject::invokeMethod(w.control("ribbonDeleteCue"), "clicked"));
        CHECK(cues->rows().size() == 2);
    }
    SECTION("the verse number changed")
    {
        w.commit("ribbonCueVerse", 17);
        CHECK(cues->current().value(QStringLiteral("verse")).toInt() == 17);
    }
    SECTION("the label taken off")
    {
        w.pick("ribbonCueLabel", QString());
        CHECK(cues->current().value(QStringLiteral("chapter")).toInt() == 0);
    }
    SECTION("the verse number hidden")
    {
        w.toggle("sideCueShowRef");
        CHECK_FALSE(cues->current().value(QStringLiteral("show_ref")).toBool());
    }
    SECTION("a field renamed")
    {
        REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
        auto* name = need(
            seventhslide::test::row_of(w.item("fieldsList"), 0)->findChild<QObject*>(QStringLiteral("fieldName")));
        REQUIRE(QMetaObject::invokeMethod(name, "committed", Q_ARG(QString, QStringLiteral("whom"))));
        CHECK(w.field_names() == std::vector<std::string>{"whom"});
        CHECK(w.state->property("textEditDraft").toString().contains(QStringLiteral("{whom}")));
        w.end_typing(true);  // the box is still open, for the fields' +
        second = "<b>the {whom}</b>";
    }
    SECTION("a field deleted")
    {
        REQUIRE(QMetaObject::invokeMethod(w.state, "fieldsAsked"));
        REQUIRE(need_qml_object(w.dialog, "FieldsWindow")->setProperty("selectedName", QStringLiteral("who")));
        REQUIRE(QMetaObject::invokeMethod(w.control("fieldsDelete"), "clicked"));
        CHECK_FALSE(w.edit()->freeform_editor().document().fields.contains("who"));
        CHECK(w.state->property("textEditing").toBool());
        w.end_typing(true);
        second = "<b>the </b>";
    }
    SECTION("line control turned off, and back by Undo")
    {
        REQUIRE(QMetaObject::invokeMethod(w.control("ribbonLineControl"), "clicked"));
        CHECK_FALSE(cues->lineControl());
        w.end_typing(true);
        REQUIRE(w.objects()->undo().isEmpty());
        w.objects()->selectObject(QStringLiteral("t1"));
    }
    SECTION("another object's animation picked")
    {
        call(w.state, "selectAnimation", w.edit()->animations()->list().front());
        CHECK(w.objects()->selectedType() == QStringLiteral("shape"));
        w.end_typing(true);
        w.objects()->selectObject(QStringLiteral("t1"));
    }
    CHECK_FALSE(w.state->property("textEditing").toBool());
    w.end_typing(true);
    CHECK(w.state->property("errorText").toString().isEmpty());
    const auto* box = need(w.edit()->freeform_editor().selected_item());
    REQUIRE(box->cue_overlays.contains("c2"));
    const auto& overlay = box->cue_overlays.at("c2");
    INFO(overlay);
    CHECK(overlay == second);
}

TEST_CASE("The Edit cues window edits each cue's words and chords", "[ui][slide-editor][chords]")
{
    EditorWindow w;
    w.open_freeform("Cues");
    auto* cues = w.edit()->cues();
    REQUIRE(cues->setLineControl(true).isEmpty());
    cues->select(0);
    REQUIRE(cues->rename(QStringLiteral("Amazing grace")).isEmpty());
    REQUIRE(cues->setVerse(QStringLiteral("Verse"), 1).isEmpty());
    REQUIRE(cues->insert(QStringLiteral("That [G]saved a wretch")).isEmpty());
    cues->select(0);
    auto* quick = w.exposed();
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("cues")));

    auto* words = w.item("cuesWords");
    auto* chord = w.control("cuesChord");
    const auto texts = [&] { return values_of(cues->rows(), "text"); };
    const auto open = [&] {
        w.press("ribbonEditCues");
        REQUIRE(seventhslide::test::wait_until([&] { return quick->activeFocusItem() == words; }));
    };
    const auto shell = [&] { return need_qml_object(w.dialog, "SlideCuesWindow"); };
    const auto set_chord = [&](int at, const char* name) {
        REQUIRE(words->setProperty("cursorPosition", at));
        call(chord, "focusInput");
        seventhslide::test::type_text(quick, QString::fromLatin1(name));
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(quick->activeFocusItem() == words);
    };

    // A chord on each of two words, then on to the next cue with Down.
    open();
    CHECK(accessible_name(words) == QStringLiteral("Words"));
    set_chord(2, "G");
    set_chord(10, "C");
    // As a Mac sends an arrow key.
    QTest::keyClick(quick, Qt::Key_Down, Qt::KeypadModifier);
    CHECK(cues->index() == 1);
    REQUIRE(words->setProperty("cursorPosition", 6));
    CHECK(chord->property("text").toString() == QStringLiteral("G"));
    // A chord still being typed lands before Done.
    call(chord, "focusInput");
    seventhslide::test::type_text(quick, QStringLiteral("Em"));
    call(shell(), "done");
    CHECK_FALSE(shell()->property("open").toBool());
    const QStringList kept{QStringLiteral("[G]Amazing [C]grace"), QStringLiteral("That [Em]saved a wretch")};
    CHECK(texts() == kept);
    // All of it is one step.
    REQUIRE(w.edit()->undo().isEmpty());
    CHECK(texts() == QStringList{QStringLiteral("Amazing grace"), QStringLiteral("That [G]saved a wretch")});
    REQUIRE(w.edit()->redo().isEmpty());

    // Enter splits a cue at the caret, and at its end starts a new one, which
    // has the same label; Backspace takes the empty one away.
    cues->select(0);
    open();
    REQUIRE(words->setProperty("cursorPosition", 8));
    QTest::keyClick(quick, Qt::Key_Return);
    REQUIRE(seventhslide::test::wait_until([&] { return cues->rows().size() == 3; }));
    CHECK(cues->index() == 1);
    REQUIRE(words->setProperty("cursorPosition", 5));
    QTest::keyClick(quick, Qt::Key_Return);
    CHECK(cues->rows().size() == 4);
    CHECK(cues->rows().at(2).toMap().value(QStringLiteral("code")).toString() == QStringLiteral("V1"));
    QTest::keyClick(quick, Qt::Key_Backspace);
    CHECK(cues->rows().size() == 3);
    CHECK(cues->index() == 1);
    CHECK(texts().at(1) == QStringLiteral("[C]grace"));

    // Cancel takes all of it back, once discarding is confirmed.
    call(shell(), "cancel");
    auto* confirm = w.control("cuesDiscardConfirm");
    REQUIRE(confirm->property("open").toBool());
    REQUIRE(QMetaObject::invokeMethod(confirm, "accepted"));
    CHECK_FALSE(shell()->property("open").toBool());
    CHECK(texts() == kept);
    CHECK_FALSE(w.edit()->canRedo());
}

TEST_CASE("The Edit cues window keeps its place and what is in hand", "[ui][slide-editor][chords]")
{
    EditorWindow w;
    w.open_freeform("Cues");
    auto* cues = w.edit()->cues();
    REQUIRE(cues->setLineControl(true).isEmpty());
    cues->select(0);
    REQUIRE(cues->rename(QStringLiteral("Amazing grace")).isEmpty());
    for (int i = 1; i < 60; ++i) {
        REQUIRE(cues->insert(QStringLiteral("Line %1 of the song").arg(i)).isEmpty());
    }
    cues->select(0);
    auto* quick = w.exposed();
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("cues")));
    auto* words = w.item("cuesWords");
    auto* chord = w.control("cuesChord");
    auto* shell = need_qml_object(w.dialog, "SlideCuesWindow");
    const auto open = [&] {
        w.press("ribbonEditCues");
        REQUIRE(seventhslide::test::wait_until([&] { return quick->activeFocusItem() == words; }));
    };
    const auto draft = [&] { return shell->property("draft").toString().toStdString(); };
    // Whether ``list`` has made row ``index``, and shows all of it.
    const auto in_sight = [](QQuickItem* list, int index) {
        const QQuickItem* row = made_row(list, index);
        const double top = list->property("contentY").toDouble();
        return row != nullptr && row->y() >= top
            && row->y() + row->height() <= top + list->property("height").toDouble();
    };

    SECTION("Cancel leaves what was selected on the slide")
    {
        REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
        const auto before = w.objects()->selectedIds();
        REQUIRE(before.size() == 1);
        open();
        QTest::keyClick(quick, Qt::Key_Down);
        CHECK(cues->index() == 1);
        call(shell, "cancel");
        CHECK_FALSE(shell->property("open").toBool());
        CHECK(cues->index() == 0);
        CHECK(w.objects()->selectedIds() == before);
    }
    SECTION("Tab goes to the word's chord, and Enter comes back")
    {
        open();
        QTest::keyClick(quick, Qt::Key_Tab);
        CHECK(chord->property("inputFocused").toBool());
        QTest::keyClick(quick, 'G');
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(quick->activeFocusItem() == words);
        CHECK(draft() == "[G]Amazing grace");
        QTest::keyClick(quick, Qt::Key_Backtab, Qt::ShiftModifier);
        CHECK(quick->activeFocusItem() != words);
        CHECK(draft() == "[G]Amazing grace");
    }
    SECTION("The chord field shows the word the caret is in once it lets go")
    {
        const auto shown = [&] { return chord->property("text").toString().toStdString(); };
        REQUIRE(cues->rename(QStringLiteral("[G]Amazing grace")).isEmpty());
        open();
        QTest::keyClick(quick, Qt::Key_Tab);
        QTest::keyClick(quick, 'D');
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(draft() == "[D]Amazing grace");
        CHECK(shown() == "D");
        QTest::keyClick(quick, Qt::Key_Tab);
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(draft() == "[D]Amazing grace");

        // Another word clicked, nothing typed.
        QTest::keyClick(quick, Qt::Key_Tab);
        REQUIRE(words->setProperty("cursorPosition", 10));
        words->forceActiveFocus();
        CHECK(shown().empty());
        QTest::keyClick(quick, Qt::Key_Tab);
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(draft() == "[D]Amazing grace");
    }
    SECTION("The chord field shows the word the caret is in once a selection is let go of")
    {
        REQUIRE(cues->rename(QStringLiteral("[G]This [E]is")).isEmpty());
        open();
        QTest::keyClick(quick, Qt::Key_End, Qt::ShiftModifier);
        REQUIRE(words->property("selectionEnd").toInt() == 7);
        REQUIRE(chord->property("text").toString() == QStringLiteral("G"));
        QTest::keyClick(quick, Qt::Key_Right);
        CHECK(chord->property("text").toString() == QStringLiteral("E"));
        for (int i = 0; i < 3; ++i) {
            QTest::keyClick(quick, Qt::Key_Left, Qt::ShiftModifier);
        }
        REQUIRE(chord->property("text").toString() == QStringLiteral("E"));
        QTest::keyClick(quick, Qt::Key_Left);
        CHECK(chord->property("text").toString() == QStringLiteral("G"));
        QTest::keyClick(quick, Qt::Key_Tab);
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(draft() == "[G]This [E]is");
    }
    SECTION("A chord cleared takes no other with it")
    {
        REQUIRE(cues->rename(QStringLiteral("[E2] [F#m7] [A]")).isEmpty());
        open();
        REQUIRE(words->setProperty("cursorPosition", 3));
        REQUIRE(chord->property("text").toString() == QStringLiteral("F#m7"));
        QTest::keyClick(quick, Qt::Key_Tab);
        QTest::keyClick(quick, Qt::Key_Backspace);
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(draft().find("F#m7") == std::string::npos);
        CHECK(draft().find("[E2]") != std::string::npos);
        CHECK(draft().find("[A]") != std::string::npos);
    }
    SECTION("The buttons add, duplicate and delete the cue picked, and the label takes a Bible verse")
    {
        const auto row = [&](int i, const char* key) {
            return cues->rows().at(i).toMap().value(QString::fromLatin1(key)).toString().toStdString();
        };
        open();
        w.pick("cuesLabel", QStringLiteral("bible"));
        w.commit("cuesLabelChapter", 3);
        w.commit("cuesLabelVerse", 16);
        CHECK(row(0, "code") == "3:16");
        w.press("cuesDuplicate");
        CHECK(cues->index() == 1);
        CHECK(row(1, "text") == "Amazing grace");
        CHECK(row(1, "code") == "3:16");
        w.press("cuesAdd");
        CHECK(cues->index() == 2);
        CHECK(row(2, "text").empty());
        CHECK(cues->rows().size() == 62);
        w.press("cuesDelete");
        CHECK(cues->rows().size() == 61);
    }
    SECTION("Backspace held down stops at the cue it empties")
    {
        cues->select(1);
        REQUIRE(cues->rename(QString()).isEmpty());
        open();
        QKeyEvent held(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier, QString(), true);
        QCoreApplication::sendEvent(quick, &held);
        CHECK(cues->rows().size() == 60);
        QTest::keyClick(quick, Qt::Key_Backspace);
        CHECK(cues->rows().size() == 59);
        CHECK(cues->index() == 0);
    }
    SECTION("Escape asks before a chord being typed is lost")
    {
        open();
        call(chord, "focusInput");
        QTest::keyClick(quick, 'G');
        QTest::keyClick(quick, Qt::Key_Escape);
        CHECK(shell->property("open").toBool());
        CHECK(w.control("cuesDiscardConfirm")->property("open").toBool());
    }
    SECTION("Escape asks before a number being typed is lost")
    {
        REQUIRE(cues->setVerse(QStringLiteral("Verse"), 1).isEmpty());
        open();
        call(w.control("cuesLabelNumber"), "focusInput");
        QTest::keyClick(quick, Qt::Key_7);
        QTest::keyClick(quick, Qt::Key_Escape);
        CHECK(shell->property("open").toBool());
        CHECK(w.control("cuesDiscardConfirm")->property("open").toBool());
    }
    SECTION("A change made and unmade is nothing to ask about")
    {
        open();
        w.pick("cuesLabel", QStringLiteral("Verse"));
        CHECK(shell->property("open").toBool());
        w.pick("cuesLabel", QString());
        call(shell, "cancel");
        CHECK_FALSE(shell->property("open").toBool());
    }
    SECTION("The cue picked is in sight in both lists")
    {
        cues->select(55);
        open();
        auto* list = w.item("cuesList");
        CHECK(seventhslide::test::wait_until([&] { return in_sight(list, 55); }));
        auto* rows = seventhslide::test::list_view_of(w.item("slideSorter"), w.edit()->slides()->list());
        REQUIRE(rows->setProperty("contentY", 0));
        call(shell, "done");
        CHECK(seventhslide::test::wait_until([&] { return in_sight(rows, 55); }));
    }
    SECTION("The caret stays in sight in a cue taller than the window")
    {
        REQUIRE(cues->rename(QStringLiteral("many words ").repeated(400).trimmed()).isEmpty());
        open();
        auto* flick = words->parentItem()->parentItem();
        REQUIRE(words->property("implicitHeight").toDouble() > flick->height());
        QTest::keyClick(quick, Qt::Key_End, Qt::ControlModifier);
        REQUIRE(words->setProperty("cursorPosition", words->property("length").toInt()));
        CHECK(flick->property("contentY").toDouble() + flick->height()
              >= words->property("cursorRectangle").toRectF().bottom());
    }
    SECTION("Lines pasted are a cue each, the caret after them")
    {
        QGuiApplication::clipboard()->setText(QStringLiteral("One \n\n  Two\r\nThree "));
        open();
        REQUIRE(words->setProperty("cursorPosition", 8));
        QTest::keySequence(quick, QKeySequence::Paste);
        REQUIRE(seventhslide::test::wait_until([&] { return cues->rows().size() == 62; }));
        const auto text = [&](int i) {
            return cues->rows().at(i).toMap().value(QStringLiteral("text")).toString().toStdString();
        };
        CHECK(text(0) == "Amazing One");
        CHECK(text(1) == "Two");
        CHECK(text(2) == "Three grace");
        CHECK(cues->index() == 2);
        CHECK(words->property("cursorPosition").toInt() == 6);
    }
}

// A number is written as its field is left, by when another cue may be the one
// picked: with the same number, a different one or none.
TEST_CASE("A number being typed in Edit cues stays on its cue, whatever is done next", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Cues");
    auto* cues = w.edit()->cues();
    REQUIRE(cues->setLineControl(true).isEmpty());
    cues->select(0);
    const bool bible = GENERATE(false, true);
    CAPTURE(bible);
    const auto label = [&](const char* type, int number) {
        REQUIRE((bible ? cues->setScripture(3, number) : cues->setVerse(QString::fromLatin1(type), number)).isEmpty());
    };
    label("Verse", 1);
    REQUIRE(cues->insert(QStringLiteral("That saved a wretch")).isEmpty());
    REQUIRE(cues->insert(QStringLiteral("My chains are gone")).isEmpty());
    label("Chorus", 1);
    REQUIRE(cues->insert(QStringLiteral("'Twas grace")).isEmpty());
    label("Verse", 2);
    REQUIRE(cues->insert(QStringLiteral("Please be seated")).isEmpty());
    REQUIRE(cues->setVerse(QString(), 1).isEmpty());
    cues->select(0);
    const auto codes = [&] { return values_of(cues->rows(), "code").join(QLatin1Char(' ')).toStdString(); };
    // The first cue's number, then the others', the last with none.
    const std::string before = bible ? "3:1" : "V1";
    const std::string typed = bible ? "7:1" : "V7";
    const std::string others = bible ? " 3:1 3:1 3:2 " : " V1 C1 V2 ";
    REQUIRE(codes() == before + others);

    auto* quick = w.exposed();
    activate(quick);
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("cues")));
    w.press("ribbonEditCues");
    auto* words = w.item("cuesWords");
    REQUIRE(seventhslide::test::wait_until([&] { return quick->activeFocusItem() == words; }));
    const auto type_over = [&](const char* field, const char* text) {
        call(w.control(field), "focusInput");
        QTest::keyClick(quick, Qt::Key_A, Qt::ControlModifier);
        seventhslide::test::type_text(quick, QString::fromLatin1(text));
    };
    // The verse of a section; the chapter of a Bible verse, which the others share.
    type_over(bible ? "cuesLabelChapter" : "cuesLabelNumber", "7");
    REQUIRE(codes() == before + others);

    SECTION("another cue picked")
    {
        const int row = GENERATE(1, 2, 3, 4);
        CAPTURE(row);
        auto* cue = seventhslide::test::row_of(w.item("cuesList"), row);
        QTest::mouseClick(quick, Qt::LeftButton, {}, seventhslide::test::centre_of(cue));
        CHECK(cues->index() == row);
        CHECK(codes() == typed + others);
    }
    SECTION("a new cue, which takes its label")
    {
        w.press("cuesAdd");
        CHECK(codes() == typed + " " + typed + others);
    }
    SECTION("duplicated")
    {
        w.press("cuesDuplicate");
        CHECK(codes() == typed + " " + typed + others);
    }
    SECTION("deleted")
    {
        w.press("cuesDelete");
        CHECK(" " + codes() == others);
    }
    SECTION("stepped on")
    {
        QTest::keyClick(quick, Qt::Key_Up);
        CHECK(codes() == (bible ? "8:1" : "V8") + others);
    }
    SECTION("kept with the window's Done, one step to undo")
    {
        call(need_qml_object(w.dialog, "SlideCuesWindow"), "done");
        CHECK(codes() == typed + others);
        REQUIRE(w.edit()->undo().isEmpty());
        CHECK(codes() == before + others);
    }
    // The field shows the number of the cue in hand, not the one typed.
    CHECK(w.control(bible ? "cuesLabelChapter" : "cuesLabelNumber")->property("text").toString().toInt()
          == cues->current().value(bible ? QStringLiteral("chapter") : QStringLiteral("verse_number")).toInt());
}

TEST_CASE("The keys stay in the field clicked in Edit cues as a number typed in another is kept",
          "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Cues");
    auto* cues = w.edit()->cues();
    REQUIRE(cues->setLineControl(true).isEmpty());
    cues->select(0);
    REQUIRE(cues->rename(QStringLiteral("[C]For God so loved")).isEmpty());
    REQUIRE(cues->setScripture(1, 1).isEmpty());
    auto* quick = w.exposed();
    activate(quick);
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("cues")));
    w.press("ribbonEditCues");
    auto* words = w.item("cuesWords");
    REQUIRE(seventhslide::test::wait_until([&] { return quick->activeFocusItem() == words; }));
    const auto type_over = [&](const char* text) {
        QTest::keyClick(quick, Qt::Key_A, Qt::ControlModifier);
        seventhslide::test::type_text(quick, QString::fromLatin1(text));
    };
    const auto click_on = [&](const char* field) {
        QTest::mouseClick(quick, Qt::LeftButton, {}, seventhslide::test::centre_of(w.item(field)));
    };
    const auto code = [&] { return values_of(cues->rows(), "code").front().toStdString(); };
    const auto draft = [&] {
        return need_qml_object(w.dialog, "SlideCuesWindow")->property("draft").toString().toStdString();
    };

    // The chord field has been in the first word, and the caret is in the last.
    click_on("cuesChord");
    QTest::keyClick(quick, Qt::Key_Return);
    REQUIRE(words->setProperty("cursorPosition", 13));
    click_on("cuesLabelChapter");
    type_over("3");
    SECTION("the verse")
    {
        click_on("cuesLabelVerse");
        type_over("16");
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(code() == "3:16");
        CHECK(draft() == "[C]For God so loved");
        CHECK(quick->activeFocusItem() == words);
    }
    SECTION("the verse, by Tab")
    {
        QTest::keyClick(quick, Qt::Key_Tab);
        seventhslide::test::type_text(quick, QStringLiteral("16"));
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(code() == "3:16");
        CHECK(draft() == "[C]For God so loved");
        CHECK(quick->activeFocusItem() == words);
    }
    SECTION("the chord")
    {
        click_on("cuesChord");
        type_over("G");
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(code() == "3:1");
        CHECK(draft() == "[C]For God so [G]loved");
    }
    SECTION("the number itself, stepped")
    {
        QTest::keyClick(quick, Qt::Key_Up);
        QTest::keyClick(quick, Qt::Key_Up);
        CHECK(code() == "5:1");
        CHECK(draft() == "[C]For God so loved");
        QTest::keyClick(quick, Qt::Key_Return);
        CHECK(quick->activeFocusItem() == words);
    }
}

TEST_CASE("A cue's number stepped on the ribbon keeps the keys as it ends the typing on the slide", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_document(seventhslide::test::linked_doc({"For God so loved"}, {0}));
    auto* cues = w.edit()->cues();
    REQUIRE(cues->setScripture(1, 1).isEmpty());
    REQUIRE(w.state->setProperty("ribbonTab", QStringLiteral("cues")));
    auto* quick = w.exposed();
    activate(quick);
    auto* words = w.begin_typing();
    REQUIRE(seventhslide::test::wait_until([&] { return quick->activeFocusItem() == words; }));

    QTest::mouseClick(quick, Qt::LeftButton, {}, seventhslide::test::centre_of(w.item("ribbonCueChapter")));
    const QVariant y = w.sel("y");
    QTest::keyClick(quick, Qt::Key_Up);
    CHECK_FALSE(w.state->property("textEditing").toBool());
    QTest::keyClick(quick, Qt::Key_Up);
    CHECK(values_of(cues->rows(), "code") == QStringList{QStringLiteral("3:1")});
    // The arrow keys move the box when the slide has them.
    CHECK(w.sel("y") == y);
}

// What the selection takes and the room its chords need are core's rules,
// read from the session.
TEST_CASE("The editor's controls and chord room come from core", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Rules");
    const auto takes = [&w](const char* control) {
        return w.objects()->property("supports").toMap().value(QString::fromLatin1(control)).toBool();
    };
    REQUIRE(w.objects()->insert(QStringLiteral("text")).isEmpty());
    CHECK(takes("runs"));
    w.objects()->clearSelection();
    for (const auto& on : w.objects()->property("supports").toMap()) {
        CHECK_FALSE(on.toBool());
    }

    // A linked box showing chords: room over its lines as the output makes it.
    w.open_document(seventhslide::test::linked_doc({"First line"}, {0}));
    // Not 48, which a size left out reads as.
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("font_size"), 64).isEmpty());
    // Upcoming cues fill a box at its own size, so it is not grown.
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("show_upcoming"), false).isEmpty());
    CHECK(takes("grow"));
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("show_upcoming"), true).isEmpty());
    CHECK_FALSE(takes("grow"));
    CHECK(takes("shrink"));
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("show_chords"), true).isEmpty());
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("chord_size_pct"), 120).isEmpty());
    const auto box = w.selection();
    seventhslide::layout::FontStyle lyric;
    lyric.family = box.value(QStringLiteral("font_family")).toString().toStdString();
    lyric.size_px = box.value(QStringLiteral("font_size")).toDouble();
    lyric.bold = box.value(QStringLiteral("bold")).toBool();
    lyric.italic = box.value(QStringLiteral("italic")).toBool();
    lyric.letter_spacing = box.value(QStringLiteral("letter_spacing")).toDouble();
    const seventhslide::layout::ChordStyle chords{.size_pct = 120,
                                                  .gap_pct = box.value(QStringLiteral("chord_gap_pct")).toInt()};
    const int room = seventhslide::layout::chord_row_px(w.facade.previews().measurer(), lyric, chords);
    CHECK(room > 0);
    CHECK(w.objects()->property("chordRoom").toInt() == room);

    w.exposed();
    w.begin_typing();
    REQUIRE(w.state->property("editChordRoom").toBool());
    const double scale = w.state->property("stageScale").toDouble();
    CHECK(w.control("stageTextEdit")->property("topPadding").toDouble() == std::round(room * scale));
}

// What the library takes is core's one list (db::media_extensions).
TEST_CASE("The slide editor's file choosers offer what the library takes", "[ui][slide-editor]")
{
    namespace MediaKindQml = seventhslide::app::MediaKindQml;
    EditorWindow w;
    const auto filter = [&](const char* label, MediaKindQml::Kind kind) {
        return QStringList{QStringLiteral("%1 (%2)").arg(QString::fromLatin1(label),
                                                         w.facade.media()->mediaFilePatterns(kind)),
                           QStringLiteral("All files (*)")};
    };
    const QStringList images = filter("Images", MediaKindQml::Image);
    const QStringList videos = filter("Videos", MediaKindQml::Video);
    CHECK(images.front().contains(QStringLiteral("*.svg")));
    CHECK(videos.front().contains(QStringLiteral("*.avi")));
    CHECK_FALSE(videos.front().contains(QStringLiteral("*.m4v")));

    const auto filters = [&](const char* name) {
        return w.control(name)->property("nameFilters").toStringList();
    };
    QObject* insert = w.control("mediaFileDialog");
    REQUIRE(insert->setProperty("forWhat", QStringLiteral("object")));
    CHECK(filters("mediaFileDialog") == images);
    for (const char* use : {"video", "video_file", "background_video"}) {
        REQUIRE(insert->setProperty("forWhat", QString::fromLatin1(use)));
        CHECK(filters("mediaFileDialog") == videos);
    }
    for (const char* use : {"element", "fill", "poster", "background_image"}) {
        REQUIRE(insert->setProperty("forWhat", QString::fromLatin1(use)));
        CHECK(filters("mediaFileDialog") == images);
    }
    QObject* asset = w.control("slideAssetDialog");
    REQUIRE(asset->setProperty("slot", QStringLiteral("bg")));
    CHECK(filters("slideAssetDialog") == images);
    REQUIRE(asset->setProperty("slot", QStringLiteral("bg_video")));
    CHECK(filters("slideAssetDialog") == videos);
}

TEST_CASE("The slide editor names a theme's contexts from the one table", "[ui][slide-editor]")
{
    EditorWindow w;
    // The media theme: its contexts are every kind of media.
    w.open_theme("media");
    auto* types = need(w.scene.engine().singletonInstance<QObject*>("SeventhSlide", "ContentTypes"));
    QObject* picker = w.control("slideEditorContext");
    const QVariantList options = picker->property("options").toList();
    REQUIRE(options.size() == w.edit()->contexts().size());
    QStringList labels;
    for (const QVariant& option : options) {
        const QString key = option.toMap().value(QStringLiteral("value")).toString();
        const QString label = option.toMap().value(QStringLiteral("label")).toString();
        INFO("context " << key.toStdString());
        labels << label;
        w.pick("slideEditorContext", key);
        REQUIRE(w.edit()->context() == key);
        const QVariantMap type = call(types, "of", key).toMap();
        REQUIRE_FALSE(type.isEmpty());
        CHECK(label == type.value(QStringLiteral("singular")).toString());
        CHECK(picker->property("icon").toString() == type.value(QStringLiteral("icon")).toString());
    }
    CHECK(labels.contains(QStringLiteral("Image")));
    CHECK(labels.contains(QStringLiteral("Live source")));
}

// What the window asks of the document by a call (how many fields, where
// one is used) follows every change to it, not only the first.
TEST_CASE("The Fields count and a clock on the stage follow what changes", "[ui][slide-editor][fields]")
{
    EditorWindow w;
    w.open_freeform("Follow");
    QObject* button = w.control("slideEditorFields");
    CHECK(button->property("label").toString() == QStringLiteral("Fields"));
    REQUIRE(w.edit()->fields()->add(QStringLiteral("speaker")).isEmpty());
    QTest::qWait(0);
    CHECK(button->property("label").toString() == QStringLiteral("Fields · 1"));
    REQUIRE(w.edit()->property("dirty").toBool());
    REQUIRE(w.edit()->fields()->add(QStringLiteral("title")).isEmpty());
    QTest::qWait(0);
    CHECK(button->property("label").toString() == QStringLiteral("Fields · 2"));
    REQUIRE(w.edit()->fields()->remove(QStringLiteral("title")).isEmpty());
    QTest::qWait(0);
    CHECK(button->property("label").toString() == QStringLiteral("Fields · 1"));

    // A clock with seconds shows another time a second on.
    REQUIRE(w.objects()->insert(QStringLiteral("clock")).isEmpty());
    REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("clock_seconds"), true).isEmpty());
    auto* quick = w.exposed();
    // The stage's boxes are a Repeater's: items, not QObject children.
    const auto shown = [&] {
        QStringList out;
        for (const QQuickItem* box : seventhslide::test::visible_qml_items_of(quick->contentItem(), "StageBox")) {
            const QString html = box->property("contentHtml").toString();
            if (!html.isEmpty()) {
                out << html;
            }
        }
        return out;
    };
    QTest::qWait(0);
    const QStringList before = shown();
    REQUIRE(before.size() == 1);
    CHECK(QTest::qWaitFor([&] { return shown() != before; }, 3000));
}

// Ctrl and the wheel zoom the stage a tenth a notch, about the pointer: once
// the slide is larger than the stage, the part of it under the pointer stays
// under it (smaller, it stays centred). The wheel alone does not zoom.
TEST_CASE("Ctrl and the wheel zoom the stage about the pointer", "[ui][slide-editor]")
{
    EditorWindow w;
    w.open_freeform("Zoom");
    auto* quick = w.exposed();
    QTest::qWait(0);
    auto* slide = w.item("stageSlide");
    const auto scale = [&] { return w.state->property("stageScale").toDouble(); };
    const auto zoom = [&] { return w.state->property("zoom").toDouble(); };
    const QPointF at = slide->mapToScene(QPointF(slide->width() * 0.3, slide->height() * 0.3));
    // Where ``at`` falls on the slide, in stage pixels at the scale shown.
    const auto under = [&] { return slide->mapFromScene(at) / scale(); };
    const auto wheel = [&](int notches, Qt::KeyboardModifiers modifiers) {
        seventhslide::test::wheel(quick, at, 120 * notches, modifiers);
        QTest::qWait(0);
    };
    const double fit = scale();

    wheel(1, Qt::ControlModifier);
    CHECK_THAT(zoom(), WithinAbs(fit * 1.1, 1e-6));
    for (int i = 0; i < 6; ++i) {
        wheel(1, Qt::ControlModifier);
    }
    CHECK_THAT(zoom(), WithinAbs(fit * std::pow(1.1, 7), 1e-6));
    // Larger than the stage both ways now: zooming in and out keeps the spot.
    auto* view = slide->parentItem()->parentItem();
    REQUIRE(slide->width() > view->width());
    REQUIRE(slide->height() > view->height());
    const QPointF spot = under();
    wheel(1, Qt::ControlModifier);
    QPointF moved = (under() - spot) * scale();
    CHECK(std::hypot(moved.x(), moved.y()) <= 1.5);
    wheel(-1, Qt::ControlModifier);
    moved = (under() - spot) * scale();
    CHECK(std::hypot(moved.x(), moved.y()) <= 1.5);

    wheel(-1, Qt::ControlModifier);
    CHECK_THAT(zoom(), WithinAbs(fit * std::pow(1.1, 6), 1e-6));
    const double shown = zoom();
    wheel(1, Qt::NoModifier);
    CHECK(zoom() == shown);

    // Never past the footer's range.
    for (int i = 0; i < 60; ++i) {
        wheel(1, Qt::ControlModifier);
    }
    CHECK(zoom() == w.state->property("maxZoom").toDouble());
    for (int i = 0; i < 80; ++i) {
        wheel(-1, Qt::ControlModifier);
    }
    CHECK(zoom() == w.state->property("minZoom").toDouble());
}

namespace {

/// Every field the sidebar shows reads a key C++ fills, and every number
/// one C++ gives a range: no field falls back to a value of its own.
void check_sidebar_fields(EditorWindow& w)
{
    // Geometry and angles take any number (an angle comes back in one turn).
    static const QStringList unbounded{QStringLiteral("x"), QStringLiteral("y"), QStringLiteral("width"),
                                       QStringLiteral("height"), QStringLiteral("rotation"),
                                       QStringLiteral("gradient_angle"), QStringLiteral("shadow_angle"),
                                       QStringLiteral("text_shadow_angle")};
    const QVariantMap selection = w.selection();
    const QVariantMap ranges = w.objects()->ranges();
    const QVariantMap settings = w.state->property("settings").toMap();
    const QVariantMap setting_ranges = w.state->property("settingRanges").toMap();
    int fields = 0;
    for (const auto* field : w.dialog->findChildren<QQuickItem*>()) {
        if (!field->isVisible()) {
            continue;
        }
        const bool number = is_qml_type(field, "SidebarNumber");
        if (!number && !is_qml_type(field, "SidebarToggleRow") && !is_qml_type(field, "SidebarColor")
            && !is_qml_type(field, "SidebarChoiceRow")) {
            continue;
        }
        ++fields;
        const QString prop = field->property("prop").toString();
        const bool setting = field->property("from").toString() == QStringLiteral("setting");
        INFO("a field that reads " << prop.toStdString());
        CHECK((setting ? settings : selection).contains(prop));
        if (number) {
            CHECK_FALSE(told(field).isEmpty());
        }
        if (number && !unbounded.contains(prop)) {
            CHECK((setting ? setting_ranges : ranges).contains(prop));
        }
    }
    CHECK(fields > 0);
}

/// Every section the sidebar shows, each with the rows it shows in order,
/// checked for one hairline between each two and none over the first.
void check_sidebar_rules(EditorWindow& w)
{
    // Every section open; the rows lay out on the next polish, which on a
    // busy computer can come well after a short wait.
    w.state->setProperty("sectionClosed", QVariantMap{});
    seventhslide::test::laid_out(w.window);
    int sections = 0;
    for (const auto* section : w.dialog->findChildren<QQuickItem*>()) {
        if (!is_qml_type(section, "SidebarSection") || !section->isVisible()) {
            continue;
        }
        ++sections;
        std::vector<QQuickItem*> rows;
        for (auto* row : section->findChildren<QQuickItem*>()) {
            if (is_qml_type(row, "SidebarRow") && row->isVisible()) {
                rows.push_back(row);
            }
        }
        std::ranges::sort(rows, {}, &QQuickItem::y);
        INFO("section " << section->property("title").toString().toStdString());
        REQUIRE_FALSE(rows.empty());
        for (std::size_t i = 0; i < rows.size(); ++i) {
            // The hairline is the row's first child item.
            const auto children = rows[i]->childItems();
            REQUIRE_FALSE(children.isEmpty());
            INFO("row " << i << ", " << rows[i]->property("label").toString().toStdString());
            CHECK(children.front()->isVisible() == (i > 0));
        }
    }
    CHECK(sections > 0);
    check_sidebar_fields(w);
}

}  // namespace

TEST_CASE("Each sidebar section rules off every row it shows but the first, and reads what C++ fills",
          "[ui][slide-editor]")
{
    SECTION("a Freeform slide's objects")
    {
        EditorWindow w;
        w.open_freeform("Card");
        const std::vector<std::pair<const char*, const char*>> kinds{
            {"text", ""},  {"shape", ""},     {"image", "sunrise.png"}, {"table", ""},
            {"video", "welcome.mp4"}, {"indicator", ""}, {"clock", ""}};
        for (const auto& [type, filename] : kinds) {
            INFO("a selected " << type);
            QVariantMap options;
            if (*filename != '\0') {
                options.insert(QStringLiteral("filename"), QString::fromLatin1(filename));
            }
            REQUIRE(w.objects()->insert(QString::fromLatin1(type), options).isEmpty());
            check_sidebar_rules(w);
        }
        // An open line: its Fill section goes, its Line section gains its ends.
        REQUIRE(w.objects()->draw({QVariantList{200, 900}, QVariantList{700, 760}}, false, false).isEmpty());
        check_sidebar_rules(w);
    }
    SECTION("a theme's lyrics box, its lines following or not, and its copyright")
    {
        EditorWindow w;
        w.open_theme("song", "te_lyrics");
        w.edit()->theme()->setSetting(QStringLiteral("fluid_slides"), true);
        w.edit()->theme()->setSetting(QStringLiteral("balance_wrapped_lines"), true);
        check_sidebar_rules(w);
        w.edit()->theme()->setSetting(QStringLiteral("follow_lines"), 2);
        check_sidebar_rules(w);
        w.objects()->selectObject(QStringLiteral("te_copyright"));
        REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("rule"), QStringLiteral("first")).isEmpty());
        check_sidebar_rules(w);
    }
    SECTION("a theme's passage box, its verses numbered")
    {
        EditorWindow w;
        w.open_theme("bible", "te_bible_text");
        REQUIRE(w.objects()->setSelectedProperty(QStringLiteral("verse_numbers"), true).isEmpty());
        check_sidebar_rules(w);
        const auto family = [&w] { return w.sel("verse_font_family"); };
        REQUIRE(family().isValid());
        CHECK(w.shown("sideVerseFont") == family());
        w.pick("sideVerseFont", QStringLiteral("Liberation Serif"));
        CHECK(family().toString() == QStringLiteral("Liberation Serif"));
    }
}
