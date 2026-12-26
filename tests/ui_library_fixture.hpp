#pragma once

// A small library for the operator-window UI tests: four songs, a Bible
// chapter, four images and a service holding the songs. And a folder of images
// for any library.

#include <catch2/catch_test_macros.hpp>

#include "library_controller.hpp"
#include "pixel_compare.hpp"
#include "rundown_adds.hpp"
#include "media_controller.hpp"
#include "service_item_model.hpp"
#include "facade_all.hpp"
#include "facade_helpers.hpp"
#include "test_qt_app.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/model/content.hpp>

#include <QPoint>
#include <QPointF>
#include <QQuickItem>
#include <QSet>
#include <QVariant>

#include <filesystem>
#include <initializer_list>
#include <string>
#include <vector>

namespace seventhslide::test::ui {

using app::SessionFacade;

inline constexpr auto k_ctrl = Qt::ControlModifier;
inline constexpr auto k_shift = Qt::ShiftModifier;

/// A folder ``name`` of the Images library holding ``files`` in that order, each
/// titled by its file name; the folder's id. The lists show it at once.
inline qint64 image_folder(SessionFacade& facade, const char* name, const std::vector<std::string>& files)
{
    constexpr auto kind = db::MediaKind::Image;
    const auto folder = facade.media_repo()->folders(kind).create(name);
    REQUIRE(folder > 0);
    for (const auto& file : files) {
        facade.media_repo()->upsert_file(kind, file, file);
        REQUIRE(facade.media_repo()->add_folder_item(kind, folder, file) > 0);
    }
    facade.refresh_library();
    return folder;
}

struct Library {
    std::vector<qint64> songs;  // in list order (by title)
    std::vector<qint64> items;  // service item ids, in rundown order
};

inline Library build(SessionFacade& facade, const std::filesystem::path& dir)
{
    Library lib;
    REQUIRE(facade.open_database(dir / "library.db"));
    for (const char* title : {"Alpha", "Bravo", "Charlie", "Delta"}) {
        lib.songs.push_back(insert_song(facade, title, "[V1]\nLine"));
    }
    std::vector<seventhslide::model::BibleVerse> verses;
    for (int n = 16; n <= 20; ++n) {
        verses.push_back({.book = "John", .chapter = 3, .verse_num = n,
                          .text = "Verse " + std::to_string(n)});
    }
    const auto bible = facade.bible_repo()->import_bible("Test Bible", "", verses);
    REQUIRE(facade.bibles()->selectBible(bible));
    REQUIRE(facade.bibles()->resolveBibleRef(QStringLiteral("John 3"))
                .value(QStringLiteral("success"))
                .toBool());

    const auto images = dir / "media" / "images";
    for (const char* name : {"a.png", "b.png", "c.png", "d.png"}) {
        save_picture(images / name, {32, 18}, Qt::darkCyan);
        facade.media_repo()->upsert_file(seventhslide::db::MediaKind::Image, name, name);
    }
    facade.refresh_library();

    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    for (const auto id : lib.songs) {
        REQUIRE(rundown_adds::add_song(*facade.library_show().rundown(), id));
    }
    for (int r = 0; r < facade.library_show().rundown()->items()->rowCount(); ++r) {
        lib.items.push_back(
            rundown_row(facade, r, seventhslide::app::ServiceItemModel::ItemIdRole).toLongLong());
    }
    REQUIRE(lib.items.size() == 4);
    return lib;
}

/// A facade on ``build``'s library, made in ``dir``; ``lib`` holds its ids.
struct BuiltFacade : private QtBootstrap, app::SessionFacade {
    explicit BuiltFacade(const std::filesystem::path& dir) : lib(build(*this, dir)) {}

    const Library lib;
};

inline QSet<qint64> id_set(const QVariant& v)
{
    QSet<qint64> out;
    for (const auto& x : v.toList()) {
        out.insert(x.toLongLong());
    }
    return out;
}

inline QSet<qint64> ids(std::initializer_list<qint64> list)
{
    return QSet<qint64>(list.begin(), list.end());
}

/// A point inside ``view`` below its last row: empty space, where a marquee
/// starts. Read once the window is laid out (point_in).
inline QPoint below_rows(QQuickItem* view)
{
    return seventhslide::test::point_in(
        view, [](QSizeF size) { return QPointF(size.width() / 2, size.height() - 6); });
}


}  // namespace seventhslide::test::ui
