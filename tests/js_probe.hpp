#pragma once

// Runs functions of the UI's scripts (src/ui/js) in a real QML engine, loaded
// the way the views load them.

#include "test_qml.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QMetaObject>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariant>
#include <QVariantMap>

namespace seventhslide::test {

/// What ``run()`` of ``object`` (a QML object) returns: a JavaScript object,
/// each value by its key. It can call ``Reorder``, ``MultiSelect`` and
/// ``ChordLabels``.
inline QVariantMap run_js(const QByteArray& object)
{
    QmlScene scene;
    // As if beside the scripts, which it then imports by name.
    const auto beside = QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR "/js/Probe.qml"));
    QObject* probe = scene.create(R"(
import QtQuick
import "Reorder.js" as Reorder
import "MultiSelect.js" as MultiSelect
import "ChordLabels.js" as ChordLabels
)" + object, beside);
    QVariant out;
    REQUIRE(QMetaObject::invokeMethod(probe, "run", Q_RETURN_ARG(QVariant, out)));
    return out.toMap();
}

}  // namespace seventhslide::test
