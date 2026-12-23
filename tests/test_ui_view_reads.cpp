// What the operator window's views read and say: model rows by role, the
// destination type names, the confirms that name a row, and next / previous.
// Each goes through the QML function the view itself calls.

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "date_text.hpp"
#include "export_controller.hpp"
#include "font_controller.hpp"
#include "glyphs.hpp"
#include "library_controller.hpp"
#include "library_models.hpp"
#include "media_controller.hpp"
#include "operator_ui.hpp"
#include "remote_controller.hpp"
#include "rundown_adds.hpp"
#include "sample_library.hpp"
#include "shipped_fonts.hpp"
#include "output_list_model.hpp"
#include "profile_controller.hpp"
#include "service_item_model.hpp"
#include "service_list_model.hpp"
#include "service_thumbs.hpp"
#include "stack_controller.hpp"
#include "facade_all.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "ui_library_fixture.hpp"
#include "ui_test_helpers.hpp"
#include "wav_fixture.hpp"

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/exchange/bundle_io.hpp>
#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/util/zip_reader.hpp>

#include <QElapsedTimer>
#include <QLocale>
#include <QMetaObject>
#include <QQmlEngine>
#include <QQuickItem>
#include <QSet>
#include <QSignalSpy>
#include <QString>
#include <QTest>
#include <QTcpServer>
#include <QTime>
#include <QUrl>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

using namespace seventhslide::test::rundown_adds;

namespace MediaKindQml = seventhslide::app::MediaKindQml;

using seventhslide::app::SessionFacade;
using seventhslide::test::OperatorUi;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::point_in;
using seventhslide::test::list_view_of;
using seventhslide::test::qml_object;
using seventhslide::test::row_of;
using seventhslide::test::visible_items_of;
using seventhslide::test::visible_qml_items_of;
using seventhslide::test::visible_button_under;
using seventhslide::test::visible_text_under;
using seventhslide::test::wait_until;
using namespace seventhslide::test::ui;

namespace {

/// ``object.method(args...)``, as QML calls it.
template <class... Args>
QVariant call(QObject* object, const char* method, const Args&... args)
{
    QVariant out;
    REQUIRE(QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, out),
                                      Q_ARG(QVariant, QVariant(args))...));
    return out;
}

/// ``row``'s ``role`` straight from the C++ model.
QVariant model_value(const QAbstractItemModel* model, int row, int role)
{
    return model->data(model->index(row, 0), role);
}

}  // namespace

TEST_CASE("Operator views read their models' rows by role", "[ui][roles]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    const Library lib = build(facade, dir.path);
    const auto& it = lib.items;
    using seventhslide::app::ServiceItemModel;
    const auto* items = facade.library_show().rundown()->items();
    // A companion has to play on another stack.
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lower"), QStringLiteral("layers")).isEmpty());
    QString lower;
    for (const auto& row : facade.library_show().stacks()->stacks()) {
        const auto m = row.toMap();
        if (m.value(QStringLiteral("name")).toString() == QLatin1String("Lower")) {
            lower = m.value(QStringLiteral("id")).toString();
        }
    }
    REQUIRE_FALSE(lower.isEmpty());
    REQUIRE(facade.library_show().rundown()->setItemsStack({it[1]}, lower).isEmpty());
    const QString linked = facade.library_show().rundown()->linkItems({it[0], it[1]});
    INFO(linked.toStdString());
    REQUIRE(linked.isEmpty());

    OperatorUi ui(facade);
    seventhslide::test::laid_out(ui.window());

    SECTION("the service rundown")
    {
        QObject* column = ui.find_component("ServicePanel");
        REQUIRE(column != nullptr);
        CHECK(call(column, "serviceItemIdAtRow", 2).toLongLong() == it[2]);
        CHECK(call(column, "serviceItemTypeAtRow", 2).toString() == QStringLiteral("song"));
        // it[1] was moved to the Lower stack above.
        CHECK(call(column, "stackIdForItemId", it[1]).toString() == lower);
        CHECK(call(column, "stackIdForItemId", it[2]).toString()
              == model_value(items, 2, ServiceItemModel::StackIdRole).toString());
        // Both rows of the linked pair are in the same set.
        CHECK(model_value(items, 0, ServiceItemModel::LinkSetRole).toInt() == 0);
        CHECK(model_value(items, 1, ServiceItemModel::LinkSetRole).toInt() == 0);

        QQuickItem* list = list_view_of(column, items);
        REQUIRE(list != nullptr);
        click(ui.window(), centre_of(row_of(list, 0)));
        CHECK(column->property("selectedItemId").toLongLong() == it[0]);
        CHECK(column->property("selectionIsLinked").toBool());
        click(ui.window(), centre_of(row_of(list, 3)));
        CHECK_FALSE(column->property("selectionIsLinked").toBool());

        // Undoing the link leaves every row where it was; the menu follows.
        click(ui.window(), centre_of(row_of(list, 0)));
        REQUIRE(column->property("selectionIsLinked").toBool());
        REQUIRE(QMetaObject::invokeMethod(column, "linkSelectedItems"));
        REQUIRE(wait_until(
            [&] {
                return model_value(items, 0, ServiceItemModel::LinkSetRole).toInt() == -1
                       && !column->property("selectionIsLinked").toBool();
            },
            5000));
        CHECK(model_value(items, 0, ServiceItemModel::LinkSetRole).toInt() == -1);
        CHECK_FALSE(column->property("selectionIsLinked").toBool());
        // And linking it again shows it.
        REQUIRE(facade.library_show().rundown()->linkItems({it[0], it[1]}).isEmpty());
        REQUIRE(wait_until([&] { return column->property("selectionIsLinked").toBool(); }, 5000));
        CHECK(column->property("selectionIsLinked").toBool());
    }

    SECTION("the output strip")
    {
        QObject* column = ui.find_component("OutputsPanel");
        REQUIRE(column != nullptr);
        const auto* outputs = facade.library_show().outputsOn();
        REQUIRE(outputs->rowCount() > 0);
        CHECK(call(column, "outputNameAt", 0).toString()
              == model_value(outputs, 0, seventhslide::app::OutputListModel::NameRole).toString());
        CHECK(call(column, "outputNameAt", outputs->rowCount()).toString().isEmpty());
    }

    SECTION("the media browser")
    {
        QObject* panel = ui.find_component("LibraryPanel");
        REQUIRE(panel != nullptr);
        REQUIRE(panel->setProperty("tabIndex", 4));
        QObject* browser = nullptr;
        for (QObject* o : panel->findChildren<QObject*>()) {
            if (QByteArray(o->metaObject()->className()).startsWith("MediaBrowser_QMLTYPE_")
                && o->property("isImage").toBool()) {
                browser = o;
            }
        }
        REQUIRE(browser != nullptr);
        REQUIRE(wait_until([&] { return browser->property("visible").toBool(); }, 5000));
        using seventhslide::app::MediaBrowserModel;
        const auto* model = facade.media()->browser(seventhslide::db::MediaKind::Image);
        REQUIRE(model != nullptr);
        REQUIRE(model->rowCount() == 4);  // a.png .. d.png

        // At the root a file is listed loose: no folder item, so no id.
        QVariantMap entry = call(browser, "browserEntry", 1).toMap();
        CHECK(entry.value(QStringLiteral("kind")).toString() == QStringLiteral("file"));
        CHECK(entry.value(QStringLiteral("filename")).toString() == QStringLiteral("b.png"));
        CHECK(entry.value(QStringLiteral("entryId")).toLongLong()
              == model_value(model, 1, MediaBrowserModel::IdRole).toLongLong());
        CHECK(call(browser, "browserEntry", 4).isNull());
        CHECK(call(browser, "fileIdsForFilenames", QVariantList{QStringLiteral("b.png")})
                  .toList()
                  .isEmpty());

        // Inside a folder the file is a folder item, and its row carries that id.
        using seventhslide::db::MediaKind;
        const auto folder = facade.media_repo()->folders(MediaKind::Image).create("Set");
        const auto item = facade.media_repo()->add_folder_item(MediaKind::Image, folder, "b.png");
        REQUIRE(item >= 0);
        facade.media()->library(MediaKindQml::Image)->setFolder(folder);
        REQUIRE(wait_until(
            [&] {
                return model->rowCount() == 2
                       && call(browser, "browserEntry", 0).toMap().value(QStringLiteral("kind")).toString()
                              == QStringLiteral("parent");
            },
            5000));
        REQUIRE(model->rowCount() == 2);  // the way up, then b.png
        CHECK(call(browser, "browserEntry", 0).toMap().value(QStringLiteral("kind")).toString()
              == QStringLiteral("parent"));
        entry = call(browser, "browserEntry", 1).toMap();
        CHECK(entry.value(QStringLiteral("kind")).toString() == QStringLiteral("file"));
        CHECK(entry.value(QStringLiteral("entryId")).toLongLong() == item);
        const QVariantList ids =
            call(browser, "fileIdsForFilenames",
                 QVariantList{QStringLiteral("b.png"), QStringLiteral("c.png")})
                .toList();
        REQUIRE(ids.size() == 1);
        CHECK(ids.front().toLongLong() == item);
    }

    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("A media file on its way says so where it is listed", "[ui][media][sync]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    (void)build(facade, dir.path);
    REQUIRE(add_image(*facade.library_show().rundown(), QStringLiteral("a.png")));

    OperatorUi ui(facade);
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel != nullptr);
    REQUIRE(panel->setProperty("tabIndex", 4));
    seventhslide::test::laid_out(ui.window());
    const auto marks = [&] {
        QStringList out;
        for (QQuickItem* mark : visible_qml_items_of(ui.window()->contentItem(), "ArrivalMark")) {
            out << mark->property("arrival").toMap().value(QStringLiteral("text")).toString();
        }
        return out;
    };
    REQUIRE(marks().isEmpty());

    using seventhslide::app::FileArrival;
    facade.media()->set_arrivals({
        {"images/a.png", {FileArrival::State::Downloading, 500, 1000}},
        {"images/c.png", {FileArrival::State::Nowhere, 0, 0}},
    });
    REQUIRE(wait_until(
        [&] {
            return marks().count(QStringLiteral("Downloading 50%")) == 2
                   && marks().count(QStringLiteral("Missing on every computer connected")) == 1;
        },
        5000));
    // In the image browser, and in the service it is in.
    CHECK(marks().count(QStringLiteral("Downloading 50%")) == 2);
    CHECK(marks().count(QStringLiteral("Missing on every computer connected")) == 1);
    // What they say may hold another computer's name: never taken for markup.
    for (QQuickItem* mark : visible_qml_items_of(ui.window()->contentItem(), "ArrivalMark")) {
        for (QQuickItem* words : seventhslide::test::visible_items_of(mark, "QQuickText")) {
            CHECK(words->property("textFormat").toInt() == Qt::PlainText);
        }
    }

    facade.media()->set_arrivals({});
    REQUIRE(wait_until([&] { return marks().isEmpty(); }, 5000));
    CHECK(marks().isEmpty());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("The controller says what live needs that is still on its way", "[ui][media][sync]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    (void)build(facade, dir.path);
    REQUIRE(add_image(*facade.library_show().rundown(), QStringLiteral("a.png")));
    OperatorUi ui(facade);
    seventhslide::test::laid_out(ui.window());
    const auto notes = [&] { return visible_qml_items_of(ui.window()->contentItem(), "ControllerArrivalNote"); };
    REQUIRE(notes().empty());

    using seventhslide::app::FileArrival;
    facade.media()->set_arrivals({{"images/a.png", {FileArrival::State::Downloading, 250, 1000}}});
    const int row = facade.library_show().rundown()->items()->rowCount() - 1;
    REQUIRE(facade.library_show().live()->selectServiceItem(row));
    REQUIRE(QTest::qWaitFor([&] { return notes().size() == 1; }, 2000));
    auto* note = notes().front();
    // Its lines have their width once the note is laid out, a frame after it
    // shows; until then none of them counts as visible.
    CHECK(QTest::qWaitFor(
        [&] {
            return visible_text_under(note, QStringLiteral("Live uses a file that is not on this computer. "
                                                           "It shows once it has come."))
                   != nullptr;
        },
        2000));
    CHECK(visible_text_under(note, QStringLiteral("a.png")) != nullptr);
    CHECK(visible_text_under(note, QStringLiteral("Downloading 25%")) != nullptr);

    // Paused for what is live: it says so, and how to let it come.
    facade.media()->set_sync_paused(true);
    REQUIRE(wait_until([&] { return visible_text_under(note, QStringLiteral("Paused at 25%")) != nullptr; }, 5000));
    CHECK(visible_text_under(note, QStringLiteral("Paused at 25%")) != nullptr);
    bool says_paused = false;
    for (QQuickItem* text : seventhslide::test::visible_items_of(note, "QQuickText")) {
        says_paused = says_paused || text->property("text").toString().contains(QStringLiteral("Pause during services"));
    }
    CHECK(says_paused);

    // On no computer connected: it says so, and promises nothing.
    facade.media()->set_arrivals({{"images/a.png", {FileArrival::State::Nowhere, 0, 0}}});
    REQUIRE(wait_until(
        [&] {
            return visible_text_under(note, QStringLiteral("Missing on every computer connected")) != nullptr;
        },
        5000));
    CHECK(visible_text_under(note, QStringLiteral("Live uses a file that is not on this computer.")) != nullptr);
    CHECK(visible_text_under(note, QStringLiteral("Missing on every computer connected")) != nullptr);
    bool still_paused = false;
    for (QQuickItem* text : seventhslide::test::visible_items_of(note, "QQuickText")) {
        still_paused = still_paused || text->property("text").toString().contains(QStringLiteral("Pause during services"));
    }
    CHECK_FALSE(still_paused);

    facade.media()->set_arrivals({});
    REQUIRE(wait_until([&] { return notes().empty(); }, 5000));
    CHECK(notes().empty());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("The output editor names each destination type", "[ui][output-edit]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("OutputEditDialog");
    REQUIRE(dialog != nullptr);
    QObject* state = qml_object(dialog, "OutputEditState");
    REQUIRE(state != nullptr);
    QObject* dests = state->property("destState").value<QObject*>();
    REQUIRE(dests != nullptr);

    const auto label = [dests](const char* t) {
        return call(dests, "destTypeLabel", QString::fromLatin1(t)).toString();
    };
    const auto icon = [dests](const char* t) {
        return call(dests, "destTypeIcon", QString::fromLatin1(t)).toString();
    };
    CHECK(label("display") == QStringLiteral("Display"));
    CHECK(label("ndi") == QStringLiteral("NDI"));
    CHECK(label("bmd") == QStringLiteral("Blackmagic"));
    CHECK(label("vcam") == QStringLiteral("Virtual camera"));
    CHECK(label("audio") == QStringLiteral("Sound device"));
    CHECK(icon("audio") == QStringLiteral("audio"));
    CHECK(icon("display") == QStringLiteral("display"));
    CHECK(icon("ndi") == QStringLiteral("ndi"));
    CHECK(icon("bmd") == QStringLiteral("bmd"));
    CHECK(icon("vcam") == QStringLiteral("video"));
    // An unknown type reads as a display.
    CHECK(label("smoke-signal") == QStringLiteral("Display"));
    CHECK(icon("smoke-signal") == QStringLiteral("display"));
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings: the Fonts page says what is missing and draws each face", "[ui][settings][fonts]")
{
    seventhslide::test::ensure_qt_application();
    // The library's own fonts, listed beside the missing one.
    const seventhslide::test::TakingShippedFonts taking;
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(dir.path / "data"));
    auto* db = facade.open_library().database();
    db->exec(R"(INSERT INTO freeform_items (name, document)
                VALUES ('one', '{"objects":[{"font_family":"Gotham"}]}'))");
    facade.fonts()->refresh();
    OperatorUi ui(facade);
    REQUIRE(seventhslide::test::took_shipped_fonts(*db));

    // The bar says so, and goes to where it is put right.
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    auto* bar = qobject_cast<QQuickItem*>(ui.find_component("AppBar"));
    REQUIRE(bar != nullptr);
    REQUIRE(wait_until([&] { return visible_text_under(bar, QStringLiteral("1 font missing")) != nullptr; }, 5000));
    QQuickItem* warning = visible_text_under(bar, QStringLiteral("1 font missing"));
    REQUIRE(warning != nullptr);
    click(ui.window(), centre_of(warning));
    REQUIRE(wait_until(
        [&] {
            return dialog->property("open").toBool()
                   && dialog->property("tab").toString() == QStringLiteral("fonts")
                   && visible_text_under(qobject_cast<QQuickItem*>(dialog), QStringLiteral("Gotham")) != nullptr;
        },
        5000));
    // The page's headings and rows are read where they stand.
    seventhslide::test::laid_out(ui.window());
    CHECK(dialog->property("open").toBool());
    CHECK(dialog->property("tab").toString() == QStringLiteral("fonts"));

    auto* sheet = qobject_cast<QQuickItem*>(dialog);
    CHECK(visible_text_under(sheet, QStringLiteral("Missing")) != nullptr);
    // The missing under their heading, then the library's under theirs.
    auto* families = sheet->findChild<QQuickItem*>(QStringLiteral("fontFamilies"));
    REQUIRE(families != nullptr);
    const auto texts = visible_items_of(families, "QQuickText");
    const auto heading = [&](const QString& title) {
        const auto found = std::ranges::find_if(
            texts, [&](const QQuickItem* text) { return text->property("text").toString() == title; });
        const auto count = std::ranges::count_if(
            texts, [&](const QQuickItem* text) { return text->property("text").toString() == title; });
        CHECK(count == 1);
        return found == texts.end() ? nullptr : *found;
    };
    const auto* missing_heading = heading(QStringLiteral("Missing"));
    const auto* library_heading = heading(QStringLiteral("In this library"));
    auto* gotham = visible_text_under(families, QStringLiteral("Gotham"));
    REQUIRE(missing_heading != nullptr);
    REQUIRE(library_heading != nullptr);
    REQUIRE(gotham != nullptr);
    const auto top = [&](const QQuickItem* item) { return item->mapToItem(families, QPointF()).y(); };
    CHECK(top(missing_heading) < top(gotham));
    CHECK(top(gotham) < top(library_heading));
    CHECK(top(library_heading) >= top(gotham) + gotham->height());

    // With none missing there is nothing to tell apart, so no heading at all,
    // and so again once one is missing once more.
    const auto headings = [&] {
        QStringList out;
        for (const auto* text : visible_items_of(families, "QQuickText")) {
            const auto said = text->property("text").toString();
            if (said == QStringLiteral("Missing") || said == QStringLiteral("In this library")) {
                out.push_back(said);
            }
        }
        out.sort();  // in the view's child order, not on screen's
        return out;
    };
    db->exec("DELETE FROM freeform_items WHERE name = 'one'");
    facade.fonts()->refresh();
    REQUIRE(wait_until([&] { return headings().isEmpty(); }, 5000));
    CHECK(headings().isEmpty());
    db->exec(R"(INSERT INTO freeform_items (name, document)
                VALUES ('one', '{"objects":[{"font_family":"Gotham"}]}'))");
    facade.fonts()->refresh();
    REQUIRE(wait_until(
        [&] {
            return headings() == QStringList{QStringLiteral("In this library"), QStringLiteral("Missing")}
                   && visible_text_under(sheet, QStringLiteral("Showing in Liberation Sans")) != nullptr
                   && visible_text_under(sheet, QStringLiteral("No font for Gotham")) != nullptr;
        },
        5000));
    CHECK(headings() ==QStringList{QStringLiteral("In this library"), QStringLiteral("Missing")});
    CHECK(visible_text_under(sheet, QStringLiteral("Gotham")) != nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("Showing in Liberation Sans")) != nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("No font for Gotham")) != nullptr);
    // And says where it is used.
    auto* uses = sheet->findChild<QQuickItem*>(QStringLiteral("fontUses"));
    REQUIRE(uses != nullptr);
    CHECK(uses->isVisible());
    CHECK(visible_text_under(uses, QStringLiteral("Used in 1 place")) != nullptr);
    CHECK(visible_text_under(uses, QStringLiteral("one")) != nullptr);
    // Its glyph says what it is: no line under it saying so again.
    CHECK(visible_text_under(uses, QStringLiteral("Freeform")) == nullptr);
    // A search that leaves it showing does not read the library again.
    QObject* fonts_state = qml_object(dialog, "SettingsFontsState");
    REQUIRE(fonts_state != nullptr);
    QSignalSpy reread(fonts_state, SIGNAL(shownUsesChanged()));
    fonts_state->setProperty("searchText", QStringLiteral("Got"));
    QTest::qWait(20);
    fonts_state->setProperty("searchText", QString());
    QTest::qWait(20);
    CHECK(reread.isEmpty());

    // A double click opens it, over Settings; closing it goes back there, and
    // the page reads again. (The editor opens what it can load: a new item's
    // empty document, not this test's stand-in for one naming the font.)
    db->exec("UPDATE freeform_items SET document = '{}' WHERE name = 'one'");
    QQuickItem* one = visible_text_under(uses, QStringLiteral("one"));
    REQUIRE(one != nullptr);
    QTest::mouseDClick(ui.window(), Qt::LeftButton, Qt::NoModifier, centre_of(one));
    REQUIRE(wait_until([&] { return facade.slideEdit()->active(); }, 5000));
    REQUIRE(facade.slideEdit()->active());
    CHECK(dialog->property("open").toBool());
    db->exec(R"(UPDATE freeform_items SET document = '{"objects":[{"font_family":"Gotham"}]}'
                WHERE name = 'one')");
    facade.slideEdit()->cancel();
    REQUIRE(wait_until([&] { return !facade.slideEdit()->active() && !reread.isEmpty(); }, 5000));
    CHECK_FALSE(facade.slideEdit()->active());
    CHECK(dialog->property("open").toBool());
    CHECK_FALSE(reread.isEmpty());

    // What ships is the library's like anything else.
    CHECK(visible_text_under(sheet, QStringLiteral("Comes with SeventhSlide")) == nullptr);
    QObject* state = qml_object(dialog, "SettingsFontsState");
    REQUIRE(state != nullptr);
    call(state, "selectFamily", QStringLiteral("Carlito"));
    REQUIRE(wait_until(
        [&] {
            return visible_text_under(sheet, QStringLiteral("Bold Italic")) != nullptr
                   && visible_text_under(sheet, QStringLiteral("Rejoice always.")) != nullptr
                   && !uses->isVisible();
        },
        5000));
    CHECK(visible_text_under(sheet, QStringLiteral("Bold Italic")) != nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("Rejoice always.")) != nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("Add to Library")) == nullptr);
    // A family the library has says nothing of where it is used.
    CHECK_FALSE(uses->isVisible());

    // What is selected can be removed, and the page says what follows.
    const auto carlito = [&] { return seventhslide::db::FontRepository(*db).list_family("Carlito").size(); };
    CHECK(carlito() == 4);
    CHECK(state->property("canRemove").toBool());
    QSignalSpy remove(state, SIGNAL(removeAsked(QString)));
    auto* trash_button = sheet->findChild<QQuickItem*>(QStringLiteral("removeFonts"));
    REQUIRE(trash_button != nullptr);
    const auto trash = [&] {
        click(ui.window(), centre_of(trash_button));
        REQUIRE(wait_until([&] { return !remove.isEmpty(); }, 5000));
        REQUIRE(!remove.isEmpty());
        return remove.takeFirst().front().toString();
    };
    const auto say_yes = [&] {
        auto* yes = visible_text_under(ui.window()->contentItem(), QStringLiteral("Remove"));
        REQUIRE(yes != nullptr);
        click(ui.window(), centre_of(yes));
        REQUIRE(wait_until([&] { return !yes->isVisible(); }, 5000));
    };
    const auto press_style = [&](const QString& style, Qt::KeyboardModifiers modifiers) {
        auto* label = visible_text_under(sheet, style);
        REQUIRE(label != nullptr);
        QTest::mouseClick(ui.window(), Qt::LeftButton, modifiers, centre_of(label));
        REQUIRE(wait_until(
            [&] {
                const QVariantList faces = state->property("selectedFaces").toList();
                return std::ranges::any_of(faces, [&](const QVariant& face) {
                    return face.toMap().value(QStringLiteral("style")).toString() == style;
                });
            },
            5000));
    };
    const auto picked = [&] { return state->property("selectedFaces").toList().size(); };

    // One style, picked by a click on its row. Its file is on its way here
    // (its row came first), so the computers that have it lose it too.
    std::string bold_italic;
    for (const auto& face : seventhslide::db::FontRepository(*db).list_family("Carlito")) {
        if (face.style == "Bold Italic") {
            bold_italic = face.filename;
        }
    }
    REQUIRE_FALSE(bold_italic.empty());
    std::filesystem::remove(facade.media_root() / "fonts" / bold_italic);
    using seventhslide::app::FileArrival;
    facade.media()->set_arrivals({{"fonts/" + bold_italic, {FileArrival::State::Downloading, 1, 2}}});
    press_style(QStringLiteral("Bold Italic"), Qt::NoModifier);
    CHECK(picked() == 1);
    auto asked = trash();
    CHECK(asked.contains(QStringLiteral("Carlito Bold Italic")));
    CHECK(asked.contains(QStringLiteral("that style")));
    CHECK(asked.contains(QStringLiteral("lose them too")));
    say_yes();
    facade.media()->set_arrivals({});
    CHECK(carlito() == 3);
    CHECK(picked() == 0);

    // Two with Ctrl, and a click on the family takes them back.
    press_style(QStringLiteral("Regular"), Qt::NoModifier);
    press_style(QStringLiteral("Italic"), Qt::ControlModifier);
    CHECK(picked() == 2);
    call(state, "selectFamily", QStringLiteral("Carlito"));
    CHECK(picked() == 0);
    press_style(QStringLiteral("Regular"), Qt::NoModifier);
    press_style(QStringLiteral("Italic"), Qt::ControlModifier);
    asked = trash();
    CHECK(asked.contains(QStringLiteral("those styles")));
    CHECK_FALSE(asked.contains(QStringLiteral("lose them too")));
    say_yes();
    CHECK(carlito() == 1);

    // All that is left goes as the family; so does the family with none picked.
    press_style(QStringLiteral("Bold"), Qt::NoModifier);
    asked = trash();
    CHECK(asked.contains(QStringLiteral("Nothing in this library names it now.")));
    say_yes();
    CHECK(carlito() == 0);
    CHECK_FALSE(state->property("canRemove").toBool());
    const auto lora = [&] { return seventhslide::db::FontRepository(*db).list_family("Lora").size(); };
    CHECK(lora() == 4);
    call(state, "selectFamily", QStringLiteral("Lora"));
    REQUIRE(wait_until([&] { return state->property("shownName").toString() == QStringLiteral("Lora"); }, 5000));
    asked = trash();
    CHECK(asked.contains(QStringLiteral("Lora")));
    say_yes();
    CHECK(lora() == 0);

    // Closed, nothing is held in Qt, and the bar still says.
    REQUIRE(QMetaObject::invokeMethod(dialog, "close"));
    QTest::qWait(50);
    CHECK(visible_text_under(bar, QStringLiteral("1 font missing")) != nullptr);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings confirms name the library or profile they remove", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(dir.path / "data"));
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    QObject* state = qml_object(dialog, "SettingsLibraryState");
    REQUIRE(state != nullptr);

    // The library in use is not offered for removal.
    QSignalSpy remove(state, SIGNAL(removeLibraryAsked(QString)));
    call(state, "chooseLibrary", facade.libraries()->activeLibraryId());
    REQUIRE(QMetaObject::invokeMethod(state, "beginRemoveLibrary"));
    REQUIRE(remove.isEmpty());

    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    call(state, "chooseLibrary", QStringLiteral("kids"));
    REQUIRE(QMetaObject::invokeMethod(state, "beginRemoveLibrary"));
    REQUIRE(remove.count() == 1);
    CHECK(remove.front().front().toString()
          == QStringLiteral("Remove “Kids” from the list? Its files stay on disk."));

    // Nor is a library's last profile offered for deleting.
    QSignalSpy del(state, SIGNAL(deleteProfileAsked(QString)));
    call(state, "chooseProfile", facade.profiles()->activeProfileId());
    REQUIRE(QMetaObject::invokeMethod(state, "beginDeleteProfile"));
    REQUIRE(del.isEmpty());

    REQUIRE(facade.profiles()->createProfile(QStringLiteral("Youth Vespers")).isEmpty());
    const QVariantMap profile = facade.profiles()->styleProfiles().value(1).toMap();
    REQUIRE(profile.value(QStringLiteral("name")).toString() == QStringLiteral("Youth Vespers"));
    call(state, "chooseProfile", profile.value(QStringLiteral("id")));
    REQUIRE(QMetaObject::invokeMethod(state, "beginDeleteProfile"));
    REQUIRE(del.count() == 1);
    CHECK(del.front().front().toString()
          == QStringLiteral("Permanently delete the profile “Youth Vespers”?"));
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings deletes a library's folder only once its name is typed", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    const auto data = dir.path / "data";
    REQUIRE(facade.init_libraries(data));
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    QObject* state = qml_object(dialog, "SettingsLibraryState");
    REQUIRE(state != nullptr);

    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    const auto kids = data / "libraries" / "kids";
    call(state, "chooseLibrary", QStringLiteral("kids"));
    REQUIRE(QMetaObject::invokeMethod(state, "beginRemoveLibrary"));
    CHECK(state->property("canDeleteFolder").toBool());
    // Removing asks for nothing typed, and is what it starts as.
    CHECK_FALSE(state->property("deleteFolder").toBool());
    CHECK(state->property("canConfirmRemove").toBool());

    REQUIRE(state->setProperty("deleteFolder", true));
    CHECK_FALSE(state->property("canConfirmRemove").toBool());
    REQUIRE(state->setProperty("deleteTyped", QStringLiteral("kids")));
    CHECK_FALSE(state->property("canConfirmRemove").toBool());
    REQUIRE(state->setProperty("deleteTyped", QStringLiteral("Kids")));
    CHECK(state->property("canConfirmRemove").toBool());
    CHECK_THAT(state->property("deleteFolderMessage").toString().toStdString(),
               Catch::Matchers::ContainsSubstring(kids.string()));

    // Asked again, it starts over: the choice is made each time.
    REQUIRE(QMetaObject::invokeMethod(state, "beginRemoveLibrary"));
    CHECK_FALSE(state->property("deleteFolder").toBool());
    CHECK(state->property("deleteTyped").toString().isEmpty());

    // Without the choice, the files stay.
    call(state, "performRemoveLibrary", QStringLiteral("kids"));
    CHECK(std::filesystem::is_directory(kids));
    CHECK(state->property("selectedLibraryId").toString() == facade.libraries()->activeLibraryId());

    // With it, they go; and the library in use is picked.
    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Youth")).isEmpty());
    call(state, "chooseLibrary", QStringLiteral("youth"));
    REQUIRE(QMetaObject::invokeMethod(state, "beginRemoveLibrary"));
    REQUIRE(state->setProperty("deleteFolder", true));
    REQUIRE(state->setProperty("deleteTyped", QStringLiteral("Youth")));
    call(state, "performRemoveLibrary", QStringLiteral("youth"));
    CHECK_FALSE(std::filesystem::exists(data / "libraries" / "youth"));
    CHECK(state->property("selectedLibraryId").toString() == facade.libraries()->activeLibraryId());
    CHECK_FALSE(state->property("deleteFolder").toBool());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings asks before adding a library from a cloud folder", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(dir.path / "data"));
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    QObject* state = qml_object(dialog, "SettingsLibraryState");
    REQUIRE(state != nullptr);
    QSignalSpy asked(state, SIGNAL(cloudFolderAsked(QString)));

    // A folder nothing syncs is added straight away.
    const auto local = dir.path / "Local Library";
    std::filesystem::create_directories(local);
    call(state, "attachLibrary", QUrl::fromLocalFile(QString::fromStdString(local.string())).toString());
    CHECK(asked.isEmpty());
    REQUIRE(facade.libraries()->libraries().size() == 2);

    // One in Dropbox waits for the operator's word, naming the service.
    const auto synced = dir.path / "Dropbox" / "Church";
    std::filesystem::create_directories(synced);
    const QString url = QUrl::fromLocalFile(QString::fromStdString(synced.string())).toString();
    call(state, "attachLibrary", url);
    REQUIRE(asked.count() == 1);
    CHECK(asked.front().front().toString().startsWith(
        QStringLiteral("This folder is synced by Dropbox. Dropbox can damage")));
    CHECK(facade.libraries()->libraries().size() == 2);
    CHECK(state->property("pendingFolder").toString() == url);

    call(state, "performAttachLibrary", url);
    CHECK(state->property("pendingFolder").toString().isEmpty());
    const auto rows = facade.libraries()->libraries();
    REQUIRE(rows.size() == 3);
    CHECK(rows.at(1).toMap().value(QStringLiteral("cloudService")).toString().isEmpty());
    CHECK(rows.at(2).toMap().value(QStringLiteral("cloudService")).toString()
          == QStringLiteral("Dropbox"));
    CHECK(state->property("selectedLibraryId").toString()
          == rows.at(2).toMap().value(QStringLiteral("id")).toString());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Next and previous step the live item and stop at its ends", "[ui][controller]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    seventhslide::model::Song song;
    song.title = "Two Verses";
    song.lyrics = "[V1]\nOne\n\n[V2]\nTwo";
    song.verse_order = "v1 v2";
    const auto id = facade.song_repo()->insert(song);
    facade.refresh_library();

    OperatorUi ui(facade);
    QObject* controller = ui.find_component("ControllerColumn");
    REQUIRE(controller != nullptr);
    QSignalSpy interacted(controller, SIGNAL(interacted()));

    // Nothing live: no step.
    CHECK_FALSE(call(controller, "navigateNext").toBool());

    REQUIRE(facade.library_show().live()->playSong(id));
    CHECK(call(controller, "navigateNext").toBool());
    CHECK_FALSE(call(controller, "navigateNext").toBool());
    CHECK(call(controller, "navigatePrev").toBool());
    CHECK_FALSE(call(controller, "navigatePrev").toBool());
    // Every press counts as the operator's, refused or not.
    CHECK(interacted.count() == 5);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("The controller shows audio as its transport alone", "[ui][controller][audio]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    (void)build(facade, dir.path);  // a service of songs, Alpha first
    OperatorUi ui(facade);
    QObject* well = seventhslide::test::program_well(ui.window());
    REQUIRE(well != nullptr);
    auto* content = ui.window()->contentItem();

    // A song: the line list and the slide transport.
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    REQUIRE(wait_until(
        [&] {
            return !well->property("mediaControls").toBool()
                   && visible_text_under(content, QStringLiteral("Next")) != nullptr
                   && visible_text_under(content, QStringLiteral("Line")) != nullptr;
        },
        5000));
    CHECK_FALSE(well->property("mediaControls").toBool());
    CHECK(visible_text_under(content, QStringLiteral("Next")) != nullptr);
    CHECK(visible_text_under(content, QStringLiteral("Line")) != nullptr);

    // Audio replaces it on the same stack: the seek strip and the
    // Play/Pause - Blank - Freeze - Restart transport, and the mark, not words,
    // in the centre.
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("hymn.mp3")));
    REQUIRE(wait_until(
        [&] {
            return well->property("mediaControls").toBool()
                   && visible_text_under(content, QStringLiteral("Restart")) != nullptr
                   && visible_text_under(content, QStringLiteral("Next")) == nullptr
                   && visible_text_under(content, QStringLiteral("Line")) == nullptr;
        },
        5000));
    CHECK(facade.library_show().program()->mediaTransport());
    CHECK_FALSE(facade.library_show().program()->videoMode());
    CHECK(well->property("mediaControls").toBool());
    CHECK(visible_text_under(content, QStringLiteral("Restart")) != nullptr);
    CHECK(visible_text_under(content, QStringLiteral("Next")) == nullptr);
    CHECK(visible_text_under(content, QStringLiteral("Line")) == nullptr);
    CHECK(visible_text_under(content, QStringLiteral("No live items.")) == nullptr);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("The seek bar follows audio, and a drag seeks to where it lets go",
          "[ui][controller][audio]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto audio = facade.media_root() / "audio";
    std::filesystem::create_directories(audio);
    seventhslide::test::write_tone_wav(audio / "bed.wav", 4.0);
    facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Audio, "bed.wav", "bed.wav");
    facade.refresh_library();
    OperatorUi ui(facade);
    QQuickItem* bar = nullptr;
    for (auto* item : seventhslide::test::program_well(ui.window())->findChildren<QQuickItem*>()) {
        if (seventhslide::test::is_qml_type(item, "ControllerSeekBar")) {
            bar = item;
        }
    }
    REQUIRE(bar != nullptr);
    QQuickItem* slider = nullptr;
    for (auto* item : bar->findChildren<QQuickItem*>()) {
        if (item->inherits("QQuickSlider")) {
            slider = item;
        }
    }
    REQUIRE(slider != nullptr);
    const auto value = [&] { return slider->property("value").toDouble(); };

    // Paused at once, before the file has opened: its length still arrives.
    REQUIRE(facade.library_show().live()->playAudio(QStringLiteral("bed.wav")));
    REQUIRE(facade.library_show().program()->mediaPause());
    REQUIRE(QTest::qWaitFor([&] { return slider->property("to").toDouble() > 3.5; }, 5000));
    REQUIRE(bar->isVisible());
    REQUIRE(slider->isEnabled());
    // The bar has only just appeared, and a short file can open before the
    // next frame: until that frame lays it out it is its implicit size, at the
    // top of the window.
    REQUIRE(QTest::qWaitFor([&] { return slider->width() > slider->implicitWidth(); }, 5000));

    // Dragged by the handle three quarters along: the audio is where it let
    // go, and the bar stays there.
    const auto at = [&](double fraction) {
        const double left = slider->property("leftPadding").toDouble();
        const double travel = slider->property("availableWidth").toDouble() - 16;
        return slider->mapToScene(QPointF(left + 8 + fraction * travel, slider->height() / 2))
            .toPoint();
    };
    seventhslide::test::drag(ui.window(), at(0.0), at(0.75));
    const double landed = facade.library_show().program()->mediaPositionSec();
    CHECK(landed == Catch::Approx(3.0).margin(0.3));
    QTest::qWait(100);
    CHECK(value() == Catch::Approx(landed).margin(0.05));
    CHECK(facade.library_show().program()->mediaPositionSec() == Catch::Approx(landed).margin(0.01));

    // A slow drag back seeks in steps, not on every move: paused, each seek
    // announces the clock at most twice (at once, and the one tick after),
    // so 30 moves seeking on each would announce it 30 times. The steps are
    // 100 ms apart, so a slower machine's longer drag has more of them.
    int announced = 0;
    const auto counting = QObject::connect(
        facade.library_show().program(), &seventhslide::app::SideView::mediaPositionChanged,
        [&] { ++announced; });
    const QPoint from = at(landed / 4.0);
    const QPoint to = at(0.25);
    QElapsedTimer dragging;
    dragging.start();
    QTest::mousePress(ui.window(), Qt::LeftButton, {}, from);
    constexpr int moves = 30;
    for (int i = 1; i <= moves; ++i) {
        QTest::mouseMove(ui.window(), from + (to - from) * i / moves);
        QTest::qWait(10);
    }
    QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, to);
    const qint64 steps = dragging.elapsed() / 100;
    QTest::qWait(100);
    QObject::disconnect(counting);
    INFO("announced " << announced << " over " << steps << " steps");
    CHECK(announced >= 1);
    // The steps, one at the start and one on letting go.
    CHECK(announced <= 2 * (steps + 2));
    CHECK(facade.library_show().program()->mediaPositionSec() == Catch::Approx(1.0).margin(0.3));
    const double back = facade.library_show().program()->mediaPositionSec();

    // Played, the bar follows the clock.
    REQUIRE(facade.library_show().program()->mediaPlay());
    REQUIRE(QTest::qWaitFor([&] { return value() > back + 0.2; }, 5000));
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Stack settings list every content type a stack can default for", "[ui][settings][audio]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    QObject* stacks = qml_object(dialog, "SettingsStacksState");
    REQUIRE(stacks != nullptr);

    // The rows the panel draws are exactly the types core keeps a default for.
    QStringList shown;
    for (const auto& row : stacks->property("stackTypeItems").toList()) {
        shown.push_back(row.toMap().value(QStringLiteral("key")).toString());
    }
    QStringList kept = facade.library_show().stacks()->stackTypeDefaults().keys();
    shown.sort();
    kept.sort();
    CHECK(shown == kept);
    CHECK(shown.contains(QStringLiteral("audio")));
}

TEST_CASE("Services: sorted by a column, narrowed by tag, and Open or a double-click loads one",
          "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("ServicePickerDialog");
    REQUIRE(dialog != nullptr);
    QObject* state = qml_object(dialog, "ServicesState");
    REQUIRE(state != nullptr);
    call(dialog, "show");
    auto* sheet = qobject_cast<QQuickItem*>(dialog);
    REQUIRE(wait_until(
        [&] {
            return state->property("selectedId").toLongLong() == lib.service
                   && visible_text_under(sheet, QStringLiteral("Good Friday")) != nullptr
                   && visible_text_under(sheet, QStringLiteral("Sunday Service")) != nullptr;
        },
        5000));

    // The open service is selected; both show, under their dates.
    CHECK(state->property("selectedId").toLongLong() == lib.service);
    CHECK(visible_text_under(sheet, QStringLiteral("Good Friday")) != nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("Sunday Service")) != nullptr);

    // A column's name sorts by it, and again turns it round: newest first,
    // then by name A to Z and Z to A.
    const auto first = [&] {
        return state->property("browser").value<QObject*>()->property("shownIds")
            .toList().front().toLongLong();
    };
    CHECK(first() == lib.other_service);
    QQuickItem* nameHead = visible_text_under(sheet, QStringLiteral("Name"));
    REQUIRE(nameHead != nullptr);
    click(ui.window(), centre_of(nameHead));
    REQUIRE(wait_until(
        [&] {
            return state->property("sortKey").toString() == QStringLiteral("name")
                   && state->property("sortAscending").toBool();
        },
        5000));
    CHECK(state->property("sortKey").toString() == QStringLiteral("name"));
    CHECK(state->property("sortAscending").toBool());
    CHECK(first() == lib.other_service);
    click(ui.window(), centre_of(nameHead));
    REQUIRE(wait_until(
        [&] { return !state->property("sortAscending").toBool() && first() == lib.service; }, 5000));
    CHECK_FALSE(state->property("sortAscending").toBool());
    CHECK(first() == lib.service);
    QQuickItem* dateHead = visible_text_under(sheet, QStringLiteral("Date"));
    REQUIRE(dateHead != nullptr);
    click(ui.window(), centre_of(dateHead));
    REQUIRE(wait_until(
        [&] {
            return state->property("sortKey").toString() == QStringLiteral("date")
                   && !state->property("sortAscending").toBool() && first() == lib.other_service;
        },
        5000));
    CHECK(state->property("sortKey").toString() == QStringLiteral("date"));
    CHECK_FALSE(state->property("sortAscending").toBool());
    CHECK(first() == lib.other_service);

    // A service's row shows its first slide; one with nothing to show, none.
    auto* thumbs = facade.serviceThumbs();
    CHECK(thumbs->thumbUrl(lib.service).startsWith(QStringLiteral("image://servicethumb/")));
    CHECK(thumbs->thumbUrl(lib.other_service).isEmpty());
    // And under its name, how many items it holds.
    const int items = facade.library()->serviceItemCount(lib.service);
    CHECK(items > 1);
    CHECK(visible_text_under(sheet, QStringLiteral("%1 items").arg(items)) != nullptr);

    // The search field's tag button opens the tags, the caret in their
    // search; it narrows them, keeping the keys as they narrow.
    auto* field = qobject_cast<QQuickItem*>(qml_object(dialog, "SearchFilterField"));
    REQUIRE(field != nullptr);
    auto* tagButton = field->property("filterButton").value<QQuickItem*>();
    REQUIRE(tagButton != nullptr);
    QObject* menu = dialog->findChild<QObject*>(QStringLiteral("serviceTagMenu"));
    REQUIRE(menu != nullptr);
    auto* content = ui.window()->contentItem();
    click(ui.window(), centre_of(tagButton));
    REQUIRE(wait_until(
        [&] {
            const QObject* search = menu->findChild<QObject*>(QStringLiteral("tagMenuSearch"));
            return menu->property("visible").toBool() && search != nullptr
                   && search->property("inputFocused").toBool();
        },
        5000));
    REQUIRE(menu->property("visible").toBool());
    QObject* tagSearch = menu->findChild<QObject*>(QStringLiteral("tagMenuSearch"));
    REQUIRE(tagSearch != nullptr);
    CHECK(tagSearch->property("inputFocused").toBool());
    QTest::keyClick(ui.window(), Qt::Key_Z);
    QTest::keyClick(ui.window(), Qt::Key_Z);
    REQUIRE(wait_until(
        [&] {
            return menu->property("search").toString() == QStringLiteral("zz")
                   && visible_text_under(content, QStringLiteral("Easter")) == nullptr
                   && visible_text_under(content, QStringLiteral("No tags match")) != nullptr;
        },
        5000));
    CHECK(menu->property("search").toString() == QStringLiteral("zz"));
    CHECK(visible_text_under(content, QStringLiteral("Easter")) == nullptr);
    CHECK(visible_text_under(content, QStringLiteral("No tags match")) != nullptr);
    // Escape closes the menu, and its search goes with it; the window stays.
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    REQUIRE(wait_until(
        [&] { return !menu->property("visible").toBool() && menu->property("search").toString().isEmpty(); },
        5000));
    CHECK_FALSE(menu->property("visible").toBool());
    CHECK(menu->property("search").toString().isEmpty());
    CHECK(dialog->property("open").toBool());

    // A tag picked narrows the page and leaves the list for a chip under
    // the search, the menu staying open for another; the service picked
    // hidden, the first shown is picked in its place.
    auto* chips = qobject_cast<QQuickItem*>(menu->findChild<QObject*>(QStringLiteral("tagMenuChips")));
    REQUIRE(chips != nullptr);
    auto* tagList = qobject_cast<QQuickItem*>(menu->findChild<QObject*>(QStringLiteral("tagMenuList")));
    REQUIRE(tagList != nullptr);
    click(ui.window(), centre_of(tagButton));
    REQUIRE(wait_until(
        [&] {
            return menu->property("visible").toBool() && tagSearch->property("inputFocused").toBool()
                   && visible_text_under(tagList, QStringLiteral("Easter")) != nullptr;
        },
        5000));
    REQUIRE(menu->property("visible").toBool());
    CHECK_FALSE(chips->isVisible());
    QQuickItem* easter = visible_text_under(tagList, QStringLiteral("Easter"));
    REQUIRE(easter != nullptr);
    click(ui.window(), centre_of(easter));
    REQUIRE(wait_until(
        [&] {
            return state->property("filterTags").toStringList() == QStringList{QStringLiteral("Easter")}
                   && chips->isVisible() && visible_text_under(chips, QStringLiteral("Easter")) != nullptr
                   && visible_text_under(tagList, QStringLiteral("Easter")) == nullptr
                   && visible_text_under(content, QStringLiteral("Every tag is picked")) != nullptr
                   && visible_text_under(sheet, QStringLiteral("Sunday Service")) == nullptr
                   && state->property("selectedId").toLongLong() == lib.other_service;
        },
        5000));
    // Where the chips stand is read below.
    seventhslide::test::laid_out(ui.window());
    CHECK(state->property("filterTags").toStringList() == QStringList{QStringLiteral("Easter")});
    CHECK(menu->property("visible").toBool());
    CHECK(chips->isVisible());
    CHECK(visible_text_under(chips, QStringLiteral("Easter")) != nullptr);
    CHECK(visible_text_under(tagList, QStringLiteral("Easter")) == nullptr);
    CHECK(visible_text_under(content, QStringLiteral("Every tag is picked")) != nullptr);
    // The chips are under the search, and over the list.
    auto* searchItem = qobject_cast<QQuickItem*>(tagSearch);
    CHECK(chips->mapToScene(QPointF(0, 0)).y() > searchItem->mapToScene(QPointF(0, 0)).y());
    // Only the menu shows them: the window has no chips of its own.
    CHECK(visible_text_under(sheet, QStringLiteral("Clear")) == nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("Sunday Service")) == nullptr);
    CHECK(state->property("selectedId").toLongLong() == lib.other_service);
    CHECK(state->property("canOpen").toBool());

    // A chip's × drops its tag, back into the list, the menu staying open.
    QQuickItem* chipText = visible_text_under(chips, QStringLiteral("Easter"));
    REQUIRE(chipText != nullptr);
    // The chip, by its own ``text``, or the label in it.
    QQuickItem* chip = chipText->property("removable").isValid() ? chipText : chipText->parentItem();
    click(ui.window(), point_in(chip, [](QSizeF s) { return QPointF(s.width() - 9, s.height() / 2); }));
    REQUIRE(wait_until(
        [&] {
            return state->property("filterTags").toStringList().isEmpty() && !chips->isVisible()
                   && visible_text_under(tagList, QStringLiteral("Easter")) != nullptr
                   && visible_text_under(sheet, QStringLiteral("Sunday Service")) != nullptr;
        },
        5000));
    CHECK(state->property("filterTags").toStringList().isEmpty());
    CHECK(menu->property("visible").toBool());
    CHECK_FALSE(chips->isVisible());
    CHECK(visible_text_under(tagList, QStringLiteral("Easter")) != nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("Sunday Service")) != nullptr);

    // From the search, Enter picks the first tag it leaves and clears it for
    // the next; Down steps onto the list, Enter picking that one.
    for (const auto key : {Qt::Key_E, Qt::Key_A, Qt::Key_S}) {
        QTest::keyClick(ui.window(), key);
    }
    REQUIRE(wait_until(
        [&] {
            return menu->property("search").toString() == QStringLiteral("eas")
                   && menu->property("cursor").toInt() == 0;
        },
        5000));
    CHECK(menu->property("cursor").toInt() == 0);
    QTest::keyClick(ui.window(), Qt::Key_Return);
    REQUIRE(wait_until(
        [&] {
            return state->property("filterTags").toStringList() == QStringList{QStringLiteral("Easter")}
                   && menu->property("search").toString().isEmpty();
        },
        5000));
    CHECK(state->property("filterTags").toStringList() == QStringList{QStringLiteral("Easter")});
    CHECK(menu->property("search").toString().isEmpty());
    CHECK(menu->property("visible").toBool());
    CHECK(dialog->property("open").toBool());
    // Nothing left to step onto. The chips have no Clear: each drops by its ×.
    QTest::keyClick(ui.window(), Qt::Key_Down);
    CHECK(menu->property("cursor").toInt() == -1);
    CHECK(visible_text_under(chips, QStringLiteral("Clear")) == nullptr);
    state->setProperty("filterTags", QStringList{});
    QTest::qWait(30);
    CHECK(menu->property("visible").toBool());
    QTest::keyClick(ui.window(), Qt::Key_Down);
    CHECK(menu->property("cursor").toInt() == 0);
    QTest::keyClick(ui.window(), Qt::Key_Return);
    REQUIRE(wait_until(
        [&] {
            return state->property("filterTags").toStringList() == QStringList{QStringLiteral("Easter")}
                   && menu->property("cursor").toInt() == -1;
        },
        5000));
    CHECK(state->property("filterTags").toStringList() == QStringList{QStringLiteral("Easter")});
    CHECK(menu->property("cursor").toInt() == -1);
    state->setProperty("filterTags", QStringList{});
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    REQUIRE(wait_until([&] { return !menu->property("visible").toBool(); }, 5000));
    CHECK_FALSE(menu->property("visible").toBool());
    // A tag no service has is not narrowed to; one in use takes its case.
    call(state, "toggleTag", QStringLiteral("Nowhere"));
    CHECK(state->property("filterTags").toStringList().isEmpty());
    call(state, "toggleTag", QStringLiteral("easter"));
    CHECK(state->property("filterTags").toStringList() == QStringList{QStringLiteral("Easter")});
    state->setProperty("filterTags", QStringList{});
    call(state, "toggleTag", QStringLiteral("Easter"));
    REQUIRE(wait_until(
        [&] {
            return visible_text_under(sheet, QStringLiteral("Sunday Service")) == nullptr
                   && visible_text_under(sheet, QStringLiteral("Good Friday")) != nullptr;
        },
        5000));

    // A double-click loads one and closes the window.
    QQuickItem* friday = visible_text_under(sheet, QStringLiteral("Good Friday"));
    REQUIRE(friday != nullptr);
    QTest::mouseDClick(ui.window(), Qt::LeftButton, {}, centre_of(friday));
    REQUIRE(wait_until(
        [&] {
            return facade.library_show().rundown()->serviceId() == lib.other_service
                   && !dialog->property("open").toBool();
        },
        5000));
    CHECK(facade.library_show().rundown()->serviceId() == lib.other_service);
    CHECK_FALSE(dialog->property("open").toBool());

    // Enter loads the one selected.
    call(dialog, "show");
    call(state, "select", QVariant::fromValue<qint64>(lib.service));
    REQUIRE(wait_until(
        [&] {
            return dialog->property("open").toBool() && state->property("selectedId").toLongLong() == lib.service
                   && sheet->hasActiveFocus();
        },
        5000));
    QTest::keyClick(ui.window(), Qt::Key_Return);
    CHECK(facade.library_show().rundown()->serviceId() == lib.service);
    CHECK_FALSE(dialog->property("open").toBool());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Service Settings: General keeps a service's title, date, time and tags on Save",
          "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    QObject* general = qml_object(settings, "ServiceGeneralState");
    REQUIRE(general != nullptr);
    const auto id = QVariant::fromValue<qint64>(lib.other_service);
    const auto stored = [&] { return *facade.service_repo()->get_service(lib.other_service); };

    // Opened on a service that is not the open one, on General.
    call(settings, "openFor", id, false);
    REQUIRE(wait_until(
        [&] {
            return settings->property("open").toBool()
                   && settings->property("tab").toString() == QStringLiteral("general")
                   && general->property("draftName").toString() == QStringLiteral("Good Friday")
                   && general->property("draftDate").toString() == QStringLiteral("2026-04-03");
        },
        5000));
    CHECK(settings->property("open").toBool());
    CHECK(settings->property("tab").toString() == QStringLiteral("general"));
    CHECK(general->property("draftName").toString() == QStringLiteral("Good Friday"));
    CHECK(general->property("draftDate").toString() == QStringLiteral("2026-04-03"));

    // Nothing is kept until Save.
    REQUIRE(general->setProperty("draftName", QStringLiteral("Good Friday Vespers")));
    REQUIRE(general->setProperty("draftDay", QStringLiteral("02")));
    REQUIRE(general->setProperty("draftTimeText", QStringLiteral("6:15 PM")));
    // A tag typed into the field (found through the items, not as QObject
    // children).
    QObject* tags = nullptr;
    for (QQuickItem* item : seventhslide::test::visible_items_of(
             qobject_cast<QQuickItem*>(settings), "QQuickItem")) {
        if (QByteArray(item->metaObject()->className()).startsWith("TagField_QMLTYPE_"))
            tags = item;
    }
    REQUIRE(tags != nullptr);
    REQUIRE(QMetaObject::invokeMethod(tags, "focusInput"));
    for (const char c : std::string("Holy Week")) {
        QTest::keyClick(ui.window(), c);
    }
    QTest::keyClick(ui.window(), Qt::Key_Return);
    CHECK(stored().name == "Good Friday");
    call(settings, "save");
    CHECK_FALSE(settings->property("open").toBool());
    CHECK(stored().name == "Good Friday Vespers");
    CHECK(stored().service_at == "2026-04-02T18:15:00");
    CHECK(stored().tags == std::vector<std::string>{"Easter", "Holy Week"});

    // A time that is not one is refused, and nothing is kept.
    call(settings, "openFor", id, false);
    REQUIRE(general->setProperty("draftName", QStringLiteral("Renamed")));
    REQUIRE(general->setProperty("draftTimeText", QStringLiteral("soon")));
    call(settings, "save");
    CHECK(settings->property("open").toBool());
    CHECK(settings->property("errorText").toString().contains(QStringLiteral("not a time")));
    CHECK(stored().name == "Good Friday Vespers");

    // So is a date that is not one.
    REQUIRE(general->setProperty("draftTimeText", QString()));
    REQUIRE(general->setProperty("draftDay", QStringLiteral("30")));
    REQUIRE(general->setProperty("draftMonth", QStringLiteral("02")));
    CHECK(general->property("draftDate").isNull());
    call(settings, "save");
    CHECK(settings->property("open").toBool());
    CHECK(settings->property("errorText").toString().contains(QStringLiteral("not a date")));
    CHECK(stored().name == "Good Friday Vespers");

    // And one with a field left empty.
    REQUIRE(general->setProperty("draftDay", QStringLiteral("03")));
    REQUIRE(general->setProperty("draftYear", QString()));
    call(settings, "save");
    CHECK(settings->property("open").toBool());
    CHECK(settings->property("errorText").toString().contains(QStringLiteral("day, month and year")));
    CHECK(stored().name == "Good Friday Vespers");

    // Cancel drops the drafts; no date clears when it is held.
    call(settings, "close");
    call(settings, "openFor", id, false);
    CHECK(general->property("draftName").toString() == QStringLiteral("Good Friday Vespers"));
    call(general, "removeTag", 0);
    for (const char* part : {"draftDay", "draftMonth", "draftYear"}) {
        REQUIRE(general->setProperty(part, QString()));
    }
    call(settings, "save");
    CHECK(stored().service_at.empty());
    CHECK(stored().tags == std::vector<std::string>{"Holy Week"});
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Service Settings: General keeps a time written as the locale writes it",
          "[ui][services]")
{
    // The field opens on the locale's own way of writing the time, which need
    // not be the way people type one: Korean and Chinese put the afternoon
    // before the hour ("오후 7:00", "下午7:00"), Canadian French writes
    // "19 h 00", Arabic its own digits, the C locale adds seconds.
    const auto name = GENERATE(as<QString>{}, "ko_KR", "zh_CN", "fr_CA", "ar_EG", "C");
    CAPTURE(name.toStdString());
    struct DefaultLocale {
        QLocale was;
        ~DefaultLocale() { QLocale::setDefault(was); }
    } const restore{QLocale()};
    QLocale::setDefault(QLocale(name));

    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    QObject* general = qml_object(settings, "ServiceGeneralState");
    REQUIRE(general != nullptr);
    const auto id = QVariant::fromValue<qint64>(lib.other_service);
    const auto stored = [&] { return *facade.service_repo()->get_service(lib.other_service); };

    // Left as it opened, it is the time stored.
    call(settings, "openFor", id, false);
    CAPTURE(general->property("draftTimeText").toString().toStdString());
    CHECK(general->property("draftTimeText").toString()
          == QLocale().toString(QTime(19, 0), QLocale::ShortFormat));
    REQUIRE(general->setProperty("draftName", QStringLiteral("Good Friday Vespers")));
    call(settings, "save");
    CHECK(settings->property("errorText").toString().isEmpty());
    CHECK_FALSE(settings->property("open").toBool());
    CHECK(stored().name == "Good Friday Vespers");
    CHECK(stored().service_at == "2026-04-03T19:00:00");

    // Changed, but still written the locale's way, it is read the same way.
    call(settings, "openFor", id, false);
    const QString later = QLocale().toString(QTime(20, 15), QLocale::ShortFormat);
    CAPTURE(later.toStdString());
    REQUIRE(general->setProperty("draftTimeText", later));
    call(settings, "save");
    CHECK(settings->property("errorText").toString().isEmpty());
    CHECK_FALSE(settings->property("open").toBool());
    CHECK(stored().service_at == "2026-04-03T20:15:00");
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

namespace {

/// The visible item under ``root`` named ``name``; null when there is none.
QQuickItem* visible_named(QQuickItem* root, const QString& name)
{
    for (QQuickItem* item : seventhslide::test::visible_items_of(root, "QQuickItem")) {
        if (item->objectName() == name) {
            return item;
        }
    }
    return nullptr;
}

/// Service Settings' Audio tile for output ``output_id``, shown on its
/// Themes page; null when it is not.
QQuickItem* service_audio_of(QQuickItem* settings, const std::string& output_id)
{
    for (QQuickItem* item : seventhslide::test::visible_items_of(settings, "QQuickItem")) {
        if (seventhslide::test::is_qml_type(item, "ServiceAudioSlot")
            && item->property("outputId").toString().toStdString() == output_id) {
            return item;
        }
    }
    return nullptr;
}

/// Output ``output_id``'s audio fades dialog, opened from its tile on
/// Service Settings' Themes page.
QQuickItem* open_service_audio(QQuickWindow* window, QObject* settings,
                               const std::string& output_id)
{
    QQuickItem* slot = service_audio_of(qobject_cast<QQuickItem*>(settings), output_id);
    REQUIRE(slot != nullptr);
    QQuickItem* tile = nullptr;
    for (QQuickItem* item : seventhslide::test::visible_items_of(slot, "QQuickItem")) {
        if (item->objectName() == QStringLiteral("serviceAudioSlot")) {
            tile = item;
        }
    }
    REQUIRE(tile != nullptr);
    click(window, centre_of(tile));
    auto* dialog = qobject_cast<QQuickItem*>(qml_object(settings, "ServiceAudioDialog"));
    REQUIRE(dialog != nullptr);
    REQUIRE(dialog->property("open").toBool());
    seventhslide::test::laid_out(window);
    return dialog;
}

/// Replace what ``field`` (a DialogField or a NumberField) holds with
/// ``text``, typed.
void type_into(QQuickWindow* window, QQuickItem* field, const std::string& text)
{
    REQUIRE(field != nullptr);
    REQUIRE(QMetaObject::invokeMethod(field, "focusInput"));
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(window, Qt::Key_Backspace);
    for (const char c : text) {
        QTest::keyClick(window, c);
    }
    QTest::qWait(10);
}

}  // namespace

// The date is typed in three fields in the locale's order: a full one, or a
// separator, moves on to the next, which is selected so typing replaces it.
TEST_CASE("Service Settings: General's date is typed in three fields, each moving on to the next",
          "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    QObject* general = qml_object(settings, "ServiceGeneralState");
    REQUIRE(general != nullptr);
    call(settings, "openFor", QVariant::fromValue<qint64>(lib.other_service), false);
    REQUIRE(wait_until(
        [&] {
            return general->property("draftDate").toString() == QStringLiteral("2026-04-03")
                   && visible_named(qobject_cast<QQuickItem*>(settings), QStringLiteral("serviceDateD")) != nullptr;
        },
        5000));
    REQUIRE(general->property("draftDate").toString() == QStringLiteral("2026-04-03"));

    auto* root = qobject_cast<QQuickItem*>(settings);
    const QString order = seventhslide::app::DateText::dateOrder();
    REQUIRE(order.size() == 3);
    const auto field = [&](QChar part) {
        QQuickItem* item = visible_named(root, QStringLiteral("serviceDate") + part);
        REQUIRE(item != nullptr);
        return item;
    };
    const auto shown = [&](QChar part) { return field(part)->property("text").toString(); };
    CHECK(shown(QLatin1Char('D')) == QStringLiteral("03"));
    CHECK(shown(QLatin1Char('M')) == QStringLiteral("04"));
    CHECK(shown(QLatin1Char('Y')) == QStringLiteral("2026"));
    const auto type = [&](const std::string& text) {
        for (const char c : text) {
            QTest::keyClick(ui.window(), c);
        }
    };
    const auto typed = [&](const char* day, const char* month, const char* year) {
        std::string out;
        for (const QChar c : order) {
            if (!out.empty()) {
                out += '/';
            }
            out += c == QLatin1Char('D') ? day : c == QLatin1Char('M') ? month : year;
        }
        return out;
    };

    // Straight through, a separator ending each short part; tidied on leaving.
    REQUIRE(QMetaObject::invokeMethod(field(order.at(0)), "focusInput"));
    REQUIRE(QMetaObject::invokeMethod(field(order.at(0)), "selectAll"));
    type(typed("3", "4", "26"));
    QTest::keyClick(ui.window(), Qt::Key_Tab);
    REQUIRE(wait_until(
        [&] {
            return shown(QLatin1Char('D')) == QStringLiteral("03") && shown(QLatin1Char('M')) == QStringLiteral("04")
                   && shown(QLatin1Char('Y')) == QStringLiteral("2026");
        },
        5000));
    CHECK(general->property("draftDate").toString() == QStringLiteral("2026-04-03"));
    CHECK(shown(QLatin1Char('D')) == QStringLiteral("03"));
    CHECK(shown(QLatin1Char('M')) == QStringLiteral("04"));
    CHECK(shown(QLatin1Char('Y')) == QStringLiteral("2026"));
    CHECK_FALSE(call(general, "hasChanges").toBool());

    // Full parts move on by themselves, each replacing what the next held.
    REQUIRE(QMetaObject::invokeMethod(field(order.at(0)), "focusInput"));
    REQUIRE(QMetaObject::invokeMethod(field(order.at(0)), "selectAll"));
    std::string digits;
    for (const QChar c : order) {
        digits += c == QLatin1Char('D') ? "06" : c == QLatin1Char('M') ? "05" : "2027";
    }
    type(digits);
    REQUIRE(wait_until(
        [&] { return general->property("draftDate").toString() == QStringLiteral("2027-05-06"); }, 5000));
    CHECK(general->property("draftDate").toString() == QStringLiteral("2027-05-06"));

    // Emptied, there is no date, and no time to set.
    for (const QChar c : order) {
        type_into(ui.window(), field(c), "");
    }
    CHECK(general->property("draftDate").toString().isEmpty());
    CHECK_FALSE(general->property("dateTyped").toBool());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Service Settings: Themes sets the service's audio fades on each output, each empty for "
          "the output's",
          "[ui][services][audio]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    auto* root = qobject_cast<QQuickItem*>(settings);
    const auto stored = [&] { return facade.service_repo()->get_service(lib.service)->audio_fades; };
    const auto output = facade.library_show().session().outputs().front().id;
    const auto main_fades = [&] { return facade.library_show().session().audio_fades_on("main").at(output); };
    const auto open_themes = [&] {
        call(settings, "openFor", QVariant::fromValue<qint64>(lib.service), false);
        REQUIRE(settings->setProperty("tab", QStringLiteral("themes")));
        REQUIRE(wait_until([&] { return service_audio_of(root, output) != nullptr; }, 5000));
    };
    // Not on General any more.
    call(settings, "openFor", QVariant::fromValue<qint64>(lib.service), false);
    REQUIRE(wait_until(
        [&] {
            return settings->property("open").toBool()
                   && visible_named(root, QStringLiteral("serviceDateD")) != nullptr;
        },
        5000));
    CHECK(visible_named(root, QStringLiteral("serviceAudio_fade_out_ms")) == nullptr);

    // The open service, none set: the tile says the output's, and each field
    // is empty.
    open_themes();
    QQuickItem* slot = service_audio_of(root, output);
    REQUIRE(slot != nullptr);
    CHECK_FALSE(slot->property("adjusted").toBool());
    QQuickItem* dialog = open_service_audio(ui.window(), settings, output);
    QQuickItem* fade_out = visible_named(dialog, QStringLiteral("serviceAudio_fade_out_ms"));
    REQUIRE(fade_out != nullptr);
    CHECK(fade_out->property("text").toString().isEmpty());
    type_into(ui.window(), fade_out, "1.5");
    // Play/pause follows the output's until it is picked.
    REQUIRE(visible_named(dialog, QStringLiteral("serviceAudio_on_play_pause")) != nullptr);
    call(dialog, "setFade", QStringLiteral("on_play_pause"), QStringLiteral("on"));
    // Done: the tile says the timing is adjusted; nothing is kept until Save.
    call(dialog, "submit");
    CHECK_FALSE(dialog->property("open").toBool());
    CHECK(slot->property("adjusted").toBool());
    CHECK(stored().empty());
    CHECK(settings->property("open").toBool());

    // Cancelled, what was typed is not the service's.
    dialog = open_service_audio(ui.window(), settings, output);
    type_into(ui.window(), visible_named(dialog, QStringLiteral("serviceAudio_fade_in_ms")), "2");
    call(dialog, "close");
    CHECK(slot->property("adjusted").toBool());

    // Saved: the service has it on that output, and so does every audio item
    // there while it is open.
    call(settings, "save");
    CHECK_FALSE(settings->property("open").toBool());
    CHECK(stored()
          == nlohmann::json{{output, {{"fade_out_ms", 1500}, {"on_play_pause", true}}}});
    CHECK(main_fades().fade_out_ms == 1500);
    CHECK(main_fades().on_play_pause);

    // Emptied again, it is the output's once more.
    open_themes();
    dialog = open_service_audio(ui.window(), settings, output);
    fade_out = visible_named(dialog, QStringLiteral("serviceAudio_fade_out_ms"));
    REQUIRE(fade_out != nullptr);
    CHECK(fade_out->property("text").toString() == QStringLiteral("1.5 s"));
    type_into(ui.window(), fade_out, "");
    call(dialog, "setFade", QStringLiteral("on_play_pause"), QString());
    call(dialog, "submit");
    call(settings, "save");
    CHECK(stored().empty());
    CHECK(main_fades().fade_out_ms == 0);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Service Settings: one output's audio fades leave another's, ask before they are lost, "
          "and Escape closes their dialog first",
          "[ui][services][audio]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    REQUIRE(facade.library_show().outputSettings()
                ->createOutput(QStringLiteral("Stage"))
                .value(QStringLiteral("error"))
                .toString()
                .isEmpty());
    REQUIRE(facade.library_show().session().outputs().size() >= 2);
    const auto main_id = facade.library_show().session().outputs().front().id;
    const auto stage_id = facade.library_show().session().outputs().back().id;
    // Stage has its own already.
    REQUIRE(facade.library()
                ->updateService(lib.service,
                                {{QStringLiteral("audioFades"),
                                  QVariantMap{{QString::fromStdString(stage_id),
                                               QVariantMap{{QStringLiteral("overlap_ms"), 700}}}}}})
                .isEmpty());
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    auto* root = qobject_cast<QQuickItem*>(settings);
    call(settings, "openFor", QVariant::fromValue<qint64>(lib.service), false);
    REQUIRE(settings->setProperty("tab", QStringLiteral("themes")));
    REQUIRE(wait_until(
        [&] { return service_audio_of(root, main_id) != nullptr && service_audio_of(root, stage_id) != nullptr; },
        5000));

    // Each output's tile says its own.
    QQuickItem* main_slot = service_audio_of(root, main_id);
    QQuickItem* stage_slot = service_audio_of(root, stage_id);
    REQUIRE(main_slot != nullptr);
    REQUIRE(stage_slot != nullptr);
    CHECK_FALSE(main_slot->property("adjusted").toBool());
    CHECK(stage_slot->property("adjusted").toBool());
    CHECK_FALSE(call(settings, "hasChanges").toBool());

    // Escape closes the dialog, not Service Settings; again, Service Settings.
    QQuickItem* dialog = open_service_audio(ui.window(), settings, main_id);
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    CHECK_FALSE(dialog->property("open").toBool());
    CHECK(settings->property("open").toBool());
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    CHECK_FALSE(settings->property("open").toBool());

    // A fade set on Main alone is a change to ask about before it is lost.
    call(settings, "openFor", QVariant::fromValue<qint64>(lib.service), false);
    REQUIRE(settings->setProperty("tab", QStringLiteral("themes")));
    REQUIRE(wait_until([&] { return service_audio_of(root, main_id) != nullptr; }, 5000));
    dialog = open_service_audio(ui.window(), settings, main_id);
    call(dialog, "setFade", QStringLiteral("fade_in_ms"), QStringLiteral("500"));
    call(dialog, "submit");
    CHECK(call(settings, "hasChanges").toBool());

    // Saved: Main's set, Stage's as it was.
    call(settings, "save");
    CHECK_FALSE(settings->property("open").toBool());
    CHECK(facade.service_repo()->get_service(lib.service)->audio_fades
          == nlohmann::json{{main_id, {{"fade_in_ms", 500}}}, {stage_id, {{"overlap_ms", 700}}}});
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

// Service Settings makes its Themes and Export pages the first time they
// show; the theme slots name their themes by id.
TEST_CASE("Service Settings makes its Themes and Export pages when they show",
          "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    auto* themes_page = settings->findChild<QObject*>(QStringLiteral("serviceThemesPage"));
    auto* export_page = settings->findChild<QObject*>(QStringLiteral("serviceExportPage"));
    REQUIRE(themes_page != nullptr);
    REQUIRE(export_page != nullptr);
    const auto made = [](QObject* page) { return page->property("item").value<QQuickItem*>(); };
    call(settings, "openFor", QVariant::fromValue<qint64>(lib.service), false);
    QTest::qWait(30);
    CHECK(made(themes_page) == nullptr);
    CHECK(made(export_page) == nullptr);

    REQUIRE(settings->setProperty("tab", QStringLiteral("themes")));
    REQUIRE(wait_until([&] { return made(themes_page) != nullptr; }, 5000));
    QQuickItem* themes_made = made(themes_page);
    REQUIRE(themes_made != nullptr);
    seventhslide::test::laid_out(themes_made->window());
    CHECK_FALSE(seventhslide::test::visible_qml_items_of(themes_made, "ScreenThemeSlots").isEmpty());
    CHECK(made(export_page) == nullptr);
    REQUIRE(settings->setProperty("tab", QStringLiteral("export")));
    REQUIRE(wait_until([&] { return made(export_page) != nullptr; }, 5000));
    CHECK(made(export_page) != nullptr);
    // Kept: back on Themes, its page is the one made before.
    REQUIRE(settings->setProperty("tab", QStringLiteral("themes")));
    QTest::qWait(30);
    CHECK(made(themes_page) == themes_made);

    const QString output = QString::fromStdString(facade.library_show().session().outputs().front().name);
    const auto themes = facade.library_show().themes()->list(output, QStringLiteral("song"));
    REQUIRE_FALSE(themes.isEmpty());
    const auto theme = themes.front().toMap();
    QObject* editor = OperatorUi::built_under(settings, "ThemeMapEditor");
    REQUIRE(editor != nullptr);
    CHECK(call(editor, "displayName", output, QStringLiteral("song"), theme.value(QStringLiteral("id")))
              .toString()
          == theme.value(QStringLiteral("name")).toString());
    CHECK(call(editor, "displayName", output, QStringLiteral("song"), QStringLiteral("no-such-theme"))
              .toString()
          == QStringLiteral("Unknown"));
    CHECK(call(editor, "themeKnown", output, QStringLiteral("song"), theme.value(QStringLiteral("id")))
              .toBool());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

// A slot left on Output Default shows its own screen's default, for each kind
// of theme, under the same words on every screen.
TEST_CASE("Service Settings shows each output's own themes in the slots left on Output Default",
          "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    const QString stage = QStringLiteral("Stage");
    REQUIRE(facade.library_show().outputSettings()->createOutput(stage)
                .value(QStringLiteral("error")).toString().isEmpty());
    auto* themes = facade.library_show().themes();
    const QString dawn = themes->create(stage, QStringLiteral("song"), QStringLiteral("Dawn"))
                             .value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(dawn.isEmpty());
    REQUIRE(themes->setDefault(stage, QStringLiteral("song"), QStringLiteral("theme"), dawn).isEmpty());

    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    call(settings, "openFor", QVariant::fromValue<qint64>(lib.service), false);
    REQUIRE(settings->setProperty("tab", QStringLiteral("themes")));
    const auto slots_shown = [&] {
        return seventhslide::test::visible_qml_items_of(qobject_cast<QQuickItem*>(settings), "ThemeSlot");
    };
    const auto outputs = static_cast<qsizetype>(facade.library_show().session().outputs().size());
    REQUIRE(outputs >= 2);
    // Text and background for songs and for Bible, and text for media.
    REQUIRE(wait_until([&] { return slots_shown().size() == outputs * 5; }, 5000));

    bool stage_song = false;
    for (const QQuickItem* slot : slots_shown()) {
        const QString output = slot->property("outputName").toString();
        const QVariantMap pick = slot->property("pick").toMap();
        const QString category = pick.value(QStringLiteral("category")).toString();
        const QString field = pick.value(QStringLiteral("field")).toString();
        INFO(output.toStdString() << " " << category.toStdString() << " " << field.toStdString());
        const QString own = themes->categoryDefaults(output).value(category).toMap().value(field).toString();
        CHECK_FALSE(own.isEmpty());
        CHECK(slot->property("shownId").toString() == own);
        CHECK(slot->property("labelText").toString() == pick.value(QStringLiteral("label")).toString());
        CHECK(slot->property("nameText").toString() == QStringLiteral("Output Default"));
        stage_song = stage_song || (output == stage && own == dawn);
    }
    CHECK(stage_song);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("A fade's field steps a tenth of a second, is in the Tab order and empties to the "
          "default",
          "[ui][services][audio]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    call(settings, "openFor", QVariant::fromValue<qint64>(lib.service), false);
    REQUIRE(settings->setProperty("tab", QStringLiteral("themes")));
    REQUIRE(wait_until(
        [&] {
            return service_audio_of(qobject_cast<QQuickItem*>(settings),
                                    facade.library_show().session().outputs().front().id)
                   != nullptr;
        },
        5000));
    QQuickItem* dialog =
        open_service_audio(ui.window(), settings, facade.library_show().session().outputs().front().id);
    const auto draft = [dialog](const char* key) {
        return dialog->property("typed").toMap().value(QString::fromLatin1(key)).toString();
    };
    const auto text_of = [](QQuickItem* field) { return field->property("text").toString(); };
    QQuickItem* fade_in = visible_named(dialog, QStringLiteral("serviceAudio_fade_in_ms"));
    QQuickItem* fade_out = visible_named(dialog, QStringLiteral("serviceAudio_fade_out_ms"));
    REQUIRE(fade_in != nullptr);
    REQUIRE(fade_out != nullptr);
    auto* up = fade_in->findChild<QQuickItem*>(QStringLiteral("stepUp"));
    auto* down = fade_in->findChild<QQuickItem*>(QStringLiteral("stepDown"));
    REQUIRE(up != nullptr);
    REQUIRE(down != nullptr);

    // + from empty is a tenth of a second, and each step another.
    CHECK(text_of(fade_in).isEmpty());
    click(ui.window(), centre_of(up));
    CHECK(draft("fade_in_ms") == QStringLiteral("100"));
    CHECK(text_of(fade_in) == QStringLiteral("0.1 s"));
    click(ui.window(), centre_of(up));
    click(ui.window(), centre_of(up));
    click(ui.window(), centre_of(down));
    CHECK(draft("fade_in_ms") == QStringLiteral("200"));
    CHECK(text_of(fade_in) == QStringLiteral("0.2 s"));
    // Up and Down in the field step it too.
    REQUIRE(QMetaObject::invokeMethod(fade_in, "focusInput"));
    QTest::keyClick(ui.window(), Qt::Key_Up);
    CHECK(draft("fade_in_ms") == QStringLiteral("300"));
    CHECK(text_of(fade_in) == QStringLiteral("0.3 s"));

    // Tab goes on to the next fade.
    QTest::keyClick(ui.window(), Qt::Key_Tab);
    REQUIRE(ui.window()->activeFocusItem() != nullptr);
    CHECK(fade_out->isAncestorOf(ui.window()->activeFocusItem()));

    // The number deleted, the unit left, it is the outputs' again.
    REQUIRE(QMetaObject::invokeMethod(fade_in, "focusInput"));
    QTest::keyClick(ui.window(), Qt::Key_Home);
    for (int i = 0; i < 3; ++i) {
        QTest::keyClick(ui.window(), Qt::Key_Delete);
    }
    CHECK(text_of(fade_in) == QStringLiteral(" s"));
    CHECK(draft("fade_in_ms").isEmpty());
    QTest::keyClick(ui.window(), Qt::Key_Tab);
    CHECK(text_of(fade_in).isEmpty());

    // Past the longest, it is the longest once the caret leaves.
    type_into(ui.window(), fade_out, "70");
    CHECK(draft("fade_out_ms") == QStringLiteral("60000"));
    QTest::keyClick(ui.window(), Qt::Key_Tab);
    CHECK(text_of(fade_out) == QStringLiteral("60 s"));

    // A length between the tenths shows as it is.
    call(dialog, "setFade", QStringLiteral("fade_out_ms"), QStringLiteral("250"));
    REQUIRE(wait_until([&] { return text_of(fade_out) == QStringLiteral("0.25 s"); }, 5000));
    CHECK(text_of(fade_out) == QStringLiteral("0.25 s"));
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("The Library's Edit on an audio file sets its name and its own fades",
          "[ui][media][audio]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    (void)seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    const auto files = facade.media_repo()->list_files(seventhslide::db::MediaKind::Audio, true);
    REQUIRE_FALSE(files.empty());
    const auto filename = files.front().filename;
    const auto extension = std::filesystem::path(files.front().title()).extension().string();
    REQUIRE(ui.find_component("LibraryPanel")->setProperty("tabIndex", 5));
    QObject* browser = nullptr;
    for (QObject* o : ui.window()->findChildren<QObject*>()) {
        if (seventhslide::test::is_qml_type(o, "MediaBrowser") && o->property("isAudio").toBool()) {
            browser = o;
        }
    }
    REQUIRE(browser != nullptr);
    REQUIRE(wait_until([&] { return browser->property("visible").toBool(); }, 5000));
    call(browser, "selectFile", QString::fromStdString(filename), false);
    call(browser, "promptRename");
    // Made the first time it is asked for, by the audio browser alone.
    QObject* dialog = nullptr;
    for (QObject* o : ui.window()->findChildren<QObject*>()) {
        if (seventhslide::test::is_qml_type(o, "AudioFileDialog")) {
            dialog = o;
        }
    }
    REQUIRE(dialog != nullptr);
    REQUIRE(wait_until(
        [&] {
            return dialog->property("open").toBool()
                   && visible_named(qobject_cast<QQuickItem*>(dialog), QStringLiteral("audioFile_fade_in_ms"))
                          != nullptr;
        },
        5000));
    CHECK(dialog->property("open").toBool());
    auto* card = qobject_cast<QQuickItem*>(dialog);
    REQUIRE(card != nullptr);
    CHECK(visible_named(card, QStringLiteral("audioFile_fade_in_ms"))->property("text").toString()
              .isEmpty());

    // A new name and a fade in of its own; the rest left to the service and
    // the outputs.
    type_into(ui.window(), visible_named(card, QStringLiteral("audioFileName")), "Walk in");
    type_into(ui.window(), visible_named(card, QStringLiteral("audioFile_fade_in_ms")), "0.8");
    REQUIRE(visible_named(card, QStringLiteral("audioFile_on_play_pause")) != nullptr);
    call(dialog, "setFade", QStringLiteral("on_play_pause"), QStringLiteral("off"));
    // Enter in the fade's field saves, with what was typed.
    QTest::keyClick(ui.window(), Qt::Key_Return);
    REQUIRE(wait_until(
        [&] {
            return !dialog->property("open").toBool()
                   && facade.media_repo()->audio_fades(filename)
                          == nlohmann::json{{"fade_in_ms", 800}, {"on_play_pause", false}};
        },
        5000));
    CHECK_FALSE(dialog->property("open").toBool());
    CHECK(facade.media_repo()->get_file(seventhslide::db::MediaKind::Audio, filename)->title()
          == "Walk in" + extension);
    CHECK(facade.media_repo()->audio_fades(filename)
          == nlohmann::json{{"fade_in_ms", 800}, {"on_play_pause", false}});
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Services: Settings opens Service Settings on the service picked; Delete asks first",
          "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("ServicePickerDialog");
    QObject* state = qml_object(dialog, "ServicesState");
    REQUIRE(state != nullptr);
    call(dialog, "show");
    const auto id = QVariant::fromValue<qint64>(lib.other_service);
    call(state, "select", id);
    QTest::qWait(30);
    // Service Settings is made when it is asked for, not with this window.
    CHECK(ui.built_component("ServiceSettingsDialog") == nullptr);

    QQuickItem* gear = visible_button_under(qobject_cast<QQuickItem*>(dialog),
                                            QStringLiteral("serviceSettingsButton"));
    REQUIRE(gear != nullptr);
    click(ui.window(), centre_of(gear));
    REQUIRE(wait_until(
        [&] {
            const QObject* made = ui.built_component("ServiceSettingsDialog");
            return made != nullptr && made->property("open").toBool()
                   && made->property("serviceId").toLongLong() == lib.other_service;
        },
        5000));
    QObject* settings = ui.built_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    CHECK(settings->property("open").toBool());
    CHECK(settings->property("serviceId").toLongLong() == lib.other_service);
    // Over the Services window, which stays open beneath it.
    CHECK(dialog->property("open").toBool());
    call(settings, "close");
    // Back from it, the keys are the Services window's.
    CHECK(qobject_cast<QQuickItem*>(dialog)->hasActiveFocus());

    // Delete asks first; the one left is picked in its place.
    QSignalSpy asked(state, SIGNAL(deleteAsked(QVariant,QString)));
    call(state, "beginDelete", id, QStringLiteral("Good Friday"));
    CHECK(asked.count() == 1);
    call(state, "performDelete", id);
    CHECK_FALSE(facade.service_repo()->get_service(lib.other_service));
    CHECK(state->property("selectedId").toLongLong() == lib.service);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Service panel: ⋯ opens the service's settings, and closes the service", "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    (void)seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    REQUIRE(facade.library_show().live()->selectServiceItem(0));

    auto* toolbar = qobject_cast<QQuickItem*>(ui.find_component("ServiceToolbar"));
    REQUIRE(toolbar != nullptr);
    QQuickItem* more = nullptr;
    for (QQuickItem* item : toolbar->findChildren<QQuickItem*>()) {
        if (seventhslide::test::is_qml_type(item, "ServiceToolButton")
            && item->property("icon").toString() == QStringLiteral("more")) {
            more = item;
        }
    }
    REQUIRE(more != nullptr);
    REQUIRE(wait_until([&] { return more->isEnabled(); }, 5000));
    REQUIRE(more->isEnabled());
    QQuickItem* overlay = ui.window()->contentItem();
    const auto open_menu = [&] {
        click(ui.window(), centre_of(more));
        return wait_until(
            [&] { return visible_text_under(overlay, QStringLiteral("Close service")) != nullptr; }, 5000);
    };
    REQUIRE(open_menu());
    QQuickItem* settings_row = visible_text_under(overlay, QStringLiteral("Service settings"));
    REQUIRE(settings_row != nullptr);
    click(ui.window(), centre_of(settings_row));
    const auto settings_open = [&] {
        const QObject* settings = ui.built_component("ServiceSettingsDialog");
        return settings != nullptr && settings->property("open").toBool();
    };
    REQUIRE(wait_until(settings_open, 5000));
    call(ui.built_component("ServiceSettingsDialog"), "close");
    REQUIRE(wait_until([&] { return !settings_open(); }, 5000));

    REQUIRE(open_menu());
    QQuickItem* label = visible_text_under(overlay, QStringLiteral("Close service"));
    REQUIRE(label != nullptr);
    // Exporting is Service Settings' Export page, not this menu's.
    CHECK(visible_text_under(overlay, QStringLiteral("Export service…")) == nullptr);
    click(ui.window(), centre_of(label));
    REQUIRE(wait_until(
        [&] {
            return facade.library_show().rundown()->serviceId() < 0
                   && facade.library_show().session().occupied_stacks().empty()
                   && visible_text_under(overlay, QStringLiteral("Close service")) == nullptr && !more->isEnabled();
        },
        5000));
    CHECK(facade.library_show().rundown()->serviceId() < 0);
    CHECK(facade.library_show().session().occupied_stacks().empty());
    // The menu closed, and ⋯ is off with no service open.
    CHECK(visible_text_under(overlay, QStringLiteral("Close service")) == nullptr);
    CHECK_FALSE(more->isEnabled());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Service panel: Edit is a menu of the item and its stack, once there are two stacks",
          "[ui][services]")
{
    using seventhslide::app::ServiceItemModel;
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    (void)seventhslide::test::fill_sample_library(facade);
    auto& show = facade.library_show();
    REQUIRE(show.stacks()->addStack(QStringLiteral("Side")).isEmpty());
    const auto side = show.stacks()->stacks().back().toMap().value(QStringLiteral("id")).toString();
    OperatorUi ui(facade);
    seventhslide::test::laid_out(ui.window());
    QQuickItem* content = ui.window()->contentItem();
    QObject* panel = ui.find_component("ServicePanel");
    REQUIRE(panel != nullptr);
    auto* selection = panel->property("itemSelection").value<QObject*>();
    REQUIRE(selection != nullptr);
    auto* edit = panel->findChild<QQuickItem*>(QStringLiteral("serviceEditButton"));
    REQUIRE(edit != nullptr);
    auto* items = show.rundown()->items();
    const auto select = [&](int row) {
        call(selection, "selectOnly", items->data(items->index(row, 0), ServiceItemModel::ItemIdRole));
    };
    const auto shown = [&](const char* text) {
        return visible_text_under(content, QString::fromUtf8(text));
    };

    CHECK_FALSE(edit->isEnabled());
    select(0);
    CHECK(edit->isEnabled());

    const auto editor_open = [&] {
        const QObject* editor = ui.built_component("SongEditDialog");
        return editor != nullptr && editor->property("open").toBool();
    };
    click(ui.window(), centre_of(edit));
    REQUIRE(wait_until([&] { return shown("Edit item") != nullptr; }, 5000));
    click(ui.window(), centre_of(shown("Edit item")));
    REQUIRE(wait_until(editor_open, 5000));
    call(ui.built_component("SongEditDialog"), "close");
    REQUIRE(wait_until([&] { return !editor_open(); }, 5000));

    click(ui.window(), centre_of(edit));
    REQUIRE(wait_until([&] { return shown("Edit stack") != nullptr; }, 5000));
    click(ui.window(), centre_of(shown("Edit stack")));
    REQUIRE(wait_until([&] { return shown("Send to") != nullptr; }, 5000));
    CHECK(shown("Edit stack") == nullptr);
    // The menu's row, not the Audio Mixer's strip of the same name.
    QQuickItem* side_row = nullptr;
    for (QQuickItem* row : visible_qml_items_of(content, "StackMenuRow")) {
        if (row->property("label").toString() == QStringLiteral("Side")) {
            side_row = row;
        }
    }
    REQUIRE(side_row != nullptr);
    click(ui.window(), centre_of(side_row));
    REQUIRE(wait_until(
        [&] { return items->data(items->index(0, 0), ServiceItemModel::StackIdRole).toString() == side; },
        5000));

    // A picture has no editor, but a stack.
    select(4);
    REQUIRE(edit->isEnabled());
    click(ui.window(), centre_of(edit));
    REQUIRE(wait_until([&] { return shown("Edit item") != nullptr; }, 5000));
    CHECK_FALSE(shown("Edit item")->isEnabled());
    CHECK(shown("Edit stack")->isEnabled());
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    REQUIRE(wait_until([&] { return shown("Edit item") == nullptr; }, 5000));

    // One stack: only the item to edit, so its editor opens at once.
    REQUIRE(show.stacks()->removeStack(side).isEmpty());
    select(0);
    REQUIRE(wait_until([&] { return !panel->property("itemStacksShown").toBool(); }, 5000));
    click(ui.window(), centre_of(edit));
    REQUIRE(wait_until(editor_open, 5000));
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Service panel: Live sends the selected item straight live, past a Preview",
          "[ui][services][preview]")
{
    using seventhslide::app::ServiceItemModel;
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    auto& show = facade.library_show();
    OperatorUi ui(facade);
    seventhslide::test::laid_out(ui.window());
    QObject* panel = ui.find_component("ServicePanel");
    REQUIRE(panel != nullptr);
    auto* selection = panel->property("itemSelection").value<QObject*>();
    REQUIRE(selection != nullptr);
    auto* send = panel->findChild<QQuickItem*>(QStringLiteral("serviceSendButton"));
    REQUIRE(send != nullptr);
    auto* items = show.rundown()->items();
    const auto id_of = [&](int row) {
        return items->data(items->index(row, 0), ServiceItemModel::ItemIdRole);
    };

    // Off with nothing, a divider or two items selected.
    CHECK_FALSE(send->isEnabled());
    call(selection, "selectOnly", id_of(2));
    CHECK_FALSE(send->isEnabled());
    call(selection, "set", QVariantList{id_of(0), id_of(1)}, id_of(1), id_of(1));
    CHECK_FALSE(send->isEnabled());

    call(selection, "selectOnly", id_of(0));
    REQUIRE(send->isEnabled());
    click(ui.window(), centre_of(send));
    REQUIRE(wait_until([&] { return show.live()->service_item_index() == 0; }, 5000));

    // With a Preview, still live: nothing is cued in it.
    REQUIRE(show.stacks()->setStackPreview(show.stacks()->focusedStackId(), true).isEmpty());
    call(selection, "selectOnly", id_of(1));
    click(ui.window(), centre_of(send));
    REQUIRE(wait_until([&] { return show.live()->service_item_index() == 1; }, 5000));
    CHECK_FALSE(show.preview()->occupied());

    // Another service opens with nothing selected to send.
    REQUIRE(show.rundown()->openService(lib.other_service));
    CHECK_FALSE(send->isEnabled());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Service panel: an open service with nothing in it says so, and no service says nothing",
          "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    OperatorUi ui(facade);
    auto* rundown = facade.library_show().rundown();
    REQUIRE(rundown->serviceId() < 0);
    QQuickItem* list = list_view_of(ui.window(), rundown->items());
    REQUIRE(list != nullptr);
    CHECK(visible_qml_items_of(list, "EmptyListNote").empty());

    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) >= 0);
    REQUIRE(rundown->serviceId() >= 0);
    CHECK(visible_qml_items_of(list, "EmptyListNote").size() == 1);
    CHECK(wait_until([&] { return visible_text_under(list, QStringLiteral("Nothing here yet")) != nullptr; }, 5000));
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Service Settings: Export saves the service as the kind picked, and tells a failure "
          "after the window closes",
          "[ui][services][export]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    auto* root = qobject_cast<QQuickItem*>(settings);
    call(settings, "openFor", QVariant::fromValue<qint64>(lib.service), false);
    REQUIRE(settings->setProperty("tab", QStringLiteral("export")));
    REQUIRE(wait_until(
        [&] {
            const QObject* page = settings->findChild<QObject*>(QStringLiteral("serviceExportPage"));
            return page != nullptr && page->property("item").value<QQuickItem*>() != nullptr;
        },
        5000));
    // What the page shows, and does not, is read below.
    seventhslide::test::laid_out(ui.window());
    QObject* state = qml_object(settings, "ServiceExportState");
    REQUIRE(state != nullptr);
    QObject* error = settings->findChild<QObject*>(QStringLiteral("serviceExportError"));
    QObject* notes = settings->findChild<QObject*>(QStringLiteral("serviceExportNotes"));
    REQUIRE(error != nullptr);
    REQUIRE(notes != nullptr);
    auto* exporter = facade.exporter();
    const auto url_of = [](const std::filesystem::path& file) {
        return QUrl::fromLocalFile(QString::fromStdString(file.string())).toString();
    };
    // Exports into ``file``; what the "Exported" dialog then says, closing
    // it, or "" when it stayed closed.
    const auto export_to = [&](const std::filesystem::path& file) {
        call(state, "exportTo", url_of(file));
        // Counted in what the bottom bar shows.
        CHECK(exporter->exporting());
        REQUIRE(QTest::qWaitFor([exporter] { return !exporter->exporting(); }, 60000));
        QTest::qWait(30);
        INFO(error->property("blurb").toString().toStdString());
        CHECK_FALSE(error->property("open").toBool());
        if (!notes->property("open").toBool())
            return QString();
        call(notes, "close");
        return notes->property("blurb").toString();
    };
    const auto entries_of = [](const std::filesystem::path& file) {
        std::string why;
        const auto zip = seventhslide::util::ZipReader::open(file, why);
        INFO(why);
        REQUIRE(zip);
        std::vector<std::string> names;
        for (const auto& entry : zip->entries())
            names.push_back(entry.name);
        return names;
    };
    const auto is_png = [](const std::string& name) { return name.ends_with(".png"); };

    // A package unless images are picked: no settings of its own.
    CHECK(state->property("kind").toString() == QStringLiteral("package"));
    CHECK(visible_text_under(root, QStringLiteral("Slides as shown on")) == nullptr);
    // The sample's slides use a font the library does not have: the package
    // says so.
    CHECK(export_to(dir.path / "package.zip").contains(QStringLiteral("Liberation Sans")));
    {
        std::string why;
        const auto opened = seventhslide::exchange::open_freeform_file(dir.path / "package.zip", why);
        INFO(why);
        REQUIRE(opened);
        CHECK(opened->package);
    }

    // Images: the output they are shown on is asked for too.
    REQUIRE(state->setProperty("kind", QStringLiteral("images")));
    REQUIRE(wait_until(
        [&] { return visible_text_under(root, QStringLiteral("Slides as shown on")) != nullptr; }, 5000));
    CHECK(visible_text_under(root, QStringLiteral("Slides as shown on")) != nullptr);
    CHECK(export_to(dir.path / "images.zip").isEmpty());
    const auto images = entries_of(dir.path / "images.zip");
    CHECK_FALSE(images.empty());
    CHECK(std::ranges::all_of(images, is_png));

    // What a finished export says beyond that it is done: a package's own
    // notes name what it left out, so only images count it.
    const QVariantMap skipped{{QStringLiteral("ok"), true},
                              {QStringLiteral("skipped"), 2},
                              {QStringLiteral("notes"), QStringList{QStringLiteral("“A” is left out.")}}};
    CHECK(call(state, "notesOf", QStringLiteral("package"), skipped).toString()
          == QStringLiteral("“A” is left out."));
    const QString counted = call(state, "notesOf", QStringLiteral("images"), skipped).toString();
    CHECK(counted.startsWith(QStringLiteral("“A” is left out.\n2 item")));
    CHECK(call(state, "notesOf", QStringLiteral("images"),
               QVariantMap{{QStringLiteral("ok"), true}, {QStringLiteral("skipped"), 0}})
              .toString()
              .isEmpty());

    // One that fails once the window has closed still says why.
    std::filesystem::create_directory(dir.path / "taken.zip");
    call(state, "exportTo", url_of(dir.path / "taken.zip"));
    call(settings, "close");
    REQUIRE(QTest::qWaitFor([error] { return error->property("open").toBool(); }, 60000));
    CHECK_FALSE(settings->property("open").toBool());
    CHECK_FALSE(error->property("blurb").toString().isEmpty());
    CHECK(qobject_cast<QQuickItem*>(error)->isVisible());
    CHECK_FALSE(notes->property("open").toBool());
    call(error, "close");

    // Opened again, on another service, the kind picked stays.
    call(settings, "openFor", QVariant::fromValue<qint64>(lib.other_service), false);
    CHECK(state->property("kind").toString() == QStringLiteral("images"));
    CHECK(state->property("serviceId").toLongLong() == lib.other_service);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Services: New makes a service and opens its settings, the cursor in its title",
          "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("ServicePickerDialog");
    QObject* state = qml_object(dialog, "ServicesState");
    REQUIRE(state != nullptr);
    call(dialog, "show");
    auto* sheet = qobject_cast<QQuickItem*>(dialog);
    REQUIRE(wait_until([&] { return visible_text_under(sheet, QStringLiteral("No services yet")) != nullptr; }, 5000));
    CHECK(visible_text_under(sheet, QStringLiteral("No services yet")) != nullptr);

    call(state, "createService");
    // Service Settings opens on it, and then puts the caret in its title.
    REQUIRE(wait_until(
        [&] {
            const auto* made = qobject_cast<const QQuickItem*>(ui.built_component("ServiceSettingsDialog"));
            const QQuickItem* focused = ui.window()->activeFocusItem();
            return state->property("selectedId").toLongLong() >= 0 && made != nullptr
                   && made->property("open").toBool() && focused != nullptr
                   && focused->inherits("QQuickTextInput") && made->isAncestorOf(focused);
        },
        5000));
    const auto id = state->property("selectedId").toLongLong();
    REQUIRE(id >= 0);
    CHECK(state->property("canOpen").toBool());
    QObject* settings = ui.built_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    CHECK(settings->property("open").toBool());
    CHECK(settings->property("serviceId").toLongLong() == id);
    // The cursor is in the title: what is typed names it, on Save.
    QTest::keySequence(ui.window(), QKeySequence::SelectAll);
    for (const char c : std::string("Vespers")) {
        QTest::keyClick(ui.window(), c);
    }
    call(settings, "save");
    CHECK(facade.service_repo()->get_service(id)->name == "Vespers");
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Services: New on a library that takes no change says why, once", "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("ServicePickerDialog");
    QObject* state = qml_object(dialog, "ServicesState");
    REQUIRE(state != nullptr);
    call(dialog, "show");
    REQUIRE(wait_until([&] { return dialog->property("open").toBool(); }, 5000));

    facade.set_read_only(true);
    QSignalSpy errors(&facade, &SessionFacade::errorOccurred);
    QSignalSpy reported(state, SIGNAL(reported(QString)));
    call(state, "createService");
    QTest::qWait(30);
    // The library's own words, in the window's error dialog; nothing of the
    // Services window's own beside them.
    CHECK(errors.count() == 1);
    for (const auto& args : reported) {
        CHECK(args.at(0).toString().isEmpty());
    }
    CHECK(state->property("selectedId").toLongLong() < 0);
}

TEST_CASE("Service Settings: a change that cannot be kept whole keeps none of it",
          "[ui][services]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("ServiceSettingsDialog");
    REQUIRE(settings != nullptr);
    QObject* general = qml_object(settings, "ServiceGeneralState");
    REQUIRE(general != nullptr);
    const auto stored = [&] { return *facade.service_repo()->get_service(lib.other_service); };
    const auto name_before = stored().name;

    call(settings, "openFor", QVariant::fromValue<qint64>(lib.other_service), false);
    REQUIRE(wait_until(
        [&] {
            return settings->property("open").toBool()
                   && general->property("draftName").toString() == QString::fromStdString(name_before);
        },
        5000));
    REQUIRE(general->setProperty("draftName", QStringLiteral("Renamed")));
    REQUIRE(settings->setProperty("themeMap", QVariantMap{{QStringLiteral("elsewhere"), QVariantMap{}}}));
    // The themes cannot be written (the disk full by then).
    facade.open_library().database()->exec(
        "CREATE TEMP TRIGGER refuse BEFORE UPDATE OF theme_map ON services "
        "BEGIN SELECT RAISE(ABORT, 'the disk is full'); END");
    call(settings, "save");
    CHECK(settings->property("open").toBool());
    CHECK_FALSE(settings->property("errorText").toString().isEmpty());
    // The title is not kept either, so Cancel loses nothing that was saved.
    CHECK(stored().name == name_before);
    CHECK(call(settings, "hasChanges").toBool());
}

TEST_CASE("Settings > Stacks keeps a name being typed when the list changes under it", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lower thirds")).isEmpty());
    const auto stacks = facade.library_show().stacks()->stacks();
    const QString lower = stacks.back().toMap().value(QStringLiteral("id")).toString();
    const QString other = stacks.front().toMap().value(QStringLiteral("id")).toString();

    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));
    REQUIRE(dialog->setProperty("tab", QStringLiteral("stacks")));
    QTest::qWait(50);
    auto* sheet = qobject_cast<QQuickItem*>(dialog);
    QObject* panel = qml_object(dialog, "SettingsStacksPanel");
    REQUIRE(panel != nullptr);

    const auto open_field = [sheet]() -> QQuickItem* {
        for (QQuickItem* cell : visible_qml_items_of(sheet, "TableTextCell")) {
            if (cell->property("open").toBool()) {
                const auto inputs = visible_items_of(cell, "QQuickTextInput");
                return inputs.isEmpty() ? nullptr : inputs.front();
            }
        }
        return nullptr;
    };
    REQUIRE(panel->setProperty("editingId", lower));
    QTest::qWait(20);
    QQuickItem* field = open_field();
    REQUIRE(field != nullptr);
    CHECK(field->hasActiveFocus());
    for (const char c : {'K', 'i', 'd', 's'}) {
        QTest::keyClick(ui.window(), c);
    }

    // Another stack changes (the remote, say) and the rows are made again:
    // the name typed so far is kept, as clicking away keeps it, and nothing
    // is left open.
    REQUIRE(facade.library_show().stacks()->setStackIcon(other, QStringLiteral("star")).isEmpty());
    QTest::qWait(20);
    CHECK(open_field() == nullptr);
    CHECK(panel->property("editingId").toString().isEmpty());
    QString name;
    for (const QVariant& v : facade.library_show().stacks()->stacks()) {
        if (v.toMap().value(QStringLiteral("id")).toString() == lower) {
            name = v.toMap().value(QStringLiteral("name")).toString();
        }
    }
    CHECK(name == QStringLiteral("Kids"));
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings > Stacks ticks and unticks what a stack receives", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Lower thirds")).isEmpty());
    const QString lower = facade.library_show().stacks()->stacks().back().toMap().value(QStringLiteral("id")).toString();
    OperatorUi ui(facade);
    QObject* state = qml_object(ui.find_component("AppSettingsDialog"), "SettingsStacksState");
    REQUIRE(state != nullptr);

    const auto on = [&](const char* type) {
        return facade.library_show().stacks()->stackTypeDefaults().value(QString::fromLatin1(type)).toString();
    };
    const auto item = [&](const QString& stack, const char* type) {
        for (const QVariant& v : call(state, "receivesModel", stack).toList()) {
            if (v.toMap().value(QStringLiteral("id")).toString() == QLatin1String(type))
                return v.toMap();
        }
        FAIL("no checklist item " << type);
        return QVariantMap{};
    };

    // Ticking Scripture on Lower thirds takes it from Main.
    call(state, "toggleReceives", lower, QStringLiteral("bible"));
    CHECK(on("bible") == lower);
    CHECK_FALSE(item(lower, "bible").value(QStringLiteral("locked")).toBool());
    // Unticking sends it back to Main, where what Main has cannot be unticked.
    call(state, "toggleReceives", lower, QStringLiteral("bible"));
    CHECK(on("bible") == QStringLiteral("main"));
    CHECK(item(QStringLiteral("main"), "bible").value(QStringLiteral("locked")).toBool());
    // Locked is all it says: the row carries no text under its label.
    CHECK_FALSE(item(QStringLiteral("main"), "bible").contains(QStringLiteral("detail")));
    call(state, "toggleReceives", QStringLiteral("main"), QStringLiteral("song"));
    CHECK(on("song") == QStringLiteral("main"));
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings > Outputs opens an output's settings over Settings", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("AppSettingsDialog");
    QObject* output = ui.find_component("OutputEditDialog");
    REQUIRE(settings != nullptr);
    REQUIRE(output != nullptr);
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    REQUIRE(settings->setProperty("tab", QStringLiteral("outputs")));

    auto* sheet = qobject_cast<QQuickItem*>(settings);
    const QString name = QString::fromStdString(facade.library_show().session().primary_output()->name);
    REQUIRE(wait_until([&] { return visible_text_under(sheet, name) != nullptr; }, 5000));
    // The main window shows the output's name too; this is the page's row. A
    // click picks it; a double click opens it.
    QQuickItem* row = visible_text_under(sheet, name);
    REQUIRE(row != nullptr);
    click(ui.window(), centre_of(row));
    CHECK_FALSE(output->property("open").toBool());
    QTest::mouseDClick(ui.window(), Qt::LeftButton, {}, centre_of(row));
    REQUIRE(wait_until([&] { return output->property("open").toBool(); }, 5000));
    REQUIRE(output->property("open").toBool());
    CHECK(settings->property("open").toBool());
    // It draws over Settings: both sit on the window's content item.
    auto* outputSheet = qobject_cast<QQuickItem*>(output);
    REQUIRE(sheet->parentItem() == outputSheet->parentItem());
    CHECK(outputSheet->z() > sheet->z());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings > Outputs: the arrows move the picked output", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const QString main = QString::fromStdString(facade.library_show().session().primary_output()->name);
    REQUIRE(facade.library_show().outputSettings()->createOutput(QStringLiteral("Stage")).contains(QStringLiteral("name")));
    const auto first = [&facade] { return QString::fromStdString(facade.library_show().session().outputs().front().name); };
    REQUIRE(first() == main);

    OperatorUi ui(facade);
    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(settings != nullptr);
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    REQUIRE(settings->setProperty("tab", QStringLiteral("outputs")));

    auto* sheet = qobject_cast<QQuickItem*>(settings);
    REQUIRE(wait_until(
        [&] {
            return visible_button_under(sheet, QStringLiteral("outputMoveUp")) != nullptr
                   && visible_button_under(sheet, QStringLiteral("outputMoveDown")) != nullptr
                   && visible_text_under(sheet, QStringLiteral("Stage")) != nullptr;
        },
        5000));
    QQuickItem* up = visible_button_under(sheet, QStringLiteral("outputMoveUp"));
    QQuickItem* down = visible_button_under(sheet, QStringLiteral("outputMoveDown"));
    REQUIRE(up != nullptr);
    REQUIRE(down != nullptr);
    // None picked: the first is shown picked, and can only go down.
    CHECK_FALSE(up->isEnabled());
    CHECK(down->isEnabled());

    // Pick Stage, the last, and move it to the top.
    QQuickItem* stage = visible_text_under(sheet, QStringLiteral("Stage"));
    REQUIRE(stage != nullptr);
    click(ui.window(), centre_of(stage));
    CHECK_FALSE(down->isEnabled());
    click(ui.window(), centre_of(up));
    REQUIRE(wait_until(
        [&] { return first() == QStringLiteral("Stage") && !up->isEnabled() && down->isEnabled(); }, 5000));
    CHECK(first() == QStringLiteral("Stage"));
    CHECK_FALSE(up->isEnabled());
    CHECK(down->isEnabled());

    // Renamed in its Output window, it stays the one picked.
    QObject* panel = qml_object(settings, "SettingsOutputsState");
    REQUIRE(panel != nullptr);
    REQUIRE(facade.library_show().outputSettings()
                ->updateOutputSettings(QStringLiteral("Stage"),
                                       {{QStringLiteral("name"), QStringLiteral("Stage 2")}})
                .contains(QStringLiteral("name")));
    REQUIRE(wait_until(
        [&] { return panel->property("shownName").toString() == QStringLiteral("Stage 2"); }, 5000));
    CHECK(panel->property("shownName").toString() == QStringLiteral("Stage 2"));
    CHECK_FALSE(up->isEnabled());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings > Outputs switches an output off, and the main page drops its card", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const QString main = QString::fromStdString(facade.library_show().session().primary_output()->name);
    REQUIRE(facade.library_show().outputSettings()->createOutput(QStringLiteral("Stage")).contains(QStringLiteral("name")));

    OperatorUi ui(facade);
    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(settings != nullptr);
    QObject* strip = ui.find_component("OutputsPanel");
    REQUIRE(strip != nullptr);
    QQuickItem* cards = list_view_of(strip, facade.library_show().outputsOn());
    REQUIRE(cards != nullptr);
    CHECK(cards->property("count").toInt() == 2);
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    REQUIRE(settings->setProperty("tab", QStringLiteral("outputs")));

    auto* sheet = qobject_cast<QQuickItem*>(settings);
    REQUIRE(wait_until([&] { return visible_qml_items_of(sheet, "ToggleSwitch").size() == 2; }, 5000));
    const auto switches = visible_qml_items_of(sheet, "ToggleSwitch");
    REQUIRE(switches.size() == 2);  // Main, then Stage
    CHECK(switches[0]->property("checked").toBool());
    CHECK(switches[1]->property("checked").toBool());

    click(ui.window(), centre_of(switches[1]));
    REQUIRE(wait_until(
        [&] {
            return !facade.library_show().session().output_is_on(facade.library_show().session().outputs().back().id)
                   && !switches[1]->property("checked").toBool() && cards->property("count").toInt() == 1;
        },
        5000));
    CHECK_FALSE(facade.library_show().session().output_is_on(
        facade.library_show().session().outputs().back().id));
    CHECK_FALSE(switches[1]->property("checked").toBool());
    // Still listed here, to switch back on; gone from the main page.
    CHECK(visible_text_under(sheet, QStringLiteral("Stage")) != nullptr);
    CHECK(cards->property("count").toInt() == 1);
    CHECK(settings->property("errorText").toString().isEmpty());

    // The last one on stays on, and says why.
    click(ui.window(), centre_of(switches[0]));
    REQUIRE(wait_until(
        [&] {
            return !settings->property("errorText").toString().isEmpty()
                   && switches[0]->property("checked").toBool()
                   && facade.library_show().session().output_is_on(
                       facade.library_show().session().outputs().front().id);
        },
        5000));
    CHECK(facade.library_show().session().output_is_on(facade.library_show().session().outputs().front().id));
    CHECK(switches[0]->property("checked").toBool());
    CHECK_FALSE(settings->property("errorText").toString().isEmpty());

    click(ui.window(), centre_of(switches[1]));
    REQUIRE(wait_until(
        [&] { return switches[1]->property("checked").toBool() && cards->property("count").toInt() == 2; }, 5000));
    CHECK(switches[1]->property("checked").toBool());
    CHECK(cards->property("count").toInt() == 2);
    CHECK(QString::fromStdString(facade.library_show().session().primary_output()->name) == main);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings > Bibles follows the translations as they come and go", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(settings != nullptr);
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    REQUIRE(settings->setProperty("tab", QStringLiteral("bibles")));
    auto* sheet = qobject_cast<QQuickItem*>(settings);
    REQUIRE(wait_until([&] { return visible_text_under(sheet, QStringLiteral("Sample Bible")) != nullptr; }, 5000));
    CHECK(visible_text_under(sheet, QStringLiteral("Sample Bible")) != nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("No Bibles imported")) == nullptr);

    // Deleting the only one leaves the empty page, not an empty list.
    QObject* state = qml_object(settings, "SettingsBiblesState");
    REQUIRE(state != nullptr);
    call(state, "performDeleteBible", QVariant::fromValue(static_cast<qint64>(lib.bible)));
    REQUIRE(wait_until(
        [&] {
            return visible_text_under(sheet, QStringLiteral("Sample Bible")) == nullptr
                   && visible_text_under(sheet, QStringLiteral("No Bibles imported")) != nullptr;
        },
        5000));
    CHECK(visible_text_under(sheet, QStringLiteral("Sample Bible")) == nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("No Bibles imported")) != nullptr);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings > Bibles: abbreviation, search and switching one off", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    const auto id = QVariant::fromValue(static_cast<qint64>(lib.bible));
    OperatorUi ui(facade);
    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    REQUIRE(settings->setProperty("tab", QStringLiteral("bibles")));
    QObject* state = qml_object(settings, "SettingsBiblesState");
    REQUIRE(state != nullptr);
    auto* sheet = qobject_cast<QQuickItem*>(settings);

    call(state, "setAbbreviation", id, QStringLiteral("SB"));
    REQUIRE(state->setProperty("bibleSearchText", QStringLiteral("sb")));
    REQUIRE(wait_until(
        [&] {
            return visible_text_under(sheet, QStringLiteral("Sample Bible")) != nullptr
                   && visible_text_under(sheet, QStringLiteral("SB")) != nullptr;
        },
        5000));
    CHECK(visible_text_under(sheet, QStringLiteral("Sample Bible")) != nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("SB")) != nullptr);

    // Renaming it out of the search shows "No matches", not an empty list.
    REQUIRE(state->setProperty("bibleSearchText", QStringLiteral("sample")));
    call(state, "renameBible", id, QStringLiteral("Other Bible"));
    REQUIRE(wait_until([&] { return visible_text_under(sheet, QStringLiteral("No matches")) != nullptr; }, 5000));
    CHECK(visible_text_under(sheet, QStringLiteral("No matches")) != nullptr);

    REQUIRE(state->setProperty("bibleSearchText", QString()));
    call(state, "setEnabled", id, false);
    REQUIRE(wait_until(
        [&] {
            const auto shown_rows = visible_qml_items_of(sheet, "BibleTableRow");
            return shown_rows.size() == 1 && !shown_rows.front()->property("on").toBool();
        },
        5000));
    const auto rows = visible_qml_items_of(sheet, "BibleTableRow");
    REQUIRE(rows.size() == 1);
    CHECK_FALSE(rows.front()->property("on").toBool());
    CHECK(facade.bibles()->enabledBibles()->rowCount() == 0);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings > Bibles: a table to sort and edit in place", "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    const auto lib = seventhslide::test::fill_sample_library(facade);
    REQUIRE(facade.bibles()->setBibleAbbreviation(lib.bible, QStringLiteral("SB")).isEmpty());
    seventhslide::model::BibleVerse verse;
    verse.book = "John";
    verse.chapter = 3;
    verse.verse_num = 16;
    verse.text = "For God so loved the world";
    const auto second = facade.bible_repo()->import_bible("Another Bible", "", {verse});
    REQUIRE(facade.bibles()->setBibleAbbreviation(second, QStringLiteral("XB")).isEmpty());
    facade.bibles()->refresh_bibles();
    OperatorUi ui(facade);
    auto* w = ui.window();
    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    REQUIRE(settings->setProperty("tab", QStringLiteral("bibles")));
    REQUIRE(wait_until(
        [&] { return visible_qml_items_of(qobject_cast<QQuickItem*>(settings), "BibleTableRow").size() == 2; },
        5000));
    QObject* state = qml_object(settings, "SettingsBiblesState");
    REQUIRE(state != nullptr);
    auto* sheet = qobject_cast<QQuickItem*>(settings);

    const auto names = [&]() {
        QStringList out;
        for (auto* item : visible_qml_items_of(sheet, "BibleTableRow")) {
            out << item->property("name").toString();
        }
        return out;
    };
    const auto row = [&](const QString& name) -> QQuickItem* {
        for (auto* item : visible_qml_items_of(sheet, "BibleTableRow")) {
            if (item->property("name").toString() == name) {
                return item;
            }
        }
        FAIL("no row " << name.toStdString());
        return nullptr;
    };
    const auto shown = [&]() {
        return state->property("shownBible").toMap().value(QStringLiteral("name")).toString();
    };
    const auto type = [&](const char* text) {
        for (const char* c = text; *c; ++c) {
            QTest::keyClick(w, *c);
        }
    };

    // By name, A to Z; a click on Abbreviation sorts by it, again the other way.
    CHECK(names() == QStringList{QStringLiteral("Another Bible"), QStringLiteral("Sample Bible")});
    click(w, centre_of(visible_text_under(sheet, QStringLiteral("Abbreviation"))));
    CHECK(state->property("bibleSortKey").toString() == QStringLiteral("abbreviation"));
    CHECK(names() == QStringList{QStringLiteral("Sample Bible"), QStringLiteral("Another Bible")});
    click(w, centre_of(visible_text_under(sheet, QStringLiteral("Abbreviation"))));
    CHECK(names() == QStringList{QStringLiteral("Another Bible"), QStringLiteral("Sample Bible")});

    // The first is picked until another is.
    CHECK(shown() == QStringLiteral("Another Bible"));
    click(w, centre_of(row(QStringLiteral("Sample Bible"))));
    CHECK(shown() == QStringLiteral("Sample Bible"));
    CHECK(row(QStringLiteral("Sample Bible"))->property("selected").toBool());

    // A double click on the name edits it in place; Enter keeps it.
    QTest::mouseDClick(w, Qt::LeftButton, {},
                       centre_of(visible_text_under(sheet, QStringLiteral("Sample Bible"))));
    REQUIRE(wait_until(
        [&] { return row(QStringLiteral("Sample Bible"))->property("editing").toString() == QStringLiteral("name"); },
        5000));
    CHECK(row(QStringLiteral("Sample Bible"))->property("editing").toString() == QStringLiteral("name"));
    type("Renamed Bible");
    QTest::keyClick(w, Qt::Key_Return);
    REQUIRE(wait_until(
        [&] {
            return shown() == QStringLiteral("Renamed Bible") && names().contains(QStringLiteral("Renamed Bible"));
        },
        5000));
    CHECK(shown() == QStringLiteral("Renamed Bible"));
    CHECK(row(QStringLiteral("Renamed Bible"))->property("editing").toString().isEmpty());

    // On the abbreviation, Escape drops the edit.
    QTest::mouseDClick(w, Qt::LeftButton, {}, centre_of(visible_text_under(sheet, QStringLiteral("SB"))));
    REQUIRE(wait_until(
        [&] {
            return row(QStringLiteral("Renamed Bible"))->property("editing").toString()
                   == QStringLiteral("abbreviation");
        },
        5000));
    CHECK(row(QStringLiteral("Renamed Bible"))->property("editing").toString()
          == QStringLiteral("abbreviation"));
    type("NO");
    QTest::keyClick(w, Qt::Key_Escape);
    QTest::qWait(30);
    CHECK(row(QStringLiteral("Renamed Bible"))->property("abbreviation").toString() == QStringLiteral("SB"));
    CHECK(settings->property("open").toBool());

    // A row's switch turns it off; the pick stays.
    const auto toggles = visible_qml_items_of(row(QStringLiteral("Another Bible")), "ToggleSwitch");
    REQUIRE(toggles.size() == 1);
    click(w, centre_of(toggles.front()));
    CHECK(facade.bibles()->enabledBibles()->rowCount() == 1);
    CHECK_FALSE(row(QStringLiteral("Another Bible"))->property("on").toBool());
    CHECK(shown() == QStringLiteral("Renamed Bible"));

    // Deleting the one showing shows the first that is left.
    call(state, "performDeleteBible", QVariant::fromValue(static_cast<qint64>(lib.bible)));
    REQUIRE(wait_until([&] { return shown() == QStringLiteral("Another Bible"); }, 5000));
    CHECK(shown() == QStringLiteral("Another Bible"));

    // A search that leaves none.
    REQUIRE(state->setProperty("bibleSearchText", QStringLiteral("zzz")));
    REQUIRE(wait_until(
        [&] {
            return state->property("shownBible").isNull()
                   && visible_text_under(sheet, QStringLiteral("No matches")) != nullptr;
        },
        5000));
    CHECK(state->property("shownBible").isNull());
    CHECK(visible_text_under(sheet, QStringLiteral("No matches")) != nullptr);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings > Remote & API shows the web remote's address and its QR code once running",
          "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    OperatorUi ui(facade);

    // A port nothing else holds.
    QTcpServer probe;
    REQUIRE(probe.listen(QHostAddress::LocalHost, 0));
    const int port = probe.serverPort() < 1024 ? 18765 : probe.serverPort();
    probe.close();
    REQUIRE(facade.updateAppSettings({{QStringLiteral("remoteEnabled"), true},
                                      {QStringLiteral("remotePort"), port}})
                .isEmpty());

    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    REQUIRE(settings->setProperty("tab", QStringLiteral("remote")));
    QObject* state = qml_object(settings, "SettingsRemoteState");
    REQUIRE(state != nullptr);
    REQUIRE(QTest::qWaitFor([&] { return !state->property("address").toString().isEmpty(); }, 5000));
    const QString address = state->property("address").toString();
    CHECK(address.contains(QStringLiteral(":%1").arg(port)));

    auto* sheet = qobject_cast<QQuickItem*>(settings);
    CHECK(visible_text_under(sheet, address) != nullptr);
    // The code is drawn whole pixels per module, for that address.
    bool drawn = false;
    for (QQuickItem* item : seventhslide::test::visible_items_of(sheet, "QQuickImage")) {
        if (item->property("source").toString().startsWith(QStringLiteral("image://ssicon/"))
            && item->width() >= 64 && qRound(item->width()) == qRound(item->height())) {
            drawn = true;
        }
    }
    CHECK(drawn);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings > Remote & API keeps the web remote to the API, and makes and revokes tokens",
          "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    // With this computer's data folder, which keeps the tokens.
    REQUIRE(facade.init_libraries(dir.path));
    OperatorUi ui(facade);

    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    REQUIRE(settings->setProperty("tab", QStringLiteral("remote")));
    QObject* state = qml_object(settings, "SettingsRemoteState");
    REQUIRE(state != nullptr);
    auto* sheet = qobject_cast<QQuickItem*>(settings);
    REQUIRE(wait_until([&] { return visible_text_under(sheet, QStringLiteral("API tokens")) != nullptr; },
                       5000));
    CHECK(visible_text_under(sheet, QStringLiteral("Remote & API")) != nullptr);
    // The table's note is laid out a frame after its heading.
    CHECK(wait_until([&] { return visible_text_under(sheet, QStringLiteral("No tokens")) != nullptr; }, 5000));

    // While the API is off, the web remote shows off and cannot be turned
    // on; its own value waits for the API.
    auto* web_remote = settings->findChild<QQuickItem*>(QStringLiteral("webRemoteSwitch"));
    REQUIRE(web_remote != nullptr);
    CHECK_FALSE(web_remote->isEnabled());
    CHECK_FALSE(web_remote->property("checked").toBool());
    CHECK(state->property("webRemoteOn").toBool());
    REQUIRE(state->setProperty("remoteOn", true));
    CHECK(web_remote->isEnabled());
    CHECK(web_remote->property("checked").toBool());

    // A token made is a row at once, with what it may do and no use yet.
    auto* remote = state->property("remote").value<seventhslide::app::RemoteController*>();
    REQUIRE(remote != nullptr);
    const QVariantMap made =
        remote->makeToken(QStringLiteral("Lobby captions"), {QStringLiteral("control")});
    CHECK(made.value(QStringLiteral("secret")).toString().startsWith(QStringLiteral("ss_")));
    CHECK_FALSE(made.contains(QStringLiteral("error")));
    REQUIRE(wait_until(
        [&] { return visible_text_under(sheet, QStringLiteral("Lobby captions")) != nullptr; }, 5000));
    CHECK(visible_text_under(sheet, QStringLiteral("Control")) != nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("Never")) != nullptr);
    CHECK(visible_text_under(sheet, QStringLiteral("No tokens")) == nullptr);
    // A second of the same name is refused, in words.
    const QVariantMap again = remote->makeToken(QStringLiteral("lobby captions"), {});
    CHECK_FALSE(again.value(QStringLiteral("error")).toString().isEmpty());
    CHECK_FALSE(again.contains(QStringLiteral("secret")));

    // Picked, and revoked once the confirm is accepted.
    const auto* store = facade.open_library().api_token_store();
    REQUIRE(store->list().size() == 1);
    REQUIRE(state->setProperty("selectedTokenId", QString::fromStdString(store->list().front().id)));
    call(state, "revokeSelected");
    QObject* confirm = settings->findChild<QObject*>(QStringLiteral("revokeTokenConfirm"));
    REQUIRE(confirm != nullptr);
    CHECK(confirm->property("open").toBool());
    CHECK(confirm->property("blurb").toString().contains(QStringLiteral("Lobby captions")));
    CHECK(store->list().size() == 1);
    REQUIRE(QMetaObject::invokeMethod(confirm, "submit"));
    REQUIRE(wait_until(
        [&] { return visible_text_under(sheet, QStringLiteral("Lobby captions")) == nullptr; }, 5000));
    CHECK(store->list().empty());
    CHECK(visible_text_under(sheet, QStringLiteral("No tokens")) != nullptr);
    CHECK(settings->property("errorText").toString().isEmpty());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Settings > Remote & API's New token shows the token it makes once, then only closes",
          "[ui][settings]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.init_libraries(dir.path));
    OperatorUi ui(facade);
    const auto* store = facade.open_library().api_token_store();
    REQUIRE(store != nullptr);

    QObject* settings = ui.find_component("AppSettingsDialog");
    REQUIRE(QMetaObject::invokeMethod(settings, "openDialog"));
    REQUIRE(settings->setProperty("tab", QStringLiteral("remote")));
    QObject* state = qml_object(settings, "SettingsRemoteState");
    REQUIRE(state != nullptr);
    QObject* loader = settings->findChild<QObject*>(QStringLiteral("ApiTokenDialog"));
    REQUIRE(loader != nullptr);

    // As New token asks for it: a name to give, and Make.
    REQUIRE(QMetaObject::invokeMethod(state, "newTokenAsked"));
    auto* card = loader->property("item").value<QQuickItem*>();
    REQUIRE(card != nullptr);
    REQUIRE(card->property("open").toBool());
    auto* name = card->findChild<QQuickItem*>(QStringLiteral("tokenName"));
    REQUIRE(name != nullptr);
    CHECK(name->property("text").toString().isEmpty());
    CHECK_FALSE(card->property("acceptEnabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(name, "focusInput"));
    for (const char c : std::string("Lobby captions")) {
        QTest::keyClick(ui.window(), c);
    }
    REQUIRE(wait_until([&] { return card->property("acceptEnabled").toBool(); }, 5000));
    CHECK(name->property("text").toString() == QStringLiteral("Lobby captions"));
    const auto scope_switch = [card](const char* scope) -> QQuickItem* {
        const QString named = QStringLiteral("tokenScope-") + QLatin1String(scope);
        for (QQuickItem* item : visible_qml_items_of(card, "ToggleSwitch")) {
            if (item->objectName() == named) {
                return item;
            }
        }
        return nullptr;
    };
    QQuickItem* library = scope_switch("library");
    REQUIRE(library != nullptr);
    CHECK_FALSE(library->property("checked").toBool());
    REQUIRE(QMetaObject::invokeMethod(library, "toggled"));
    CHECK(library->property("checked").toBool());
    QQuickItem* setup = scope_switch("setup");
    REQUIRE(setup != nullptr);
    CHECK_FALSE(setup->property("checked").toBool());
    REQUIRE(QMetaObject::invokeMethod(setup, "toggled"));
    call(card, "submit");

    // Made, the token shows in place of the form, with Close alone; Make
    // again makes no second.
    const QString secret = card->property("secret").toString();
    CHECK(secret.startsWith(QStringLiteral("ss_")));
    REQUIRE(store->list().size() == 1);
    // It may do what was switched on, and no more.
    CHECK(store->list().front().scopes == std::vector<std::string>{"read", "library", "setup"});
    CHECK(card->property("open").toBool());
    REQUIRE(wait_until([&] { return visible_text_under(card, secret) != nullptr; }, 5000));
    CHECK(visible_text_under(card, QStringLiteral("Close")) != nullptr);
    CHECK(visible_text_under(card, QStringLiteral("Make")) == nullptr);
    CHECK(visible_text_under(card, QStringLiteral("Cancel")) == nullptr);
    CHECK_FALSE(name->isVisible());
    call(card, "submit");
    CHECK(store->list().size() == 1);
    CHECK(card->property("secret").toString() == secret);

    // Closed, the token is gone from the card; asked again, the form is
    // fresh.
    call(card, "close");
    CHECK_FALSE(card->property("open").toBool());
    CHECK(card->property("secret").toString().isEmpty());
    REQUIRE(QMetaObject::invokeMethod(state, "newTokenAsked"));
    CHECK(card->property("open").toBool());
    CHECK(card->property("secret").toString().isEmpty());
    CHECK(name->property("text").toString().isEmpty());
    CHECK(name->isVisible());
    CHECK_FALSE(library->property("checked").toBool());
    CHECK_FALSE(card->property("acceptEnabled").toBool());
    REQUIRE(wait_until([&] { return visible_text_under(card, QStringLiteral("Make")) != nullptr; }, 5000));
    CHECK(visible_text_under(card, secret) == nullptr);
    CHECK(store->list().size() == 1);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Every content type is named and drawn from the one table", "[ui]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    OperatorUi ui(facade);
    auto* types = qmlEngine(ui.window())->singletonInstance<QObject*>("SeventhSlide", "ContentTypes");
    REQUIRE(types != nullptr);
    const auto of_tab = [&](const QString& tab) {
        QVariant out;
        REQUIRE(QMetaObject::invokeMethod(types, "ofTab", Q_RETURN_ARG(QVariant, out),
                                          Q_ARG(QVariant, QVariant(tab))));
        return out.toMap();
    };

    // One row a stack type, in core's order, each with a glyph and names of
    // its own.
    const QVariantList items = types->property("items").toList();
    REQUIRE(items.size() == static_cast<qsizetype>(seventhslide::model::k_stack_type_keys.size()));
    QSet<QString> labels;
    QSet<QString> singulars;
    for (qsizetype i = 0; i < items.size(); ++i) {
        const QVariantMap item = items[i].toMap();
        INFO("type " << item.value(QStringLiteral("key")).toString().toStdString());
        CHECK(item.value(QStringLiteral("key")).toString()
              == QString::fromUtf8(seventhslide::model::k_stack_type_keys[static_cast<std::size_t>(i)]));
        CHECK(seventhslide::app::glyphs::find(
                  item.value(QStringLiteral("icon")).toString().toStdString()) != nullptr);
        CHECK_FALSE(item.value(QStringLiteral("label")).toString().isEmpty());
        CHECK_FALSE(item.value(QStringLiteral("singular")).toString().isEmpty());
        labels.insert(item.value(QStringLiteral("label")).toString());
        singulars.insert(item.value(QStringLiteral("singular")).toString());
    }
    CHECK(labels.size() == items.size());
    CHECK(singulars.size() == items.size());

    // The Library's tabs are those kinds, named as the table names them.
    QObject* panel = ui.find_component("LibraryPanel");
    REQUIRE(panel != nullptr);
    auto* strip = qml_object(panel, "PanelTabStrip");
    REQUIRE(strip != nullptr);
    const QStringList ids = panel->property("shownTabIds").toStringList();
    const QStringList titles = strip->property("titles").toStringList();
    REQUIRE(ids.size() == items.size());
    REQUIRE(titles.size() == ids.size());
    for (qsizetype i = 0; i < ids.size(); ++i) {
        INFO("tab " << ids[i].toStdString());
        CHECK(titles[i] == of_tab(ids[i]).value(QStringLiteral("label")).toString());
    }

    // The rundown draws each kind with the table's glyph.
    QObject* service = ui.find_component("ServicePanel");
    REQUIRE(service != nullptr);
    const auto icon_url = [&](const QString& kind) {
        QVariant out;
        REQUIRE(QMetaObject::invokeMethod(service, "iconUrl", Q_RETURN_ARG(QVariant, out),
                                          Q_ARG(QVariant, kind), Q_ARG(QVariant, QStringLiteral("#000000"))));
        return out.toString();
    };
    for (const QVariant& v : items) {
        const QVariantMap item = v.toMap();
        CHECK(icon_url(item.value(QStringLiteral("key")).toString())
              == icon_url(item.value(QStringLiteral("icon")).toString()));
    }
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

// Deleting rows, or pinning them to a stack, is one command for all of them:
// the rundown is read again once, not once a row.
TEST_CASE("The rundown's selection is deleted and pinned in one command", "[ui]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    for (const char* title : {"One", "Two", "Three", "Four"}) {
        REQUIRE(facade.library_show().rundown()->addDivider(QString::fromLatin1(title)));
    }
    const auto ids = [&] {
        QVariantList out;
        for (int r = 0; r < facade.library_show().rundown()->items()->rowCount(); ++r) {
            out.push_back(facade.library_show().rundown()->items()->data(facade.library_show().rundown()->items()->index(r),
                                                      seventhslide::app::ServiceItemModel::ItemIdRole));
        }
        return out;
    };
    OperatorUi ui(facade);
    QObject* panel = ui.find_component("ServicePanel");
    REQUIRE(panel != nullptr);
    QSignalSpy reloads(facade.library_show().rundown(), &seventhslide::app::RundownController::liveChanged);

    const QVariantList three = ids().mid(0, 3);
    REQUIRE(panel->setProperty("stackMenuIds", three));
    REQUIRE(QMetaObject::invokeMethod(panel, "applyStackToMenuIds", Q_ARG(QVariant, QStringLiteral("main"))));
    CHECK(reloads.size() == 1);
    for (int r = 0; r < 3; ++r) {
        CHECK(facade.library_show().rundown()->items()->data(facade.library_show().rundown()->items()->index(r), seventhslide::app::ServiceItemModel::StackIdRole)
                  .toString() == QStringLiteral("main"));
    }

    reloads.clear();
    auto* selection = panel->property("itemSelection").value<QObject*>();
    REQUIRE(selection != nullptr);
    REQUIRE(QMetaObject::invokeMethod(selection, "set", Q_ARG(QVariant, three),
                                      Q_ARG(QVariant, three.front()), Q_ARG(QVariant, three.front())));
    REQUIRE(QMetaObject::invokeMethod(panel, "toolDeleteItem"));
    CHECK(reloads.size() == 1);
    CHECK(facade.library_show().rundown()->items()->rowCount() == 1);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}
