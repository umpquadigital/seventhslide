// A Freeform document's own pictures and videos (freeform/own_media.hpp):
// how they are named, taken in from elsewhere, and let go.

#include "file_test_helpers.hpp"
#include "test_temp_dir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/freeform/own_media.hpp>
#include <seventhslide/library/library.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ff = seventhslide::freeform;
namespace fs = std::filesystem;
using seventhslide::test::read_file;
using seventhslide::test::write_file;

namespace {

const std::string k_owner(32, 'a');
const std::string k_other(32, 'b');

/// A one-slide document with a picture object named ``picture``, a
/// background named ``background`` and a video object named ``video``.
[[nodiscard]] ff::Document document(const std::string& picture, const std::string& background,
                                    const std::string& video = {})
{
    auto doc = ff::make_document("Promo", {"out-main"});
    auto& slide = doc.decks[0].slides[0];
    slide.background.kind = ff::SlideBackgroundKind::Image;
    slide.background.image = background;
    ff::Object image;
    image.id = "pic";
    image.type = ff::ObjectType::Image;
    image.filename = picture;
    slide.objects.push_back(image);
    if (!video.empty()) {
        ff::Object clip;
        clip.id = "clip";
        clip.type = ff::ObjectType::Video;
        clip.filename = video;
        slide.objects.push_back(clip);
    }
    return doc;
}

}  // namespace

TEST_CASE("A document's own file is named by a URL that says whose it is", "[freeform][own-media]")
{
    const ff::OwnMedia file{k_owner, "1234abcd-Sunrise.jpg"};
    const auto url = ff::own_media_url(file);
    CHECK(url == "/static/freeform_media/" + k_owner + "/1234abcd-Sunrise.jpg");
    REQUIRE(ff::own_media_of(url));
    CHECK(*ff::own_media_of(url) == file);
    CHECK(ff::own_media_at(file.place()) == file);

    // A library file, a theme's background and a path that leaves the folder
    // are none of a document's.
    CHECK_FALSE(ff::own_media_of("ab12.png"));
    CHECK_FALSE(ff::own_media_of("/static/images/ab12.png"));
    CHECK_FALSE(ff::own_media_of("/static/theme_backgrounds/t1.image.ab12.png"));
    CHECK_FALSE(ff::own_media_of("/static/freeform_media/" + k_owner));
    CHECK_FALSE(ff::own_media_of("/static/freeform_media/../images/ab12.png"));
    CHECK_FALSE(ff::own_media_of("/static/freeform_media/" + k_owner + "/../x.png"));
    CHECK_FALSE(ff::own_media_of("/static/freeform_media/" + k_owner + "/a/b.png"));
    CHECK_FALSE(ff::own_media_of("/static/freeform_media/" + k_owner + "/my photo.png"));

    // Sync takes it as a file of its own, one folder down.
    CHECK(seventhslide::db::is_sync_media_path("freeform_media/" + file.place()));
    CHECK_FALSE(seventhslide::db::is_sync_media_path("freeform_media/" + file.name));
    CHECK_FALSE(seventhslide::db::is_sync_media_path("freeform_media/" + k_owner + "/a/b.png"));
    CHECK_FALSE(seventhslide::db::is_sync_media_path("images/" + file.place()));
}

TEST_CASE("A new own file is named for what it came in as", "[freeform][own-media]")
{
    const auto name = ff::new_own_media_name("Sunrise over the lake.JPG", ".JPG");
    INFO(name);
    CHECK(ff::is_own_media_part(name));
    CHECK(name.size() > 9);
    CHECK(name.substr(8) == "-Sunrise_over_the_lake.jpg");
    CHECK(ff::own_media_title(name) == "Sunrise over the lake.jpg");
    // Two of one title are two files.
    CHECK(ff::new_own_media_name("Sunrise.jpg", ".jpg") != ff::new_own_media_name("Sunrise.jpg", ".jpg"));

    // What a URL cannot carry is a gap; with nothing left, the name is its tag.
    const auto odd = ff::new_own_media_name("Café: \"Ünïcode\"?", ".png");
    INFO(odd);
    CHECK(ff::is_own_media_part(odd));
    // Only ASCII is kept, whatever the locale: a name reads the same anywhere.
    CHECK(ff::new_own_media_name("Café", ".png").substr(8) == "-Caf.png");
    const auto bare = ff::new_own_media_name("???", ".png");
    CHECK(bare.size() == 8 + 4);
    CHECK(ff::is_own_media_part(bare));
    // A name made elsewhere is shown as it is.
    CHECK(ff::own_media_title("photo.png") == "photo.png");
}

TEST_CASE("Taking a document's files makes each its owner's own", "[freeform][own-media]")
{
    const seventhslide::test::TempDir tmp;
    const auto& root = tmp.path;
    write_file(root / "images" / "ab12.png", "library picture");
    write_file(root / "theme_backgrounds" / "t1.image.cd34.png", "theme picture");
    const ff::OwnMedia others{k_other, "1234abcd-Clip.mp4"};
    write_file(ff::own_media_path(root, others), "another's video");

    auto doc = document("ab12.png", "/static/theme_backgrounds/t1.image.cd34.png",
                        ff::own_media_url(others));
    // The library's picture again, by its URL.
    doc.decks[0].slides[0].objects[0].fill.kind = seventhslide::canvas::FillKind::Picture;
    doc.decks[0].slides[0].objects[0].fill.picture.file = "/static/images/ab12.png";
    const int failed = ff::take_own_media(doc, k_owner, root, [](std::string_view ref, seventhslide::canvas::MediaRefKind) {
        return ref.starts_with("/static/theme_backgrounds/") ? std::string("Dawn") : std::string("Lilies.png");
    });
    CHECK(failed == 0);

    const auto& slide = doc.decks[0].slides[0];
    const auto picture = ff::own_media_of(slide.objects[0].filename);
    const auto fill = ff::own_media_of(slide.objects[0].fill.picture.file);
    const auto background = ff::own_media_of(slide.background.image);
    const auto video = ff::own_media_of(slide.objects[1].filename);
    REQUIRE(picture);
    REQUIRE(fill);
    REQUIRE(background);
    REQUIRE(video);
    for (const auto* f : {&*picture, &*fill, &*background, &*video}) {
        CHECK(f->owner == k_owner);
    }
    CHECK(read_file(ff::own_media_path(root, *picture)) == "library picture");
    CHECK(ff::own_media_title(picture->name) == "Lilies.png");
    CHECK(ff::own_media_title(background->name) == "Dawn.png");
    CHECK(read_file(ff::own_media_path(root, *background)) == "theme picture");
    // Another's file keeps its name; its bytes are the same.
    CHECK(video->name == others.name);
    CHECK(read_file(ff::own_media_path(root, *video)) == "another's video");
    // The originals stay where they were.
    CHECK(fs::exists(root / "images" / "ab12.png"));
    CHECK(fs::exists(ff::own_media_path(root, others)));

    // Taken again, nothing moves.
    const auto before = doc.to_json();
    CHECK(ff::take_own_media(doc, k_owner, root) == 0);
    CHECK(doc.to_json() == before);

    // A file not on this computer stays named as it was.
    auto waiting = document("not-here.png", "");
    CHECK(ff::take_own_media(waiting, k_owner, root) == 0);
    CHECK(waiting.decks[0].slides[0].objects[0].filename == "not-here.png");
}

TEST_CASE("A document names a library file by one name in one of three folders", "[freeform][own-media]")
{
    using seventhslide::canvas::MediaRefKind;
    struct Named {
        std::string ref;
        MediaRefKind kind;
        std::string_view folder;
        std::string_view name;
    };
    for (const auto& [ref, kind, folder, name] : std::vector<Named>{
             {"ab12.png", MediaRefKind::Picture, "images", "ab12.png"},
             {"ab12.mp4", MediaRefKind::Video, "videos", "ab12.mp4"},
             // Without a URL only the last name counts.
             {"../../ab12.png", MediaRefKind::Picture, "images", "ab12.png"},
             {"/etc/passwd", MediaRefKind::Picture, "images", "passwd"},
             {"C:\\Pictures\\ab12.png", MediaRefKind::Picture, "images", "ab12.png"},
             // A URL says the folder itself.
             {"/static/images/ab12.png", MediaRefKind::Video, "images", "ab12.png"},
             {"/static/videos/ab12.mp4", MediaRefKind::Picture, "videos", "ab12.mp4"},
             {"/static/theme_backgrounds/t1.png", MediaRefKind::Picture, "theme_backgrounds", "t1.png"},
         }) {
        CAPTURE(ref);
        const auto file = ff::library_file_of(ref, kind);
        REQUIRE(file);
        CHECK(file->folder == folder);
        CHECK(file->name == name);
    }

    const std::string own = "/static/freeform_media/" + k_owner;
    for (const std::string& ref : std::vector<std::string>{
             "", ".", "..", "images/", "images/..", "D:x.png",
             "/static/", "/static/images", "/static/images/", "/static/images/.", "/static/images/..",
             "/static/images/../fonts/x.ttf", "/static/images/a/b.png", "/static/images/a\\b.png",
             "/static/images/D:x.png", "/static/../x.png", "/static//x.png", "/static/Images/x.png",
             "/static/fonts/x.ttf", "/static/audio/x.mp3",
             // A document's own file, well named or not, is no library file.
             own + "/x.png", own + "/../x.png", own + "/my photo.png", "/static/freeform_media/x.png",
         }) {
        CAPTURE(ref);
        CHECK_FALSE(ff::library_file_of(ref, MediaRefKind::Picture));
        CHECK_FALSE(ff::library_file_of(ref, MediaRefKind::Video));
    }
}

TEST_CASE("A drive-relative name is never taken into a document", "[freeform][own-media]")
{
    // On Windows a name with a drive in it ("D:x.png") replaces the whole
    // path it is joined to, so it would reach outside the library. Elsewhere
    // the same names are plain files here, and are refused all the same, so
    // a document behaves alike on every computer.
    const seventhslide::test::TempDir tmp;
    const auto& root = tmp.path;
#if !defined(_WIN32)
    write_file(root / "images" / "D:x.png", "a file outside the library");
    write_file(root / "images" / "C:x.png", "a file outside the library");
    write_file(root / "videos" / "E:clip.mp4", "a file outside the library");
#endif
    auto doc = document("D:x.png", "/static/images/C:x.png", "E:clip.mp4");
    CHECK(ff::take_own_media(doc, k_owner, root) == 0);
    CHECK(doc.decks[0].slides[0].objects[0].filename == "D:x.png");
    CHECK(doc.decks[0].slides[0].background.image == "/static/images/C:x.png");
    CHECK(doc.decks[0].slides[0].objects[1].filename == "E:clip.mp4");
    CHECK_FALSE(fs::exists(ff::own_media_dir(root, k_owner)));
}

TEST_CASE("A media reference's file is found inside the media folder only", "[freeform][own-media]")
{
    const seventhslide::test::TempDir tmp;
    const auto root = tmp.path / "media";
    const auto outside = tmp.path / "outside";
    const ff::OwnMedia own{k_owner, "1234abcd-Lake.png"};
    const auto own_url = ff::own_media_url(own);
    write_file(root / "images" / "a.png", "a picture");
    write_file(ff::own_media_path(root, own), "a document's picture");
    write_file(root / "images" / "folder.png" / "x", "a file in a folder");
    write_file(outside / "a.png", "another a.png");
    write_file(outside / "b.png", "a file outside the media folder");
    fs::create_directories(root / "videos");
    const auto resolved = fs::weakly_canonical(root);
    const auto found = [&](std::string_view subdir, std::string_view filename) {
        return ff::media_file(root, resolved, subdir, filename);
    };

    CHECK(found("images", "a.png") == root / "images" / "a.png");
    CHECK(found("videos", own_url) == ff::own_media_path(root, own));
    CHECK(found("images", "missing.png").empty());
    CHECK(found("images", "folder.png").empty());

    // Only the last part of a name counts, wherever the rest leads.
    CHECK(found("images", "sub/a.png") == root / "images" / "a.png");
    CHECK(found("images", (outside / "a.png").string()) == root / "images" / "a.png");
    CHECK(found("videos", "../images/a.png").empty());
    CHECK(found("images", "/static/freeform_media/../images/a.png") == root / "images" / "a.png");
    CHECK(found("images", "../../outside/b.png").empty());
    for (const char* none : {"", ".", "..", "images/", "a.png/.."}) {
        CAPTURE(none);
        CHECK(found("images", none).empty());
    }

    // Nor does the folder asked for lead out.
    CHECK(found("../outside", "b.png").empty());
    CHECK(found(outside.string(), "b.png").empty());

    // With no folder asked for, or no media folder, nothing is found.
    for (const auto& name : {std::string("a.png"), own_url}) {
        CAPTURE(name);
        CHECK(found("", name).empty());
        CHECK(ff::media_file(root, {}, "images", name).empty());
    }
}

TEST_CASE("A link out of the media folder is not followed", "[freeform][own-media]")
{
    const seventhslide::test::TempDir tmp;
    const auto root = tmp.path / "media";
    write_file(root / "images" / "a.png", "a picture");
    write_file(tmp.path / "outside" / "b.png", "a file outside the media folder");
    const ff::OwnMedia linked{k_other, "b.png"};
    fs::create_directories(ff::own_media_dir(root, k_owner));
    std::error_code ec;
    fs::create_symlink(root / "images" / "a.png", root / "images" / "inside.png", ec);
    if (ec) {
        SKIP("No links here: " << ec.message());
    }
    fs::create_symlink(tmp.path / "outside" / "b.png", root / "images" / "out.png");
    fs::create_directory_symlink(tmp.path / "outside", ff::own_media_dir(root, linked.owner));
    fs::create_directory_symlink(root, tmp.path / "way-in");

    const auto resolved = fs::weakly_canonical(root);
    CHECK(ff::media_file(root, resolved, "images", "inside.png") == root / "images" / "inside.png");
    CHECK(ff::media_file(root, resolved, "images", "out.png").empty());
    REQUIRE(fs::is_regular_file(ff::own_media_path(root, linked)));
    CHECK(ff::media_file(root, resolved, "images", ff::own_media_url(linked)).empty());
    // A media folder that is itself reached by a link is searched as named.
    const auto way_in = tmp.path / "way-in";
    CHECK(ff::media_file(way_in, resolved, "images", "a.png") == way_in / "images" / "a.png");
}

TEST_CASE("An owner's files no document names go", "[freeform][own-media]")
{
    const seventhslide::test::TempDir tmp;
    const auto& root = tmp.path;
    const ff::OwnMedia kept{k_owner, "1111aaaa-Kept.png"};
    const ff::OwnMedia shared{k_owner, "2222bbbb-Shared.png"};
    const ff::OwnMedia dropped{k_owner, "3333cccc-Dropped.png"};
    for (const auto& f : {kept, shared, dropped}) {
        write_file(ff::own_media_path(root, f), f.name);
    }
    // A file an import is still copying is no one's to take.
    const auto staging = seventhslide::library::staging_path(ff::own_media_dir(root, k_owner));
    write_file(staging, "half");
    // Nor one sync is still fetching, or a write's temp file.
    const auto fetching = ff::own_media_dir(root, k_owner) / "4444dddd-Coming.png.part";
    write_file(fetching, "some");
    const auto writing = ff::own_media_dir(root, k_owner) / "x.tmp";
    write_file(writing, "some");

    // The item names one; a service's copy of it, another.
    std::set<std::string, std::less<>> named;
    ff::note_own_media(document(ff::own_media_url(kept), "").to_json(), named);
    ff::note_own_media(document("library.png", ff::own_media_url(shared)).to_json(), named);
    CHECK(named == std::set<std::string, std::less<>>{kept.place(), shared.place()});

    CHECK(ff::remove_unnamed_own_media(root, k_owner, named) == 1);
    CHECK(fs::exists(ff::own_media_path(root, kept)));
    CHECK(fs::exists(ff::own_media_path(root, shared)));
    CHECK_FALSE(fs::exists(ff::own_media_path(root, dropped)));
    CHECK(fs::exists(staging));
    CHECK(fs::exists(fetching));
    CHECK(fs::exists(writing));

    // Once nothing is named, the folder goes too.
    fs::remove(staging);
    fs::remove(fetching);
    fs::remove(writing);
    CHECK(ff::remove_unnamed_own_media(root, k_owner, {}) == 2);
    CHECK_FALSE(fs::exists(ff::own_media_dir(root, k_owner)));
}

TEST_CASE("A fill that is not a picture keeps no file of its own", "[freeform][own-media]")
{
    const seventhslide::test::TempDir tmp;
    const auto& root = tmp.path;
    write_file(root / "images" / "ab12.png", "library picture");
    const ff::OwnMedia left{k_owner, "1111aaaa-Left.png"};
    write_file(ff::own_media_path(root, left), left.name);

    // A box whose fill was a picture before it was a colour.
    auto doc = document("", "");
    auto& box = doc.decks[0].slides[0].objects[0];
    box.type = ff::ObjectType::Text;
    box.fill.color = "#123456";
    box.fill.picture.file = "ab12.png";
    CHECK(ff::take_own_media(doc, k_owner, root) == 0);
    CHECK(box.fill.picture.file == "ab12.png");
    CHECK_FALSE(fs::exists(ff::own_media_dir(root, k_owner) / "ab12.png"));

    // Stored naming one of its owner's files: the file is no one's, and goes.
    auto stored = document("", "").to_json();
    stored["decks"][0]["slides"][0]["objects"][0] = {
        {"id", "box"},
        {"type", "text"},
        {"fill", "#123456"},
        {"fill_picture", {{"file", ff::own_media_url(left)}, {"fit", "cover"}}}};
    std::set<std::string, std::less<>> named;
    ff::note_own_media(stored, named);
    CHECK(named.empty());
    CHECK(ff::remove_unnamed_own_media(root, k_owner, named) == 1);
    CHECK_FALSE(fs::exists(ff::own_media_path(root, left)));
}
