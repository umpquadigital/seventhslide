// The slide editor on a Freeform item or a theme, and what is imported into
// it and the library: slide backgrounds, pictures and videos chosen from
// disk, imports under way, the stage and its keys and Arrange menus.

#include <catch2/catch_test_macros.hpp>

#include "canvas_test_helpers.hpp"
#include "facade_helpers.hpp"
#include "file_test_helpers.hpp"
#include "slide_edit_session.hpp"
#include "freeform_library_controller.hpp"
#include "library_models.hpp"
#include "media_controller.hpp"
#include "operator_ui.hpp"
#include "output_settings_controller.hpp"
#include "facade_all.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "theme_controller.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/transition.hpp>

#include <optional>

#include <QSignalSpy>
#include <QVariant>
#include <QColor>
#include <QImage>
#include <QPoint>
#include <QRectF>
#include <QSet>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QUrl>

#include <cmath>
#include <filesystem>
#include <string>

namespace CanvasFlipQml = seventhslide::app::CanvasFlipQml;

using seventhslide::app::SessionFacade;
using seventhslide::test::DiskFacade;
using seventhslide::test::LibrariesFacade;
using seventhslide::test::call;
using seventhslide::test::centre_of;
using seventhslide::test::drag;
using seventhslide::test::is_qml_type;
using seventhslide::test::OperatorUi;
using seventhslide::test::need_qml_object;
using seventhslide::test::newest_freeform;
using seventhslide::test::laid_out;
using seventhslide::test::list_view_of;
using seventhslide::test::point_in;
using seventhslide::test::qml_object;
using seventhslide::test::row_of;
using seventhslide::test::visible_items_of;
using seventhslide::test::visible_qml_items_of;
using seventhslide::test::visible_text_under;
using seventhslide::test::wait_until;
using seventhslide::test::wheel;
using seventhslide::test::write_file;

namespace {

QString png_url(const std::filesystem::path& path)
{
    QImage img(16, 16, QImage::Format_RGB32);
    img.fill(Qt::darkCyan);
    const auto file = QString::fromStdString(path.string());
    REQUIRE(img.save(file));
    return QUrl::fromLocalFile(file).toString();
}

/// Make a Freeform called ``name`` and open it in the slide editor: its id.
qint64 new_freeform(SessionFacade& facade, const char* name)
{
    const auto id = facade.freeformLibrary()->createFreeform(QString::fromLatin1(name));
    REQUIRE(id > 0);
    REQUIRE(facade.slideEdit()->openFreeform(id));
    return id;
}

/// The slide editor's window and view-model, open on ``freeform``.
struct SlideEditor {
    QObject* window = nullptr;
    QObject* state = nullptr;
};

SlideEditor open_slide_editor(OperatorUi& ui)
{
    SlideEditor out;
    out.window = ui.find_component("SlideEditorWindow");
    out.state = need_qml_object(out.window, "SlideEditState");
    return out;
}

/// Press the row labeled ``label`` of the ribbon button ``name``'s menu.
void press_menu_row(QObject* window, const char* name, const char* label)
{
    auto* button = window->findChild<QObject*>(QString::fromLatin1(name));
    INFO(name << ": " << label);
    REQUIRE(button != nullptr);
    for (QObject* row : button->findChildren<QObject*>()) {
        if (is_qml_type(row, "MenuItemRow") && row->property("label").toString() == QString::fromLatin1(label)) {
            REQUIRE(row->property("enabled").toBool());
            REQUIRE(QMetaObject::invokeMethod(row, "triggered"));
            return;
        }
    }
    FAIL("no such row");
}

/// Whether ``url`` names a file of Freeform item ``id``'s own that is on the
/// disk (freeform/own_media.hpp): an item's pictures are never the library's.
[[nodiscard]] bool is_own_file_of(SessionFacade& facade, qint64 id, const QString& url)
{
    const auto own = seventhslide::freeform::own_media_of(url.toStdString());
    const auto item = facade.freeform_repo()->get_item(id);
    return own && item && own->owner == item->uid
           && std::filesystem::exists(
               seventhslide::freeform::own_media_path(facade.open_library().media_root(), *own));
}

}  // namespace

// The image is copied in the background, and the editor applies it when the
// copy reports back.
TEST_CASE("A slide background image is applied once its import finishes", "[ui][import]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto freeform = new_freeform(facade, "Bg");

    OperatorUi ui(facade);
    const auto editor = open_slide_editor(ui);
    call(editor.state, "importMediaFile", png_url(dir.path / "bg.png"), QStringLiteral("background_image"));
    REQUIRE(facade.media()->importing());

    const auto bg_image = [&] {
        return facade.slideEdit()->slides()->background().value(QStringLiteral("image")).toString();
    };
    REQUIRE(QTest::qWaitFor([&] { return !bg_image().isEmpty(); }, 10000));
    // The item's own picture; the library has nothing new.
    CHECK(is_own_file_of(facade, freeform, bg_image()));
    CHECK(facade.media_repo()->list_files(seventhslide::db::MediaKind::Image).empty());
}

TEST_CASE("The slide editor's output picker lists the item's outputs that are on", "[ui][freeform]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path);
    REQUIRE(facade.library_show().outputSettings()->createOutput(QStringLiteral("Stage")).contains(QStringLiteral("name")));
    new_freeform(facade, "Bg");

    OperatorUi ui(facade);
    const auto editor = open_slide_editor(ui);
    auto* picker = editor.window->findChild<QObject*>(QStringLiteral("slideEditorOutput"));
    REQUIRE(picker != nullptr);
    // In the outputs' own order, whichever is picked: the menu does not
    // reorder under the pointer.
    const auto listed = [&] {
        QStringList names;
        for (const auto& option : picker->property("options").toList()) {
            names << option.toMap().value(QStringLiteral("value")).toString();
        }
        return names;
    };
    const QStringList both{QStringLiteral("Main"), QStringLiteral("Stage")};
    REQUIRE(listed() == both);
    REQUIRE(picker->property("value").toString() == QStringLiteral("Main"));
    facade.slideEdit()->setOutput(QStringLiteral("Stage"));
    QTest::qWait(0);
    CHECK(picker->property("value").toString() == QStringLiteral("Stage"));
    CHECK(listed() == both);
    facade.slideEdit()->setOutput(QStringLiteral("Main"));
    QTest::qWait(0);

    REQUIRE(facade.library_show().outputSettings()->setOutputOn(QStringLiteral("Stage"), false).isEmpty());
}

TEST_CASE("Reopening the slide editor lays out its slide list without a binding loop", "[ui][scrollbar]")
{
    // Closing the editor collapses the slide list to nothing; reopening grows
    // it back. Its scrollbar must not reserve the gutter from inside its own
    // "overflowing" change: that resizes the 16:9 rows, and with them the
    // content height "overflowing" reads.
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto freeform = new_freeform(facade, "Card");

    OperatorUi ui(facade);
    REQUIRE(ui.window() != nullptr);
    // Close and reopen before the window has laid out once: the list grows
    // from nothing with the editor's rows already in it.
    facade.slideEdit()->cancel();
    REQUIRE(facade.slideEdit()->openFreeform(freeform));
    QTest::qWait(50);
    CHECK(ui.warnings().find("Binding loop") == std::string::npos);
}

// Closing the editor drops the pending background, so a copy that finishes
// later never lands on whatever is open by then.
TEST_CASE("A slide background import that outlives its editor is not applied", "[ui][import]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto freeform = new_freeform(facade, "Bg");

    OperatorUi ui(facade);
    const auto editor = open_slide_editor(ui);
    call(editor.state, "importMediaFile", png_url(dir.path / "bg.png"), QStringLiteral("background_image"));
    facade.slideEdit()->cancel();
    REQUIRE(facade.slideEdit()->openFreeform(freeform));

    REQUIRE(QTest::qWaitFor([&] { return !facade.media()->importing(); }, 10000));
    QTest::qWait(20);
    // It is no one's background, and never the library's.
    CHECK(facade.media_repo()->list_files(seventhslide::db::MediaKind::Image).empty());
    REQUIRE(facade.slideEdit()->slides()->background().value(QStringLiteral("image")).toString().isEmpty());
}

// A background theme is copied into the slide: its colour
// and fade at once, a picture it owns once the item has its own copy.
// The slide keeps them when the theme goes; nothing of the theme's shows on
// the stage but what the slide now has.
TEST_CASE("A background theme is copied into the slide, not linked", "[ui][freeform][bg]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto freeform = new_freeform(facade, "Bg");
    auto* slides = facade.slideEdit()->slides();
    const auto bg = [slides](const char* key) {
        return slides->background().value(QString::fromLatin1(key)).toString();
    };

    auto* themes = facade.library_show().themes();
    const auto dusk = themes->create(QStringLiteral("Main"), QStringLiteral("bg"), QStringLiteral("Dusk"),
                                     {{QStringLiteral("background_type"), QStringLiteral("color")},
                                      {QStringLiteral("background_color"), QStringLiteral("#123456")},
                                      {QStringLiteral("bg_enable_fade"), true},
                                      {QStringLiteral("bg_fade_duration"), 700}});
    const auto dusk_id = dusk.value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(dusk_id.isEmpty());
    REQUIRE(slides->copyBackgroundTheme(dusk_id).isEmpty());
    CHECK(bg("kind") == QStringLiteral("color"));
    CHECK(bg("color") == QStringLiteral("#123456"));
    CHECK(bg("transition_type") == QStringLiteral("fade"));
    CHECK(slides->background().value(QStringLiteral("transition_ms")).toInt() == 700);

    // A picture the theme owns: the slide gets the item's own copy.
    QImage picture(32, 18, QImage::Format_RGB32);
    picture.fill(QColor(QStringLiteral("#336699")));
    const auto png = dir.path / "dawn.png";
    REQUIRE(picture.save(QString::fromStdString(png.string())));
    const auto dawn = themes->create(QStringLiteral("Main"), QStringLiteral("bg"), QStringLiteral("Dawn"),
                                     {{QStringLiteral("background_type"), QStringLiteral("image")}});
    const auto dawn_id = dawn.value(QStringLiteral("id")).toString();
    QSignalSpy uploaded(themes, &seventhslide::app::ThemeController::assetUploadFinished);
    themes->upload_asset(QStringLiteral("Main"), dawn_id, QStringLiteral("bg"),
                        QString::fromStdString(png.string()));
    REQUIRE(uploaded.wait(10000));
    REQUIRE(uploaded.front().at(1).toString().isEmpty());

    REQUIRE(slides->copyBackgroundTheme(dawn_id).isEmpty());
    REQUIRE(QTest::qWaitFor([&] { return bg("kind") == QStringLiteral("image") && !bg("image").isEmpty(); },
                            10000));
    const auto copied = bg("image");
    CHECK(is_own_file_of(facade, freeform, copied));
    CHECK(facade.media_repo()->list_files(seventhslide::db::MediaKind::Image).empty());
    // A cut: the theme had no fade.
    CHECK(bg("transition_type") == QStringLiteral("cut"));

    // The theme goes; the slide keeps its picture, which is the item's.
    REQUIRE(themes->remove(QStringLiteral("Main"), QStringLiteral("bg"), dawn_id).isEmpty());
    CHECK(bg("image") == copied);
    CHECK(is_own_file_of(facade, freeform, copied));

    // Nothing of a theme's shows on the stage.
    OperatorUi ui(facade);
    const auto editor = open_slide_editor(ui);
    auto* stage = editor.window->findChild<QQuickItem*>(QStringLiteral("slideStage"));
    REQUIRE(stage != nullptr);
    for (QQuickItem* item : stage->findChildren<QQuickItem*>()) {
        const QString src = item->property("source").toUrl().toString();
        CHECK_FALSE((src.startsWith(QStringLiteral("image://themepreview/theme/")) && item->isVisible()));
    }
}

// Choosing "Color" for the slide background makes it a colour and offers the
// colour picker for it.
TEST_CASE("A colour slide background opens its colour picker", "[ui][freeform]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    new_freeform(facade, "Bg");

    OperatorUi ui(facade);
    const auto editor = open_slide_editor(ui);
    const auto open_pickers = [window = editor.window] {
        int n = 0;
        for (QObject* o : window->findChildren<QObject*>()) {
            if (o->property("hue").isValid() && o->property("open").toBool()
                && o->parent() != nullptr && is_qml_type(o->parent(), "ColorPicker")) {
                ++n;
            }
        }
        return n;
    };
    REQUIRE(open_pickers() == 0);
    // Picked on the Slide tab, whose swatch the picker opens under.
    REQUIRE(editor.state->setProperty("ribbonTab", QStringLiteral("slide")));
    QTest::qWait(0);
    call(editor.state, "applySlideBgKind", QStringLiteral("color"));
    QTest::qWait(20);
    CHECK(facade.slideEdit()->slides()->background().value(QStringLiteral("kind")).toString()
          == QStringLiteral("color"));
    CHECK(open_pickers() == 1);
    ui.check_no_warnings();
}

TEST_CASE("The library panel imports media in the background", "[ui][import]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto src = dir.path / "clip.mp4";
    write_file(src, "mp4");

    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    // The Videos tab, as its Import button would.
    call(panel, "selectTab", 3);
    QObject* videos = panel->property("activeTab").value<QObject*>();
    REQUIRE(videos != nullptr);
    REQUIRE(videos->property("isVideo").toBool());
    call(videos, "importFiles",
         QStringList{QUrl::fromLocalFile(QString::fromStdString(src.string())).toString()}, -1);
    REQUIRE(facade.media()->importing());
    REQUIRE(facade.media()->browser(seventhslide::db::MediaKind::Video)->rowCount() == 0);

    REQUIRE(QTest::qWaitFor([&] { return !facade.media()->importing(); }, 10000));
    QTest::qWait(20);
    REQUIRE(facade.media()->browser(seventhslide::db::MediaKind::Video)->rowCount() == 1);
    ui.check_no_warnings();
}

namespace {

/// Open the output editor on Main's ``kind`` themes and design its first
/// theme: the slide editor opens over it.
SlideEditor open_theme_design(SessionFacade& facade, OperatorUi& ui, const char* kind)
{
    const auto themes = facade.library_show().themes()->list(QStringLiteral("Main"), QString::fromLatin1(kind));
    REQUIRE_FALSE(themes.isEmpty());
    const auto theme_id = themes.front().toMap().value(QStringLiteral("id")).toString();
    QObject* dialog = ui.find_component("OutputEditDialog");
    QObject* state = need_qml_object(dialog, "OutputEditState");
    ui.open_output(QStringLiteral("Main"), QString::fromLatin1(kind));
    call(state, "enterDesign", theme_id);
    REQUIRE(facade.slideEdit()->active());
    // What is open: a text theme of whichever kind, or a background.
    REQUIRE(facade.slideEdit()->property("mode").toString()
            == (QString::fromLatin1(kind) == QStringLiteral("bg") ? QStringLiteral("bg")
                                                                   : QStringLiteral("text")));
    return open_slide_editor(ui);
}

}  // namespace

// A media theme's Live context, its Video Area selected: what a live source
// shows once its signal is lost, kept with the theme when it is saved. Not
// offered with nothing selected, nor for a video's Video Area.
TEST_CASE("A media theme's Live design chooses what a lost live source shows",
          "[ui][design][live]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    const auto editor = open_theme_design(facade, ui, "media");
    const auto theme_id = facade.library_show().themes()
                              ->list(QStringLiteral("Main"), QStringLiteral("media"))
                              .front()
                              .toMap()
                              .value(QStringLiteral("id"))
                              .toString();
    const auto field = [&] {
        return editor.window->findChild<QQuickItem*>(QStringLiteral("sideLiveSignalLoss"));
    };
    const auto setting = [&] {
        return facade.slideEdit()->theme()->settings().value(QStringLiteral("live_signal_loss"));
    };

    // Not on a video's design, whose area is the same kind of box.
    REQUIRE(field() != nullptr);
    facade.slideEdit()->setContext(QStringLiteral("video"));
    facade.slideEdit()->objects()->selectObject(QStringLiteral("te_video_area"));
    QTest::qWait(20);
    REQUIRE(editor.state->property("selBinding").toString() == QStringLiteral("video_area"));
    CHECK_FALSE(field()->isVisible());

    // On the live source's, its area selected: held, as a theme is made;
    // picked, the draft has it; saved, the theme keeps it.
    facade.slideEdit()->setContext(QStringLiteral("live"));
    facade.slideEdit()->objects()->clearSelection();
    QTest::qWait(20);
    CHECK_FALSE(field()->isVisible());
    facade.slideEdit()->objects()->selectObject(QStringLiteral("te_live_area"));
    QTest::qWait(20);
    CHECK(field()->isVisible());
    CHECK(field()->property("value").toString() == QStringLiteral("hold"));
    CHECK(setting().toString() == QStringLiteral("hold"));
    REQUIRE(QMetaObject::invokeMethod(field(), "picked", Q_ARG(QVariant, QStringLiteral("clear"))));
    QTest::qWait(20);
    CHECK(setting().toString() == QStringLiteral("clear"));
    CHECK(field()->property("value").toString() == QStringLiteral("clear"));
    // It undoes and redoes as the design's other edits do.
    REQUIRE(facade.slideEdit()->undo().isEmpty());
    CHECK(setting().toString() == QStringLiteral("hold"));
    CHECK(field()->property("value").toString() == QStringLiteral("hold"));
    REQUIRE(facade.slideEdit()->redo().isEmpty());
    CHECK(setting().toString() == QStringLiteral("clear"));
    REQUIRE(facade.slideEdit()->save().isEmpty());
    CHECK(facade.library_show().themes()
              ->theme_map(QStringLiteral("Main"), QStringLiteral("media"), theme_id)
              .value(QStringLiteral("style"))
              .toMap()
              .value(QStringLiteral("live_signal_loss"))
              .toString()
          == QStringLiteral("clear"));
    ui.check_no_warnings();
}

// The stage is the draft raster under chrome: the raster paints the design,
// each element at its own place in the stack, and no box on the stage draws a
// design's words or stand-ins over it, which would put them over everything.
TEST_CASE("A theme's stage draws only chrome over its draft", "[ui][design][paint_order]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);

    // No box on the stage draws words or a stand-in: what is open has none
    // in QML, in every context it is designed in.
    const auto check_chrome_only = [&](const char* kind, std::initializer_list<const char*> contexts) {
        const auto editor = open_theme_design(facade, ui, kind);
        auto* root = qobject_cast<QQuickItem*>(editor.window);
        REQUIRE(root != nullptr);
        for (const char* context : contexts) {
            INFO(context);
            facade.slideEdit()->setContext(QString::fromLatin1(context));
            REQUIRE(facade.slideEdit()->property("context").toString()
                    == QString::fromLatin1(context));
            QTest::qWait(0);
            // Hidden boxes count too: a box shows only while it is selected,
            // typed into or draws its words.
            int boxes = 0;
            QList<QQuickItem*> todo{root};
            while (!todo.isEmpty()) {
                QQuickItem* item = todo.takeLast();
                todo.append(item->childItems());
                if (!is_qml_type(item, "StageBox")) {
                    continue;
                }
                ++boxes;
                CHECK_FALSE(item->property("showContent").toBool());
                CHECK(item->property("contentHtml").toString().isEmpty());
            }
            CHECK(boxes > 0);
        }
    };
    SECTION("the lyrics") { check_chrome_only("song", {"song"}); }
    SECTION("the passage") { check_chrome_only("bible", {"bible"}); }
    SECTION("the media areas") { check_chrome_only("media", {"image", "video", "web", "live"}); }
    ui.check_no_warnings();
}

// The theme designer's "Choose image" for an Image element.
TEST_CASE("The theme designer's image picker sets the element's image", "[ui][design]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    const auto editor = open_theme_design(facade, ui, "song");
    auto* objects = facade.slideEdit()->objects();
    REQUIRE(objects->insert(QStringLiteral("image"), {{QStringLiteral("binding"), QStringLiteral("static")}})
                .isEmpty());

    // Until it has a file, the new image stands in on the stage as a "Pick an
    // image" box, painted in the draft at its own place, tinted when selected.
    const QString picked_id = objects->selection().value(QStringLiteral("id")).toString();
    const auto stand_in_text = [&] {
        for (const auto& so : facade.library_show().themes()->draft_frame().objects) {
            if (QString::fromStdString(so.id) == picked_id && so.text && !so.text->lines.empty()) {
                return QString::fromStdString(seventhslide::model::plain_text(so.text->lines[0]));
            }
        }
        return QString();
    };
    CHECK(stand_in_text() == QStringLiteral("Pick an image"));
    const auto tint = [&] {
        return call(editor.state, "stageStandInTint", objects->selection()).value<QColor>();
    };
    CHECK(tint() == QColor(QStringLiteral("#2200c8c8")));

    // The file, once in the library, goes onto the element it was chosen for.
    const QVariantMap pending{{QStringLiteral("use"), QStringLiteral("element")},
                              {QStringLiteral("objectId"), objects->selection().value(QStringLiteral("id"))}};
    call(editor.state, "useImportedMedia", pending, QStringLiteral("logo.png"));

    CHECK(objects->selection().value(QStringLiteral("filename")).toString() == QStringLiteral("logo.png"));
    CHECK(facade.slideEdit()->property("dirty").toBool());
    CHECK(tint().alpha() == 0);
    CHECK(stand_in_text().isEmpty());
    ui.check_no_warnings();
}

// The Insert ribbon's Picture and Video choose a file from disk, as the
// slide background's Picture does, not from the library.
TEST_CASE("Insert Picture and Video choose a file, imported then placed", "[ui][import]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto freeform = new_freeform(facade, "Pic");

    OperatorUi ui(facade);
    const auto editor = open_slide_editor(ui);
    QObject* chooser = editor.window->findChild<QObject*>(QStringLiteral("mediaFileDialog"));
    REQUIRE(chooser != nullptr);
    const auto count = [&] { return facade.slideEdit()->objects()->property("canvasObjects").toList().size(); };
    const auto before = count();
    QSignalSpy asked(editor.state, SIGNAL(mediaFileAsked(QString)));
    for (const char* kind : {"video", "image"}) {
        call(editor.state, "insert", QString::fromLatin1(kind), QVariant());
        REQUIRE(QMetaObject::invokeMethod(chooser, "close"));
    }
    REQUIRE(asked.size() == 2);
    CHECK(asked.at(0).at(0).toString() == QStringLiteral("video"));
    CHECK(asked.at(1).at(0).toString() == QStringLiteral("object"));
    // Nothing is placed until a file is chosen.
    CHECK(count() == before);

    call(editor.state, "importMediaFile", png_url(dir.path / "pic.png"), QStringLiteral("object"));
    const auto sel = [&] { return facade.slideEdit()->objects()->selection(); };
    REQUIRE(QTest::qWaitFor([&] { return sel().value(QStringLiteral("type")).toString() == QStringLiteral("image"); },
                            10000));
    // The item's own picture; the library has nothing new.
    CHECK(is_own_file_of(facade, freeform, sel().value(QStringLiteral("filename")).toString()));
    CHECK(facade.media_repo()->list_files(seventhslide::db::MediaKind::Image).empty());
    CHECK(count() == before + 1);
}

// A text theme's Picture asks for a file first, so a chooser cancelled
// leaves no empty element; the element is placed once the file is in the
// library. A Change… with nothing selected is refused before any copy.
TEST_CASE("A theme's inserted picture takes a file chosen from disk", "[ui][import][design]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    const auto editor = open_theme_design(facade, ui, "song");
    QObject* chooser = editor.window->findChild<QObject*>(QStringLiteral("mediaFileDialog"));
    REQUIRE(chooser != nullptr);
    auto* objects = facade.slideEdit()->objects();
    const auto count = [&] { return editor.state->property("canvasObjects").toList().size(); };
    const auto before = count();
    QSignalSpy asked(editor.state, SIGNAL(mediaFileAsked(QString)));
    call(editor.state, "insert", QStringLiteral("image"), QVariant());
    REQUIRE(QMetaObject::invokeMethod(chooser, "close"));
    REQUIRE(asked.size() == 1);
    CHECK(asked.at(0).at(0).toString() == QStringLiteral("object"));
    CHECK(count() == before);

    objects->clearSelection();
    call(editor.state, "importMediaFile", png_url(dir.path / "stray.png"), QStringLiteral("element"));
    CHECK_FALSE(facade.media()->importing());
    // Refused: it says why in the footer until an edit goes through.
    const QString why = QStringLiteral("Select the object the file is for.");
    CHECK(editor.state->property("errorText").toString() == why);

    call(editor.state, "importMediaFile", png_url(dir.path / "logo.png"), QStringLiteral("object"));
    CHECK(editor.state->property("errorText").toString() == why);
    REQUIRE(QTest::qWaitFor([&] { return count() == before + 1; }, 10000));
    const auto images = facade.media_repo()->list_files(seventhslide::db::MediaKind::Image);
    REQUIRE(images.size() == 1);
    CHECK(objects->selection().value(QStringLiteral("type")).toString() == QStringLiteral("image"));
    CHECK(objects->selection().value(QStringLiteral("filename")).toString()
          == QString::fromStdString(images.front().filename));
    // The picture placed is an edit that went through.
    CHECK(editor.state->property("errorText").toString().isEmpty());
}

// Imports under way at once each land: a slide background and a picture
// chosen while it copies.
TEST_CASE("Two imports under way at once both land", "[ui][import]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto freeform = new_freeform(facade, "Both");

    OperatorUi ui(facade);
    const auto editor = open_slide_editor(ui);
    const auto bg = png_url(dir.path / "bg.png");
    const auto pic = png_url(dir.path / "pic.png");
    call(editor.state, "importMediaFile", bg, QStringLiteral("background_image"));
    call(editor.state, "importMediaFile", pic, QStringLiteral("object"));
    const auto bg_image = [&] {
        return facade.slideEdit()->slides()->background().value(QStringLiteral("image")).toString();
    };
    const auto sel = [&] { return facade.slideEdit()->objects()->selection(); };
    REQUIRE(QTest::qWaitFor([&] {
        return !bg_image().isEmpty() && sel().value(QStringLiteral("type")).toString() == QStringLiteral("image");
    }, 10000));
    CHECK(facade.media_repo()->list_files(seventhslide::db::MediaKind::Image).empty());
    CHECK(is_own_file_of(facade, freeform, bg_image()));
    CHECK(is_own_file_of(facade, freeform, sel().value(QStringLiteral("filename")).toString()));
    CHECK(bg_image() != sel().value(QStringLiteral("filename")).toString());
}

// A refused edit says why in the window's footer.
TEST_CASE("The slide editor shows why an edit was refused", "[ui][design]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    const auto editor = open_theme_design(facade, ui, "song");
    auto* objects = facade.slideEdit()->objects();
    REQUIRE(objects->insert(QStringLiteral("text")).isEmpty());
    REQUIRE(objects->setLocked(true).isEmpty());

    press_menu_row(editor.window, "ribbonAlign", "Left");
    CHECK(editor.state->property("errorText").toString() == QStringLiteral("selection is locked"));

    // The next edit that goes through clears it.
    auto* lock = editor.window->findChild<QObject*>(QStringLiteral("ribbonLock"));
    REQUIRE(lock != nullptr);
    REQUIRE(lock->property("enabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(lock, "clicked"));
    CHECK_FALSE(objects->selectionLocked());
    CHECK(editor.state->property("errorText").toString().isEmpty());
    REQUIRE(QMetaObject::invokeMethod(lock, "clicked"));
    CHECK(objects->selectionLocked());
    ui.check_no_warnings();
}

// The window follows the session by signal: the selection it shows is the
// session's, and the draft raster repaints after any edit of the elements.
TEST_CASE("The slide editor follows the session's selection and edits", "[ui][design]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    const auto editor = open_theme_design(facade, ui, "song");
    auto* objects = facade.slideEdit()->objects();
    REQUIRE(objects->insert(QStringLiteral("shape")).isEmpty());
    const auto id = objects->selection().value(QStringLiteral("id")).toString();
    const auto shown = [&] { return editor.state->property("sel").toMap().value(QStringLiteral("id")).toString(); };
    CHECK(shown() == id);

    objects->clearSelection();
    CHECK(shown().isEmpty());
    CHECK_FALSE(editor.state->property("hasSel").toBool());
    objects->selectObject(id);
    CHECK(shown() == id);

    const int before = facade.library_show().themes()->draftRevision();
    call(editor.state, "setProp", QStringLiteral("opacity"), 0.5);
    CHECK(facade.library_show().themes()->draftRevision() > before);
    ui.check_no_warnings();
}

// The window's controls act on the selection as a whole: an edit keeps a
// selection of several, and Delete removes all of it.
TEST_CASE("The slide editor's buttons act on the whole selection", "[ui][design]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    const auto editor = open_theme_design(facade, ui, "song");
    auto* objects = facade.slideEdit()->objects();
    const auto before = objects->canvasObjects().size();
    REQUIRE(objects->insert(QStringLiteral("shape")).isEmpty());
    const auto first = objects->selection().value(QStringLiteral("id")).toString();
    REQUIRE(objects->insert(QStringLiteral("shape")).isEmpty());
    objects->selectObject(first, true);
    REQUIRE(objects->selectedIds().size() == 2);

    call(editor.state, "setProp", QStringLiteral("opacity"), 0.5);
    CHECK(objects->selectedIds().size() == 2);

    auto* ribbon_delete = editor.window->findChild<QObject*>(QStringLiteral("ribbonDelete"));
    REQUIRE(ribbon_delete != nullptr);
    REQUIRE(QMetaObject::invokeMethod(ribbon_delete, "clicked"));
    CHECK(objects->canvasObjects().size() == before);
    ui.check_no_warnings();
}

// The editor takes the canvas shortcuts (CanvasEditorKeys.qml) on a theme
// and a Freeform item alike, driven here by real key presses.
TEST_CASE("The slide editor takes the canvas keyboard shortcuts", "[ui][design][keys]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);

    SECTION("a theme: clipboard, stacking, nudge and delete")
    {
        OperatorUi ui(facade);
        const auto editor = open_theme_design(facade, ui, "song");
        auto* objects = facade.slideEdit()->objects();
        const auto before = objects->canvasObjects().size();

        // With nothing selected there is nothing to copy, and nothing to say.
        objects->clearSelection();
        REQUIRE(QMetaObject::invokeMethod(editor.window, "forceActiveFocus"));
        QTest::keyClick(ui.window(), Qt::Key_C, Qt::ControlModifier);
        CHECK(editor.state->property("statusMessage").toString().isEmpty());

        REQUIRE(objects->insert(QStringLiteral("shape")).isEmpty());
        const auto shape = objects->selection().value(QStringLiteral("id")).toString();
        REQUIRE(QMetaObject::invokeMethod(editor.window, "forceActiveFocus"));

        QTest::keyClick(ui.window(), Qt::Key_C, Qt::ControlModifier);
        QTest::keyClick(ui.window(), Qt::Key_V, Qt::ControlModifier);
        REQUIRE(objects->canvasObjects().size() == before + 2);
        const auto copy = objects->selection().value(QStringLiteral("id")).toString();
        CHECK(copy != shape);

        // The copy is on top; Ctrl+Shift+[ sends it to the back.
        QTest::keyClick(ui.window(), Qt::Key_BracketLeft,
                        Qt::ControlModifier | Qt::ShiftModifier);
        CHECK(objects->canvasObjects().front().toMap().value(QStringLiteral("id")).toString() == copy);

        const double x = objects->canvasObjects().front().toMap().value(QStringLiteral("x")).toDouble();
        QTest::keyClick(ui.window(), Qt::Key_Right, Qt::ShiftModifier);
        CHECK(objects->canvasObjects().front().toMap().value(QStringLiteral("x")).toDouble() == x + 10);

        QTest::keyClick(ui.window(), Qt::Key_Backspace);
        CHECK(objects->canvasObjects().size() == before + 1);
        CHECK(objects->selectedIds().isEmpty());
        ui.check_no_warnings();
    }
    SECTION("a Freeform item: copy, paste, delete and undo")
    {
        new_freeform(facade, "Keys");
        auto* objects = facade.slideEdit()->objects();
        OperatorUi ui(facade);
        const auto editor = open_slide_editor(ui);

        // With no box selected the slide is copied.
        REQUIRE(QMetaObject::invokeMethod(editor.window, "forceActiveFocus"));
        QTest::keyClick(ui.window(), Qt::Key_C, Qt::ControlModifier);
        CHECK(editor.state->property("statusMessage").toString()
              == QStringLiteral("Slide copied to clipboard"));

        REQUIRE(objects->insert(QStringLiteral("text")).isEmpty());
        REQUIRE(QMetaObject::invokeMethod(editor.window, "forceActiveFocus"));

        QTest::keyClick(ui.window(), Qt::Key_C, Qt::ControlModifier);
        CHECK(editor.state->property("statusMessage").toString() == QStringLiteral("Copied to clipboard"));
        QTest::keyClick(ui.window(), Qt::Key_V, Qt::ControlModifier);
        CHECK(objects->canvasObjects().size() == 2);

        QTest::keyClick(ui.window(), Qt::Key_Backspace);
        CHECK(objects->canvasObjects().size() == 1);
        QTest::keyClick(ui.window(), Qt::Key_Z, Qt::ControlModifier);
        CHECK(objects->canvasObjects().size() == 2);
        ui.check_no_warnings();
    }
}

// A press on each row of the Arrange menus, and what it does to the boxes.
TEST_CASE("Each row of the Arrange menus does what it says", "[ui][design][arrange]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    new_freeform(facade, "Arrange");
    OperatorUi ui(facade);
    const auto editor = open_slide_editor(ui);
    auto* edit = facade.slideEdit();
    auto* objects = edit->objects();
    // The boxes, back to front: from the left, and from the top.
    QStringList ids;
    for (const QRectF& at : {QRectF(10, 20, 100, 50), QRectF(200, 90, 100, 50), QRectF(810, 420, 100, 50)}) {
        REQUIRE(objects->insert(QStringLiteral("shape")).isEmpty());
        ids << objects->selection().value(QStringLiteral("id")).toString();
        REQUIRE(objects->setGeometries(seventhslide::test::geometry(ids.back(), at.x(), at.y(), at.width(),
                                                                   at.height())).isEmpty());
    }
    const auto box = [&](const QString& id) {
        for (const auto& o : objects->canvasObjects()) {
            if (o.toMap().value(QStringLiteral("id")).toString() == id) {
                return o.toMap();
            }
        }
        FAIL("no box " << id.toStdString());
        return QVariantMap{};
    };
    const auto at = [&](const QString& id, const char* side) {
        return box(id).value(QString::fromLatin1(side)).toDouble();
    };
    const auto press = [&](const char* menu, const char* row) { press_menu_row(editor.window, menu, row); };
    const QString first = ids[0];
    const QString second = ids[1];
    const QString third = ids[2];

    SECTION("Align: one box, on the slide")
    {
        objects->selectObject(second);
        press("ribbonAlign", "Left");
        CHECK(at(second, "x") == 0);
        press("ribbonAlign", "Center");
        CHECK(at(second, "x") == (edit->canvasWidth() - 100) / 2.0);
        press("ribbonAlign", "Right");
        CHECK(at(second, "x") == edit->canvasWidth() - 100);
        press("ribbonAlign", "Top");
        CHECK(at(second, "y") == 0);
        press("ribbonAlign", "Middle");
        CHECK(at(second, "y") == (edit->canvasHeight() - 50) / 2.0);
        press("ribbonAlign", "Bottom");
        CHECK(at(second, "y") == edit->canvasHeight() - 50);
    }
    SECTION("Distribute: the same gap between three")
    {
        objects->selectIds(ids);
        press("ribbonAlign", "Distribute horizontally");
        CHECK(at(second, "x") == 410);
        CHECK(at(second, "y") == 90);
        press("ribbonAlign", "Distribute vertically");
        CHECK(at(second, "y") == 220);
    }
    SECTION("Order: one place, or all the way")
    {
        const auto order = [&] {
            QStringList out;
            for (const auto& o : objects->canvasObjects()) {
                out << o.toMap().value(QStringLiteral("id")).toString();
            }
            return out;
        };
        objects->selectObject(first);
        press("ribbonOrder", "Bring forward");
        CHECK(order() == QStringList{second, first, third});
        press("ribbonOrder", "Bring to front");
        CHECK(order() == QStringList{second, third, first});
        press("ribbonOrder", "Send backward");
        CHECK(order() == QStringList{second, first, third});
        press("ribbonOrder", "Bring to front");
        press("ribbonOrder", "Send to back");
        CHECK(order() == ids);
    }
    SECTION("Flip")
    {
        objects->selectObject(second);
        press("ribbonFlip", "Flip horizontally");
        CHECK(box(second).value(QStringLiteral("flip_h")).toBool());
        CHECK_FALSE(box(second).value(QStringLiteral("flip_v")).toBool());
        press("ribbonFlip", "Flip vertically");
        CHECK(box(second).value(QStringLiteral("flip_h")).toBool());
        CHECK(box(second).value(QStringLiteral("flip_v")).toBool());
        // The button itself flips horizontally.
        auto* flip = editor.window->findChild<QObject*>(QStringLiteral("ribbonFlip"));
        REQUIRE(flip != nullptr);
        REQUIRE(QMetaObject::invokeMethod(flip, "clicked"));
        CHECK_FALSE(box(second).value(QStringLiteral("flip_h")).toBool());
    }
    SECTION("Group and ungroup")
    {
        // A click on a box selects its whole group.
        const auto selected_with = [&](const QString& id) {
            objects->selectObject(id);
            return objects->selectedIds();
        };
        objects->selectIds({first, second});
        press("ribbonGroup", "Group");
        CHECK(selected_with(third) == QStringList{third});
        CHECK(selected_with(first) == QStringList{first, second});
        press("ribbonGroup", "Ungroup");
        CHECK(selected_with(first) == QStringList{first});
        CHECK(selected_with(second) == QStringList{second});
    }
    CHECK(editor.state->property("errorText").toString().isEmpty());
    ui.check_no_warnings();
}

// A background theme's picture: the copy runs in the background and the
// draft picks the new file up when it lands.
TEST_CASE("The theme designer takes a background upload into the draft", "[ui][import]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    OperatorUi ui(facade);
    const auto editor = open_theme_design(facade, ui, "bg");
    auto* theme = facade.slideEdit()->theme();
    const auto draft_image = [&] {
        return theme->settings().value(QStringLiteral("background_image")).toString();
    };
    const auto before = draft_image();

    theme->uploadAsset(QStringLiteral("bg"), png_url(dir.path / "bg.png"));
    REQUIRE(facade.library_show().themes()->copyingAsset());
    REQUIRE(draft_image() == before);

    REQUIRE(QTest::qWaitFor([&] { return draft_image() != before; }, 10000));
    CHECK_FALSE(draft_image().isEmpty());
    CHECK(facade.slideEdit()->property("dirty").toBool());
    CHECK(editor.state->property("errorText").toString().isEmpty());
    ui.check_no_warnings();

    // Only the draft has it: the saved theme is as it was until saved, and a
    // draft let go takes its copy with it.
    const auto theme_id = facade.library_show().themes()->list(QStringLiteral("Main"), QStringLiteral("bg"))
                              .front().toMap().value(QStringLiteral("id")).toString();
    const auto saved_image = [&] {
        return facade.library_show().themes()->theme_map(QStringLiteral("Main"), QStringLiteral("bg"), theme_id)
            .value(QStringLiteral("style")).toMap().value(QStringLiteral("background_image")).toString();
    };
    CHECK(saved_image() == before);
    const auto copy = facade.media_root()
                      / draft_image().mid(QStringLiteral("/static/").size()).toStdString();
    REQUIRE(std::filesystem::exists(copy));
    facade.slideEdit()->cancel();
    CHECK(saved_image() == before);
    CHECK_FALSE(std::filesystem::exists(copy));

    // Saved, it is the theme's.
    REQUIRE(facade.slideEdit()->openTheme(nullptr, QStringLiteral("Main"), QStringLiteral("bg"), theme_id));
    theme->uploadAsset(QStringLiteral("bg"), png_url(dir.path / "bg.png"));
    REQUIRE(QTest::qWaitFor([&] { return draft_image() != before; }, 10000));
    const auto kept = draft_image();
    REQUIRE(facade.slideEdit()->save().isEmpty());
    CHECK(saved_image() == kept);
    const auto kept_file = facade.media_root() / kept.mid(QStringLiteral("/static/").size()).toStdString();
    CHECK(std::filesystem::exists(kept_file));

    // A copy still coming when the editor closes is not left behind.
    const auto files_here = [&] {
        return std::distance(std::filesystem::directory_iterator(kept_file.parent_path()),
                             std::filesystem::directory_iterator());
    };
    const auto files_before = files_here();
    REQUIRE(facade.slideEdit()->openTheme(nullptr, QStringLiteral("Main"), QStringLiteral("bg"), theme_id));
    QSignalSpy finished(facade.library_show().themes(), &seventhslide::app::ThemeController::assetUploadFinished);
    theme->uploadAsset(QStringLiteral("bg"), png_url(dir.path / "bg.png"));
    facade.slideEdit()->cancel();
    REQUIRE(finished.wait(10000));
    CHECK(saved_image() == kept);
    CHECK(files_here() == files_before);
}

// Dragging a slide in the sorter moves it: dropped on the lower half of the
// last slide, the first slide becomes the last.
TEST_CASE("Dragging a slide in the Freeform sorter reorders the slides", "[ui][freeform][drag]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    new_freeform(facade, "Sorter");
    auto* edit = facade.slideEdit()->slides();
    REQUIRE(edit->insert().isEmpty());
    REQUIRE(edit->insert().isEmpty());
    const auto slide_ids = [edit] {
        QStringList out;
        for (int i = 0; i < 3; ++i) {
            edit->select(i);
            out.push_back(edit->currentId());
        }
        return out;
    };
    const QStringList before = slide_ids();
    REQUIRE(before.size() == 3);
    REQUIRE(QSet<QString>(before.begin(), before.end()).size() == 3);

    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("SlideEditorWindow");
    QTest::qWait(50);
    QObject* slides = edit->list();
    REQUIRE(slides != nullptr);
    QQuickItem* sorter = list_view_of(dialog, slides);
    REQUIRE(sorter != nullptr);
    QQuickItem* first = row_of(sorter, 0);
    QQuickItem* last = row_of(sorter, 2);
    // Each shows its number, counted from 1.
    CHECK(visible_text_under(first, QStringLiteral("1")) != nullptr);
    CHECK(visible_text_under(last, QStringLiteral("3")) != nullptr);
    const QPoint lower_last =
        last->mapToScene(QPointF(last->width() / 2, last->height() * 0.8)).toPoint();
    drag(ui.window(), centre_of(first), lower_last);

    CHECK(slide_ids() == QStringList{before[1], before[2], before[0]});
    ui.check_no_warnings();
}

// A deck longer than the sorter: the wheel scrolls it as it does any list, and
// a slide dragged scrolls it at the view's edges alone.
TEST_CASE("The Freeform sorter scrolls a long deck", "[ui][freeform][drag]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    new_freeform(facade, "Long");
    auto* slides = facade.slideEdit()->slides();
    QStringList ids{slides->currentId()};
    for (int i = 1; i < 30; ++i) {
        REQUIRE(slides->insert().isEmpty());
        ids << slides->currentId();
    }
    OperatorUi ui(facade);
    const auto editor = open_slide_editor(ui);
    QQuickItem* sorter = list_view_of(editor.window, slides->list());
    REQUIRE(sorter != nullptr);
    // The scroll bar takes its room a moment after the rows are laid out, and
    // the rows are lower for it.
    REQUIRE(wait_until([&] {
        const auto bars = visible_qml_items_of(sorter, "AppScrollBar");
        return !bars.isEmpty() && bars.front()->property("reservedWidth").toInt() > 0
            && sorter->property("contentHeight").toDouble() > 2 * sorter->height();
    }));
    laid_out(ui.window());
    const auto scrolled = [&] { return sorter->property("contentY").toDouble(); };
    REQUIRE(sorter->setProperty("contentY", 0));

    SECTION("by the wheel")
    {
        wheel(ui.window(), centre_of(sorter), -120);
        CHECK(wait_until([&] { return scrolled() > 20; }));
    }
    SECTION("by a slide dragged to its edge")
    {
        // More than a view's height down, and short of the end.
        const double end = sorter->property("contentHeight").toDouble() - sorter->height();
        const double from = end - 60;
        REQUIRE(from > sorter->height() + 60);
        REQUIRE(sorter->setProperty("contentY", from));
        QObject* pane = need_qml_object(editor.window, "SlideSorter");
        const QPoint middle = centre_of(sorter);
        REQUIRE(scrolled() == from);
        QTest::mousePress(ui.window(), Qt::LeftButton, {}, middle);
        QTest::mouseMove(ui.window(), middle + QPoint(0, 10));
        QTest::mouseMove(ui.window(), middle + QPoint(0, 20));
        REQUIRE(pane->property("sorterDragging").toBool());
        CHECK(scrolled() == from);

        // The label is under the pointer.
        const int dragged = pane->property("sorterDragSlide").toInt();
        QQuickItem* label = visible_text_under(sorter, QStringLiteral("Slide %1").arg(dragged + 1));
        REQUIRE(label != nullptr);
        CHECK(std::abs(centre_of(label).y() - (middle.y() + 20)) <= 1);

        const QPoint top = point_in(sorter, QPointF(sorter->width() / 2, 0));
        QTest::mouseMove(ui.window(), top + QPoint(0, 10));
        CHECK(scrolled() < from);

        // Above the view it drops at the first slide that shows.
        QTest::mouseMove(ui.window(), QPoint(top.x(), 1));
        const double row = (sorter->property("contentHeight").toDouble()
                            + sorter->property("spacing").toDouble()) / slides->count();
        const int shown = static_cast<int>(scrolled() / row);
        const int drop = pane->property("sorterDropInsertBefore").toInt();
        CHECK((drop == shown || drop == shown + 1));
        QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, QPoint(top.x(), 1));
        slides->select(drop);
        CHECK(slides->currentId() == ids.at(dragged));
    }
    ui.check_no_warnings();
}

// A flipped shape is mirrored in place on the Freeform stage: about its own
// centre, not somewhere else on the slide.
TEST_CASE("A flipped shape stays on its box on the Freeform stage", "[ui][freeform]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto freeform = facade.freeformLibrary()->createFreeform(QStringLiteral("Flip"));
    REQUIRE(freeform > 0);
    auto* edit = facade.slideEdit();

    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("SlideEditorWindow");
    REQUIRE(edit->openFreeform(freeform));
    REQUIRE(edit->objects()
                ->insert(QStringLiteral("shape"), {{QStringLiteral("shapeKind"), QStringLiteral("triangle")}})
                .isEmpty());
    REQUIRE(edit->objects()->flip(CanvasFlipQml::Horizontal).isEmpty());
    QTest::qWait(50);
    // The stage's object: the one shape item sized to a box, not a menu icon.
    QQuickItem* shape = nullptr;
    for (QQuickItem* item :
         visible_items_of(qobject_cast<QQuickItem*>(dialog), "seventhslide::app::FreeformShapeItem")) {
        if (item->width() > 40) {
            shape = item;
        }
    }
    REQUIRE(shape != nullptr);
    QQuickItem* box = shape->parentItem();
    REQUIRE(box != nullptr);
    const qreal a = shape->mapToScene(QPointF(0, 0)).x();
    const qreal b = shape->mapToScene(QPointF(shape->width(), 0)).x();
    const qreal left = box->mapToScene(QPointF(0, 0)).x();
    const qreal right = box->mapToScene(QPointF(box->width(), 0)).x();
    INFO("shape " << std::min(a, b) << ".." << std::max(a, b) << " box " << left << ".." << right);
    // The paint surface overhangs the box by its border pad on each side.
    CHECK(std::abs((a + b) / 2 - (left + right) / 2) < 1.0);
    CHECK(a > b);  // mirrored
    ui.check_no_warnings();
}

// A linked box's room between lines is not in its text. The canvas draws such a
// box as the output does, with that room.
TEST_CASE("The canvas draws a linked box as the output does", "[ui][freeform]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    auto doc = seventhslide::freeform::make_document("Gaps", {facade.library_show().session().primary_output()->id});
    doc.line_control = true;
    doc.cues = {seventhslide::freeform::Cue{.id = "c1", .text = "Verse one"},
                seventhslide::freeform::Cue{.id = "c2", .text = "Verse two"}};
    auto& deck = doc.decks[0];
    deck.line_to_slide = {0, 0};
    deck.cue_flow = {{.id = "c2", .gap_above = 30}};
    seventhslide::freeform::Object text;
    text.id = "t1";
    text.w = 1600;
    text.h = 900;
    text.cue_linked = true;
    deck.slides[0].objects.push_back(text);
    seventhslide::model::FreeformItem item{.name = "Gaps", .document = doc.to_json()};
    const auto id = facade.freeform_repo()->create_item(item);

    OperatorUi ui(facade);
    auto* panel = qobject_cast<QQuickItem*>(
        qml_object(ui.find_component("SlideEditorWindow"), "SlideStage"));
    REQUIRE(panel != nullptr);
    REQUIRE(facade.slideEdit()->openFreeform(static_cast<qint64>(id)));
    QTest::qWait(20);
    QVariantList gaps;
    for (QQuickItem* box : visible_items_of(panel, "seventhslide::app::OverlayTextItem")) {
        const auto object = box->property("object").toMap();
        if (!object.value(QStringLiteral("text")).toString().isEmpty()) {
            gaps = object.value(QStringLiteral("gaps_above")).toList();
        }
    }
    REQUIRE(gaps.size() == 2);
    CHECK(gaps[1].toInt() == 30);
}

// A song saved as Freeform owns its background theme: each
// slide has the theme's colour and fade, and a picture the theme owns as the
// library's own copy, the item saved once that is in.
TEST_CASE("A song saved as Freeform owns its background theme", "[ui][freeform][bg]")
{
    using seventhslide::freeform::SlideBackgroundKind;
    using seventhslide::model::Transition;
    using seventhslide::model::TransitionType;
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const qint64 song_id = seventhslide::test::insert_song(
        facade, "Hymn", "[V1]\nBe thou my vision\nO Lord of my heart");
    auto* themes = facade.library_show().themes();
    const auto main = QStringLiteral("Main");
    const auto bg = QStringLiteral("bg");
    const auto use = [&](const QString& theme_id) {
        REQUIRE(themes->setDefault(main, QStringLiteral("song"), bg, theme_id).isEmpty());
    };

    // A colour: in at once.
    const auto dusk = themes->create(main, bg, QStringLiteral("Dusk"),
                                     {{QStringLiteral("background_type"), QStringLiteral("color")},
                                      {QStringLiteral("background_color"), QStringLiteral("#654321")},
                                      {QStringLiteral("bg_enable_fade"), true},
                                      {QStringLiteral("bg_fade_duration"), 700}})
                          .value(QStringLiteral("id"))
                          .toString();
    REQUIRE_FALSE(dusk.isEmpty());
    use(dusk);
    REQUIRE(facade.saveSongAsFreeform(song_id, QStringLiteral("Dusk hymn")).isEmpty());
    const auto dusk_hymn = newest_freeform(facade);
    REQUIRE(dusk_hymn >= 0);
    const auto dusk_doc = facade.freeformLibrary()->load_freeform_document(dusk_hymn);
    REQUIRE(dusk_doc);
    REQUIRE_FALSE(dusk_doc->decks.empty());
    for (const auto& slide : dusk_doc->decks[0].slides) {
        CHECK(slide.background.kind == SlideBackgroundKind::Color);
        CHECK(slide.background.color == "#654321");
        CHECK(slide.background_transition == Transition{TransitionType::Fade, 700});
    }

    // A picture the theme owns: saved once the item has its own copy.
    QImage picture(32, 18, QImage::Format_RGB32);
    picture.fill(QColor(QStringLiteral("#336699")));
    const auto png = dir.path / "dawn.png";
    REQUIRE(picture.save(QString::fromStdString(png.string())));
    const auto dawn = themes->create(main, bg, QStringLiteral("Dawn"),
                                     {{QStringLiteral("background_type"), QStringLiteral("image")}})
                          .value(QStringLiteral("id"))
                          .toString();
    QSignalSpy uploaded(themes, &seventhslide::app::ThemeController::assetUploadFinished);
    themes->upload_asset(main, dawn, bg, QString::fromStdString(png.string()));
    REQUIRE(uploaded.wait(10000));
    REQUIRE(uploaded.front().at(1).toString().isEmpty());
    use(dawn);
    const auto saved_item = [&]() -> std::optional<qint64> {
        for (const auto& item : facade.freeform_repo()->list_items()) {
            if (item.name == "Dawn hymn" && item.id) {
                return static_cast<qint64>(*item.id);
            }
        }
        return std::nullopt;
    };
    CHECK(facade.saveSongAsFreeform(song_id, QStringLiteral("Dawn hymn")).isEmpty());
    CHECK_FALSE(saved_item());
    REQUIRE(QTest::qWaitFor([&] { return saved_item().has_value(); }, 10000));
    const auto pictured = facade.freeformLibrary()->load_freeform_document(*saved_item());
    REQUIRE(pictured);
    REQUIRE_FALSE(pictured->decks.empty());
    const auto copied = pictured->decks[0].slides.front().background.image;
    CHECK(is_own_file_of(facade, *saved_item(), QString::fromStdString(copied)));
    for (const auto& slide : pictured->decks[0].slides) {
        CHECK(slide.background.kind == SlideBackgroundKind::Image);
        CHECK(slide.background.image == copied);
        // A cut: the theme had no fade.
        REQUIRE(slide.background_transition.has_value());
        CHECK(slide.background_transition->type == TransitionType::Cut);
    }
    CHECK(facade.media_repo()->list_files(seventhslide::db::MediaKind::Image).empty());

    // The theme goes; the item keeps its picture, which is its own.
    REQUIRE(themes->remove(main, bg, dawn).isEmpty());
    CHECK(is_own_file_of(facade, *saved_item(), QString::fromStdString(copied)));

    // A theme whose picture is gone: saved at once with no background, and
    // said so.
    const auto lost = themes->create(main, bg, QStringLiteral("Lost"),
                                     {{QStringLiteral("background_type"), QStringLiteral("image")},
                                      {QStringLiteral("background_image"),
                                       QStringLiteral("/static/theme_backgrounds/lost.png")}})
                          .value(QStringLiteral("id"))
                          .toString();
    use(lost);
    QSignalSpy errors(&facade, &SessionFacade::errorOccurred);
    CHECK(facade.saveSongAsFreeform(song_id, QStringLiteral("Lost hymn")).isEmpty());
    CHECK(errors.count() == 1);
    const auto bare = facade.freeformLibrary()->load_freeform_document(newest_freeform(facade));
    REQUIRE(bare);
    CHECK(bare->name == "Lost hymn");
    REQUIRE_FALSE(bare->decks.empty());
    for (const auto& slide : bare->decks[0].slides) {
        CHECK(slide.background.kind == SlideBackgroundKind::None);
    }
}
