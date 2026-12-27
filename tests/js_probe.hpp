#pragma once

// Checks functions of the UI's scripts (src/ui/js) in a real QML engine,
// loaded the way the views load them.

#include "test_qml.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QMetaObject>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariant>
#include <QVariantList>

namespace seventhslide::test {

/// Checks what ``run()`` of ``object`` (a QML object) returns: a list of
/// ``[name, what came, what it must be]``, compared as text; a list or null
/// has none, so neither may stand there. It can call ``Reorder``,
/// ``MultiSelect`` and ``ChordLabels``.
inline void check_js(const QByteArray& object)
{
    QmlScene scene;
    // As if beside the scripts, which it then imports by name.
    const auto beside = QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR "/js/Probe.qml"));
    QObject* probe = scene.create(R"(
import QtQuick
import "Reorder.js" as Reorder
import "MultiSelect.js" as MultiSelect
import "ChordLabels.js" as ChordLabels
)" + object, {}, beside);
    QVariant out;
    REQUIRE(QMetaObject::invokeMethod(probe, "run", Q_RETURN_ARG(QVariant, out)));
    const auto checks = out.toList();
    REQUIRE_FALSE(checks.isEmpty());
    for (const auto& check : checks) {
        const auto row = check.toList();
        REQUIRE(row.size() == 3);
        INFO(row.at(0).toString().toStdString());
        CHECK(row.at(1).toString().toStdString() == row.at(2).toString().toStdString());
    }
}

}  // namespace seventhslide::test
