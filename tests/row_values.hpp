#pragma once

// Reading a list of maps, as the pickers, tabs, stacks and lists of choices
// come to QML.

#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

namespace seventhslide::test {

/// What each map in ``rows`` holds as ``key``, as text, in order; empty for a
/// map without it.
[[nodiscard]] inline QStringList values_of(const QVariantList& rows, const char* key)
{
    QStringList out;
    for (const QVariant& row : rows) {
        out.push_back(row.toMap().value(QLatin1StringView(key)).toString());
    }
    return out;
}

}  // namespace seventhslide::test
