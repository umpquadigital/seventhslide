#include <catch2/catch_test_macros.hpp>

#include "db_test_helpers.hpp"
#include "facade_helpers.hpp"
#include "file_test_helpers.hpp"
#include "rundown_adds.hpp"

#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/signage/program.hpp>
#include <seventhslide/freeform/doc_edit.hpp>

#include <set>
#include <unordered_set>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide::test::rundown_adds;

namespace MediaKindQml = seventhslide::app::MediaKindQml;

using seventhslide::db::FreeformRepository;
using seventhslide::db::Database;
using seventhslide::db::MediaKind;
using seventhslide::db::MediaRepository;
using seventhslide::db::ServiceRepository;
using seventhslide::test::memory_library;
using seventhslide::test::MediaFacade;
using seventhslide::test::rundown_row;
using seventhslide::test::write_file;

namespace {

/// Native Freeform document with one image object and, optionally, an image
/// slide background.
nlohmann::json doc_with_image(const std::string& object_file, const std::string& bg_file = {})
{
    auto doc = seventhslide::freeform::make_document("Promo", {"Main"});
    auto& slide = doc.decks.front().slides.front();
    if (!object_file.empty()) {
        seventhslide::freeform::Object img;
        img.id = seventhslide::freeform::alloc_id(doc, 'o');
        img.type = seventhslide::freeform::ObjectType::Image;
        img.filename = object_file;
        slide.objects.push_back(img);
    }
    if (!bg_file.empty()) {
        slide.background.kind = seventhslide::freeform::SlideBackgroundKind::Image;
        slide.background.image = bg_file;
    }
    return doc.to_json();
}

[[nodiscard]] bool referenced(MediaRepository& media, const std::string& filename)
{
    return media.referenced_files(MediaKind::Image, {filename}).contains(filename);
}

/// A library with one service.
struct Library {
    Database db = memory_library();
    MediaRepository media{db};
    ServiceRepository services{db};
    FreeformRepository freeforms{db};
    std::int64_t sid = services.create_service("S");

    /// A library Freeform with this document; its id.
    std::int64_t add_freeform(nlohmann::json document)
    {
        seventhslide::model::FreeformItem item{.name = "Promo", .document = std::move(document)};
        return freeforms.create_item(item);
    }
};

}  // namespace

TEST_CASE_METHOD(Library, "referenced_files sees every place an image is shown", "[db][media][refs]")
{
    SECTION("image service item")
    {
        (void)services.add_item(sid, "image", {{"filename", "a.png"}});
        REQUIRE(referenced(media, "a.png"));
    }
    SECTION("freeform service item document: object and background")
    {
        (void)services.add_item(sid, "freeform", {{"document", doc_with_image("a.png")}});
        (void)services.add_item(sid, "freeform",
                                {{"document", doc_with_image({}, "/static/images/c.png")}});
        REQUIRE(referenced(media, "a.png"));
        REQUIRE(referenced(media, "c.png"));
    }
    SECTION("freeform library item")
    {
        (void)add_freeform(doc_with_image("a.png"));
        REQUIRE(referenced(media, "a.png"));
    }
    SECTION("a picture fill on any object")
    {
        auto doc = doc_with_image("a.png");
        doc["decks"][0]["slides"][0]["objects"][0]["fill_kind"] = "picture";
        doc["decks"][0]["slides"][0]["objects"][0]["fill_picture"] = {{"file", "f.png"}, {"fit", "cover"}};
        (void)add_freeform(doc);
        REQUIRE(referenced(media, "f.png"));
    }
    SECTION("other filenames and malformed rows do not count")
    {
        (void)services.add_item(sid, "image", {{"filename", "other.png"}});
        (void)services.add_item(sid, "image", {{"filename", nlohmann::json::array({"a.png"})}});
        (void)services.add_item(sid, "freeform", {{"document", "not-an-object"}});
        REQUIRE_FALSE(referenced(media, "a.png"));
    }
}

TEST_CASE_METHOD(Library, "retarget_file repoints every place referenced_files looks", "[db][media][refs]")
{
    const auto image = services.add_item(sid, "image", {{"filename", "a.png"}});
    const auto by_path = services.add_item(sid, "image", {{"filename", "images/a.png"}});
    const auto in_service = services.add_item(
        sid, "freeform", {{"document", doc_with_image("a.png", "/static/images/a.png")}});
    const auto other = services.add_item(sid, "image", {{"filename", "keep.png"}});
    const auto promo_id = add_freeform(doc_with_image("a.png"));
    const auto f1 = media.folders(MediaKind::Image).create("One");
    const auto f2 = media.folders(MediaKind::Image).create("Two");
    (void)media.add_folder_item(MediaKind::Image, f1, "b.png");
    (void)media.add_folder_item(MediaKind::Image, f1, "a.png");
    (void)media.add_folder_item(MediaKind::Image, f2, "a.png");

    // Two folder links, three service items, one library Freeform.
    CHECK(media.retarget_file(MediaKind::Image, "a.png", "n.webp") == 6);

    CHECK(services.get_item(image)->data["filename"] == "n.webp");
    // The path before the leaf stays.
    CHECK(services.get_item(by_path)->data["filename"] == "images/n.webp");
    const auto shown = services.get_item(in_service)->data["document"];
    CHECK(shown["decks"][0]["slides"][0]["objects"][0]["filename"] == "n.webp");
    CHECK(shown["decks"][0]["slides"][0]["background"]["image"] == "/static/images/n.webp");
    CHECK(services.get_item(other)->data["filename"] == "keep.png");
    CHECK(freeforms.get_item(promo_id)->document["decks"][0]["slides"][0]["objects"][0]["filename"]
          == "n.webp");
    // Each folder link keeps its place.
    const auto one = media.list_folder_filenames(MediaKind::Image, f1);
    REQUIRE(one.size() == 2);
    CHECK(one[0] == "b.png");
    CHECK(one[1] == "n.webp");
    CHECK(media.list_folder_filenames(MediaKind::Image, f2)[0] == "n.webp");
    REQUIRE_FALSE(referenced(media, "a.png"));

    // Nothing else uses it now.
    CHECK(media.retarget_file(MediaKind::Image, "a.png", "z.png") == 0);
}

TEST_CASE_METHOD(Library, "retarget_file repoints the service items that play a video or audio file",
                 "[db][media][refs]")
{
    const auto video = services.add_item(sid, "video", {{"filename", "a.mp4"}, {"title", "A"}});
    const auto audio = services.add_item(sid, "audio", {{"filename", "a.mp4"}});
    const auto f = media.folders(MediaKind::Video).create("Clips");
    (void)media.add_folder_item(MediaKind::Video, f, "a.mp4");

    CHECK(media.retarget_file(MediaKind::Video, "a.mp4", "n.webm") == 2);
    CHECK(services.get_item(video)->data["filename"] == "n.webm");
    // The title it was made with stays; so does another kind's item.
    CHECK(services.get_item(video)->data["title"] == "A");
    CHECK(services.get_item(audio)->data["filename"] == "a.mp4");
    CHECK(media.list_folder_filenames(MediaKind::Video, f)[0] == "n.webm");
}

TEST_CASE_METHOD(Library, "every media kind has its own folder tree", "[db][media][schema]")
{
    for (const auto kind : seventhslide::db::k_media_kinds) {
        INFO("kind " << static_cast<int>(kind));
        const auto root = media.folders(kind).create("Root");
        const auto child = media.folders(kind).create("Child", root);
        REQUIRE(media.add_folder_item(kind, root, "a.file") > 0);
        REQUIRE(media.add_folder_item(kind, child, "b.file") > 0);
        // The same file may be in two folders, but in each only once.
        const auto grandchild = media.folders(kind).create("Grand", child);
        REQUIRE(media.add_folder_item(kind, grandchild, "a.file") > 0);
        REQUIRE_THROWS(media.add_folder_item(kind, root, "a.file"));
        REQUIRE(media.list_folder_filenames(kind, root).size() == 1);

        // The other kinds see none of it.
        for (const auto other : seventhslide::db::k_media_kinds) {
            if (other != kind) {
                REQUIRE(media.folders(other).children(std::nullopt).empty());
                REQUIRE(media.list_linked_filenames(other).empty());
            }
        }

        REQUIRE(media.delete_folder_tree(kind, root).size() == 3);
        REQUIRE(media.folders(kind).children(std::nullopt).empty());
        REQUIRE_FALSE(media.folders(kind).get(child));
        REQUIRE_FALSE(media.folders(kind).get(grandchild));
        REQUIRE(media.list_linked_filenames(kind).empty());
    }
}

TEST_CASE_METHOD(Library, "Playback references answer per kind for a whole folder in one pass",
                 "[db][media][refs][audio]")
{
    auto add = [&](const char* type, const std::string& filename) {
        (void)services.add_item(sid, type, nlohmann::json{{"filename", filename}});
    };
    add("video", "used.mp4");
    add("video", "used.mp4");  // the same clip twice in one rundown
    add("video", "other.mp4");
    add("audio", "hymn.mp3");
    // An audio item named like a video is not a reference to that video.
    add("audio", "spare.mp4");

    const std::vector<std::string> asked{"used.mp4", "spare.mp4", "missing.mp4"};
    REQUIRE(media.referenced_files(MediaKind::Video, asked)
            == std::unordered_set<std::string>{"used.mp4"});
    REQUIRE(media.referenced_files(MediaKind::Video, {}).empty());

    REQUIRE(media.referenced_files(MediaKind::Audio, {"hymn.mp3", "used.mp4", "spare.mp4"})
            == std::unordered_set<std::string>{"hymn.mp3", "spare.mp4"});
}

TEST_CASE("Deleting images keeps files that a service or Freeform still shows", "[app][media][refs]")
{
    MediaFacade facade;
    const auto root = facade.media_root();
    auto* media = facade.media_repo();

    for (const char* fn : {"in-folder-item.png", "in-freeform.png", "orphan.png", "solo.png"}) {
        write_file(root / "images" / fn, "x");
        media->upsert_file(seventhslide::db::MediaKind::Image, fn, std::string("Nice ") + fn);
    }
    const auto folder = media->folders(MediaKind::Image).create("Pack");
    (void)media->add_folder_item(MediaKind::Image, folder, "in-folder-item.png");
    (void)media->add_folder_item(MediaKind::Image, folder, "orphan.png");

    const auto sid = facade.library()->createService(QStringLiteral("S"));
    REQUIRE(sid > 0);
    (void)facade.service_repo()->add_item(sid, "image", {{"filename", "in-folder-item.png"}});
    seventhslide::model::FreeformItem promo{.name = "Promo",
                                            .document = doc_with_image("in-freeform.png")};
    (void)facade.freeform_repo()->create_item(promo);

    auto* images = facade.media()->library(MediaKindQml::Image);
    SECTION("folder delete")
    {
        REQUIRE(images->deleteItems({}, {static_cast<qint64>(folder)}).isEmpty());
        REQUIRE(media->folders(MediaKind::Image).children(std::nullopt).empty());
        // Used by the rundown item: kept on disk, hidden, name kept.
        REQUIRE(std::filesystem::exists(root / "images" / "in-folder-item.png"));
        const auto kept = media->get_file(seventhslide::db::MediaKind::Image, "in-folder-item.png");
        REQUIRE(kept);
        REQUIRE_FALSE(kept->library_visible);
        REQUIRE(kept->display_name == "Nice in-folder-item.png");
        // Nothing uses it: gone from disk and registry.
        REQUIRE_FALSE(std::filesystem::exists(root / "images" / "orphan.png"));
        REQUIRE_FALSE(media->get_file(seventhslide::db::MediaKind::Image, "orphan.png"));
    }
    SECTION("single image used only by a Freeform library item")
    {
        REQUIRE(images->deleteItems({QStringLiteral("in-freeform.png")}, {}).isEmpty());
        REQUIRE(std::filesystem::exists(root / "images" / "in-freeform.png"));
        REQUIRE_FALSE(media->get_file(seventhslide::db::MediaKind::Image, "in-freeform.png")->library_visible);
    }
    SECTION("single unused image is removed")
    {
        REQUIRE(images->deleteItems({QStringLiteral("solo.png")}, {}).isEmpty());
        REQUIRE_FALSE(std::filesystem::exists(root / "images" / "solo.png"));
    }
}

TEST_CASE("Deleting a video folder hides a video a service plays until nothing does",
          "[app][media][refs]")
{
    MediaFacade facade;
    const auto root = facade.media_root();
    auto* media = facade.media_repo();

    write_file(root / "videos" / "used.mp4", "x");
    write_file(root / "videos" / "spare.mp4", "x");
    const auto folder = media->folders(MediaKind::Video).create("Clips");
    const auto nested = media->folders(MediaKind::Video).create("More", folder);
    (void)media->add_folder_item(MediaKind::Video, folder, "spare.mp4");
    (void)media->add_folder_item(MediaKind::Video, nested, "used.mp4");

    const auto sid = facade.library()->createService(QStringLiteral("S"));
    REQUIRE(sid > 0);
    REQUIRE(add_video(*facade.library_show().rundown(), QStringLiteral("used.mp4")));

    // The folders go; the video the service plays stays on disk, hidden.
    REQUIRE(facade.media()->library(MediaKindQml::Video)->deleteItems({}, {static_cast<qint64>(folder)}).isEmpty());
    REQUIRE(media->folders(MediaKind::Video).children(std::nullopt).empty());
    REQUIRE_FALSE(media->folders(MediaKind::Video).get(nested));
    REQUIRE(std::filesystem::exists(root / "videos" / "used.mp4"));
    REQUIRE_FALSE(media->get_file(MediaKind::Video, "used.mp4")->library_visible);
    REQUIRE_FALSE(std::filesystem::exists(root / "videos" / "spare.mp4"));

    // While the service plays it, a library opening keeps it.
    facade.media()->prune_hidden_files();
    REQUIRE(std::filesystem::exists(root / "videos" / "used.mp4"));

    // Once the rundown no longer plays it, the next opening removes it.
    const auto item_id =
        rundown_row(facade, 0, seventhslide::app::ServiceItemModel::ItemIdRole).toLongLong();
    REQUIRE(facade.library_show().rundown()->removeItems({item_id}).isEmpty());
    // Not while a folder holds it: another computer filed it there before it
    // heard that it was deleted.
    const auto kept = media->folders(MediaKind::Video).create("Kept");
    (void)media->add_folder_item(MediaKind::Video, kept, "used.mp4");
    facade.media()->prune_hidden_files();
    REQUIRE(std::filesystem::exists(root / "videos" / "used.mp4"));
    REQUIRE(media->list_folder_files(MediaKind::Video, kept).size() == 1);
    media->unlink_filename_from_folders(MediaKind::Video, "used.mp4");
    // Not from a library this computer only views.
    facade.set_read_only(true);
    facade.media()->prune_hidden_files();
    REQUIRE(std::filesystem::exists(root / "videos" / "used.mp4"));
    facade.set_read_only(false);
    facade.media()->prune_hidden_files();
    REQUIRE_FALSE(std::filesystem::exists(root / "videos" / "used.mp4"));
    REQUIRE_FALSE(media->get_file(MediaKind::Video, "used.mp4"));
}

TEST_CASE_METHOD(Library, "A file a signage program shows or plays is in use, and is replaced in it",
                 "[db][media][refs][signage]")
{
    seventhslide::db::SignageRepository programs(db);
    const auto program = programs.create_program(seventhslide::signage::new_program("Lobby", "UTC"));
    (void)programs.add_entry(
        program.id,
        {.item_type = "image", .data = seventhslide::model::image_item_data("lobby.png", "Lobby")});
    (void)programs.add_entry(
        program.id, {.item_type = "freeform",
                     .data = {{"name", "Notices"}, {"document", doc_with_image("in-slides.png")}}});
    (void)programs.add_entry(
        program.id,
        {.item_type = "video", .data = seventhslide::model::playback_item_data("loop.mp4", "Loop")});

    CHECK(referenced(media, "lobby.png"));
    CHECK(referenced(media, "in-slides.png"));
    CHECK(media.referenced_files(MediaKind::Video, {"loop.mp4"}).contains("loop.mp4"));

    // A file replaced is replaced in the program too.
    CHECK(media.retarget_file(MediaKind::Image, "lobby.png", "lobby2.png") == 1);
    CHECK(programs.list_entries(program.id).front().data.at("filename") == "lobby2.png");
    CHECK(media.retarget_file(MediaKind::Image, "in-slides.png", "in-slides2.png") == 1);
    CHECK(referenced(media, "in-slides2.png"));
    CHECK(media.retarget_file(MediaKind::Video, "loop.mp4", "loop2.mp4") == 1);
    CHECK(programs.list_entries(program.id).back().data.at("filename") == "loop2.mp4");
}

TEST_CASE_METHOD(Library, "A Freeform's video objects use their videos and their posters", "[db][media][refs][video]")
{
    auto doc = seventhslide::freeform::make_document("Clip", {"Main"});
    seventhslide::freeform::Object clip;
    clip.id = seventhslide::freeform::alloc_id(doc, 'o');
    clip.type = seventhslide::freeform::ObjectType::Video;
    clip.filename = "a.mp4";
    clip.video.poster = "still.png";
    doc.decks.front().slides.front().objects.push_back(clip);
    const auto id = add_freeform(doc.to_json());
    const auto in_service = services.add_item(sid, "freeform", {{"document", doc.to_json()}});

    // In use: the library's item and the service's copy of it.
    CHECK(media.referenced_files(MediaKind::Video, {"a.mp4", "b.mp4"})
          == std::unordered_set<std::string>{"a.mp4"});
    CHECK(referenced(media, "still.png"));

    // Renamed, each follows.
    CHECK(media.retarget_file(MediaKind::Video, "a.mp4", "b.mp4") == 2);
    CHECK(freeforms.get_item(id)->document["decks"][0]["slides"][0]["objects"][0]["filename"] == "b.mp4");
    CHECK(services.get_item(in_service)->data["document"]["decks"][0]["slides"][0]["objects"][0]["filename"]
          == "b.mp4");
    CHECK(media.referenced_files(MediaKind::Video, {"a.mp4"}).empty());
}

TEST_CASE_METHOD(Library, "referenced_files answers many names in one pass, with the statements of one",
                 "[db][media][refs]")
{
    for (int i = 0; i < 5; ++i) {
        const auto name = "p" + std::to_string(i) + ".png";
        (void)services.add_item(sid, "image", {{"filename", name}});
        (void)services.add_item(sid, "freeform", {{"document", doc_with_image("s" + name)}});
        (void)add_freeform(doc_with_image("l" + name));
    }
    std::vector<std::string> asked;
    for (int i = 0; i < 40; ++i) {
        for (const char* prefix : {"", "s", "l"}) {
            asked.push_back(prefix + ("p" + std::to_string(i) + ".png"));
        }
    }

    const auto before_one = db.statements_prepared();
    CHECK(media.referenced_files(MediaKind::Image, {"sp3.png"}) == std::unordered_set<std::string>{"sp3.png"});
    const auto for_one = db.statements_prepared() - before_one;
    const auto before_many = db.statements_prepared();
    const auto found = media.referenced_files(MediaKind::Image, asked);
    CHECK(db.statements_prepared() - before_many == for_one);
    CHECK(found.size() == 15);
    CHECK(found.contains("p4.png"));
    CHECK(found.contains("sp0.png"));
    CHECK(found.contains("lp2.png"));
    CHECK_FALSE(found.contains("p5.png"));
}

TEST_CASE_METHOD(Library, "own_media_named sees the files a document owns in the library and in every copy",
                 "[db][freeform][refs]")
{
    const std::string owner(32, 'a');
    const auto own = [&](const std::string& name) {
        return "/static/freeform_media/" + owner + "/" + name;
    };
    (void)add_freeform(doc_with_image(own("1234abcd-Library.png")));
    (void)services.add_item(sid, "freeform",
                            {{"document", doc_with_image(own("5678abcd-Copy.png"))}});
    (void)services.add_item(sid, "image", {{"filename", own("9abcabcd-Not-a-document.png")}});

    CHECK(seventhslide::db::own_media_named(db)
          == std::set<std::string, std::less<>>{owner + "/1234abcd-Library.png",
                                                owner + "/5678abcd-Copy.png"});
}
