// The colour picker opens on the colour it shows and, where it offers
// opacity, keeps a translucent colour translucent.

#include <catch2/catch_test_macros.hpp>

#include "test_qml.hpp"
#include "ui_test_helpers.hpp"

#include <QQuickWindow>
#include <QSignalSpy>
#include <QVariant>

#include <string>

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
    seventhslide::test::call(picker, "openDialog");
    // The card opened before is only deleted later: it must not be found.
    seventhslide::test::flush_deferred_deletes();
    REQUIRE(QMetaObject::invokeMethod(seventhslide::test::need_qml_object(picker, "FooterButtons"),
                                      "accepted"));
    REQUIRE(edited.size() == 1);
    return edited.front().front().toString().toStdString();
}

}  // namespace

TEST_CASE("The colour picker opens on the colour it shows", "[ui][color-picker]")
{
    seventhslide::test::QmlScene scene;
    auto* window = qobject_cast<QQuickWindow*>(scene.create(k_picker_qml));
    REQUIRE(window != nullptr);
    QObject* picker = window->property("picker").value<QObject*>();
    REQUIRE(picker != nullptr);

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
