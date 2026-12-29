#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "test_qml.hpp"
#include "ui_test_helpers.hpp"

#include <QClipboard>
#include <QGuiApplication>
#include <QSignalSpy>
#include <QVariant>

#include <algorithm>
#include <string>
#include <string_view>

using seventhslide::test::activate;
using seventhslide::test::call;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::item;
using seventhslide::test::need;
using seventhslide::test::text_input_in;
using seventhslide::test::type_over;
using seventhslide::test::type_text;
using seventhslide::test::visible_qml_items_of;
using seventhslide::test::wait_until;

namespace {

constexpr const char* k_picker_qml = R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    width: 400; height: 400; visible: true
    property alias picker: picker
    Ui.ColorPicker { id: picker }
}
)QML";

/// Open ``picker`` on ``value`` and accept it without touching anything:
/// what it hands back is the colour it opened on.
std::string reselect(QObject* picker, const QString& value, bool alpha)
{
    REQUIRE(picker->setProperty("value", value));
    REQUIRE(picker->setProperty("alpha", alpha));
    QSignalSpy edited(picker, SIGNAL(edited(QString)));
    call(picker, "openDialog");
    // The card opened before is only deleted later: it must not be found.
    seventhslide::test::flush_deferred_deletes();
    REQUIRE(QMetaObject::invokeMethod(seventhslide::test::need_qml_object(picker, "FooterButtons"),
                                      "accepted"));
    REQUIRE(edited.size() == 1);
    return edited.front().front().toString().toStdString();
}

/// The picker opened on ``value``, its hex field with the keys.
struct OpenPicker {
    seventhslide::test::QmlScene scene;
    QQuickWindow* window = scene.create_window(k_picker_qml);
    QObject* picker = need(window->property("picker").value<QObject*>());
    QSignalSpy edited{picker, SIGNAL(edited(QString))};
    QQuickItem* input = nullptr;

    explicit OpenPicker(const char* value, bool alpha = false)
    {
        activate(window);
        REQUIRE(picker->setProperty("value", QString::fromLatin1(value)));
        REQUIRE(picker->setProperty("alpha", alpha));
        call(picker, "openDialog");
        input = text_input_in(picker);
        REQUIRE(wait_until([&] { return input->hasActiveFocus(); }));
    }

    [[nodiscard]] std::string shown() const { return input->property("text").toString().toStdString(); }

    /// Null once the picker is closed.
    [[nodiscard]] QQuickItem* select_button() const
    {
        const auto buttons = visible_qml_items_of(window->contentItem(), "AppButton");
        const auto at = std::ranges::find_if(
            buttons, [](const QQuickItem* b) { return b->property("label").toString() == QLatin1String("Select"); });
        return at == buttons.end() ? nullptr : *at;
    }

    /// The colors picked so far, one after another.
    [[nodiscard]] std::string picked() const
    {
        std::string all;
        for (const auto& args : edited) {
            all += args.front().toString().toStdString();
        }
        return all;
    }
};

}  // namespace

TEST_CASE("The colour picker opens on the colour it shows", "[ui][color-picker]")
{
    seventhslide::test::QmlScene scene;
    QObject* picker =
        need(scene.create(k_picker_qml)->property("picker").value<QObject*>());

    CHECK(reselect(picker, QStringLiteral("#ff0000"), false) == "#ff0000");
    CHECK(reselect(picker, QStringLiteral("#336699"), false) == "#336699");

    // With opacity, a translucent color stays translucent.
    CHECK(reselect(picker, QStringLiteral("#14ffffff"), true) == "#14ffffff");
    CHECK(reselect(picker, QStringLiteral("#80336699"), true) == "#80336699");
    // An opaque one is still written as #rrggbb.
    CHECK(reselect(picker, QStringLiteral("#336699"), true) == "#336699");
    // Without opacity, the pick is opaque.
    CHECK(reselect(picker, QStringLiteral("#80336699"), false) == "#336699");
}

TEST_CASE("A hex value typed in the color picker is the color picked", "[ui][color-picker]")
{
    SECTION("over the color it opened on, by Select or by Enter")
    {
        const auto [typed, picked] = GENERATE(table<const char*, const char*>({
            {"#336699", "#336699"},
            {"33AAfe", "#33aafe"},
            {"#369", "#336699"},
            {" 808080 ", "#808080"},
        }));
        const bool by_enter = GENERATE(false, true);
        INFO(typed << (by_enter ? ", Enter" : ", Select"));
        OpenPicker p("#ff0000");
        CHECK(p.shown() == "#ff0000");
        type_text(p.window, QString::fromLatin1(typed));
        if (by_enter) {
            QTest::keyClick(p.window, Qt::Key_Return);
        } else {
            click(p.window, centre_of(p.select_button()));
        }
        CHECK(p.picked() == picked);
    }
    SECTION("pasted")
    {
        OpenPicker p("#ff0000");
        QGuiApplication::clipboard()->setText(QStringLiteral("#12ab9f"));
        QTest::keySequence(p.window, QKeySequence::Paste);
        QTest::keyClick(p.window, Qt::Key_Return);
        CHECK(p.picked() == "#12ab9f");
    }
    SECTION("at the opacity the picker has")
    {
        OpenPicker p("#80336699", true);
        CHECK(p.shown() == "#336699");
        type_text(p.window, QStringLiteral("#ff0000"));
        QTest::keyClick(p.window, Qt::Key_Return);
        CHECK(p.picked() == "#80ff0000");
    }
}

TEST_CASE("The color picker's opacity is a number to type or step", "[ui][color-picker]")
{
    // 0x80 of 0xff is 50.2%.
    OpenPicker p("#80336699", true);
    QQuickItem* field = item(p.window, "opacityField");

    SECTION("left alone, it is kept as it was")
    {
        CHECK(field->property("text").toString().toStdString() == "50 %");
        click(p.window, centre_of(p.select_button()));
        CHECK(p.picked() == "#80336699");
    }
    SECTION("typed, then Select or Enter")
    {
        const bool by_enter = GENERATE(false, true);
        INFO((by_enter ? "Enter" : "Select"));
        type_over(field, QStringLiteral("20"));
        if (by_enter) {
            QTest::keyClick(p.window, Qt::Key_Return);
        } else {
            click(p.window, centre_of(p.select_button()));
        }
        CHECK(p.picked() == "#33336699");
    }
    SECTION("stepped by its + and -")
    {
        const auto press = [&](const char* step) {
            click(p.window, centre_of(item(p.window, step)));
        };
        press("stepUp");
        CHECK(field->property("text").toString().toStdString() == "51 %");
        press("stepDown");
        press("stepDown");
        CHECK(field->property("text").toString().toStdString() == "49 %");
        click(p.window, centre_of(p.select_button()));
        CHECK(p.picked() == "#7d336699");
    }
    SECTION("typed after a hex value that is none, which its field drops")
    {
        type_text(p.window, QStringLiteral("red"));
        type_over(field, QStringLiteral("20"));
        CHECK(p.shown() == "#336699");
        QTest::keyClick(p.window, Qt::Key_Return);
        CHECK(p.picked() == "#33336699");
    }
}

TEST_CASE("The color picker picks nothing while its field holds no hex value", "[ui][color-picker]")
{
    // Eight digits are refused: they could be #aarrggbb or #rrggbbaa.
    const char* typed = GENERATE("#33669", "#80336699", "red", "##336699");
    INFO(typed);
    OpenPicker p("#ffffff", true);
    type_text(p.window, QString::fromLatin1(typed));
    REQUIRE(p.select_button() != nullptr);
    CHECK_FALSE(p.select_button()->isEnabled());
    QTest::keyClick(p.window, Qt::Key_Return);
    CHECK(p.picked().empty());

    SECTION("Escape closes it")
    {
        QTest::keyClick(p.window, Qt::Key_Escape);
        CHECK(p.select_button() == nullptr);
        CHECK(p.picked().empty());
    }
    SECTION("A press on the square or a bar puts the picker's color back in the field")
    {
        const char* pressed = GENERATE("shadeSquare", "hueBar", "opacityBar");
        INFO(pressed);
        click(p.window, centre_of(item(p.window, pressed)));
        // The square's middle is another color; no hue or opacity changes white.
        CHECK(p.shown() == (std::string_view(pressed) == "shadeSquare" ? "#804040" : "#ffffff"));
        CHECK(p.select_button()->isEnabled());
    }
}
