// The theme gallery's browsing rules (src/ui/js/ThemeGallery.js), run through a
// real QML engine the way both dialogs load them.

#include <catch2/catch_test_macros.hpp>

#include "test_qml.hpp"

#include <QMetaObject>
#include <QString>
#include <QUrl>
#include <QVariant>
#include <QVariantMap>

TEST_CASE("theme gallery filters by name, tags and defaults, and counts its tags", "[ui][gallery]")
{
    seventhslide::test::QmlScene scene;
    QObject* probe = scene.create(R"(
import QtQuick
import "ThemeGallery.js" as G
QtObject {
    readonly property var themes: [
        { id: "a", name: "Beta", tags: ["live", "stage"] },
        { id: "b", name: "alpha", tags: ["live"] },
        { id: "c", name: "Gamma", tags: [] }
    ]
    function tagsOf(t) { return t.tags }
    function ids(list) { return list.map(function (t) { return t.id }).join(",") }
    function run() {
        const base = { query: "", filterTags: [], defaultsOnly: false, defaultIds: [],
                       tagsOf: tagsOf }
        function with_(o) { return Object.assign({}, base, o) }
        return {
            byName: ids(G.filterAndSort(themes, base)),
            tagLive: ids(G.filterAndSort(themes, with_({ filterTags: ["live"] }))),
            tagBoth: ids(G.filterAndSort(themes, with_({ filterTags: ["live", "stage"] }))),
            searchTag: ids(G.filterAndSort(themes, with_({ query: " STAG " }))),
            defaults: ids(G.filterAndSort(themes, with_({ defaultsOnly: true, defaultIds: ["c", ""] }))),
            catalog: G.tagCatalog(themes, tagsOf).map(function (t) { return t.name + ":" + t.count }).join(",")
        }
    }
}
)",
                                  QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR)
                                                      + QStringLiteral("/js/GalleryProbe.qml")));

    QVariant out;
    REQUIRE(QMetaObject::invokeMethod(probe, "run", Q_RETURN_ARG(QVariant, out)));
    const QVariantMap r = out.toMap();
    const auto str = [&r](const char* key) { return r.value(QLatin1String(key)).toString(); };

    CHECK(str("byName") == QStringLiteral("b,a,c"));       // case-insensitive name order
    CHECK(str("tagLive") == QStringLiteral("b,a"));
    CHECK(str("tagBoth") == QStringLiteral("a"));          // every tag picked
    CHECK(str("searchTag") == QStringLiteral("a"));        // query matches a tag
    CHECK(str("defaults") == QStringLiteral("c"));
    CHECK(str("catalog") == QStringLiteral("live:2,stage:1"));
}
