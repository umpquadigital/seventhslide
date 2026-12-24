// A Freeform item's pictures and videos are its own, never the library's:
// brought in from the editor, kept while a document names them, and gone once
// none does.

#include "session_facade_fixture.hpp"

#include "freeform_library_controller.hpp"
#include "media_controller.hpp"
#include "media_import_helpers.hpp"
#include "pixel_compare.hpp"
#include "programs_controller.hpp"
#include "rundown_adds.hpp"
#include "rundown_controller.hpp"
#include "schedule_controller.hpp"
#include "slide_edit_session.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/signage/copy.hpp>
#include <seventhslide/signage/program.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/model/library.hpp>

#include <QImage>

#include <filesystem>
#include <string>
#include <utility>

using namespace seventhslide::test::rundown_adds;

using namespace seventhslide::test::facade;
namespace MediaKindQml = seventhslide::app::MediaKindQml;
using seventhslide::db::MediaKind;
namespace ff = seventhslide::freeform;
namespace fs = std::filesystem;

namespace {

/// A picture on the disk outside the library, as an operator picks one.
[[nodiscard]] fs::path picture_on_disk(const fs::path& dir, const std::string& name, Qt::GlobalColor colour)
{
    fs::create_directories(dir);
    QImage image(32, 18, QImage::Format_RGB32);
    image.fill(colour);
    const auto path = dir / name;
    REQUIRE(image.save(QString::fromStdString(path.string())));
    return path;
}

/// Bring ``path`` into the open item from the editor; the URL it is named by.
[[nodiscard]] std::string import_into_open_item(SessionFacade& facade, const fs::path& path)
{
    const auto id = facade.slideEdit()->importMedia(false, QString::fromStdString(path.string()));
    const auto result = seventhslide::test::wait_for_import(*facade.media(), id);
    INFO(result.value(QStringLiteral("errors")).toStringList().join(QStringLiteral("; ")).toStdString());
    REQUIRE(result.value(QStringLiteral("ok")).toBool());
    const auto names = result.value(QStringLiteral("filenames")).toStringList();
    REQUIRE(names.size() == 1);
    return names.front().toStdString();
}

[[nodiscard]] std::string uid_of(SessionFacade& facade, qint64 id)
{
    const auto item = facade.freeform_repo()->get_item(id);
    REQUIRE(item);
    REQUIRE_FALSE(item->uid.empty());
    return item->uid;
}

/// Whether ``path`` goes as ``tidy`` runs, until it has. The thumbnails made
/// for a file after its import may still be reading it, and Windows keeps a
/// file that is being read; a later tidying takes it then.
template <typename Tidy>
[[nodiscard]] bool goes(const fs::path& path, const Tidy& tidy)
{
    return seventhslide::test::wait_until([&] {
        tidy();
        return !fs::exists(path);
    }, 5000);
}

/// Whether ``path`` goes as the library's openings prune it.
[[nodiscard]] bool pruned(SessionFacade& facade, const fs::path& path)
{
    return goes(path, [&] { facade.freeformLibrary()->prune_own_media(); });
}

void name_picture(SessionFacade& facade, const std::string& url)
{
    auto* edit = facade.slideEdit();
    REQUIRE(edit->slides()->setBackground(QStringLiteral("image"), QString::fromStdString(url)).isEmpty());
}

}  // namespace

TEST_CASE("A picture brought into a Freeform item is its own, not the library's", "[app][freeform][own-media]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const seventhslide::test::TempDir tmp;
    fs::create_directories(tmp.path / "media");
    facade.set_media_root(tmp.path / "media");
    const auto picked = picture_on_disk(tmp.path / "Pictures", "Sunrise over the lake.png", Qt::red);

    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Welcome"));
    REQUIRE(id >= 0);
    const auto owner = uid_of(facade, id);
    auto* edit = facade.slideEdit();
    REQUIRE(edit->openFreeform(id));
    const auto url = import_into_open_item(facade, picked);
    const auto own = ff::own_media_of(url);
    REQUIRE(own);
    CHECK(own->owner == owner);
    CHECK(fs::exists(ff::own_media_path(facade.media_root(), *own)));

    // The library has nothing new: no file, no row.
    CHECK(facade.media_repo()->list_files(MediaKind::Image, false).empty());
    CHECK_FALSE(fs::exists(facade.media_root() / "images" / own->name));
    // The editor calls it what it was, and shows it.
    const auto qurl = QString::fromStdString(url);
    CHECK(facade.media()->mediaFileDisplayName(MediaKindQml::Image, qurl)
          == QStringLiteral("Sunrise over the lake.png"));
    CHECK_FALSE(facade.media()->mediaFileUrl(MediaKindQml::Image, qurl).isEmpty());
    CHECK(facade.media()->mediaThumbUrl(MediaKindQml::Image, qurl).startsWith(QStringLiteral("image://mediathumb/")));
    CHECK(facade.media()->resolve_media_path(QStringLiteral("images"), qurl)
          == ff::own_media_path(facade.media_root(), *own));

    // Saved, it stays with the item.
    name_picture(facade, url);
    REQUIRE(edit->save().isEmpty());
    const auto saved = facade.freeformLibrary()->load_freeform_document(id);
    REQUIRE(saved);
    CHECK(saved->decks[0].slides[0].background.image == url);
    CHECK(fs::exists(ff::own_media_path(facade.media_root(), *own)));
}

TEST_CASE("A picture brought in and not kept goes when the editor closes", "[app][freeform][own-media]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const seventhslide::test::TempDir tmp;
    fs::create_directories(tmp.path / "media");
    facade.set_media_root(tmp.path / "media");
    const auto picked = picture_on_disk(tmp.path / "Pictures", "Unused.png", Qt::blue);

    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Draft"));
    auto* edit = facade.slideEdit();
    REQUIRE(edit->openFreeform(id));
    const auto own = ff::own_media_of(import_into_open_item(facade, picked));
    REQUIRE(own);
    const auto path = ff::own_media_path(facade.media_root(), *own);
    REQUIRE(fs::exists(path));
    edit->cancel();
    CHECK_FALSE(fs::exists(path));
    // The picture it came from is the operator's still.
    CHECK(fs::exists(picked));
}

TEST_CASE("An item's own files go with it, but for those a service's copy shows", "[app][freeform][own-media]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const seventhslide::test::TempDir tmp;
    fs::create_directories(tmp.path / "media");
    facade.set_media_root(tmp.path / "media");

    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Notices"));
    auto* edit = facade.slideEdit();
    REQUIRE(edit->openFreeform(id));
    const auto url = import_into_open_item(facade, picture_on_disk(tmp.path / "in", "Notice.png", Qt::green));
    name_picture(facade, url);
    REQUIRE(edit->save().isEmpty());
    const auto own = ff::own_media_of(url);
    REQUIRE(own);

    // A copy of it is its own, with its own files.
    const auto copy = facade.freeformLibrary()->duplicateItem(id);
    REQUIRE(copy >= 0);
    const auto copied = facade.freeformLibrary()->load_freeform_document(copy);
    REQUIRE(copied);
    const auto copy_own = ff::own_media_of(copied->decks[0].slides[0].background.image);
    REQUIRE(copy_own);
    CHECK(copy_own->owner == uid_of(facade, copy));
    CHECK(copy_own->owner != own->owner);
    CHECK(fs::exists(ff::own_media_path(facade.media_root(), *copy_own)));

    // A service's copy of the item names the item's file.
    const auto service = facade.library()->createService(QStringLiteral("Sunday"));
    REQUIRE(service > 0);
    const auto item = facade.freeform_repo()->get_item(id);
    REQUIRE(item);
    const auto row = facade.service_repo()->add_item(service, seventhslide::model::k_item_type_freeform,
                                                     seventhslide::model::freeform_item_data(*item));

    REQUIRE(facade.freeformLibrary()->deleteItems({id}, {}).isEmpty());
    CHECK(fs::exists(ff::own_media_path(facade.media_root(), *own)));
    // The row gone too, the next opening of the library takes the file.
    REQUIRE(facade.service_repo()->remove_item(row));
    CHECK(pruned(facade, ff::own_media_path(facade.media_root(), *own)));
    // The copy keeps its own.
    CHECK(fs::exists(ff::own_media_path(facade.media_root(), *copy_own)));
    REQUIRE(facade.freeformLibrary()->deleteItems({copy}, {}).isEmpty());
    CHECK(pruned(facade, ff::own_media_dir(facade.media_root(), copy_own->owner)));
}

TEST_CASE("An item's own files a signage program's copy shows stay, opening after opening",
          "[app][freeform][own-media][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const seventhslide::test::TempDir tmp;
    fs::create_directories(tmp.path / "media");
    facade.set_media_root(tmp.path / "media");

    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Notices"));
    auto* edit = facade.slideEdit();
    REQUIRE(edit->openFreeform(id));
    const auto url = import_into_open_item(facade, picture_on_disk(tmp.path / "in", "Notice.png", Qt::green));
    name_picture(facade, url);
    REQUIRE(edit->save().isEmpty());
    const auto own = ff::own_media_of(url);
    REQUIRE(own);

    // A program's entry is a copy of the item, its slides on the program's
    // output, naming the item's file.
    seventhslide::db::SignageRepository programs(*facade.open_library().database());
    const auto program = programs.create_program(seventhslide::signage::new_program("Lobby", "UTC"));
    const auto item = facade.freeform_repo()->get_item(id);
    REQUIRE(item);
    auto copy = seventhslide::signage::copy_for_program(
        seventhslide::model::k_item_type_freeform, seventhslide::model::freeform_item_data(*item),
        facade.library_show().session().outputs(), program.outputs);
    INFO(copy.refusal);
    REQUIRE(copy.data);
    seventhslide::model::SignageEntry entry;
    entry.item_type = std::string(seventhslide::model::k_item_type_freeform);
    entry.data = std::move(*copy.data);
    const auto stored = programs.add_entry(program.id, entry);
    CHECK(stored.data.dump().find(url) != std::string::npos);

    // The item gone, and the library opened again, the file stays.
    REQUIRE(facade.freeformLibrary()->deleteItems({id}, {}).isEmpty());
    facade.freeformLibrary()->prune_own_media();
    CHECK(fs::exists(ff::own_media_path(facade.media_root(), *own)));

    // The entry gone too, the next opening takes it.
    REQUIRE(programs.remove_entry(stored.id));
    CHECK(pruned(facade, ff::own_media_path(facade.media_root(), *own)));
}

TEST_CASE("A picture brought into a schedule entry's Freeform copy is the entry's own",
          "[app][freeform][own-media][signage]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const seventhslide::test::TempDir tmp;
    fs::create_directories(tmp.path / "media");
    facade.set_media_root(tmp.path / "media");
    const auto kept_pick = picture_on_disk(tmp.path / "Pictures", "Lobby.png", Qt::green);
    const auto dropped_pick = picture_on_disk(tmp.path / "Pictures", "Draft.png", Qt::blue);

    const auto item = facade.freeformLibrary()->createFreeform(QStringLiteral("Welcome"));
    REQUIRE(item >= 0);
    const auto made = facade.programs()->createProgram(QStringLiteral("Lobby"));
    const auto program = made.value(QStringLiteral("id")).toLongLong();
    REQUIRE(facade.openProgram(program).isEmpty());
    auto& show = *facade.other_show();
    REQUIRE(add_freeform(*show.rundown(), item));
    const auto entry = seventhslide::db::SignageRepository(*facade.open_library().database())
                           .list_entries(program)
                           .front();

    // Brought in and kept: the entry's, by its uid, never the item's.
    auto* edit = facade.slideEdit();
    REQUIRE(edit->openEntry(show.schedule(), entry.id));
    const auto url = import_into_open_item(facade, kept_pick);
    const auto own = ff::own_media_of(url);
    REQUIRE(own);
    CHECK(own->owner == entry.uid);
    CHECK(own->owner != uid_of(facade, item));
    name_picture(facade, url);
    REQUIRE(edit->save().isEmpty());
    CHECK(fs::exists(ff::own_media_path(facade.media_root(), *own)));

    // Brought in and not kept: gone when the editor closes; the kept one
    // stays.
    REQUIRE(edit->openEntry(show.schedule(), entry.id));
    const auto dropped = ff::own_media_of(import_into_open_item(facade, dropped_pick));
    REQUIRE(dropped);
    const auto dropped_path = ff::own_media_path(facade.media_root(), *dropped);
    REQUIRE(fs::exists(dropped_path));
    edit->cancel();
    const auto open_and_close = [&] {
        if (edit->openEntry(show.schedule(), entry.id)) {
            edit->cancel();
        }
    };
    CHECK(goes(dropped_path, open_and_close));
    CHECK(fs::exists(ff::own_media_path(facade.media_root(), *own)));
}

// Deleted together, an item and a folder holding another take both items'
// own files with them.
TEST_CASE("Items deleted with a folder take their own files with them", "[app][freeform][own-media]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const seventhslide::test::TempDir tmp;
    fs::create_directories(tmp.path / "media");
    facade.set_media_root(tmp.path / "media");
    auto* library = facade.freeformLibrary();
    auto* edit = facade.slideEdit();
    const auto with_picture = [&](const char* name, Qt::GlobalColor colour) {
        const auto id = library->createFreeform(QString::fromLatin1(name));
        REQUIRE(edit->openFreeform(id));
        const auto url = import_into_open_item(
            facade, picture_on_disk(tmp.path / "in", std::string(name) + ".png", colour));
        name_picture(facade, url);
        REQUIRE(edit->save().isEmpty());
        edit->cancel();
        const auto own = ff::own_media_of(url);
        REQUIRE(own);
        REQUIRE(fs::exists(ff::own_media_path(facade.media_root(), *own)));
        return std::pair{id, *own};
    };
    const auto [loose, loose_own] = with_picture("Loose", Qt::green);
    const auto [filed, filed_own] = with_picture("Filed", Qt::blue);
    const auto folder = library->createFolder(QStringLiteral("Folder"));
    REQUIRE(folder >= 0);
    REQUIRE(library->moveItems({QVariant::fromValue(filed)}, folder).isEmpty());

    REQUIRE(library->deleteItems({QVariant::fromValue(loose)}, {QVariant::fromValue(folder)})
                .isEmpty());
    CHECK(pruned(facade, ff::own_media_dir(facade.media_root(), loose_own.owner)));
    CHECK(pruned(facade, ff::own_media_dir(facade.media_root(), filed_own.owner)));
}

TEST_CASE("A library picture an item names is copied in as its own when it is saved", "[app][freeform][own-media]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const seventhslide::test::TempDir tmp;
    fs::create_directories(tmp.path / "media");
    facade.set_media_root(tmp.path / "media");
    const auto media_dir = facade.media_root();
    (void)picture_on_disk(media_dir / "images", "ab12.png", Qt::yellow);
    facade.media_repo()->upsert_file(MediaKind::Image, "ab12.png", "Lilies.png");

    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Easter"));
    auto doc = facade.freeformLibrary()->load_freeform_document(id);
    REQUIRE(doc);
    auto& background = doc->decks[0].slides[0].background;
    background.kind = ff::SlideBackgroundKind::Image;
    background.image = "ab12.png";
    REQUIRE(facade.freeformLibrary()->commit_freeform_document(id, *doc).isEmpty());

    const auto saved = facade.freeformLibrary()->load_freeform_document(id);
    REQUIRE(saved);
    const auto own = ff::own_media_of(saved->decks[0].slides[0].background.image);
    REQUIRE(own);
    CHECK(own->owner == uid_of(facade, id));
    CHECK(ff::own_media_title(own->name) == "Lilies.png");
    CHECK(fs::exists(ff::own_media_path(media_dir, *own)));
    // The library's picture is the library's still, and only it lists it.
    CHECK(fs::exists(media_dir / "images" / "ab12.png"));
    CHECK(facade.media_repo()->list_files(MediaKind::Image, false).size() == 1);
}

TEST_CASE("A live item shows its own files, and keeps them while it is live", "[app][freeform][own-media]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const seventhslide::test::TempDir tmp;
    fs::create_directories(tmp.path / "media");
    facade.set_media_root(tmp.path / "media");
    const auto media_dir = facade.media_root();
    (void)picture_on_disk(media_dir / "images", "cd34.png", Qt::cyan);
    facade.media_repo()->upsert_file(MediaKind::Image, "cd34.png", "Banner.png");

    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Live"));
    REQUIRE(facade.library_show().live()->playFreeform(id));
    auto doc = facade.freeformLibrary()->load_freeform_document(id);
    REQUIRE(doc);
    auto& background = doc->decks[0].slides[0].background;
    background.kind = ff::SlideBackgroundKind::Image;
    background.image = "cd34.png";
    REQUIRE(facade.freeformLibrary()->commit_freeform_document(id, *doc).isEmpty());

    // The outputs show what was stored: the item's own copy, not the library's.
    const auto& live = facade.library_show().session().focused_stack().program.freeform();
    REQUIRE(live.library_id == id);
    const auto own = ff::own_media_of(live.document.decks[0].slides[0].background.image);
    REQUIRE(own);
    CHECK(own->owner == uid_of(facade, id));

    // Deleted while it is live, its files stay until it leaves the screen.
    REQUIRE(facade.freeformLibrary()->deleteItems({id}, {}).isEmpty());
    CHECK(fs::exists(ff::own_media_path(media_dir, *own)));
    facade.library_show().stacks()->clearAllStacks();
    facade.freeformLibrary()->prune_own_media();
    CHECK_FALSE(fs::exists(ff::own_media_path(media_dir, *own)));
}

TEST_CASE("Images and image folders saved as Freeform show as they play", "[app][freeform][own-media]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    facade.set_outputs({make_main()});
    const seventhslide::test::TempDir tmp;
    fs::create_directories(tmp.path / "media");
    facade.set_media_root(tmp.path / "media");
    const auto media_dir = facade.media_root();
    // Wide, tall and square, so each is letterboxed its own way.
    const auto picture = [&](const char* name, QSize size, Qt::GlobalColor left, Qt::GlobalColor right) {
        fs::create_directories(media_dir / "images");
        QImage image(size, QImage::Format_RGB32);
        image.fill(left);
        for (int y = 0; y < size.height(); ++y) {
            for (int x = size.width() / 2; x < size.width(); ++x) {
                image.setPixelColor(x, y, right);
            }
        }
        REQUIRE(image.save(QString::fromStdString((media_dir / "images" / name).string())));
        facade.media_repo()->upsert_file(MediaKind::Image, name, name);
    };
    picture("wide.png", {400, 100}, Qt::red, Qt::blue);
    picture("tall.png", {90, 300}, Qt::green, Qt::yellow);
    picture("loose.png", {200, 200}, Qt::cyan, Qt::white);
    const auto folder = facade.media_repo()->folders(MediaKind::Image).create("Set");
    (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder, "wide.png");
    (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder, "tall.png");
    const auto empty = facade.media_repo()->folders(MediaKind::Image).create("Empty");
    facade.refresh_library();

    const auto result = facade.saveImagesAsFreeform({QStringLiteral("loose.png")},
                                                    {QVariant::fromValue<qint64>(folder)},
                                                    QStringLiteral(" Set (edit) "));
    REQUIRE(result.value(QStringLiteral("error")).toString().isEmpty());
    const auto id = result.value(QStringLiteral("id")).toLongLong();
    REQUIRE(id >= 0);
    const auto doc = facade.freeformLibrary()->load_freeform_document(id);
    REQUIRE(doc);
    CHECK(doc->name == "Set (edit)");
    REQUIRE(doc->decks.size() == 1);
    REQUIRE(doc->decks[0].slides.size() == 3);

    auto* live = facade.library_show().live();
    const auto out = QString::fromStdString(facade.library_show().session().primary_output()->id);
    const auto shown = [&](int slide) {
        QImage last;
        // Its picture is decoded off this thread: until it is in, black.
        REQUIRE(seventhslide::test::wait_until([&] {
            last = facade.library_show().outputPreviews()->render_output_preview(out, QSize(320, 180), slide);
            return !last.isNull() && !seventhslide::test::near_black(last.pixel(160, 90), 12);
        }, 5000));
        return last;
    };
    const char* order[] = {"wide.png", "tall.png", "loose.png"};
    for (int i = 0; i < 3; ++i) {
        INFO(order[i]);
        // The item's own copy, called what the library calls it.
        const auto own = ff::own_media_of(doc->decks[0].slides[static_cast<std::size_t>(i)].objects.at(0).filename);
        REQUIRE(own);
        CHECK(own->owner == uid_of(facade, id));
        CHECK(ff::own_media_title(own->name) == order[i]);
        REQUIRE(live->playImage(QString::fromUtf8(order[i]), true));
        const auto played = shown(-1);
        REQUIRE(live->playFreeform(id, true));
        CHECK(seventhslide::test::mean_abs_diff(played, shown(i)) < 0.5);
    }

    // What is not there is refused, and nothing is made.
    const auto items = facade.freeform_repo()->list_items().size();
    const auto refused = [&](const QStringList& files, const QVariantList& folders) {
        const auto r = facade.saveImagesAsFreeform(files, folders, QStringLiteral("No"));
        CHECK(r.value(QStringLiteral("id")).toLongLong() == -1);
        return !r.value(QStringLiteral("error")).toString().isEmpty();
    };
    CHECK(refused({}, {QVariant::fromValue<qint64>(empty)}));
    CHECK(refused({}, {QVariant::fromValue<qint64>(9999)}));
    CHECK(refused({QStringLiteral("gone.png")}, {}));
    CHECK(facade.freeform_repo()->list_items().size() == items);
}
