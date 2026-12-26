#include <catch2/catch_test_macros.hpp>

#include "test_qml.hpp"
#include "test_wait.hpp"
#include "ui_test_helpers.hpp"

#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QUrl>

using seventhslide::test::call;
using seventhslide::test::text_input_in;
using seventhslide::test::type_text;

namespace {

// A DialogField bound the way every dialog binds one: ``text`` reads the
// caller's value and ``edited`` writes it back, here upper-cased so the
// caller's answer differs from what was typed.
constexpr const char* k_field_qml = R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    id: win
    width: 200; height: 60; visible: true
    property string value: ""
    property int edits: 0
    property alias field: field

    Ui.DialogField {
        id: field
        width: 180
        text: win.value
        onEdited: function (v) {
            win.edits++
            win.value = v.toUpperCase()
        }
    }
}
)QML";

// A DialogField that saves when editing ends, as the Sync page's do, and refuses
// what is not a number: ``value`` then stays what it was.
constexpr const char* k_saved_field_qml = R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    id: win
    width: 200; height: 60; visible: true
    property string value: "8766"
    property string refused: ""
    property alias field: field

    Ui.DialogField {
        id: field
        width: 180
        text: win.value
        onCommitted: function (v) {
            if (/^[0-9]*$/.test(v))
                win.value = v
            else
                win.refused = v
        }
    }
}
)QML";

// A NumberField as the slide editor binds one: ``value`` reads the caller's
// number and ``commit`` writes it back.
constexpr const char* k_number_field_qml = R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    id: win
    width: 200; height: 60; visible: true
    property real value: 12
    property real least: 0
    property alias field: field

    Ui.NumberField {
        id: field
        maxValue: 2000
        value: win.value
        onCommit: n => win.value = Math.max(n, win.least)
    }
}
)QML";

// A password prompt, as the Sync page asks for the library's admin password.
constexpr const char* k_password_prompt_qml = R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    id: win
    width: 480; height: 320; visible: true
    property alias field: prompt

    Ui.AppPromptDialog {
        id: prompt
        title: "Password"
        password: true
    }
}
)QML";

constexpr const char* k_rename_prompt_qml = R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    id: win
    width: 900; height: 320; visible: true
    property alias field: prompt

    Ui.AppPromptDialog {
        id: prompt
        title: "Rename"
        suffix: ".mp4"
    }
}
)QML";

QString typed_text(QObject& window)
{
    return text_input_in(&window)->property("text").toString();
}

struct FieldWindow {
    seventhslide::test::QmlScene scene;
    QQuickWindow* window = nullptr;
    QObject* field = nullptr;

    explicit FieldWindow(const char* qml = k_field_qml)
    {
        window = qobject_cast<QQuickWindow*>(scene.create(
            qml, QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR "/"))));
        REQUIRE(window != nullptr);
        field = window->property("field").value<QObject*>();
        REQUIRE(field != nullptr);
        seventhslide::test::activate(window);
    }

    void focus() { call(field, "focusInput"); }
    void end_edit() { call(field, "clearFocus"); }
};

}  // namespace

TEST_CASE("A dialog field keeps what is typed while the caller rewrites it", "[ui][dialog-field]")
{
    FieldWindow w;
    w.focus();
    type_text(w.window, "ab");
    CHECK(w.window->property("value").toString() == QStringLiteral("AB"));
    // The caller's answer to each keystroke does not replace the typing.
    CHECK(typed_text(*w.window) == QStringLiteral("ab"));

    w.end_edit();
    CHECK(typed_text(*w.window) == QStringLiteral("AB"));
}

TEST_CASE("A dialog field shows a change made elsewhere, even mid-edit", "[ui][dialog-field]")
{
    FieldWindow w;
    w.window->setProperty("value", QStringLiteral("FIRST"));
    CHECK(typed_text(*w.window) == QStringLiteral("FIRST"));

    w.focus();
    type_text(w.window, "x");
    // An arrangement chip, a reload: not an answer to the typing.
    w.window->setProperty("value", QStringLiteral("CHIP"));
    CHECK(typed_text(*w.window) == QStringLiteral("CHIP"));

    // Ending the edit does not write the stale text back over it.
    const int edits = w.window->property("edits").toInt();
    w.end_edit();
    CHECK(w.window->property("value").toString() == QStringLiteral("CHIP"));
    CHECK(w.window->property("edits").toInt() == edits);
}

TEST_CASE("A dialog field does not echo the caller's value back as an edit", "[ui][dialog-field]")
{
    FieldWindow w;
    w.window->setProperty("value", QStringLiteral("LOADED"));
    w.focus();
    w.end_edit();
    CHECK(w.window->property("edits").toInt() == 0);
}

TEST_CASE("A dialog field shows what was saved once editing ends, not what was refused", "[ui][dialog-field]")
{
    FieldWindow w(k_saved_field_qml);
    w.focus();
    type_text(w.window, "x");
    SECTION("leaving the field")
    {
        w.end_edit();
    }
    SECTION("Enter, then leaving the field")
    {
        QTest::keyClick(w.window, Qt::Key_Return);
        // Still there to correct, while it has the focus.
        CHECK(typed_text(*w.window) == QStringLiteral("8766x"));
        w.end_edit();
    }
    CHECK(w.window->property("refused").toString() == QStringLiteral("8766x"));
    CHECK(w.window->property("value").toString() == QStringLiteral("8766"));
    CHECK(typed_text(*w.window) == QStringLiteral("8766"));
}

TEST_CASE("A dialog field saves what was typed when editing ends", "[ui][dialog-field]")
{
    FieldWindow w(k_saved_field_qml);
    w.focus();
    type_text(w.window, "1");
    w.end_edit();
    CHECK(w.window->property("value").toString() == QStringLiteral("87661"));
    CHECK(typed_text(*w.window) == QStringLiteral("87661"));
}

TEST_CASE("A number field steps on from the number typed", "[ui][number-field]")
{
    FieldWindow w(k_number_field_qml);
    const auto value = [&] { return w.window->property("value").toDouble(); };
    const auto click_more = [&] {
        auto* more = w.field->findChild<QQuickItem*>(QStringLiteral("stepUp"));
        REQUIRE(more != nullptr);
        QTest::mouseClick(w.window, Qt::LeftButton, {},
                          more->mapToScene(QPointF(more->width() / 2, more->height() / 2)).toPoint());
    };
    const auto type_over = [&](const char* text) {
        REQUIRE(QMetaObject::invokeMethod(text_input_in(w.window), "selectAll"));
        type_text(w.window, text);
    };
    w.focus();

    SECTION("by the arrow keys")
    {
        type_over("40");
        QTest::keyClick(w.window, Qt::Key_Up);
        CHECK(value() == 41);
        CHECK(typed_text(*w.window) == QStringLiteral("41"));
        type_over("7");
        QTest::keyClick(w.window, Qt::Key_Down);
        CHECK(value() == 6);
    }
    SECTION("by the + beside it")
    {
        type_over("40");
        click_more();
        CHECK(value() == 41);
        click_more();
        CHECK(value() == 42);
    }
    SECTION("from its value, where what is typed is no number")
    {
        type_over("x");
        QTest::keyClick(w.window, Qt::Key_Up);
        CHECK(value() == 13);
    }
    SECTION("from the number the caller holds it to")
    {
        w.window->setProperty("least", 12);
        QTest::keyClick(w.window, Qt::Key_Down);
        QTest::keyClick(w.window, Qt::Key_Down);
        CHECK(typed_text(*w.window) == QStringLiteral("12"));
        QTest::keyClick(w.window, Qt::Key_Up);
        CHECK(value() == 13);
    }
    SECTION("from its whole value, where it shows that rounded")
    {
        w.field->setProperty("displayScale", 0.001);
        w.field->setProperty("decimals", 2);
        w.field->setProperty("step", 100);
        w.window->setProperty("value", 1234);
        CHECK(typed_text(*w.window) == QStringLiteral("1.23"));
        QTest::keyClick(w.window, Qt::Key_Up);
        CHECK(value() == 1334);
    }
    SECTION("from the value it is held to, where each number typed is committed")
    {
        w.field->setProperty("live", true);
        type_over("5000");
        CHECK(value() == 2000);
        QTest::keyClick(w.window, Qt::Key_Down);
        CHECK(value() == 1999);
    }
}

TEST_CASE("A number field tells of a number typed that it has not committed", "[ui][number-field]")
{
    FieldWindow w(k_number_field_qml);
    w.field->setProperty("unit", QStringLiteral("px"));
    const auto uncommitted = [&] { return w.field->property("uncommitted").toBool(); };
    const auto type_over = [&](const char* text) {
        REQUIRE(QMetaObject::invokeMethod(text_input_in(w.window), "selectAll"));
        type_text(w.window, text);
    };
    w.focus();
    REQUIRE(typed_text(*w.window) == QStringLiteral("12 px"));
    CHECK_FALSE(uncommitted());
    type_over("40");
    CHECK(uncommitted());
    CHECK(w.window->property("value").toDouble() == 12);
    // The number it was, written another way.
    type_over("12");
    CHECK_FALSE(uncommitted());
    // Not a number: leaving the field puts back the one it was.
    type_over("x");
    CHECK_FALSE(uncommitted());
    type_over("40");
    REQUIRE(QMetaObject::invokeMethod(w.field, "forceActiveFocus"));
    CHECK(w.window->property("value").toDouble() == 40);
    CHECK_FALSE(uncommitted());
    // Past the limit it is held to already.
    w.window->setProperty("value", 2000);
    w.focus();
    type_over("5000");
    CHECK_FALSE(uncommitted());
}

TEST_CASE("A number field shows a change made elsewhere, even mid-edit", "[ui][number-field]")
{
    FieldWindow w(k_number_field_qml);
    w.focus();
    type_text(w.window, "5");
    // An undo.
    w.window->setProperty("value", 30);
    CHECK(typed_text(*w.window) == QStringLiteral("30"));
    // Leaving the field does not write the stale text back over it.
    REQUIRE(QMetaObject::invokeMethod(w.field, "forceActiveFocus"));
    CHECK(w.window->property("value").toDouble() == 30);
}

// A prompt has one field, so the caret stays in it while the password is
// typed: the dots must show then, not only once editing ends.
TEST_CASE("A password prompt hides the password while it is typed", "[ui][dialog-field]")
{
    FieldWindow w(k_password_prompt_qml);
    call(w.field, "ask", QString());
    QQuickItem* input = text_input_in(w.window);
    REQUIRE(seventhslide::test::wait_until([&] { return input->property("activeFocus").toBool(); }));

    type_text(w.window, "secret");
    CHECK(w.field->property("value").toString() == QStringLiteral("secret"));
    CHECK(input->property("activeFocus").toBool());
    CHECK(input->property("displayText").toString() != QStringLiteral("secret"));
}

TEST_CASE("A rename shows the file's extension in the field and keeps the prompt's width",
          "[ui][dialog-field]")
{
    FieldWindow w(k_rename_prompt_qml);
    QQuickWindow* window = w.window;
    QObject* prompt = w.field;
    call(prompt, "ask", QStringLiteral("a"));
    QQuickItem* input = text_input_in(window);
    QQuickItem* field = input->parentItem();
    // The name is selected once the prompt has settled; a drawn frame is laid out.
    REQUIRE(seventhslide::test::wait_until(
        [&] { return input->property("selectedText").toString() == QStringLiteral("a"); }));
    (void)window->grabWindow();
    const double width = field->width();

    // The typed text stops before the extension.
    QQuickItem* suffix = nullptr;
    for (QQuickItem* item : field->childItems()) {
        if (item->property("text").toString() == QStringLiteral(".mp4")) {
            suffix = item;
        }
    }
    REQUIRE(suffix != nullptr);
    CHECK(input->x() + input->width() <= suffix->x());
    CHECK(suffix->x() + suffix->width() <= field->width());

    prompt->setProperty("value", QString(200, QLatin1Char('m')));
    REQUIRE(input->property("text").toString().size() == 200);
    (void)window->grabWindow();
    CHECK(field->width() == width);
    CHECK(input->x() + input->width() <= suffix->x());

    // A click on the extension takes the caret to the end of the name.
    call(field, "clearFocus");
    QTest::mouseClick(window, Qt::LeftButton, {},
                      suffix->mapToScene(QPointF(suffix->width() / 2, suffix->height() / 2)).toPoint());
    CHECK(input->hasActiveFocus());
    CHECK(input->property("cursorPosition").toInt() == 200);

    // The extension is not part of the answer.
    call(prompt, "ask", QString());
    input->forceActiveFocus();
    type_text(window, "opener");
    CHECK(prompt->property("value").toString() == QStringLiteral("opener"));
}
