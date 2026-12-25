#pragma once

// The library search rule (db::SearchQuery: case, accents and punctuation
// aside) and name order (db::name_collator) for the lists QML filters and
// sorts itself.

#include <QtQml/qqmlregistration.h>

#include <QObject>
#include <QString>

namespace seventhslide::app {

/// ``SearchText`` in QML.
class SearchText : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    using QObject::QObject;

    /// ``text`` holds ``query`` by the library search rule. An empty query
    /// matches everything.
    Q_INVOKABLE [[nodiscard]] bool matches(const QString& text, const QString& query) const;
    /// Where name ``a`` stands to ``b`` in the library's name order: before
    /// (negative), the same (0) or after (positive), as JavaScript's sort asks.
    Q_INVOKABLE [[nodiscard]] int compareNames(const QString& a, const QString& b) const;
};

}  // namespace seventhslide::app
