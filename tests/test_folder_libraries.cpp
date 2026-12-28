// Every library tab has the same folder calls (FolderLibrary): the first test
// runs against all five (images, videos, audio, Freeform, web pages), each
// with rows of its own kind, keyed its own way.

#include <catch2/catch_test_macros.hpp>

#include "session_facade_fixture.hpp"
#include "refusals.hpp"
#include "folder_library.hpp"
#include "media_library.hpp"

#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/web_page.hpp>

#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>
#include <string>
#include <vector>

using seventhslide::app::FolderLibrary;
namespace MediaKindQml = seventhslide::app::MediaKindQml;
using seventhslide::db::MediaKind;
using seventhslide::test::facade::rows_of;
using seventhslide::app::refusal;

namespace {

/// One library tab, and how to put an item of its own kind in it: the item
/// is called ``name`` in the browser, and the key returned is what its
/// library moves it by.
struct Tab {
    const char* name;
    FolderLibrary* library;
    std::function<QVariant(const std::string& name)> add;
};

std::vector<Tab> tabs(SessionFacade& facade)
{
    const auto media_tab = [&facade](const char* tab, MediaKindQml::Kind kind, MediaKind db_kind,
                                     std::string ext) {
        return Tab{tab, facade.media()->library(kind),
                   [&facade, db_kind, ext](const std::string& name) {
                       const auto filename = name + ext;
                       facade.media_repo()->upsert_file(db_kind, filename, name);
                       return QVariant(QString::fromStdString(filename));
                   }};
    };
    return {
        media_tab("images", MediaKindQml::Image, MediaKind::Image, ".png"),
        media_tab("videos", MediaKindQml::Video, MediaKind::Video, ".mp4"),
        media_tab("audio", MediaKindQml::Audio, MediaKind::Audio, ".mp3"),
        {"Freeform", facade.freeformLibrary(),
         [&facade](const std::string& name) {
             seventhslide::model::FreeformItem item;
             item.name = name;
             return QVariant(static_cast<qint64>(facade.freeform_repo()->create_item(item)));
         }},
        {"web pages", facade.webLibrary(),
         [&facade](const std::string& name) {
             seventhslide::model::WebPage page{.name = name, .url = "https://example.com/" + name};
             return QVariant(static_cast<qint64>(facade.webLibrary()->repo()->create_item(page)));
         }},
    };
}

}  // namespace

TEST_CASE("Every library tab files its rows in folders by the same calls", "[app][folders]")
{
    MemoryFacade facade;

    for (auto& tab : tabs(facade)) {
        INFO("tab: " << tab.name);
        REQUIRE(tab.library != nullptr);
        auto& lib = *tab.library;
        const auto alpha = tab.add("Alpha");
        const auto bravo = tab.add("Bravo");

        // Folders: made where the browser is, renamed, listed.
        const auto hymns = lib.createFolder(QStringLiteral("Hymns"));
        const auto spare = lib.createFolder(QStringLiteral("Spare"));
        REQUIRE(hymns >= 0);
        CHECK(lib.renameFolder(spare, QStringLiteral("Seasonal")).isEmpty());
        CHECK(lib.renameFolder(spare, QStringLiteral("  ")) == refusal::name_required());
        CHECK(lib.browser()->entryIds(QStringLiteral("folder")).size() == 2);

        // Rows move in, all of them, and only into a folder there is.
        CHECK(lib.moveItems({bravo, alpha}, 9999) == refusal::folder_gone());
        CHECK(lib.moveItems({bravo, alpha}, hymns).isEmpty());
        lib.setFolder(hymns);
        CHECK(lib.folderId() == hymns);
        CHECK(lib.folderParentId() == -1);
        CHECK(rows_of(lib.browser()) == QStringList{"parent:..", "file:Bravo", "file:Alpha"});

        // In the order asked, by the browser's own ids.
        auto ids = lib.browser()->entryIds(QStringLiteral("file"));
        REQUIRE(ids.size() == 2);
        CHECK(lib.reorderItems(hymns, {ids[1], ids[0]}));
        CHECK(rows_of(lib.browser()) == QStringList{"parent:..", "file:Alpha", "file:Bravo"});

        // A search filters what the folder shows, and clears.
        lib.setSearch(QStringLiteral("brav"));
        CHECK(rows_of(lib.browser()) == QStringList{"file:Bravo"});
        lib.folderUp();
        CHECK(lib.folderId() == -1);
        CHECK(rows_of(lib.browser()).isEmpty());
        lib.setSearch(QStringLiteral("seas"));
        CHECK(rows_of(lib.browser()) == QStringList{"folder:Seasonal"});
        lib.setSearch({});

        // Folders move and reorder; the one shown going takes the browser up.
        CHECK(lib.reorderFolders(-1, {spare, hymns}));
        CHECK(rows_of(lib.browser()).mid(0, 2) == QStringList{"folder:Seasonal", "folder:Hymns"});
        CHECK(lib.moveFolder(spare, hymns).isEmpty());
        const auto inside_itself = QStringLiteral("A folder can’t go into itself, or into a folder inside it.");
        CHECK(lib.moveFolder(hymns, spare) == inside_itself);
        CHECK(lib.moveFolder(hymns, hymns) == inside_itself);
        CHECK(lib.moveFolder(spare, 9999) == refusal::folder_gone());
        CHECK(lib.moveFolder(9999, -1) == refusal::folder_gone());
        CHECK(lib.moveFolder(spare, -1).isEmpty());
        CHECK(lib.browser()->entryIds(QStringLiteral("folder")).size() == 2);
        CHECK(lib.moveFolder(spare, hymns).isEmpty());
        lib.setFolder(spare);
        const QSignalSpy told(&lib, &FolderLibrary::changed);
        CHECK(lib.deleteItems({}, {hymns}).isEmpty());
        CHECK(lib.folderId() == -1);
        CHECK_FALSE(told.isEmpty());
        CHECK(lib.browser()->entryIds(QStringLiteral("folder")).isEmpty());
        CHECK(lib.moveItems({}, spare) == refusal::folder_gone());  // went with it
        CHECK(lib.deleteItems({}, {-1}) == refusal::folder_gone());
    }
}

TEST_CASE("A library tab goes to a folder there is, and says nothing when nothing changed", "[app][folders]")
{
    MemoryFacade facade;
    auto& lib = *facade.freeformLibrary();
    const auto outer = lib.createFolder(QStringLiteral(" Outer "));
    lib.setFolder(outer);
    const auto inner = lib.createFolder(QStringLiteral("Inner"));
    lib.setFolder(inner);
    CHECK(lib.folderParentId() == outer);
    lib.setFolder(inner + 100);
    CHECK(lib.folderId() == inner);
    lib.setFolder(-1);
    CHECK(lib.folderId() == -1);
    CHECK(rows_of(lib.browser()) == QStringList{"folder:Outer"});

    const QSignalSpy told(&lib, &FolderLibrary::changed);
    lib.folderUp();
    CHECK(told.isEmpty());
    lib.setSearch(QStringLiteral("inn"));
    CHECK(told.count() == 1);
    lib.setSearch(QStringLiteral("inn"));
    CHECK(told.count() == 1);
    const QSignalSpy reset(lib.browser(), &MediaBrowserModel::modelReset);
    lib.setSearch(QStringLiteral("inn "));
    CHECK(reset.isEmpty());

    // Spaces are no search.
    lib.setFolder(outer);
    lib.setSearch(QStringLiteral("  "));
    CHECK(rows_of(lib.browser()) == QStringList{"parent:..", "folder:Inner"});

    CHECK(lib.createFolder(QStringLiteral("   ")) == -1);
    CHECK(lib.renameFolder(inner, QStringLiteral(" Hymns ")).isEmpty());
    CHECK(rows_of(lib.browser()) == QStringList{"parent:..", "folder:Hymns"});
    CHECK(lib.renameFolder(inner + 100, QStringLiteral("X")) == refusal::folder_gone());
    CHECK_FALSE(lib.reorderFolders(-1, {QStringLiteral("not an id")}));
}

TEST_CASE("A library tab lists nothing with no library open, and starts at the root of the next",
          "[app][folders]")
{
    MemoryFacade facade;
    auto& lib = *facade.freeformLibrary();
    const auto folder = lib.createFolder(QStringLiteral("Folder"));
    lib.setFolder(folder);

    facade.close_library();
    CHECK(lib.folderId() == -1);
    CHECK(rows_of(lib.browser()).isEmpty());
    lib.setFolder(folder);
    CHECK(lib.folderId() == -1);
    CHECK(lib.createFolder(QStringLiteral("Early")) == -1);
    CHECK(lib.renameFolder(folder, QStringLiteral("Early")) == refusal::no_library());
    CHECK(lib.moveFolder(folder, -1) == refusal::no_library());
    CHECK_FALSE(lib.reorderFolders(-1, {folder}));

    lib.setSearch(QStringLiteral("early"));
    REQUIRE(facade.open_memory_database());
    (void)lib.createFolder(QStringLiteral("Next"));
    CHECK(rows_of(lib.browser()) == QStringList{"folder:Next"});
}
