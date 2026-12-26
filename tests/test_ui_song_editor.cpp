// The song editor, driven as the operator drives it: its lyric views and
// verses, the play order and its theme changes, keys and chords, authors,
// songbooks and topics, names typed in place, and what it saves.

#include <catch2/catch_test_macros.hpp>

#include "author_list_model.hpp"
#include "facade_helpers.hpp"
#include "rundown_adds.hpp"
#include "songbook_list_model.hpp"
#include "library_controller.hpp"
#include "operator_ui.hpp"
#include "qvariant_json.hpp"
#include "facade_all.hpp"
#include "test_temp_dir.hpp"
#include "theme_controller.hpp"
#include "theme_test_helpers.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/theme/song_theme_pack.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/music/key.hpp>

#include <QCoreApplication>
#include <QKeySequence>
#include <QSignalSpy>
#include <QVariant>
#include <QPoint>
#include <QPointF>
#include <QPointingDevice>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QStringList>
#include <QTest>
#include <QTextDocument>
#include <QWindow>

#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace seventhslide::test::rundown_adds;

using seventhslide::test::DiskFacade;
using seventhslide::test::browser_of;
using seventhslide::test::centre_of;
using seventhslide::test::chip_pack;
using seventhslide::test::click;
using seventhslide::test::drag;
using seventhslide::test::insert_song;
using seventhslide::test::OperatorUi;
using seventhslide::test::need_qml_object;
using seventhslide::test::open_dialog;
using seventhslide::test::qml_object;
using seventhslide::test::point_in;
using seventhslide::test::row_of;
using seventhslide::test::scrolled_to;
using seventhslide::test::type_text;
using seventhslide::test::visible_text_under;
using seventhslide::test::visible_button_under;
using seventhslide::test::visible_named;
using seventhslide::test::works_its_menu;

namespace {

/// The words of the verse picked in song editor ``dialog``, once they have
/// loaded, with the keys.
QQuickItem* focused_words(QObject* dialog, const QObject* state)
{
    REQUIRE(QTest::qWaitFor([&] { return !state->property("verseEditorLoading").toBool(); }, 5000));
    auto* words = need_qml_object(dialog, "SongVerseEditor")->property("textEdit").value<QQuickItem*>();
    REQUIRE(words != nullptr);
    words->forceActiveFocus();
    return words;
}

/// Shows ``page`` ("lyrics", "authors", "comments", "play") of the song editor.
void show_page(QObject* state, const char* page)
{
    REQUIRE(state->setProperty("tab", QString::fromLatin1(page)));
    QTest::qWait(20);
}

/// Shows the Details page, the cursor in the field a topic is typed in.
void focus_topics(QObject* dialog, QObject* state)
{
    show_page(state, "authors");
    REQUIRE(QMetaObject::invokeMethod(need_qml_object(dialog, "TagField"), "focusInput"));
}

/// Saves the song in the editor, which closes, and reads it back.
seventhslide::model::Song saved_song(DiskFacade& facade, QObject* dialog, const QObject* state,
                                     std::int64_t id)
{
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    INFO("error: " << state->property("errorText").toString().toStdString());
    CHECK_FALSE(dialog->property("open").toBool());
    const auto saved = facade.song_repo()->get(id);
    REQUIRE(saved);
    return *saved;
}

/// The code of the chip picked in the play order, or nothing. ``state`` is the
/// editor's.
QString picked_chip(const QObject& state)
{
    const QStringList order = state.property("orderChips").toStringList();
    const int at = state.property("selectedOrderIndex").toInt();
    return at >= 0 && at < order.size() ? order.at(at) : QString();
}

/// The repeater that makes the chips of song editor ``dialog``'s play order.
QQuickItem* chip_repeater(QObject* dialog)
{
    auto* chips = need_qml_object(dialog, "SongTitleOrder")->property("chips").value<QQuickItem*>();
    REQUIRE(chips != nullptr);
    QQuickItem* repeater = nullptr;
    for (QQuickItem* child : chips->childItems()) {
        if (child->inherits("QQuickRepeater")) {
            repeater = child;
        }
    }
    REQUIRE(repeater != nullptr);
    return repeater;
}

/// Shows the Details page's list ``name`` ("Authors", "Songbooks"), by a
/// click on its name over the well.
void show_list(const OperatorUi& ui, const char* name)
{
    QQuickItem* option = visible_text_under(ui.window()->contentItem(), QLatin1String(name));
    REQUIRE(option != nullptr);
    QTest::mouseClick(ui.window(), Qt::LeftButton, {}, centre_of(option));
    seventhslide::test::laid_out(ui.window());
}

/// The rows of the open menu that can be picked, in order.
QList<QQuickItem*> menu_rows(const OperatorUi& ui)
{
    return seventhslide::test::visible_qml_items_of(ui.window()->contentItem(), "MenuItemRow");
}

/// The row labelled ``label`` in the open menu; null when it has none.
QQuickItem* menu_row(const OperatorUi& ui, const QString& label)
{
    for (QQuickItem* row : menu_rows(ui)) {
        if (row->property("label").toString() == label) {
            return row;
        }
    }
    return nullptr;
}

/// Opens the menu of the field on show named ``field``.
void open_menu(const OperatorUi& ui, const char* field)
{
    QQuickItem* item = nullptr;
    REQUIRE(QTest::qWaitFor([&] {
        return (item = visible_named(ui.window()->contentItem(), QLatin1String(field))) != nullptr;
    }));
    QTest::mouseClick(ui.window(), Qt::LeftButton, {}, centre_of(seventhslide::test::scrolled_to(item)));
    REQUIRE(QTest::qWaitFor([&] { return !menu_rows(ui).isEmpty(); }));
}

/// Picks ``label`` from the menu of ``field``, which closes.
void pick_from(const OperatorUi& ui, const char* field, const QString& label)
{
    open_menu(ui, field);
    QQuickItem* row = menu_row(ui, label);
    INFO("picking " << label.toStdString());
    REQUIRE(row != nullptr);
    QTest::mouseClick(ui.window(), Qt::LeftButton, {}, centre_of(row));
    REQUIRE(QTest::qWaitFor([&] { return menu_rows(ui).isEmpty(); }));
}

/// Closes the open menu, picking nothing.
void close_menu(const OperatorUi& ui)
{
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    REQUIRE(QTest::qWaitFor([&] { return menu_rows(ui).isEmpty(); }));
}

}  // namespace

// The song editor's state is its view-model: edits made there, through the
// raw and guided views, are what Save writes.
TEST_CASE("The song editor saves edits made in both lyric views", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Amazing Grace", "[V1]\nAmazing grace\nHow sweet the sound");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QTest::qWait(20);

    REQUIRE(state->setProperty("titleText", QStringLiteral("Amazing Grace (2)")));
    REQUIRE(QMetaObject::invokeMethod(state, "setLyricsMode", Q_ARG(QVariant, QStringLiteral("raw"))));
    REQUIRE(state->setProperty("rawLyrics", QStringLiteral(
        "---[Verse:1]---\nAmazing grace\nHow sweet the sound\n"
        "---[Chorus:1]---\nMy chains are gone")));
    REQUIRE(state->setProperty("rawOrder", QStringLiteral("v1 c1 v1")));
    REQUIRE(QMetaObject::invokeMethod(state, "setLyricsMode", Q_ARG(QVariant, QStringLiteral("guided"))));
    QTest::qWait(20);
    REQUIRE(state->property("verses").toList().size() == 2);
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    INFO("error: " << state->property("errorText").toString().toStdString());

    const auto saved = facade.library()->getSong(id);
    CHECK(saved.value(QStringLiteral("title")).toString() == QStringLiteral("Amazing Grace (2)"));
    CHECK(saved.value(QStringLiteral("lyrics")).toString().contains(QStringLiteral("My chains are gone")));
    CHECK(saved.value(QStringLiteral("verseOrder")).toString().toLower()
          == QStringLiteral("v1 c1 v1"));
    CHECK_FALSE(dialog->property("open").toBool());
    ui.check_no_warnings();
}

// A new song starts empty, whatever the editor showed before. It is not made
// until it has a title, and then it is the library's.
TEST_CASE("A new song is written and saved in the song editor", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto other = insert_song(facade, "Plain", "---[Verse:1]---\nOne", "v1");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(other);
    REQUIRE(QMetaObject::invokeMethod(dialog, "close"));
    REQUIRE(QMetaObject::invokeMethod(dialog, "openNewLibrary"));
    CHECK(state->property("titleText").toString().isEmpty());
    CHECK(state->property("verses").toList().isEmpty());
    CHECK(state->property("orderChips").toStringList().isEmpty());
    CHECK_FALSE(state->property("dirty").toBool());

    REQUIRE(QMetaObject::invokeMethod(state, "addVerse"));
    focused_words(dialog, state);
    type_text(ui.window(), QStringLiteral("new words"));
    REQUIRE(QMetaObject::invokeMethod(state, "addToVerseOrder", Q_ARG(QVariant, 0), Q_ARG(QVariant, -1)));
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    CHECK(state->property("errorText").toString() == QStringLiteral("Type a title."));
    CHECK(dialog->property("open").toBool());
    REQUIRE(facade.song_repo()->list_ids().size() == 1);

    REQUIRE(state->setProperty("titleText", QStringLiteral("Written Here")));
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    INFO("error: " << state->property("errorText").toString().toStdString());
    CHECK_FALSE(dialog->property("open").toBool());
    const auto songs = facade.song_repo()->list_searchable();
    REQUIRE(songs.size() == 2);
    const auto& saved = songs.front().id == other ? songs.back() : songs.front();
    CHECK(saved.title == "Written Here");
    CHECK(saved.lyrics.find("---[Verse:1]---\nnew words") != std::string::npos);
    CHECK(QString::fromStdString(saved.verse_order).toLower() == QStringLiteral("v1"));
    ui.check_no_warnings();
}

// One rule for every editor's error: it shows in the footer until an edit
// goes through.
TEST_CASE("The song editor's error stays until an edit goes through", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song;
    song.title = "Ninety-nine";
    for (int n = 1; n <= 99; ++n) {
        song.lyrics += "---[Verse:" + std::to_string(n) + "]---\nLine " + std::to_string(n) + "\n";
    }
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QObject* shell = need_qml_object(dialog, "WindowShell");
    QTest::qWait(20);
    // The error weighs the edit once it is done.
    const auto error = [&] {
        QCoreApplication::processEvents();
        return state->property("errorText").toString();
    };

    REQUIRE(QMetaObject::invokeMethod(state, "addVerse"));
    const QString taken = QStringLiteral("Every Verse number up to 99 is taken.");
    REQUIRE(error() == taken);
    CHECK(shell->property("errorText").toString() == taken);

    // Refused again, another verse picked or another page shown: nothing
    // Save writes changed, and it stays.
    REQUIRE(QMetaObject::invokeMethod(state, "duplicateSelectedVerse"));
    REQUIRE(QMetaObject::invokeMethod(state, "selectVerse", Q_ARG(QVariant, 4)));
    CHECK(error() == taken);
    show_page(state, "authors");
    CHECK(error() == taken);

    // A topic added is an edit: it goes.
    REQUIRE(QMetaObject::invokeMethod(state, "addTopic", Q_ARG(QVariant, QStringLiteral("Grace"))));
    CHECK(error().isEmpty());
    CHECK(shell->property("errorText").toString().isEmpty());

    // So is an author named, which the author list holds.
    REQUIRE(QMetaObject::invokeMethod(state, "addVerse"));
    REQUIRE(error() == taken);
    REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
    CHECK(error() == taken);
    REQUIRE(QMetaObject::invokeMethod(state, "finishAuthorName", Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, QStringLiteral("Ada"))));
    CHECK(error().isEmpty());

    ui.check_no_warnings();
}

// The verse editor scrolls by its words, not by the pane it fills: a short
// verse shows no scrollbar, a long one does, and going back to the short one
// lets it go. (Scrolled by the editor's full height, the bar stayed for good.)
TEST_CASE("The song editor's verse pane shows its scrollbar only for a long verse",
          "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{.title = "Long and Short",
                                   .lyrics = "---[Verse:1]---\nA short verse\n---[Verse:2]---\n"};
    for (int line = 1; line <= 60; ++line) {
        song.lyrics += "Line " + std::to_string(line) + "\n";
    }
    song.verse_order = "v1 v2";
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QObject* pane = need_qml_object(dialog, "SongVerseEditor");
    QObject* bar = need_qml_object(pane, "AppScrollBar");
    QTest::qWait(50);

    const auto select = [&](int verse) {
        REQUIRE(QMetaObject::invokeMethod(state, "selectVerse", Q_ARG(QVariant, verse)));
        QTest::qWait(50);
    };
    // The bar follows the verse's height a moment after it changes, which on
    // a busy computer can be well after a short wait.
    const auto shown = [&] { return bar->property("barShown").toBool(); };
    select(0);
    CHECK_FALSE(shown());
    select(1);
    CHECK(QTest::qWaitFor(shown, 5000));
    select(0);
    CHECK(QTest::qWaitFor([&] { return !shown(); }, 5000));
    ui.check_no_warnings();
}

// Verse labels follow the song editor's rules (SongText): a new verse takes the
// next free number, a number already in use swaps the two verses, and a type
// change onto a used label moves to the next free number. The play order
// follows each move.
TEST_CASE("The song editor renumbers and retypes verses", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Numbers",
                                "---[Verse:1]---\nOne\n---[Verse:2]---\nTwo\n---[Chorus:1]---\nChorus", "v1 v2 c1");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QTest::qWait(20);
    const auto labels = [&] {
        QStringList out;
        for (const auto& v : state->property("verses").toList()) {
            out.push_back(v.toMap().value(QStringLiteral("label")).toString());
        }
        return out;
    };
    const auto order = [&] { return state->property("orderChips").toStringList().join(u' '); };
    const auto call = [&](const char* fn, const QVariant& arg) {
        return QMetaObject::invokeMethod(state, fn, Q_ARG(QVariant, arg));
    };
    REQUIRE(labels() == QStringList{QStringLiteral("Verse:1"), QStringLiteral("Verse:2"),
                                    QStringLiteral("Chorus:1")});

    REQUIRE(QMetaObject::invokeMethod(state, "addVerse"));
    CHECK(labels().last() == QStringLiteral("Verse:3"));

    REQUIRE(call("selectVerse", 0));
    REQUIRE(call("setSelectedVerseNumber", 2));
    CHECK(labels().mid(0, 2) == QStringList{QStringLiteral("Verse:2"), QStringLiteral("Verse:1")});
    CHECK(order() == QStringLiteral("V2 V1 C1"));

    REQUIRE(call("selectVerse", 2));
    REQUIRE(call("setSelectedVerseType", 0));
    CHECK(labels().at(2) == QStringLiteral("Verse:4"));
    CHECK(order() == QStringLiteral("V2 V1 V4"));
    CHECK(state->property("selectedTypeIndex").toInt() == 0);
    CHECK(state->property("selectedVerseNumber").toInt() == 4);

    // The verse picker's number field says which numbers the type has.
    QVariant used;
    REQUIRE(QMetaObject::invokeMethod(state, "verseNumbersInUse", Q_RETURN_ARG(QVariant, used),
                                      Q_ARG(QVariant, QStringLiteral("Verse"))));
    CHECK(used.toList() == QVariantList{1, 2, 3});

    // A duplicate follows its verse, as the next free number of its type.
    REQUIRE(call("selectVerse", 0));
    REQUIRE(QMetaObject::invokeMethod(state, "duplicateSelectedVerse"));
    CHECK(labels().mid(0, 2) == QStringList{QStringLiteral("Verse:2"), QStringLiteral("Verse:5")});
    CHECK(state->property("selectedVerse").toInt() == 1);
    const auto verses = state->property("verses").toList();
    CHECK(verses.at(1).toMap().value(QStringLiteral("content"))
          == verses.at(0).toMap().value(QStringLiteral("content")));
    ui.check_no_warnings();
}

// The verse editor shows the words of the verse at the picked place, also
// when another verse comes to that place: a verse dragged there without being
// clicked first, or the verse after the picked one when it is removed. What
// is typed next goes into that verse, and every other verse keeps its words.
TEST_CASE("A verse moved or removed in the song editor shows its own words to type into",
          "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Three Verses",
                                "---[Verse:1]---\nAmazing grace\n---[Verse:2]---\nHow sweet the sound\n"
                                "---[Verse:3]---\nThat saved a wretch", "v1 v2 v3");

    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("SongEditDialog");
    const auto open = [&] {
        REQUIRE(QMetaObject::invokeMethod(dialog, "openLibrary",
                                          Q_ARG(QVariant, QVariant::fromValue<qint64>(id))));
    };
    open();
    QObject* state = need_qml_object(dialog, "SongEditState");
    QObject* editor = need_qml_object(dialog, "SongVerseEditor");
    auto* text = editor->property("textEdit").value<QObject*>();
    REQUIRE(text != nullptr);
    auto* document = text->property("textDocument").value<QQuickTextDocument*>();
    REQUIRE(document != nullptr);

    const auto call = [&](const char* fn, const QVariant& arg) {
        REQUIRE(QMetaObject::invokeMethod(state, fn, Q_ARG(QVariant, arg)));
    };
    // What the verse editor shows, once it has loaded: its own document's
    // text, without the holders that keep a chord with no word.
    const auto shows = [&](const QString& words) {
        return QTest::qWaitFor([&] {
            QString shown = document->textDocument()->toPlainText();
            shown.remove(QChar(0x200B));
            return !state->property("verseEditorLoading").toBool() && shown == words;
        }, 5000);
    };
    const auto type_at_end = [&](const QString& typed) {
        REQUIRE(QMetaObject::invokeMethod(text, "insert",
                                          Q_ARG(int, text->property("length").toInt()),
                                          Q_ARG(QString, typed)));
    };
    const auto saved_lyrics = [&] {
        return facade.library()->getSong(id).value(QStringLiteral("lyrics")).toString();
    };

    // Verse 2 picked; verse 1 dragged, not clicked, into the place after
    // verse 2, which is verse 2's place, so the picked place stays the same.
    call("selectVerse", 1);
    REQUIRE(shows(QStringLiteral("How sweet the sound")));
    call("beginVerseOrderDrag", 0);
    REQUIRE(state->setProperty("verseDropInsert", 2));
    REQUIRE(QMetaObject::invokeMethod(state, "finishVerseOrderDrag"));
    REQUIRE(state->property("selectedVerse").toInt() == 1);
    CHECK(shows(QStringLiteral("Amazing grace")));
    CHECK(picked_chip(*state) == QStringLiteral("V1"));
    type_at_end(QStringLiteral("!"));
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    CHECK_FALSE(dialog->property("open").toBool());
    CHECK(saved_lyrics().contains(QStringLiteral("---[Verse:1]---\nAmazing grace!\n")));
    CHECK(saved_lyrics().contains(QStringLiteral("---[Verse:2]---\nHow sweet the sound\n")));
    CHECK_FALSE(saved_lyrics().contains(QStringLiteral("How sweet the sound!")));

    // Verse 2, now first, removed while picked: verse 1 comes to its place.
    open();
    call("selectVerse", 0);
    REQUIRE(shows(QStringLiteral("How sweet the sound")));
    REQUIRE(QMetaObject::invokeMethod(state, "removeSelectedVerse"));
    REQUIRE(state->property("selectedVerse").toInt() == 0);
    CHECK(shows(QStringLiteral("Amazing grace!")));
    type_at_end(QStringLiteral("!"));
    // The order no longer plays the removed verse, so the song can be saved.
    REQUIRE(state->setProperty("orderChips", QVariantList{"V1", "V3"}));
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    INFO("error: " << state->property("errorText").toString().toStdString());
    CHECK_FALSE(dialog->property("open").toBool());
    CHECK(saved_lyrics().contains(QStringLiteral("---[Verse:1]---\nAmazing grace!!\n")));
    CHECK_FALSE(saved_lyrics().contains(QStringLiteral("How sweet the sound")));
    CHECK(saved_lyrics().contains(QStringLiteral("---[Verse:3]---\nThat saved a wretch")));
    ui.check_no_warnings();
}

// A verse removed gives its place to the one after it, the last one to the one
// before; with none left there is nothing to type into.
TEST_CASE("Removing the song editor's last verse picks the one before it", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Two Verses", "---[Verse:1]---\nOne\n---[Verse:2]---\nTwo", "v1 v2");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    const auto draft = [state] { return state->property("draftContent").toString(); };
    REQUIRE(QMetaObject::invokeMethod(state, "selectVerse", Q_ARG(QVariant, 1)));
    REQUIRE(draft() == QStringLiteral("Two"));

    REQUIRE(QMetaObject::invokeMethod(state, "removeSelectedVerse"));
    CHECK(state->property("selectedVerse").toInt() == 0);
    CHECK(draft() == QStringLiteral("One"));
    CHECK(picked_chip(*state) == QStringLiteral("V1"));

    REQUIRE(QMetaObject::invokeMethod(state, "removeSelectedVerse"));
    CHECK(state->property("verses").toList().isEmpty());
    CHECK(state->property("selectedVerse").toInt() == -1);
    CHECK(draft().isEmpty());
    CHECK(state->property("selectedOrderIndex").toInt() == -1);
    // With none picked it does nothing.
    REQUIRE(QMetaObject::invokeMethod(state, "removeSelectedVerse"));
    CHECK(state->property("selectedVerse").toInt() == -1);
    ui.check_no_warnings();
}

// Picking the verse picked already, by its row or its chip, leaves what is being
// typed in it.
TEST_CASE("Words typed in the song editor stay when their verse is picked again", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Again", "---[Verse:1]---\nOne\n---[Verse:2]---\nTwo", "v1 v2");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    focused_words(dialog, state);
    const char* pick = "selectVerse";
    SECTION("by its row") {}
    SECTION("by its chip") { pick = "selectOrderChip"; }
    type_text(ui.window(), QStringLiteral("ab"));
    REQUIRE(QMetaObject::invokeMethod(state, pick, Q_ARG(QVariant, 0)));
    CHECK(state->property("draftContent").toString() == QStringLiteral("abOne"));
    focused_words(dialog, state);
    type_text(ui.window(), QStringLiteral("c"));
    CHECK(state->property("draftContent").toString() == QStringLiteral("abcOne"));
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    CHECK(facade.library()->getSong(id).value(QStringLiteral("lyrics")).toString()
          == QStringLiteral("---[Verse:1]---\nabcOne\n\n---[Verse:2]---\nTwo\n"));
    ui.check_no_warnings();
}

// Only typing changes a verse: not its scroll bar coming and going, nor the
// window made narrower. A chord with a space beside it would come back moved.
TEST_CASE("Looking through a song in the song editor changes none of its words", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    std::string lyrics = "---[Verse:1]---\nHow[E2] deep\n\n---[Verse:2]---\n";
    for (int line = 1; line <= 60; ++line) {
        lyrics += "[G] Line " + std::to_string(line) + "\n";
    }
    const auto id = insert_song(facade, "Looked At", lyrics, "v1 v2");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QQuickItem* words = focused_words(dialog, state);
    QObject* bar = need_qml_object(need_qml_object(dialog, "SongVerseEditor"), "AppScrollBar");
    for (const int verse : {1, 0, 1}) {
        REQUIRE(QMetaObject::invokeMethod(state, "selectVerse", Q_ARG(QVariant, verse)));
        CHECK(QTest::qWaitFor([&] { return bar->property("barShown").toBool() == (verse == 1); }, 5000));
        CHECK_FALSE(state->property("dirty").toBool());
    }
    // Loaded, its scroll bar in place, before the window alone changes the width.
    REQUIRE(QTest::qWaitFor([&] {
        return !state->property("verseEditorLoading").toBool() && bar->property("reservedWidth").toInt() > 0;
    }, 5000));
    const qreal width = words->width();
    ui.window()->resize(760, ui.window()->height());
    REQUIRE(QTest::qWaitFor([&] { return words->width() < width; }, 5000));
    QCoreApplication::processEvents();
    CHECK_FALSE(state->property("dirty").toBool());
    ui.check_no_warnings();
}

// However quickly verses are typed into and picked, each keeps its own words
// and what was typed in it.
TEST_CASE("Words typed quickly in the song editor stay in their verse", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Quick",
                                "---[Verse:1]---\nOne\n---[Verse:2]---\nTwo\n---[Verse:3]---\nThree",
                                "v1 v2 v3");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QQuickItem* words = focused_words(dialog, state);
    const auto pick = [&](int verse) {
        REQUIRE(QMetaObject::invokeMethod(state, "selectVerse", Q_ARG(QVariant, verse)));
    };
    // Typed as soon as the verse's own words show, with no wait for more.
    const auto type_in = [&](const QString& own, const QString& typed) {
        auto* document = words->property("textDocument").value<QQuickTextDocument*>()->textDocument();
        for (int turn = 0; turn < 50 && document->toPlainText() != own; ++turn) {
            QCoreApplication::sendPostedEvents();
        }
        REQUIRE(document->toPlainText() == own);
        type_text(ui.window(), typed);
    };
    type_text(ui.window(), QStringLiteral("ab"));
    pick(1);
    type_in(QStringLiteral("Two"), QStringLiteral("cd"));
    // Three picked with no turn between: the last one loads.
    pick(2);
    pick(0);
    pick(2);
    type_in(QStringLiteral("Three"), QStringLiteral("e"));
    pick(0);
    type_in(QStringLiteral("abOne"), QStringLiteral("f"));
    REQUIRE(QMetaObject::invokeMethod(state, "setSelectedVerseNumber", Q_ARG(QVariant, 2)));
    type_text(ui.window(), QStringLiteral("g"));
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    CHECK(facade.library()->getSong(id).value(QStringLiteral("lyrics")).toString()
          == QStringLiteral("---[Verse:2]---\nfgabOne\n\n---[Verse:1]---\ncdTwo\n\n---[Verse:3]---\neThree\n"));
    ui.check_no_warnings();
}

// Between a pick and its load the editor still shows the verse left: a key then
// is that verse's no more, and the one picked keeps its own words.
TEST_CASE("A key before a picked verse has loaded changes no other verse", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Early", "---[Verse:1]---\nOne\n---[Verse:2]---\nTwo", "v1 v2");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    focused_words(dialog, state);
    QString picked = QStringLiteral("Two");
    SECTION("another verse picked")
    {
        REQUIRE(QMetaObject::invokeMethod(state, "selectVerse", Q_ARG(QVariant, 1)));
    }
    SECTION("a new verse")
    {
        REQUIRE(QMetaObject::invokeMethod(state, "addVerse"));
        picked.clear();
    }
    type_text(ui.window(), QStringLiteral("x"));
    CHECK(state->property("draftContent").toString() == picked);
    focused_words(dialog, state);
    type_text(ui.window(), QStringLiteral("y"));
    CHECK(state->property("draftContent").toString() == QStringLiteral("y") + picked);
    CHECK(state->property("verses").toList().at(0).toMap().value(QStringLiteral("content")).toString()
          == QStringLiteral("One"));
    ui.check_no_warnings();
}

// A slide break is one thing to the keys: Backspace just after it, and
// Backspace or Delete on it, take it out whole, and a letter typed on it goes
// after it.
TEST_CASE("The song editor's keys beside a slide break", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Breaks", "---[Verse:1]---\nOne\n[---][---]\nTwo", "v1");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QQuickItem* words = focused_words(dialog, state);
    const int two = words->property("length").toInt() - 3;
    const QString broken = QStringLiteral("One\n[---][---]\nTwo");
    REQUIRE(state->property("draftContent").toString() == broken);
    int at = two;
    QString left = QStringLiteral("One\nTwo");
    int key = Qt::Key_Backspace;

    SECTION("Backspace just after it") {}
    SECTION("Backspace on it") { at = two - 2; }
    SECTION("Delete on it")
    {
        at = two - 2;
        key = Qt::Key_Delete;
    }
    SECTION("a letter on it")
    {
        at = two - 2;
        key = Qt::Key_X;
        left = QStringLiteral("One\n[---][---]\nxTwo");
    }
    SECTION("Backspace elsewhere")
    {
        at = two + 1;
        left = QStringLiteral("One\n[---][---]\nwo");
    }
    SECTION("Delete elsewhere")
    {
        at = 0;
        key = Qt::Key_Delete;
        left = QStringLiteral("ne\n[---][---]\nTwo");
    }
    REQUIRE(words->setProperty("cursorPosition", at));
    QTest::keyClick(ui.window(), static_cast<Qt::Key>(key));
    CHECK(state->property("draftContent").toString() == left);
    ui.check_no_warnings();
}

// A chip can play more than once: the theme change picked is the one at the
// place it was picked, and its Previous is what played before that place.
TEST_CASE("The song editor's Previous follows the place a theme change is picked",
          "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto song_pick = [](nlohmann::json pick) {
        return nlohmann::json{{"out-x", {{"song", std::move(pick)}}}};
    };
    const std::string play_order = "TH1 v1 TH2 v2 TH1 c1";
    seventhslide::model::Song song{
        .title = "Changes",
        .lyrics = "---[Verse:1]---\nOne\n---[Verse:2]---\nTwo\n---[Chorus:1]---\nChorus",
        .verse_order = play_order,
        .theme_map = chip_pack(
            play_order, {{"TH1", {{"theme", "t-a"}, {"bg", "b-a"}}}, {"TH2", {{"theme", "t-b"}}}}, "out-x")};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QTest::qWait(20);
    const auto pick = [&](int index) {
        REQUIRE(QMetaObject::invokeMethod(state, "selectOrderChip", Q_ARG(QVariant, index)));
    };
    const auto previous = [&] {
        return seventhslide::app::to_json(state->property("previousThemeMap"));
    };

    pick(4);
    CHECK(state->property("selectedThemeCode").toString() == QStringLiteral("TH1"));
    CHECK(state->property("selectedThemePlace").toInt() == 4);
    CHECK(previous() == song_pick({{"theme", "t-b"}, {"bg", "b-a"}}));

    // Picking a verse moves the order's selection, not the theme change's.
    pick(5);
    CHECK(state->property("selectedThemePlace").toInt() == 4);

    pick(0);
    CHECK(state->property("selectedThemePlace").toInt() == 0);
    CHECK(previous() == nlohmann::json::object());

    pick(2);
    CHECK(previous() == song_pick({{"theme", "t-a"}, {"bg", "b-a"}}));
    ui.check_no_warnings();
}

// A theme change picked in the order turns the Lyrics page's well to the
// theme changes, however many: each card named for its place in the order,
// the picked one scrolled to, and a verse picked turns the well back.
TEST_CASE("The song editor's well shows a song's theme changes, ten and more",
          "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    constexpr int k_changes = 12;
    seventhslide::model::Song song{.title = "Many Changes", .lyrics = "---[Verse:1]---\nOne"};
    for (int n = 1; n <= k_changes; ++n)
        song.verse_order += "TH" + std::to_string(n) + " v1 ";
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    auto* cards = dialog->findChild<QQuickItem*>(QStringLiteral("themeChangeCards"));
    REQUIRE(cards != nullptr);
    QTest::qWait(20);
    CHECK_FALSE(state->property("showingThemes").toBool());
    CHECK_FALSE(cards->isVisible());

    const auto pick = [&](int index) {
        REQUIRE(QMetaObject::invokeMethod(state, "selectOrderChip", Q_ARG(QVariant, index)));
    };
    // The tenth change, the 19th chip.
    pick(18);
    CHECK(state->property("tab").toString() == QStringLiteral("lyrics"));
    CHECK(state->property("showingThemes").toBool());
    CHECK(state->property("selectedThemeCode").toString() == QStringLiteral("TH10"));
    REQUIRE(QTest::qWaitFor([&] { return cards->isVisible(); }, 1000));
    CHECK(cards->property("count").toInt() == k_changes);
    QObject* list = need_qml_object(dialog, "SongThemeChangeList");
    CHECK(list->property("selectedIndex").toInt() == 9);
    CHECK(list->property("looks").toList().size() == k_changes);

    // Rows below the first screenful: the view scrolls to the picked card,
    // and it is named for its place.
    REQUIRE(QTest::qWaitFor([&] { return cards->property("contentY").toReal() > 0; }, 1000));
    QQuickItem* tenth = seventhslide::test::visible_text_under(cards, QStringLiteral("Theme change 10"));
    REQUIRE(tenth != nullptr);
    const QPointF at = tenth->mapToItem(cards, QPointF(0, 0));
    CHECK(at.y() >= 0);
    CHECK(at.y() + tenth->height() <= cards->height());

    // A verse picked turns the well back to the verses.
    pick(19);
    CHECK_FALSE(state->property("showingThemes").toBool());
    REQUIRE(QTest::qWaitFor([&] { return !cards->isVisible(); }, 1000));
    ui.check_no_warnings();
}

// While the well shows the theme changes, the order's pick stays on the
// picked change as chips come and go, so the strip and the well agree; a
// change that still plays elsewhere keeps its picks, and with none left, or
// a title added, the well shows the verses again.
TEST_CASE("The song editor's order and well agree on the picked theme change",
          "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Picks", "---[Verse:1]---\nOne\n---[Chorus:1]---\nChorus", "");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    const QVariantMap picks{{QStringLiteral("o1"), QVariantMap{}}};
    REQUIRE(state->setProperty("chipMaps", QVariantMap{{QStringLiteral("TH1"), picks},
                                                       {QStringLiteral("TH2"), picks}}));
    REQUIRE(state->setProperty("orderChips",
                               QVariantList{"TH1", "V1", "TH2", "C1", "TH1", "V1"}));

    auto* play_order = state->property("playOrder").value<QObject*>();
    REQUIRE(play_order != nullptr);
    const auto pick = [&](int index) {
        REQUIRE(QMetaObject::invokeMethod(state, "selectOrderChip", Q_ARG(QVariant, index)));
    };
    const auto remove = [&](int index) {
        REQUIRE(QMetaObject::invokeMethod(play_order, "remove", Q_ARG(int, index)));
    };
    const auto chip_maps = [&] { return state->property("chipMaps").toMap(); };

    pick(2);
    REQUIRE(state->property("showingThemes").toBool());
    REQUIRE(state->property("selectedThemeCode").toString() == QStringLiteral("TH2"));

    // The picked change taken out: the first is picked, in the strip too.
    remove(2);
    CHECK(state->property("showingThemes").toBool());
    CHECK(state->property("selectedThemeCode").toString() == QStringLiteral("TH1"));
    CHECK(picked_chip(*state) == QStringLiteral("TH1"));
    CHECK(state->property("selectedOrderIndex").toInt()
          == state->property("selectedThemePlace").toInt());
    CHECK_FALSE(chip_maps().contains(QStringLiteral("TH2")));

    // A verse taken out from before it: the pick moves with the change.
    pick(3);  // TH1's second place: [TH1, V1, C1, TH1, V1]
    remove(1);
    CHECK(picked_chip(*state) == QStringLiteral("TH1"));
    CHECK(state->property("selectedOrderIndex").toInt() == 2);

    // One of a change's two places taken out: it keeps its picks.
    remove(2);  // [TH1, C1, V1]
    CHECK(chip_maps().contains(QStringLiteral("TH1")));
    CHECK(state->property("showingThemes").toBool());
    CHECK(picked_chip(*state) == QStringLiteral("TH1"));

    // A title added is picked, and the well shows the verses.
    REQUIRE(QMetaObject::invokeMethod(state, "addTitleChip"));
    CHECK_FALSE(state->property("showingThemes").toBool());
    CHECK(picked_chip(*state) == QStringLiteral("T1"));

    // The last change taken out while picked: the verses again.
    pick(0);
    REQUIRE(state->property("showingThemes").toBool());
    remove(0);
    CHECK_FALSE(state->property("showingThemes").toBool());
    CHECK_FALSE(play_order->property("themeOpen").toBool());
    ui.check_no_warnings();
}

// A verse dragged onto the play order joins it beside the chip it is dropped
// on, not only at the end, and the strip marks where while it is held there.
// What is picked in the order stays picked, a repeated theme change at its
// own place.
TEST_CASE("A verse dropped on the song editor's order lands where it is dropped",
          "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const std::string play_order = "v1 TH1 c1 TH1";
    seventhslide::model::Song song{
        .title = "Drops",
        .lyrics = "---[Verse:1]---\nOne\n---[Verse:2]---\nTwo\n---[Chorus:1]---\nChorus",
        .verse_order = play_order,
        .theme_map = chip_pack(play_order, {{"TH1", {{"theme", "t-a"}}}}, "out-x")};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QObject* panel = need_qml_object(dialog, "SongLyricsPanel");
    QQuickItem* repeater = chip_repeater(dialog);
    QQuickItem* chips = repeater->parentItem();
    QTest::qWait(20);
    const auto order = [&] { return state->property("orderChips").toStringList().join(u' '); };
    const auto prop = [&](const char* name) { return state->property(name).toInt(); };
    // Hold verse `verse` from the list over the strip at `x` across the chips' row.
    const auto hover_verse = [&](int verse, qreal x) {
        REQUIRE(QMetaObject::invokeMethod(state, "beginVerseOrderDrag", Q_ARG(QVariant, verse)));
        REQUIRE(QMetaObject::invokeMethod(panel, "updateVerseOrderDrag",
                                          Q_ARG(QVariant, QVariant::fromValue<QObject*>(chips)),
                                          Q_ARG(QVariant, x), Q_ARG(QVariant, chips->height() / 2)));
        REQUIRE(state->property("orderDropHover").toBool());
    };
    const auto drop = [&] {
        REQUIRE(QMetaObject::invokeMethod(state, "finishVerseOrderDrag"));
        CHECK(prop("chipDropHover") == -1);
    };
    REQUIRE(order() == QStringLiteral("V1 TH1 C1 TH1"));

    // On the left half of C1: before it, and C1 is marked on that side.
    QQuickItem* chorus = row_of(repeater, 2);
    hover_verse(1, chorus->x() + 2);
    CHECK(chorus->property("dropHere").toBool());
    CHECK(state->property("chipDropBefore").toBool());
    CHECK_FALSE(row_of(repeater, 1)->property("dropHere").toBool());
    drop();
    CHECK(order() == QStringLiteral("V1 TH1 V2 C1 TH1"));

    // On the right half of the last chip: after it, at the end.
    QQuickItem* last = row_of(repeater, 4);
    hover_verse(0, last->x() + last->width() - 2);
    CHECK(last->property("dropHere").toBool());
    CHECK_FALSE(state->property("chipDropBefore").toBool());
    drop();
    CHECK(order() == QStringLiteral("V1 TH1 V2 C1 TH1 V1"));

    // A drag let go of (Escape) adds nothing and leaves no mark.
    hover_verse(1, row_of(repeater, 0)->x() + 2);
    REQUIRE(QMetaObject::invokeMethod(state, "cancelOrderDrag"));
    CHECK(order() == QStringLiteral("V1 TH1 V2 C1 TH1 V1"));
    CHECK(prop("chipDropHover") == -1);
    CHECK_FALSE(row_of(repeater, 0)->property("dropHere").toBool());

    // The second TH1 is picked; a verse added ahead of it keeps that TH1,
    // not the first, as the picked chip and the theme change being edited.
    REQUIRE(QMetaObject::invokeMethod(state, "selectOrderChip", Q_ARG(QVariant, 4)));
    REQUIRE(prop("selectedThemePlace") == 4);
    hover_verse(2, row_of(repeater, 0)->x() + 2);
    drop();
    CHECK(order() == QStringLiteral("C1 V1 TH1 V2 C1 TH1 V1"));
    CHECK(prop("selectedOrderIndex") == 5);
    CHECK(prop("selectedThemePlace") == 5);

    // Dropped on an empty order, a verse is all of it.
    REQUIRE(state->setProperty("orderChips", QVariantList{}));
    hover_verse(1, 2);
    CHECK(prop("chipDropHover") == -1);
    drop();
    CHECK(order() == QStringLiteral("V2"));
    ui.check_no_warnings();
}

// A verse picked in the list, or by one of its chips, shows every place it
// plays in the order; a verse not in the order shows none.
TEST_CASE("The song editor marks each place the picked verse plays", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Places",
                                "---[Verse:1]---\nOne\n---[Chorus:1]---\nChorus", "v1 c1 v1 T1 c1");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QQuickItem* repeater = chip_repeater(dialog);
    QTest::qWait(20);
    REQUIRE(state->property("orderChips").toStringList().join(u' ')
            == QStringLiteral("V1 C1 V1 T1 C1"));
    // Which chips show as picked, as "x" for each one that does.
    const auto marked = [&] {
        QString out;
        for (int i = 0; i < 5; ++i) {
            out += row_of(repeater, i)->property("selected").toBool() ? u'x' : u'.';
        }
        return out;
    };
    const auto call = [&](const char* fn, int arg) {
        REQUIRE(QMetaObject::invokeMethod(state, fn, Q_ARG(QVariant, arg)));
    };
    const auto pick_chip = [&](int index) {
        REQUIRE(QMetaObject::invokeMethod(state, "selectOrderChip", Q_ARG(QVariant, index)));
    };

    call("selectVerse", 0);
    CHECK(marked() == QStringLiteral("x.x.."));
    call("selectVerse", 1);
    CHECK(marked() == QStringLiteral(".x..x"));

    // Picking the second V1 chip shows both V1s; the title is one chip.
    pick_chip(2);
    CHECK(state->property("selectedVerse").toInt() == 0);
    CHECK(marked() == QStringLiteral("x.x.."));
    pick_chip(3);
    CHECK(marked() == QStringLiteral("...x."));

    // A new verse, or a copy, is not in the order yet; when the picked
    // verse is removed, the order shows the verse picked in its place.
    REQUIRE(QMetaObject::invokeMethod(state, "addVerse"));
    CHECK(state->property("selectedOrderIndex").toInt() == -1);
    CHECK(marked() == QStringLiteral("....."));
    call("selectVerse", 0);
    REQUIRE(QMetaObject::invokeMethod(state, "duplicateSelectedVerse"));
    REQUIRE(state->property("selectedVerse").toInt() == 1);
    CHECK(marked() == QStringLiteral("....."));
    REQUIRE(QMetaObject::invokeMethod(state, "removeSelectedVerse"));
    REQUIRE(state->property("selectedVerse").toInt() == 1);
    CHECK(marked() == QStringLiteral(".x..x"));
    ui.check_no_warnings();
}

// Numbering a stored order's titles is no edit, nor is looking at another
// arrangement.
TEST_CASE("The song editor numbers the title chips", "[ui][song-edit][title]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{.title = "Titles",
                                   .lyrics = "---[Verse:1]---\nOne\n---[Chorus:1]---\nChorus",
                                   .verse_order = "T1 V1 T1"};
    const auto arrangement = [](const char* id, const char* order) {
        return nlohmann::json{{"id", id}, {"name", id}, {"order", order},
                              {"chips", nlohmann::json::object()}};
    };
    song.theme_map = {{"active", "a1"},
                      {"arrangements", {arrangement("a1", "T1 V1 T1"), arrangement("a2", "T1 C1 T1")}}};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    const auto labels = [&] {
        QStringList out;
        for (const auto& code : state->property("orderChips").toStringList()) {
            QVariant label;
            REQUIRE(QMetaObject::invokeMethod(state, "chipLabel", Q_RETURN_ARG(QVariant, label),
                                              Q_ARG(QVariant, code)));
            out << label.toString();
        }
        return out.join(u' ');
    };
    const auto show = [&](const char* arrangement_id) {
        REQUIRE(QMetaObject::invokeMethod(state, "selectArrangement",
                                          Q_ARG(QVariant, QString::fromLatin1(arrangement_id))));
    };
    CHECK(labels() == QStringLiteral("Ti1 V1 Ti2"));
    show("a2");
    CHECK(labels() == QStringLiteral("Ti1 C1 Ti2"));
    show("a1");
    CHECK_FALSE(state->property("dirty").toBool());

    REQUIRE(QMetaObject::invokeMethod(state, "addTitleChip"));
    CHECK(labels() == QStringLiteral("Ti1 V1 Ti2 Ti3"));
    CHECK(state->property("dirty").toBool());
    ui.check_no_warnings();
}

// A chip dragged to another place in the order takes the pick with it, and a
// chip moved past the picked one leaves the pick on its chip. A theme change
// that plays twice stays picked at its own place.
TEST_CASE("Moving a chip in the song editor's order keeps what is picked", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const std::string play_order = "v1 TH1 c1 TH1";
    seventhslide::model::Song song{.title = "Moves",
                                   .lyrics = "---[Verse:1]---\nOne\n---[Chorus:1]---\nChorus",
                                   .verse_order = play_order,
                                   .theme_map = chip_pack(play_order, {{"TH1", {{"theme", "t-a"}}}},
                                                          "out-x")};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QTest::qWait(20);
    const auto order = [&] { return state->property("orderChips").toStringList().join(u' '); };
    const auto prop = [&](const char* name) { return state->property(name).toInt(); };
    auto* order_model = state->property("playOrder").value<QObject*>();
    REQUIRE(order_model != nullptr);
    const auto move = [&](int from, int insert_before) {
        REQUIRE(QMetaObject::invokeMethod(order_model, "move", Q_ARG(int, from),
                                          Q_ARG(int, insert_before)));
    };
    REQUIRE(QMetaObject::invokeMethod(state, "selectOrderChip", Q_ARG(QVariant, 3)));
    REQUIRE(prop("selectedThemePlace") == 3);

    // The picked chip, the second TH1, is moved to the front.
    move(3, 0);
    CHECK(order() == QStringLiteral("TH1 V1 TH1 C1"));
    CHECK(prop("selectedOrderIndex") == 0);
    CHECK(prop("selectedThemePlace") == 0);

    // The other TH1 is moved in front of it, so the picked one is second.
    move(2, 0);
    CHECK(order() == QStringLiteral("TH1 TH1 V1 C1"));
    CHECK(prop("selectedOrderIndex") == 1);
    CHECK(prop("selectedThemePlace") == 1);

    // A chip moved from before the picked one to after it.
    move(0, 4);
    CHECK(order() == QStringLiteral("TH1 V1 C1 TH1"));
    CHECK(prop("selectedOrderIndex") == 0);
    CHECK(prop("selectedThemePlace") == 0);
    ui.check_no_warnings();
}

TEST_CASE("The song editor's chord field and menus take Escape first", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Chords", "---[Verse:1]---\nAmazing grace", "");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QTest::qWait(30);
    QObject* editor = need_qml_object(dialog, "SongVerseEditor");
    auto* text = editor->property("textEdit").value<QObject*>();
    REQUIRE(text != nullptr);

    // The chord field is always there, beside the words: Enter sets the
    // chord of the word the cursor is in and gives the words the keys back;
    // Escape in it puts its chord back before it leaves the editor.
    QObject* tools = need_qml_object(dialog, "SongVerseTools");
    auto* chord = tools->property("chordInput").value<QObject*>();
    REQUIRE(chord != nullptr);
    CHECK_FALSE(text->property("readOnly").toBool());
    REQUIRE(text->setProperty("cursorPosition", 2));
    REQUIRE(QMetaObject::invokeMethod(chord, "focusInput"));
    REQUIRE(chord->setProperty("text", QStringLiteral("G")));
    QTest::keyClick(ui.window(), Qt::Key_Return);
    QTest::qWait(30);
    CHECK(text->property("activeFocus").toBool());
    CHECK(chord->property("text").toString() == QStringLiteral("G"));
    REQUIRE(QMetaObject::invokeMethod(chord, "focusInput"));
    REQUIRE(chord->setProperty("text", QStringLiteral("Am")));
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    QTest::qWait(30);
    CHECK(chord->property("text").toString() == QStringLiteral("G"));
    CHECK(text->property("activeFocus").toBool());
    CHECK(dialog->property("open").toBool());

    // An open menu takes Escape too.
    QObject* menu = need_qml_object(dialog, "AppMenu");
    REQUIRE(QMetaObject::invokeMethod(menu, "openAt"));
    QTest::qWait(30);
    REQUIRE(menu->property("visible").toBool());
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    QTest::qWait(30);
    CHECK_FALSE(menu->property("visible").toBool());
    CHECK(dialog->property("open").toBool());
    ui.check_no_warnings();
}

TEST_CASE("The song editor's verse picker is worked by the mouse and from the keyboard", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Verses", "---[Verse:1]---\nAmazing grace", "");

    OperatorUi ui(facade);
    const auto editor = ui.open_song(id);
    QTest::qWait(30);
    auto* picker = qobject_cast<QQuickItem*>(need_qml_object(editor.dialog, "SongVersePicker"));
    REQUIRE(picker != nullptr);
    REQUIRE(picker->isEnabled());
    works_its_menu(ui.window(), picker, [&] { return picker->property("open").toBool(); });
    CHECK(editor.dialog->property("open").toBool());
    ui.check_no_warnings();
}

// The default arrangement is stored as SongText.defaultArrangementName in every
// language; a song with only that arrangement and no theme chips stores no
// theme map, and renaming it to the name it shows changes nothing.
TEST_CASE("The song editor keeps the default arrangement's stored name", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Plain", "---[Verse:1]---\nOne");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QTest::qWait(20);
    const auto arrangement = [&] { return state->property("arrangements").toList().front().toMap(); };
    CHECK(arrangement().value(QStringLiteral("name")).toString()
          == QString::fromUtf8(seventhslide::theme::k_default_arrangement_name));

    // The prompt starts from the name shown; taken as it is, nothing changes.
    QSignalSpy asked(state, SIGNAL(arrangementNameAsked(QString,QString)));
    REQUIRE(QMetaObject::invokeMethod(state, "beginRenameArrangement"));
    REQUIRE(asked.size() == 1);
    REQUIRE(QMetaObject::invokeMethod(state, "submitArrangementName",
                                      Q_ARG(QString, asked.front().at(0).toString()),
                                      Q_ARG(QString, asked.front().at(1).toString())));
    CHECK(arrangement().value(QStringLiteral("name")).toString()
          == QString::fromUtf8(seventhslide::theme::k_default_arrangement_name));

    CHECK(saved_song(facade, dialog, state, id).theme_map == nlohmann::json::object());
    ui.check_no_warnings();
}

// One prompt names everything, and its button says what it does: Create for
// something new in the library, Add for something put into the service,
// Rename for a rename.
TEST_CASE("Every name prompt is the one prompt, its button saying what it does", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Plain", "---[Verse:1]---\nOne");
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);

    OperatorUi ui(facade);
    // The prompt showing: its title and its button.
    const auto shown = [&]() -> std::pair<QString, QString> {
        QObject* prompt = open_dialog(ui.window(), "AppPromptDialog");
        if (prompt == nullptr) {
            return {};
        }
        const std::pair<QString, QString> out{prompt->property("title").toString(),
                                              prompt->property("acceptLabel").toString()};
        REQUIRE(QMetaObject::invokeMethod(prompt, "close"));
        return out;
    };
    using Shown = std::pair<QString, QString>;

    // A folder in the Library.
    QObject* panel = ui.find_component("LibraryPanel");
    QObject* images = browser_of(panel, "isImage");
    REQUIRE(QMetaObject::invokeMethod(images, "newFolder"));
    CHECK(shown() == Shown{QStringLiteral("New folder"), QStringLiteral("Create")});

    // A song saved as a new Freeform item: a prompt of its own type.
    REQUIRE(QMetaObject::invokeMethod(panel, "requestSaveAsFreeform", Q_ARG(int, static_cast<int>(id)),
                                      Q_ARG(QString, QStringLiteral("Plain (edit)"))));
    QObject* save_as = ui.built_component("SaveAsFreeformDialog");
    REQUIRE(save_as != nullptr);
    CHECK(save_as->property("open").toBool());
    CHECK(save_as->property("title").toString() == QStringLiteral("Save as Freeform"));
    CHECK(save_as->property("acceptLabel").toString() == QStringLiteral("Create"));
    REQUIRE(QMetaObject::invokeMethod(save_as, "close"));

    // A divider in the service: a dialog of its own, to add one or edit it.
    QObject* service = ui.find_component("ServicePanel");
    REQUIRE(QMetaObject::invokeMethod(service, "openDividerDialog"));
    QObject* divider = ui.built_component("DividerDialog");
    REQUIRE(divider != nullptr);
    const auto divider_shown = [&]() -> Shown {
        CHECK(divider->property("open").toBool());
        const Shown out{divider->property("title").toString(), divider->property("acceptLabel").toString()};
        REQUIRE(QMetaObject::invokeMethod(divider, "close"));
        return out;
    };
    CHECK(divider_shown() == Shown{QStringLiteral("Add divider"), QStringLiteral("Add")});
    REQUIRE(facade.library_show().rundown()->addDivider(QStringLiteral("Welcome"), -1, {}));
    const auto& rows = facade.library_show().session().service_items();
    REQUIRE_FALSE(rows.empty());
    REQUIRE(QMetaObject::invokeMethod(divider, "openToEdit",
                                      Q_ARG(QVariant, QVariant::fromValue<qint64>(*rows.back().item_id))));
    CHECK(divider_shown() == Shown{QStringLiteral("Edit divider"), QStringLiteral("Save")});

    // An arrangement of a song.
    const auto [dialog, state] = ui.open_song(id);
    QTest::qWait(20);
    REQUIRE(QMetaObject::invokeMethod(state, "beginNewArrangement"));
    CHECK(shown() == Shown{QStringLiteral("New arrangement"), QStringLiteral("Create")});
    REQUIRE(QMetaObject::invokeMethod(state, "beginRenameArrangement"));
    CHECK(shown() == Shown{QStringLiteral("Rename arrangement"), QStringLiteral("Rename")});
    REQUIRE(QMetaObject::invokeMethod(dialog, "close"));
    ui.check_no_warnings();
}

TEST_CASE("The divider dialog keeps what its section does at its end", "[ui][section]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    auto* rundown = facade.library_show().rundown();
    REQUIRE(rundown->addDivider(QStringLiteral("Welcome")));
    const auto id = QVariant::fromValue<qint64>(*facade.library_show().session().service_items().front().item_id);

    OperatorUi ui(facade);
    REQUIRE(ui.find_component("ServicePanel") != nullptr);
    QObject* dialog = ui.built_component("DividerDialog");
    REQUIRE(dialog != nullptr);
    QObject* choice = dialog->findChild<QObject*>(QStringLiteral("dividerEnding"));
    REQUIRE(choice != nullptr);
    for (const auto& [ending, loop, next] : {std::tuple{2, false, true}, {1, true, false}, {0, false, false}}) {
        INFO(ending);
        REQUIRE(QMetaObject::invokeMethod(dialog, "openToEdit", Q_ARG(QVariant, id)));
        REQUIRE(QMetaObject::invokeMethod(choice, "chosen", Q_ARG(int, ending)));
        REQUIRE(QMetaObject::invokeMethod(dialog, "submit"));
        const auto kept = rundown->divider(id.toLongLong());
        CHECK(kept.value(QStringLiteral("loop")).toBool() == loop);
        CHECK(kept.value(QStringLiteral("playNext")).toBool() == next);
        REQUIRE(QMetaObject::invokeMethod(dialog, "openToEdit", Q_ARG(QVariant, id)));
        CHECK(choice->property("current").toInt() == ending);
        REQUIRE(QMetaObject::invokeMethod(dialog, "close"));
    }
    ui.check_no_warnings();
}

TEST_CASE("The actions dialog keeps what is chosen, once every action is finished", "[ui][actions]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    auto& show = facade.library_show();
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    REQUIRE(show.stacks()->addStack(QStringLiteral("Audio"), QStringLiteral("audio")).isEmpty());
    REQUIRE(show.rundown()->addDivider(QStringLiteral("Welcome")));
    REQUIRE(show.rundown()->addDivider(QStringLiteral("Walk-in music")));
    const auto& rows = show.session().service_items();
    const auto welcome = QVariant::fromValue<qint64>(*rows[0].item_id);
    const auto music = QString::number(*rows[1].item_id);

    OperatorUi ui(facade);
    REQUIRE(ui.find_component("ServicePanel") != nullptr);
    QObject* dialog = ui.built_component("ActionsDialog");
    REQUIRE(dialog != nullptr);
    const auto open = [&] { REQUIRE(QMetaObject::invokeMethod(dialog, "openFor", Q_ARG(QVariant, welcome))); };
    const auto choose = [&](const char* kind, const QString& target) {
        const QVariantMap action{{QStringLiteral("kind"), QString::fromLatin1(kind)},
                                 {QStringLiteral("target"), target}};
        REQUIRE(QMetaObject::invokeMethod(dialog, "change", Q_ARG(QVariant, 0),
                                          Q_ARG(QVariant, QVariant::fromValue(action))));
    };
    open();
    CHECK(dialog->property("open").toBool());
    REQUIRE(QMetaObject::invokeMethod(dialog, "add"));
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    choose("play", {});
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    choose("play", music);
    CHECK(dialog->property("acceptEnabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(dialog, "submit"));
    CHECK(seventhslide::model::actions_of(rows[0])
          == std::vector<seventhslide::model::Action>{seventhslide::model::PlayAction{*rows[1].item_id}});

    open();
    REQUIRE(QMetaObject::invokeMethod(dialog, "removePicked"));
    REQUIRE(QMetaObject::invokeMethod(dialog, "submit"));
    CHECK(seventhslide::model::actions_of(rows[0]).empty());
    ui.check_no_warnings();
}

// Credits load from the song into their author's field, in words, toggle as a
// set in the checklist it opens (which picks the author and keeps a name being
// typed), move with their author, and save as they read.
TEST_CASE("The song editor credits its authors", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{.title = "Credits", .lyrics = "---[Verse:1]---\nOne",
                                   .verse_order = "v1",
                                   .authors = {seventhslide::model::Author("John Newton", {{"words", ""}}),
                                               seventhslide::model::Author("Anon")}};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    show_page(state, "authors");
    auto* authors = state->property("authorModel").value<seventhslide::app::AuthorListModel*>();
    REQUIRE(authors != nullptr);
    const auto types_at = [&](int row) {
        QStringList out;
        for (const auto& r : authors->credits_at(row)) {
            out.push_back(r.toMap().value(QStringLiteral("type")).toString());
        }
        return out;
    };
    QQuickItem* view = seventhslide::test::list_view_of(dialog, authors);
    REQUIRE(view != nullptr);
    const auto field_of = [&](int row) {
        QQuickItem* item = seventhslide::test::row_of(view, row);
        REQUIRE(item != nullptr);
        QQuickItem* field = visible_named(item, QStringLiteral("authorCredits"));
        REQUIRE(field != nullptr);
        return field;
    };
    const auto credits_said = [&](int row) { return field_of(row)->property("text").toString(); };
    // A click on the row's field, which opens its checklist (and picks its
    // author) or closes it.
    const auto click_field = [&](int row, bool opens) {
        QQuickItem* field = field_of(row);
        click(ui.window(), centre_of(field));
        REQUIRE(QTest::qWaitFor([&] { return field->property("open").toBool() == opens; }));
        REQUIRE(QTest::qWaitFor([&] { return state->property("selectedAuthorIndex").toInt() == row; }));
    };
    // The open checklist's row labelled ``label``.
    const auto tick = [&](const char* label) {
        QQuickItem* row = menu_row(ui, QLatin1String(label));
        INFO("credit " << label);
        REQUIRE(row != nullptr);
        click(ui.window(), centre_of(row));
    };

    CHECK(credits_said(0) == QStringLiteral("Words"));
    CHECK(credits_said(1) == QStringLiteral("No credit"));

    // The checklist stays open from one tick to the next.
    click_field(0, true);
    tick("Music");
    tick("Other");
    tick("Words");  // off
    CHECK(types_at(0) == QStringList{QStringLiteral("music"), QStringLiteral("other")});
    CHECK(credits_said(0) == QStringLiteral("Music, Other"));
    click_field(0, false);

    // Opened on another row, it picks that author.
    click_field(1, true);
    tick("Arrangement");
    CHECK(types_at(1) == QStringList{QStringLiteral("arrangement")});
    click_field(1, false);

    // A name being typed is kept as its own credits open, and as another's do.
    for (const int opened : {2, 0}) {
        REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
        REQUIRE(seventhslide::test::row_of(view, 2) != nullptr);  // made, open for its name
        type_text(ui.window(), QStringLiteral("Dee"));
        click_field(opened, true);
        REQUIRE(authors->count() == 3);
        CHECK(authors->name_at(2) == QStringLiteral("Dee"));
        click_field(opened, false);
        authors->remove(2);
    }
    authors->pick(1);

    // Up the list, credits and all: the order the song credits them in.
    REQUIRE(QMetaObject::invokeMethod(state, "moveAuthor", Q_ARG(QVariant, -1)));
    CHECK(state->property("selectedAuthorIndex").toInt() == 0);
    CHECK(authors->name_at(0) == QStringLiteral("Anon"));
    QTest::qWait(20);
    CHECK(credits_said(0) == QStringLiteral("Arrangement"));

    const auto saved = saved_song(facade, dialog, state, id);
    REQUIRE(saved.authors.size() == 2);
    CHECK(saved.authors[0].name == "Anon");
    CHECK(saved.authors[0].roles == std::vector<seventhslide::model::AuthorRole>{{"arrangement", ""}});
    CHECK(saved.authors[1].name == "John Newton");
    CHECK(saved.authors[1].roles
          == std::vector<seventhslide::model::AuthorRole>{{"music", ""}, {"other", ""}});
    ui.check_no_warnings();
}

// The well is as tall with one row as with many, and for either list: more
// than it shows scroll within it, and the row picked is scrolled to. In a
// narrow window the music goes from beside the well to under it.
TEST_CASE("The song editor's well keeps its size", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{.title = "Wells", .lyrics = "---[Verse:1]---\nOne",
                                   .verse_order = "v1",
                                   .authors = {seventhslide::model::Author("Ada")}};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    show_page(state, "authors");
    auto* authors = state->property("authorModel").value<seventhslide::app::AuthorListModel*>();
    auto* books = state->property("songbookModel").value<seventhslide::app::SongbookListModel*>();
    REQUIRE(authors != nullptr);
    REQUIRE(books != nullptr);
    QQuickItem* author_view = seventhslide::test::list_view_of(dialog, authors);
    REQUIRE(author_view != nullptr);
    CHECK(seventhslide::test::shown_view_of(dialog, books) == nullptr);
    const qreal height = author_view->height();
    CHECK(height > 0);

    for (int i = 0; i < 9; ++i) {
        authors->append(QStringLiteral("Author %1").arg(i));
    }
    for (int i = 0; i < 8; ++i) {
        books->append();
        books->setField(i, QStringLiteral("name"), QStringLiteral("Hymnal %1").arg(i));
    }
    QTest::qWait(20);
    CHECK(author_view->height() == height);
    CHECK(author_view->property("contentHeight").toReal() > height);

    // Whether row ``row`` of ``view`` is wholly within the well's view.
    const auto in_view = [](QQuickItem* view, int row) {
        QQuickItem* item = seventhslide::test::row_of(view, row);
        REQUIRE(item != nullptr);
        const qreal top = view->property("contentY").toReal();
        return item->y() >= top - 0.5
               && item->y() + item->height() <= top + view->height() + 0.5;
    };
    authors->pick(9);
    QTest::qWait(20);
    CHECK(in_view(author_view, 9));
    authors->pick(0);
    QTest::qWait(20);
    CHECK(in_view(author_view, 0));

    show_list(ui, "Songbooks");
    CHECK(seventhslide::test::shown_view_of(dialog, authors) == nullptr);
    QQuickItem* book_view = seventhslide::test::list_view_of(dialog, books);
    REQUIRE(book_view != nullptr);
    books->pick(7);
    CHECK(in_view(book_view, 7));
    CHECK(book_view->height() == height);
    CHECK(book_view->property("contentHeight").toReal() > height);

    QQuickItem* key = visible_named(ui.window()->contentItem(), QStringLiteral("keyField"));
    REQUIRE(key != nullptr);
    const auto well_foot = [&] { return book_view->mapToScene(QPointF(0, book_view->height())).y(); };
    CHECK(centre_of(key).y() < well_foot());
    ui.window()->resize(960, 720);
    CHECK(QTest::qWaitFor([&] { return centre_of(key).y() > well_foot(); }));
    ui.check_no_warnings();
}

// A song's songbooks, driven by real keys: a new one opens on its book, Tab
// goes on to the number and the tune, Return keeps the row. One added and
// left empty goes. The order is the operator's, and Save keeps it with the
// meter.
TEST_CASE("The song editor keeps a song's songbooks and meter", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{.title = "Hymnals", .lyrics = "---[Verse:1]---\nOne",
                                   .verse_order = "v1", .songbooks = {{"Hymnal", "45", "Slane"}}};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    show_page(state, "authors");
    auto* books = state->property("songbookModel").value<seventhslide::app::SongbookListModel*>();
    REQUIRE(books != nullptr);
    REQUIRE(books->count() == 1);
    QQuickItem* root = ui.window()->contentItem();
    // The authors show first, and the songbooks once picked over the well.
    CHECK(seventhslide::test::visible_text_under(root, QStringLiteral("Slane")) == nullptr);
    show_list(ui, "Songbooks");
    CHECK(seventhslide::test::visible_text_under(root, QStringLiteral("Slane")) != nullptr);
    // From the keyboard, back and forth: the tabs keep the focus.
    QQuickItem* tabs = visible_named(root, QStringLiteral("listTabs"));
    REQUIRE(tabs != nullptr);
    tabs->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(ui.window(), Qt::Key_Left);
    CHECK(seventhslide::test::visible_text_under(root, QStringLiteral("Slane")) == nullptr);
    QTest::keyClick(ui.window(), Qt::Key_Right);
    CHECK(seventhslide::test::visible_text_under(root, QStringLiteral("Slane")) != nullptr);
    CHECK(tabs->hasActiveFocus());

    REQUIRE(QMetaObject::invokeMethod(state, "addSongbook"));
    QTest::qWait(20);
    type_text(ui.window(), QStringLiteral("Psalter"));
    QTest::keyClick(ui.window(), Qt::Key_Tab);
    QTest::qWait(10);
    type_text(ui.window(), QStringLiteral("12"));
    QTest::keyClick(ui.window(), Qt::Key_Tab);
    QTest::qWait(10);
    type_text(ui.window(), QStringLiteral("Old 100th"));
    QTest::keyClick(ui.window(), Qt::Key_Return);
    QTest::qWait(10);
    REQUIRE(books->count() == 2);
    CHECK(books->songbooks().at(1).toMap()
          == QVariantMap{{QStringLiteral("name"), QStringLiteral("Psalter")},
                         {QStringLiteral("entry"), QStringLiteral("12")},
                         {QStringLiteral("tune"), QStringLiteral("Old 100th")}});

    // One added and left empty goes when its row closes.
    REQUIRE(QMetaObject::invokeMethod(state, "addSongbook"));
    QTest::keyClick(ui.window(), Qt::Key_Return);
    QTest::qWait(10);
    CHECK(books->count() == 2);

    REQUIRE(state->setProperty("meterText", QStringLiteral("8.7.8.7 D")));
    const auto saved = saved_song(facade, dialog, state, id);
    CHECK(saved.songbooks
          == std::vector<seventhslide::model::SongbookEntry>{{"Hymnal", "45", "Slane"},
                                                             {"Psalter", "12", "Old 100th"}});
    CHECK(saved.meter == "8.7.8.7 D");
    ui.check_no_warnings();
}

// The key a song is played in and its capo, each picked from a menu on its
// Details page (the capo's says the shapes on each fret), while the chords in
// the lyrics stay as written. Save keeps all three. Rewriting the chords, on
// a yes, writes them as played and makes that the key.
TEST_CASE("The song editor plays a song in another key, with a capo", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    // Its lyrics as the editor writes them, so a save with no change keeps them.
    seventhslide::model::Song song{.title = "Moved",
                                   .lyrics = "---[Verse:1]---\n[G]Amazing [C]grace how [D7]sweet\n",
                                   .verse_order = "v1", .key = "G"};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    show_page(state, "authors");
    QQuickItem* root = ui.window()->contentItem();
    const auto view = [state] { return state->property("keyView").toMap(); };
    const auto field_says = [root](const char* field) {
        return visible_named(root, QLatin1String(field))->property("text").toString();
    };
    CHECK(field_says("playIn") == QStringLiteral("G"));
    CHECK(field_says("capoField") == QStringLiteral("None"));
    // The key it is written in is picked. Not moved, there is nothing to rewrite.
    open_menu(ui, "playIn");
    REQUIRE(menu_row(ui, QStringLiteral("G")) != nullptr);
    CHECK(menu_row(ui, QStringLiteral("G"))->property("checked").toBool());
    CHECK(menu_row(ui, QStringLiteral("G"))->property("shortcut").toString() == QStringLiteral("As written"));
    CHECK(menu_row(ui, QStringLiteral("Rewrite chords…")) == nullptr);
    close_menu(ui);
    for (const char* field : {"playIn", "capoField"}) {
        INFO(field);
        works_its_menu(ui.window(), visible_named(root, QLatin1String(field)),
                       [&] { return !menu_rows(ui).isEmpty(); });
    }

    pick_from(ui, "playIn", QStringLiteral("A"));
    CHECK(state->property("transposeSteps").toInt() == 2);
    CHECK(view().value(QStringLiteral("playing")).toString() == QStringLiteral("A"));
    CHECK(field_says("playIn") == QStringLiteral("A"));
    open_menu(ui, "capoField");
    REQUIRE(menu_row(ui, QStringLiteral("2")) != nullptr);
    CHECK(menu_row(ui, QStringLiteral("2"))->property("shortcut").toString() == QStringLiteral("G shapes"));
    close_menu(ui);
    pick_from(ui, "capoField", QStringLiteral("2"));
    CHECK(state->property("capoFret").toInt() == 2);
    CHECK(field_says("capoField") == QStringLiteral("2"));

    auto saved = saved_song(facade, dialog, state, id);
    CHECK(saved.key == "G");
    CHECK(saved.transpose == 2);
    CHECK(saved.capo == 2);
    CHECK(saved.lyrics == song.lyrics);

    // Opened again: as saved. Rewrite asks first.
    REQUIRE(QMetaObject::invokeMethod(dialog, "openLibrary",
                                      Q_ARG(QVariant, QVariant::fromValue<qint64>(id))));
    show_page(state, "authors");
    CHECK(state->property("transposeSteps").toInt() == 2);
    CHECK(state->property("capoFret").toInt() == 2);
    pick_from(ui, "playIn", QStringLiteral("Rewrite chords…"));
    QObject* confirm = dialog->findChild<QObject*>(QStringLiteral("songChordRewriteConfirm"));
    REQUIRE(confirm != nullptr);
    CHECK(confirm->property("open").toBool());
    CHECK(confirm->property("title").toString() == QStringLiteral("Rewrite the chords in A?"));
    // What its Rewrite button does.
    REQUIRE(QMetaObject::invokeMethod(confirm, "submit"));
    QTest::qWait(20);
    CHECK_FALSE(confirm->property("open").toBool());
    CHECK(state->property("keyText").toString() == QStringLiteral("A"));
    CHECK(state->property("transposeSteps").toInt() == 0);
    saved = saved_song(facade, dialog, state, id);
    CHECK(saved.key == "A");
    CHECK(saved.transpose == 0);
    CHECK(saved.capo == 2);
    CHECK(saved.lyrics == "---[Verse:1]---\n[A]Amazing [D]grace how [E7]sweet\n");
    ui.check_no_warnings();
}

// Rewriting the chords takes the song as it stands: the markup in XML, or in
// Guided the verse still being typed into.
TEST_CASE("The song editor rewrites the chords from either view", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{
        .title = "Moved",
        .lyrics = "---[Verse:1]---\n[G]Amazing [C]grace\n\n---[Verse:2]---\n[D]How sweet\n",
        .verse_order = "v1 v2", .key = "G", .transpose = 2};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("SongEditDialog");
    QObject* state = need_qml_object(dialog, "SongEditState");
    const auto open = [&] {
        REQUIRE(QMetaObject::invokeMethod(dialog, "openLibrary",
                                          Q_ARG(QVariant, QVariant::fromValue<qint64>(id))));
        QTest::qWait(30);
    };

    // XML: the markup as typed, and it stays in XML.
    open();
    REQUIRE(QMetaObject::invokeMethod(state, "setLyricsMode", Q_ARG(QVariant, QStringLiteral("raw"))));
    REQUIRE(state->setProperty("rawLyrics", QStringLiteral("---[Verse:1]---\n[G]Amazing [Em]grace\n\n"
                                                           "---[Verse:2]---\n[D]How sweet\n")));
    REQUIRE(QMetaObject::invokeMethod(state, "rewriteChordsAsPlayed"));
    CHECK(state->property("lyricsMode").toString() == QStringLiteral("raw"));
    CHECK(state->property("rawLyrics").toString()
          == QStringLiteral("---[Verse:1]---\n[A]Amazing [F#m]grace\n\n---[Verse:2]---\n[E]How sweet\n"));
    CHECK(state->property("rawOrder").toString() == QStringLiteral("V1 V2"));
    CHECK(state->property("keyText").toString() == QStringLiteral("A"));
    CHECK(state->property("transposeSteps").toInt() == 0);

    // Guided: what is typed in the open verse is kept, and the verse stays open.
    open();
    QObject* editor = need_qml_object(dialog, "SongVerseEditor");
    auto* text = editor->property("textEdit").value<QObject*>();
    REQUIRE(text != nullptr);
    REQUIRE(state->property("selectedVerse").toInt() == 0);
    // The verse is loaded a turn of the event loop later, and typing before
    // then is not taken.
    REQUIRE(QTest::qWaitFor([&] { return !state->property("verseEditorLoading").toBool(); }, 5000));
    REQUIRE(QMetaObject::invokeMethod(text, "insert", Q_ARG(int, text->property("length").toInt()),
                                      Q_ARG(QString, QStringLiteral("s"))));
    REQUIRE(QTest::qWaitFor(
        [&] { return state->property("draftContent").toString().contains(QStringLiteral("graces")); }, 5000));
    REQUIRE(QMetaObject::invokeMethod(state, "rewriteChordsAsPlayed"));
    QTest::qWait(30);
    CHECK(state->property("selectedVerse").toInt() == 0);
    const auto saved = saved_song(facade, dialog, state, id);
    CHECK(saved.key == "A");
    CHECK(saved.transpose == 0);
    CHECK(saved.verse_order == "V1 V2");
    INFO("lyrics: " << saved.lyrics);
    CHECK(saved.lyrics.find("[A]Amazing [D]graces\n") != std::string::npos);
    CHECK(saved.lyrics.find("[E]How sweet") != std::string::npos);
    ui.check_no_warnings();
}

// A song moved with its Key field blank is moved from the key its chords
// suggest: rewritten, it is in the key it was played in.
TEST_CASE("The song editor rewrites the chords of a song with no key", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song;
    song.title = "No key";
    song.transpose = 2;
    song.lyrics = "---[Verse:1]---\n[D]Amazing [G]grace how [A7]sweet the [D]sound\n";
    song.verse_order = "v1";
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    REQUIRE(state->property("keyText").toString().isEmpty());
    REQUIRE(QMetaObject::invokeMethod(state, "rewriteChordsAsPlayed"));
    const auto saved = saved_song(facade, dialog, state, id);
    CHECK(saved.key == "E");
    CHECK(saved.transpose == 0);
    CHECK(saved.lyrics == "---[Verse:1]---\n[E]Amazing [A]grace how [B7]sweet the [E]sound\n");
    ui.check_no_warnings();
}

// A key moved into that has two names is in the menu under each, and saved as
// the one picked; moved back to as written, the choice goes.
TEST_CASE("The song editor names a key that has two names", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{.title = "Two names",
                                   .lyrics = "---[Verse:1]---\n[E]Amazing [A]grace\n",
                                   .verse_order = "v1", .key = "E"};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    show_page(state, "authors");

    pick_from(ui, "playIn", QStringLiteral("F♯"));
    CHECK(state->property("keyView").toMap().value(QStringLiteral("playing")).toString()
          == QStringLiteral("F♯"));
    pick_from(ui, "playIn", QStringLiteral("G♭"));
    CHECK(state->property("transposeSteps").toInt() == 2);
    CHECK(state->property("playSpelling").toString() == QStringLiteral("flats"));
    CHECK(state->property("keyView").toMap().value(QStringLiteral("playing")).toString()
          == QStringLiteral("G♭"));
    // Only the name picked is ticked.
    open_menu(ui, "playIn");
    CHECK(menu_row(ui, QStringLiteral("G♭"))->property("checked").toBool());
    CHECK_FALSE(menu_row(ui, QStringLiteral("F♯"))->property("checked").toBool());
    close_menu(ui);

    auto saved = saved_song(facade, dialog, state, id);
    CHECK(saved.transpose == 2);
    CHECK(saved.play_spelling == seventhslide::music::Spelling::Flats);

    // Back to as written: the choice goes with the move.
    REQUIRE(QMetaObject::invokeMethod(dialog, "openLibrary",
                                      Q_ARG(QVariant, QVariant::fromValue<qint64>(id))));
    show_page(state, "authors");
    CHECK(state->property("playSpelling").toString() == QStringLiteral("flats"));
    pick_from(ui, "playIn", QStringLiteral("E"));
    CHECK(state->property("transposeSteps").toInt() == 0);
    CHECK(state->property("playSpelling").toString().isEmpty());
    ui.check_no_warnings();
}

// A blank Key field shows the key the chords suggest, and takes it when the
// song is moved from it; text that names no key is kept, and moved by steps.
TEST_CASE("The song editor suggests a key from the chords", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "No key",
                                "---[Verse:1]---\n[D]Amazing [G]grace how [A7]sweet the [D]sound");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    show_page(state, "authors");
    QQuickItem* root = ui.window()->contentItem();
    QQuickItem* key = visible_named(root, QStringLiteral("keyField"));
    REQUIRE(key != nullptr);
    CHECK(key->property("placeholder").toString() == QStringLiteral("D"));
    // Shown, not filled in: looking at the page changes nothing.
    CHECK(state->property("keyText").toString().isEmpty());
    CHECK_FALSE(state->property("dirty").toBool());
    pick_from(ui, "playIn", QStringLiteral("E"));
    CHECK(state->property("keyText").toString() == QStringLiteral("D"));
    CHECK(state->property("transposeSteps").toInt() == 2);

    REQUIRE(state->setProperty("keyText", QStringLiteral("Key of D")));
    CHECK(QTest::qWaitFor([&] { return visible_text_under(root, QStringLiteral("Not a key")) != nullptr; }));
    pick_from(ui, "playIn", QStringLiteral("+3"));
    CHECK(state->property("transposeSteps").toInt() == 3);
    CHECK(state->property("keyText").toString() == QStringLiteral("Key of D"));
    pick_from(ui, "playIn", QStringLiteral("As written"));
    CHECK(state->property("transposeSteps").toInt() == 0);
    ui.check_no_warnings();
}

// A service's copy of a song has no Details page: on its Key & Capo page it is
// played in its own key, with its own capo, saved to that service only.
TEST_CASE("The song editor plays a service's song in its own key", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{.title = "Moved",
                                   .lyrics = "---[Verse:1]---\n[G]Amazing [C]grace how [D7]sweet\n",
                                   .verse_order = "v1", .key = "G", .transpose = 2};
    const auto song_id = facade.song_repo()->insert(song);
    facade.library()->refresh_songs();
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    REQUIRE(add_song(*facade.library_show().rundown(), static_cast<qint64>(song_id)));
    const auto row = facade.library_show().rundown()->items()->index(0);
    const auto item_id =
        facade.library_show().rundown()->items()->data(row, seventhslide::app::ServiceItemModel::ItemIdRole).toLongLong();

    OperatorUi ui(facade);
    QObject* dialog = ui.find_component("SongEditDialog");
    REQUIRE(QMetaObject::invokeMethod(dialog, "openItem",
                                      Q_ARG(QVariant, QVariant::fromValue<qint64>(item_id))));
    QObject* state = need_qml_object(dialog, "SongEditState");
    QTest::qWait(20);
    QQuickItem* root = ui.window()->contentItem();
    // As the library played it when it was added; the key is set on a page of
    // its own, not on Lyrics.
    CHECK(state->property("transposeSteps").toInt() == 2);
    CHECK(visible_named(root, QStringLiteral("playIn")) == nullptr);

    QQuickItem* tab = seventhslide::test::visible_text_under(root, QStringLiteral("Key & Capo"));
    REQUIRE(tab != nullptr);
    click(ui.window(), centre_of(tab));
    open_menu(ui, "playIn");
    CHECK(state->property("tab").toString() == QStringLiteral("play"));
    REQUIRE(menu_row(ui, QStringLiteral("A")) != nullptr);
    CHECK(menu_row(ui, QStringLiteral("A"))->property("checked").toBool());
    // Rewriting the chords is for the library's song.
    CHECK(menu_row(ui, QStringLiteral("Rewrite chords…")) == nullptr);
    close_menu(ui);

    pick_from(ui, "playIn", QStringLiteral("B♭"));
    CHECK(state->property("transposeSteps").toInt() == 3);
    CHECK(state->property("keyView").toMap().value(QStringLiteral("playing")).toString()
          == QStringLiteral("B♭"));
    pick_from(ui, "capoField", QStringLiteral("3"));
    CHECK(state->property("capoFret").toInt() == 3);
    CHECK(state->property("dirty").toBool());

    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    INFO("error: " << state->property("errorText").toString().toStdString());
    auto item = facade.service_repo()->get_item(static_cast<std::int64_t>(item_id));
    REQUIRE(item);
    CHECK(item->song().transpose == 3);
    CHECK(item->song().capo == 3);
    CHECK(item->song().lyrics == song.lyrics);
    const auto library = facade.song_repo()->get(song_id);
    REQUIRE(library);
    CHECK(library->transpose == 2);
    CHECK(library->capo == 0);

    // Opened again: as this service plays it.
    REQUIRE(QMetaObject::invokeMethod(dialog, "openItem",
                                      Q_ARG(QVariant, QVariant::fromValue<qint64>(item_id))));
    CHECK(state->property("transposeSteps").toInt() == 3);
    CHECK(state->property("capoFret").toInt() == 3);

    // Back to the chords as they are written.
    CHECK(state->property("tab").toString() == QStringLiteral("lyrics"));
    REQUIRE(state->setProperty("tab", QStringLiteral("play")));
    pick_from(ui, "playIn", QStringLiteral("G"));
    CHECK(state->property("transposeSteps").toInt() == 0);
    CHECK(state->property("capoFret").toInt() == 3);

    // A song whose key the library does not say.
    const auto written = [root] {
        return visible_named(root, QStringLiteral("writtenKey"))->property("text").toString();
    };
    CHECK(written() == QStringLiteral("G"));
    REQUIRE(state->setProperty("keyText", QString()));
    CHECK(written() == QStringLiteral("No key"));
    ui.check_no_warnings();
}

// What is typed in a cell is kept when a well's button is pressed, before the
// button acts; a cell open for editing stays with its row. One added and left empty
// goes when another row is picked, and the row picked is still the one
// clicked.
TEST_CASE("A song editor cell being edited stays with its row", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{
        .title = "Rows", .lyrics = "---[Verse:1]---\nOne",
        .authors = {seventhslide::model::Author("Ada"), seventhslide::model::Author("Bo"),
                    seventhslide::model::Author("Cy")},
        .songbooks = {{"Hymnal", "1", ""}, {"Psalter", "2", ""}}};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    show_page(state, "authors");
    QObject* panel = need_qml_object(dialog, "SongDetailsPanel");
    auto* authors = state->property("authorModel").value<seventhslide::app::AuthorListModel*>();
    auto* books = state->property("songbookModel").value<seventhslide::app::SongbookListModel*>();
    REQUIRE(authors != nullptr);
    REQUIRE(books != nullptr);
    const auto author_names = [&] {
        QStringList out;
        for (int row = 0; row < authors->count(); ++row) {
            out.push_back(authors->name_at(row));
        }
        return out;
    };
    QQuickItem* root = ui.window()->contentItem();
    QQuickItem* up = seventhslide::test::visible_button_under(root, QStringLiteral("authorUp"));
    REQUIRE(up != nullptr);

    // A name being typed is kept when Up is pressed, and goes up with it.
    REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
    QTest::qWait(20);
    type_text(ui.window(), QStringLiteral("Dee"));
    seventhslide::test::click(ui.window(), seventhslide::test::centre_of(up));
    QTest::qWait(20);
    CHECK(author_names()
          == QStringList{QStringLiteral("Ada"), QStringLiteral("Bo"), QStringLiteral("Dee"),
                         QStringLiteral("Cy")});
    CHECK(state->property("selectedAuthorIndex").toInt() == 2);
    CHECK(panel->property("editingIndex").toInt() == -1);

    // A new author moved up, still open for its name, keeps it open.
    REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
    QTest::qWait(20);
    REQUIRE(QMetaObject::invokeMethod(state, "moveAuthor", Q_ARG(QVariant, -1)));
    REQUIRE(QMetaObject::invokeMethod(state, "moveAuthor", Q_ARG(QVariant, -1)));
    QTest::qWait(20);
    CHECK(state->property("selectedAuthorIndex").toInt() == 2);
    CHECK(panel->property("editingIndex").toInt() == 2);
    // Crediting a row below it lets the unnamed one go: the credit is still
    // Cy's, now a row up, not the row that moved up into Cy's place.
    REQUIRE(QMetaObject::invokeMethod(state, "toggleAuthorRole", Q_ARG(QVariant, 4),
                                      Q_ARG(QVariant, QStringLiteral("words"))));
    QTest::qWait(20);
    CHECK(author_names()
          == QStringList{QStringLiteral("Ada"), QStringLiteral("Bo"), QStringLiteral("Dee"),
                         QStringLiteral("Cy")});
    CHECK(state->property("selectedAuthorIndex").toInt() == 3);
    CHECK(authors->credits_at(3).size() == 1);
    CHECK(authors->credits_at(2).isEmpty());
    CHECK(panel->property("editingIndex").toInt() == -1);

    // A name being typed is kept when the songbooks are shown in the authors'
    // place, and one left empty goes.
    REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
    REQUIRE(seventhslide::test::list_view_of(dialog, authors) != nullptr);
    seventhslide::test::laid_out(ui.window());
    type_text(ui.window(), QStringLiteral("Eve"));
    show_list(ui, "Songbooks");
    CHECK(authors->name_at(4) == QStringLiteral("Eve"));
    CHECK(panel->property("editingIndex").toInt() == -1);
    show_list(ui, "Authors");
    REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
    seventhslide::test::laid_out(ui.window());
    show_list(ui, "Songbooks");
    CHECK(authors->count() == 5);

    // A songbook's name being typed is kept when Add is pressed for the
    // next, which opens in its turn.
    QQuickItem* book_add = seventhslide::test::visible_button_under(root, QStringLiteral("songbookAdd"));
    REQUIRE(book_add != nullptr);
    scrolled_to(book_add);
    REQUIRE(QMetaObject::invokeMethod(state, "addSongbook"));
    QTest::qWait(20);
    type_text(ui.window(), QStringLiteral("Zed"));
    const QPoint at = seventhslide::test::centre_of(book_add);
    REQUIRE(seventhslide::test::in_view(book_add, at));
    seventhslide::test::click(ui.window(), at);
    QTest::qWait(20);
    REQUIRE(books->count() == 4);
    CHECK(books->data(books->index(2), seventhslide::app::SongbookListModel::NameRole).toString()
          == QStringLiteral("Zed"));
    CHECK(books->empty_at(3));
    CHECK(panel->property("editingSongbook").toInt() == 3);
    // Left by Shift+Tab before its first cell with nothing typed, it goes.
    QTest::keyClick(ui.window(), Qt::Key_Backtab, Qt::ShiftModifier);
    QTest::qWait(20);
    CHECK(books->count() == 3);
    CHECK(state->property("selectedSongbookIndex").toInt() == -1);
    ui.check_no_warnings();
}

// A song author's name, driven by real keys: a new author takes them at once,
// Return keeps the name, Escape leaves the field with it.
TEST_CASE("Names are edited in place with Return and Escape", "[ui][rename]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Rename", "---[Verse:1]---\nOne");
    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    show_page(state, "authors");
    // A new author opens with the cursor in its name.
    REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
    QTest::qWait(20);
    type_text(ui.window(), QStringLiteral("Ada"));
    QTest::keyClick(ui.window(), Qt::Key_Return);
    auto* model = state->property("authorModel").value<seventhslide::app::AuthorListModel*>();
    REQUIRE(model != nullptr);
    CHECK(model->rowCount() == 1);
    CHECK(model->index(0, 0).data(seventhslide::app::AuthorListModel::NameRole).toString() == QStringLiteral("Ada"));
    CHECK(state->property("selectedAuthorIndex").toInt() == 0);

    // Escape leaves the field with what was typed, as every field here does.
    REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
    QTest::qWait(20);
    type_text(ui.window(), QStringLiteral("Bob"));
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    CHECK(model->index(1, 0).data(seventhslide::app::AuthorListModel::NameRole).toString() == QStringLiteral("Bob"));
    CHECK(dialog->property("open").toBool());

    // One added and left without a name goes when its row closes.
    REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
    model->letGo();
    CHECK(model->rowCount() == 2);
    ui.check_no_warnings();
}

// Save is there only while there is something to save: an edit not saved yet,
// or words being typed that Save keeps.
TEST_CASE("The song editor's Save waits for something to save", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Unchanged", "---[Verse:1]---\nOne");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QObject* shell = need_qml_object(dialog, "WindowShell");
    QTest::qWait(20);
    const auto can_save = [&] { return shell->property("acceptEnabled").toBool(); };
    CHECK_FALSE(can_save());

    REQUIRE(state->setProperty("titleText", QStringLiteral("Changed")));
    CHECK(can_save());
    REQUIRE(state->setProperty("titleText", QStringLiteral("Unchanged")));
    CHECK_FALSE(can_save());

    // A topic typed and not added yet is kept by Save.
    focus_topics(dialog, state);
    QTest::keyClick(ui.window(), Qt::Key_H);
    CHECK(can_save());
    QTest::keyClick(ui.window(), Qt::Key_Backspace);
    CHECK_FALSE(can_save());

    ui.check_no_warnings();
}

// Ctrl+S (Command+S on macOS) is the song editor's Save: with something to
// save, typing included, it saves as Save does; with nothing, or with the keys
// in another window, it does nothing.
TEST_CASE("Ctrl+S in the song editor is its Save", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Keys", "---[Verse:1]---\nOne");

    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    REQUIRE(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(window));
    const auto [dialog, state] = ui.open_song(id);
    QObject* shell = need_qml_object(dialog, "WindowShell");
    QTest::qWait(20);
    QSignalSpy saves(shell, SIGNAL(accepted()));
    const auto is_open = [state] { return state->property("open").toBool(); };
    const auto save_key = [window] { QTest::keySequence(window, QKeySequence(QKeySequence::Save)); };

    SECTION("nothing to save")
    {
        REQUIRE_FALSE(shell->property("acceptEnabled").toBool());
        save_key();
        CHECK(saves.isEmpty());
        CHECK(is_open());
    }
    SECTION("an edit")
    {
        REQUIRE(state->setProperty("titleText", QStringLiteral("Saved by key")));
        save_key();
        CHECK(saves.size() == 1);
        CHECK_FALSE(is_open());
        const auto saved = facade.song_repo()->get(id);
        REQUIRE(saved);
        CHECK(saved->title == "Saved by key");
    }
    SECTION("a topic still being typed")
    {
        focus_topics(dialog, state);
        type_text(window, QStringLiteral("Hope"));
        save_key();
        INFO("error: " << state->property("errorText").toString().toStdString());
        CHECK(saves.size() == 1);
        CHECK_FALSE(is_open());
        const auto saved = facade.song_repo()->get(id);
        REQUIRE(saved);
        CHECK(saved->topics == std::vector<std::string>{"Hope"});
    }
    SECTION("the keys in the theme picker over it")
    {
        REQUIRE(state->setProperty("titleText", QStringLiteral("Not saved")));
        QObject* picker = need_qml_object(dialog, "ThemePickerDialog");
        REQUIRE(QMetaObject::invokeMethod(picker, "openFor", Q_ARG(QVariant, QStringLiteral("Main")),
                                          Q_ARG(QVariant, QStringLiteral("song")),
                                          Q_ARG(QVariant, QString())));
        REQUIRE(picker->property("open").toBool());
        save_key();
        CHECK(saves.isEmpty());
        CHECK(is_open());
        CHECK(picker->property("open").toBool());
    }
    SECTION("the keys in another window")
    {
        REQUIRE(state->setProperty("titleText", QStringLiteral("Not saved")));
        QWindow other;
        other.resize(200, 100);
        other.show();
        other.requestActivate();
        REQUIRE(QTest::qWaitForWindowActive(&other));
        save_key();
        CHECK(saves.isEmpty());
        CHECK(is_open());
        other.hide();
    }
    ui.check_no_warnings();
}

TEST_CASE("The song editor saves topics typed as chips, and comments", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    seventhslide::model::Song song{.title = "O Come", .lyrics = "---[Verse:1]---\nOne",
                                   .verse_order = "v1", .topics = {"Christmas"}};
    const auto id = facade.song_repo()->insert(song);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    focus_topics(dialog, state);
    // A comma or Enter adds what is typed; a repeat in another case does not.
    type_text(ui.window(), QStringLiteral("Advent,christmas"));
    QTest::keyClick(ui.window(), Qt::Key_Return);
    type_text(ui.window(), QStringLiteral("Hope"));
    QTest::keyClick(ui.window(), Qt::Key_Return);
    CHECK(state->property("topics").toStringList()
          == QStringList({QStringLiteral("Christmas"), QStringLiteral("Advent"),
                          QStringLiteral("Hope")}));
    // Backspace in the empty slot takes the last one off.
    QTest::keyClick(ui.window(), Qt::Key_Backspace);
    CHECK(state->property("topics").toStringList().size() == 2);

    // The comments are typed on a page of their own.
    show_page(state, "comments");
    const auto areas = [&] {
        return seventhslide::test::visible_qml_items_of(ui.window()->contentItem(), "DialogTextArea");
    };
    REQUIRE(QTest::qWaitFor([&] { return areas().size() == 1; }));
    QTest::mouseClick(ui.window(), Qt::LeftButton, {}, centre_of(areas().front()));
    type_text(ui.window(), QStringLiteral("choir sings v2."));
    const auto saved = saved_song(facade, dialog, state, id);
    CHECK(saved.topics == std::vector<std::string>{"Christmas", "Advent"});
    CHECK(saved.comments == "choir sings v2.");
    ui.check_no_warnings();
}

// Save takes what is still being typed: a field commits as its focus leaves,
// and the window's Save moves it off first.
TEST_CASE("The song editor saves a name or topic still being typed", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Typing", "---[Verse:1]---\nOne");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QObject* shell = need_qml_object(dialog, "WindowShell");

    SECTION("an author's name")
    {
        show_page(state, "authors");
        REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
        QTest::qWait(20);
        type_text(ui.window(), QStringLiteral("Ada"));
        REQUIRE(QMetaObject::invokeMethod(shell, "accept"));
        INFO("error: " << state->property("errorText").toString().toStdString());
        const auto saved = facade.song_repo()->get(id);
        REQUIRE(saved);
        REQUIRE(saved->authors.size() == 1);
        CHECK(saved->authors[0].name == "Ada");
    }
    SECTION("a topic")
    {
        focus_topics(dialog, state);
        type_text(ui.window(), QStringLiteral("Hope"));
        REQUIRE(QMetaObject::invokeMethod(shell, "accept"));
        INFO("error: " << state->property("errorText").toString().toStdString());
        const auto saved = facade.song_repo()->get(id);
        REQUIRE(saved);
        CHECK(saved->topics == std::vector<std::string>{"Hope"});
    }
    ui.check_no_warnings();
}

TEST_CASE("The song editor saves authors and theme chips", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Amazing Grace", "[V1]\nAmazing grace\nHow sweet the sound");
    const QString output = QString::fromStdString(facade.library_show().session().outputs().front().id);
    const auto themes = facade.library_show().themes()->list(QStringLiteral("Main"), QStringLiteral("song"));
    REQUIRE_FALSE(themes.isEmpty());
    const QString theme = themes.front().toMap().value(QStringLiteral("id")).toString();

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QTest::qWait(20);

    REQUIRE(QMetaObject::invokeMethod(state, "addAuthor"));
    REQUIRE(QMetaObject::invokeMethod(state, "finishAuthorName", Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, QStringLiteral("John Newton"))));
    REQUIRE(QMetaObject::invokeMethod(state, "addThemeChip"));
    QTest::qWait(20);
    auto* editor = state->property("themeMapEditor").value<QObject*>();
    REQUIRE(editor != nullptr);
    // As a slot does when its picker closes: the new chip's song theme.
    REQUIRE(QMetaObject::invokeMethod(editor, "setThemeId", Q_ARG(QVariant, output),
                                      Q_ARG(QVariant, QStringLiteral("song")),
                                      Q_ARG(QVariant, QStringLiteral("theme")),
                                      Q_ARG(QVariant, theme)));
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    INFO("error: " << state->property("errorText").toString().toStdString());

    const auto saved = facade.library()->getSong(id);
    const auto authors = saved.value(QStringLiteral("authors")).toList();
    REQUIRE(authors.size() == 1);
    CHECK(authors.front().toMap().value(QStringLiteral("name")).toString()
          == QStringLiteral("John Newton"));
    const auto map = saved.value(QStringLiteral("themeMap")).toMap();
    const auto arrangements = map.value(QStringLiteral("arrangements")).toList();
    REQUIRE(arrangements.size() == 1);
    const auto arrangement = arrangements.front().toMap();
    CHECK(arrangement.value(QStringLiteral("order")).toString().toUpper()
          == QStringLiteral("V1 TH1"));
    CHECK(arrangement.value(QStringLiteral("chips")).toMap().value(QStringLiteral("TH1")).toMap()
              .value(output).toMap().value(QStringLiteral("song")).toMap()
              .value(QStringLiteral("theme")).toString()
          == theme);
    ui.check_no_warnings();
}

// The play order is built by dragging: a verse row dropped on a chip's left
// half joins the order in front of it, and so does a chip moved there.
TEST_CASE("The song editor's play order follows verse and chip drags", "[ui][song-edit][drag]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Amazing Grace",
                                "---[Verse:1]---\nAmazing grace\n---[Chorus:1]---\nMy chains are gone", "v1 c1");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QTest::qWait(50);
    const auto order = [state] { return state->property("orderChips").toStringList(); };
    REQUIRE(order() == QStringList{"V1", "C1"});

    // The order strip sits above the verse list, so the first "V1"/"C1" in
    // the sheet are its chips; the rows also show their codes.
    auto* sheet = qobject_cast<QQuickItem*>(dialog);
    QQuickItem* chorusRow = visible_text_under(sheet, QStringLiteral("Chorus 1"));
    QQuickItem* firstChip = visible_text_under(sheet, QStringLiteral("V1"));
    REQUIRE(chorusRow != nullptr);
    REQUIRE(firstChip != nullptr);
    REQUIRE(centre_of(firstChip).y() < centre_of(chorusRow).y());
    // A chip's label sits on its left half, the remove x on its right.
    drag(ui.window(), centre_of(chorusRow), centre_of(firstChip));
    CHECK(order() == QStringList{"C1", "V1", "C1"});
    CHECK_FALSE(state->property("verseDragActive").toBool());

    // The chips were rebuilt for the new order: the first C1 found is the
    // first chip.
    QQuickItem* verseChip = visible_text_under(sheet, QStringLiteral("V1"));
    QQuickItem* chorusChip = visible_text_under(sheet, QStringLiteral("C1"));
    REQUIRE(verseChip != nullptr);
    REQUIRE(chorusChip != nullptr);
    REQUIRE(centre_of(chorusChip).y() == centre_of(verseChip).y());
    REQUIRE(centre_of(chorusChip).x() < centre_of(verseChip).x());
    drag(ui.window(), centre_of(verseChip), centre_of(chorusChip) - QPoint(6, 0));
    CHECK(order() == QStringList{"V1", "C1", "C1"});
    CHECK_FALSE(state->property("chipDragActive").toBool());

    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    CHECK(facade.library()->getSong(id).value(QStringLiteral("verseOrder")).toString().toLower()
          == QStringLiteral("v1 c1 c1"));
    ui.check_no_warnings();
}

// A long order, so the strip of its chips can scroll.
TEST_CASE("A chip of the song editor's order is picked where it is let go of, or dragged",
          "[ui][song-edit][drag]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    std::string play_order;
    for (int i = 0; i < 30; ++i) {
        play_order += "v1 c1 ";
    }
    const auto id = insert_song(facade, "Long order",
                                "---[Verse:1]---\nAmazing grace\n---[Chorus:1]---\nMy chains are gone",
                                play_order);

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    QQuickItem* chips = chip_repeater(dialog);
    auto* strip = need_qml_object(dialog, "SongTitleOrder")->property("stripFlick").value<QQuickItem*>();
    auto* verses = need_qml_object(dialog, "SongVerseList")->property("list").value<QQuickItem*>();
    REQUIRE(strip != nullptr);
    REQUIRE(verses != nullptr);
    const auto order = [state] { return state->property("orderChips").toStringList(); };
    const auto picked = [state] { return state->property("selectedOrderIndex").toInt(); };
    const auto held = [state](const char* what) { return state->property(what).toBool(); };
    const auto scrolled = [strip] { return strip->property("contentX").toReal(); };
    const auto in_chip = [chips](int index, QPointF at) { return point_in(row_of(chips, index), at); };
    const auto press = [&](QPoint at) { QTest::mousePress(ui.window(), Qt::LeftButton, {}, at); };
    const auto move = [&](QPoint to) { QTest::mouseMove(ui.window(), to); };
    const auto release = [&](QPoint at) { QTest::mouseRelease(ui.window(), Qt::LeftButton, {}, at); };
    const QStringList before = order();
    REQUIRE(before.size() == 60);
    REQUIRE(QTest::qWaitFor([strip] {
        return strip->width() > 0 && strip->property("contentWidth").toReal() > strip->width() + 100;
    }));

    // Six pixels are no drag yet: let go on the chip, or just outside it, it
    // is picked.
    QPoint at = in_chip(2, {6, 10});
    press(at);
    move(at + QPoint(6, 0));
    CHECK_FALSE(held("chipDragActive"));
    release(at + QPoint(6, 0));
    CHECK(picked() == 2);
    at = in_chip(4, {6, 2});
    press(at);
    move(at - QPoint(0, 6));
    release(at - QPoint(0, 6));
    CHECK(picked() == 4);

    // Seven are, and a chip dropped where it was is not picked.
    at = in_chip(6, {6, 10});
    press(at);
    move(at + QPoint(7, 0));
    CHECK(held("chipDragActive"));
    release(at + QPoint(7, 0));
    CHECK_FALSE(held("chipDragActive"));
    CHECK(order() == before);
    CHECK(picked() == 4);

    // A chip or a verse let go of by Escape, by the other button or because
    // the mouse is taken away stays where it was, unpicked, wherever it is
    // released.
    const QPoint verse = centre_of(row_of(verses, 1));
    REQUIRE(state->property("selectedVerse").toInt() == 0);
    for (const auto& [from, holds] : {std::pair{at, "chipDragActive"}, std::pair{verse, "verseDragActive"}}) {
        for (const char* by : {"Escape", "the other button", "the mouse taken away"}) {
            INFO(holds << ", let go of by " << by);
            const QPoint to = in_chip(9, {6, 10});
            press(from);
            move(from + QPoint(7, 0));
            move(to);
            REQUIRE(held(holds));
            REQUIRE(state->property("chipDropHover").toInt() == 9);
            if (by == std::string("Escape")) {
                QTest::keyClick(ui.window(), Qt::Key_Escape);
            } else if (by == std::string("the other button")) {
                QTest::mousePress(ui.window(), Qt::RightButton, {}, to);
                QTest::mouseRelease(ui.window(), Qt::RightButton, {}, to);
            } else {
                REQUIRE(ui.window()->mouseGrabberItem() != nullptr);
                ui.window()->mouseGrabberItem()->ungrabMouse();
            }
            CHECK_FALSE(held(holds));
            move(to + QPoint(5, 0));
            CHECK_FALSE(held(holds));
            release(to + QPoint(5, 0));
            CHECK(dialog->property("open").toBool());
            CHECK(order() == before);
            CHECK(picked() == 4);
            CHECK(state->property("selectedVerse").toInt() == 0);
            CHECK(verses->property("currentIndex").toInt() == -1);
        }
    }

    // A drag that starts near the strip's end scrolls it one step a move.
    REQUIRE(scrolled() == 0);
    int last = 0;
    while (in_chip(last + 1, {6, 10}).x() < point_in(strip, QPointF(strip->width() - 35, 0)).x()) {
        ++last;
    }
    at = in_chip(last, {6, 10});
    press(at);
    move(point_in(strip, QPointF(strip->width() - 10, 0)) + QPoint(0, 10));
    REQUIRE(held("chipDragActive"));
    CHECK(scrolled() == 14);
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    release(at);
    CHECK(order() == before);

    // A finger drags the chip; the strip stays. Each move is waited for, as
    // the window hands on several that come between two frames as one.
    static QPointingDevice* const finger = QTest::createTouchDevice();
    const qreal stays = scrolled();
    const auto over = [state] { return state->property("chipDropHover").toInt(); };
    at = in_chip(9, {6, 10});
    QTest::touchEvent(ui.window(), finger).press(0, at);
    for (const int to : {6, 4}) {
        QTest::touchEvent(ui.window(), finger).move(0, in_chip(to, {2, 10}));
        REQUIRE(QTest::qWaitFor([&] { return over() == to; }));
        CHECK(held("chipDragActive"));
        CHECK(scrolled() == stays);
    }
    QTest::touchEvent(ui.window(), finger).release(0, in_chip(4, {2, 10}));
    CHECK_FALSE(held("chipDragActive"));
    QStringList moved = before;
    moved.move(9, 4);
    CHECK(order() == moved);
    ui.check_no_warnings();
}

// The editor splits lyrics with the parser that builds the slides, so a verse
// it shows is a verse that plays. Sections 1a / 1b of one verse are one verse
// whatever the case of their labels.
TEST_CASE("The song editor shows the verses that play", "[ui][song-edit]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = insert_song(facade, "Sections",
                                "---[Verse:1a]---\nOne\n---[verse:1b]---\nTwo\n---[Chorus:1]---\nThree", "v1 c1");

    OperatorUi ui(facade);
    const auto [dialog, state] = ui.open_song(id);
    const auto verses = state->property("verses").toList();
    REQUIRE(verses.size() == 2);
    CHECK(verses[0].toMap().value(QStringLiteral("label")).toString() == QStringLiteral("Verse:1"));
    CHECK(verses[0].toMap().value(QStringLiteral("content")).toString()
          == QStringLiteral("One\n[---][---]\nTwo"));
    CHECK(state->property("orderChips").toStringList() == QStringList{"V1", "C1"});
    ui.check_no_warnings();
}
