// The one set of browse rules the operator console and the phone remote share.
// The root rule in particular - only unfiled files show there - is easy to get
// subtly wrong.

#include <catch2/catch_test_macros.hpp>

#include "db_test_helpers.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/media_listing.hpp>
#include <seventhslide/db/media_repository.hpp>

#include <QSqlQuery>
#include <QString>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using seventhslide::db::Database;
using seventhslide::db::is_media_filename;
using seventhslide::db::list_media;
using seventhslide::db::MediaKind;
using seventhslide::db::MediaRepository;
using seventhslide::test::memory_library;

namespace {

std::vector<std::string> filenames(const seventhslide::db::MediaListing& listing)
{
    std::vector<std::string> out;
    out.reserve(listing.files.size());
    for (const auto& f : listing.files) {
        out.push_back(f.filename);
    }
    return out;
}

std::vector<std::string> folder_names(const seventhslide::db::MediaListing& listing)
{
    std::vector<std::string> out;
    out.reserve(listing.folders.size());
    for (const auto& f : listing.folders) {
        out.push_back(f.name);
    }
    return out;
}

} // namespace

TEST_CASE("extension predicates accept the pipeline's formats, any case", "[media][listing]")
{
    REQUIRE(is_media_filename(MediaKind::Image, "photo.JPG"));
    REQUIRE(is_media_filename(MediaKind::Image, "a.b.png"));
    REQUIRE_FALSE(is_media_filename(MediaKind::Image, "clip.mp4"));
    REQUIRE_FALSE(is_media_filename(MediaKind::Image, "noextension"));

    REQUIRE(is_media_filename(MediaKind::Video, "clip.MOV"));
    REQUIRE(is_media_filename(MediaKind::Video, "clip.mkv"));
    REQUIRE_FALSE(is_media_filename(MediaKind::Video, "photo.png"));
    REQUIRE_FALSE(is_media_filename(MediaKind::Video, "noextension"));

    REQUIRE(is_media_filename(MediaKind::Audio, "hymn.MP3"));
    REQUIRE(is_media_filename(MediaKind::Audio, "pad.flac"));
    REQUIRE(is_media_filename(MediaKind::Audio, "take.m4a"));
    REQUIRE_FALSE(is_media_filename(MediaKind::Audio, "clip.mp4"));
    REQUIRE_FALSE(is_media_filename(MediaKind::Audio, "photo.png"));

    // An Ogg file can hold either, so both kinds take it.
    REQUIRE(is_media_filename(MediaKind::Video, "x.ogg"));
    REQUIRE(is_media_filename(MediaKind::Audio, "x.ogg"));

    REQUIRE(seventhslide::db::is_any_media_filename("a.png"));
    REQUIRE(seventhslide::db::is_any_media_filename("a.wav"));
    REQUIRE_FALSE(seventhslide::db::is_any_media_filename("notes.txt"));
}

TEST_CASE("images: the root lists only unfiled files", "[media][listing]")
{
    Database db = memory_library();
    MediaRepository repo(db);

    const auto folder = repo.folders(MediaKind::Image).create("Backgrounds");
    for (const auto* fn : {"filed.png", "loose.png", "hidden.png"}) {
        repo.upsert_file(seventhslide::db::MediaKind::Image, fn, fn);
    }
    (void)repo.add_folder_item(MediaKind::Image, folder, "filed.png");

    auto root = list_media(repo, MediaKind::Image, std::nullopt, "");
    REQUIRE(folder_names(root) == std::vector<std::string>{"Backgrounds"});
    // filed.png lives in the folder, so the root does not repeat it.
    auto names = filenames(root);
    std::sort(names.begin(), names.end());
    REQUIRE(names == std::vector<std::string>{"hidden.png", "loose.png"});

    // An image hidden from the library disappears from both views.
    repo.set_file_visible(seventhslide::db::MediaKind::Image, "hidden.png", false);
    names = filenames(list_media(repo, MediaKind::Image, std::nullopt, ""));
    REQUIRE(names == std::vector<std::string>{"loose.png"});

    const auto inside = list_media(repo, MediaKind::Image, folder, "");
    REQUIRE(filenames(inside) == std::vector<std::string>{"filed.png"});
    REQUIRE(inside.folders.empty());
    REQUIRE(inside.files.front().item_id > 0);
}

TEST_CASE("images: a file filed where it was not known to be hidden is listed in its folder",
          "[media][listing]")
{
    Database db = memory_library();
    MediaRepository repo(db);

    const auto folder = repo.folders(MediaKind::Image).create("Slides");
    repo.upsert_file(seventhslide::db::MediaKind::Image, "gone.png", "gone.png");
    (void)repo.add_folder_item(MediaKind::Image, folder, "gone.png");
    repo.set_file_visible(seventhslide::db::MediaKind::Image, "gone.png", false);

    // Hiding takes a file out of every folder; a sync can bring in a filing made
    // before the other computer knew of it.
    const auto listed = [&](std::optional<std::int64_t> in) {
        return filenames(list_media(repo, MediaKind::Image, in, ""));
    };
    CHECK(listed(folder) == std::vector<std::string>{"gone.png"});
    CHECK(listed(std::nullopt).empty());

    // Moved out of the folder, it is shown again rather than lost.
    repo.move_filenames_to_folder(MediaKind::Image, {"gone.png"}, std::nullopt);
    CHECK(listed(std::nullopt) == std::vector<std::string>{"gone.png"});
    CHECK(repo.get_file(MediaKind::Image, "gone.png")->library_visible);
}

TEST_CASE("images: the display name is the title, and both are searched", "[media][listing]")
{
    Database db = memory_library();
    MediaRepository repo(db);

    repo.upsert_file(seventhslide::db::MediaKind::Image, "a1b2c3.png", "Sunrise Over Water");
    repo.upsert_file(seventhslide::db::MediaKind::Image, "plain.png", "");

    const auto titled = list_media(repo, MediaKind::Image, std::nullopt, "sunrise");
    REQUIRE(titled.files.size() == 1);
    REQUIRE(titled.files.front().title == "Sunrise Over Water");
    // A file with no display name falls back to its filename.
    const auto plain = list_media(repo, MediaKind::Image, std::nullopt, "plain");
    REQUIRE(plain.files.size() == 1);
    REQUIRE(plain.files.front().title == "plain.png");
    // The opaque on-disk name still finds it, so a search never loses a file.
    REQUIRE(list_media(repo, MediaKind::Image, std::nullopt, "a1b2").files.size() == 1);
    REQUIRE(list_media(repo, MediaKind::Image, std::nullopt, "SUNRISE").files.size() == 1);
}

TEST_CASE("audio: the registry is what is listed, by title", "[media][listing]")
{
    Database db = memory_library();
    MediaRepository repo(db);

    const auto folder = repo.folders(MediaKind::Audio).create("Preludes");
    repo.upsert_file(MediaKind::Audio, "a1.mp3", "Prelude in G.mp3");
    repo.upsert_file(MediaKind::Audio, "b2.flac", "Offertory.flac");
    (void)repo.add_folder_item(MediaKind::Audio, folder, "a1.mp3");
    // Filed, but not in the registry (never imported, or deleted): not listed.
    (void)repo.add_folder_item(MediaKind::Audio, folder, "stray.wav");

    REQUIRE(filenames(list_media(repo, MediaKind::Audio, folder, ""))
            == std::vector<std::string>{"a1.mp3"});
    REQUIRE(filenames(list_media(repo, MediaKind::Audio, std::nullopt, ""))
            == std::vector<std::string>{"b2.flac"});
    REQUIRE(list_media(repo, MediaKind::Audio, std::nullopt, "").files.front().title
            == "Offertory.flac");
    // Searched by title as well as by name.
    REQUIRE(filenames(list_media(repo, MediaKind::Audio, std::nullopt, "OFFERTORY"))
            == std::vector<std::string>{"b2.flac"});
    REQUIRE(filenames(list_media(repo, MediaKind::Audio, std::nullopt, "FLAC"))
            == std::vector<std::string>{"b2.flac"});
    // Each kind has its own registry and folders.
    REQUIRE(list_media(repo, MediaKind::Video, std::nullopt, "").folders.empty());
    REQUIRE(list_media(repo, MediaKind::Video, std::nullopt, "").files.empty());
}

TEST_CASE("videos: the root lists only unfiled, visible files", "[media][listing]")
{
    Database db = memory_library();
    MediaRepository repo(db);

    const auto folder = repo.folders(MediaKind::Video).create("Bumpers");
    for (const auto* fn : {"filed.mp4", "loose.mp4", "hidden.mp4"}) {
        repo.upsert_file(MediaKind::Video, fn, fn);
    }
    (void)repo.add_folder_item(MediaKind::Video, folder, "filed.mp4");
    repo.set_file_visible(MediaKind::Video, "hidden.mp4", false);

    REQUIRE(filenames(list_media(repo, MediaKind::Video, folder, ""))
            == std::vector<std::string>{"filed.mp4"});
    REQUIRE(filenames(list_media(repo, MediaKind::Video, std::nullopt, ""))
            == std::vector<std::string>{"loose.mp4"});
    REQUIRE(list_media(repo, MediaKind::Video, std::nullopt, "nomatch").files.empty());
}

TEST_CASE("folders are filtered by the same search", "[media][listing]")
{
    Database db = memory_library();
    MediaRepository repo(db);

    (void)repo.folders(MediaKind::Image).create("Christmas");
    (void)repo.folders(MediaKind::Image).create("Easter");

    REQUIRE(folder_names(list_media(repo, MediaKind::Image, std::nullopt, "chris"))
            == std::vector<std::string>{"Christmas"});
    REQUIRE(list_media(repo, MediaKind::Image, std::nullopt, "").folders.size() == 2);
}

TEST_CASE("a folder's and the root's files are found by index, not by reading every row",
          "[media][listing]")
{
    Database db = memory_library();
    for (const std::string kind : {"image", "video", "audio"}) {
        const auto items = kind + "_folder_items";
        const auto files = kind + "_files";
        const auto plan = [&](const std::string& sql) {
            QSqlQuery q(db.handle());
            REQUIRE(q.exec(QString::fromStdString("EXPLAIN QUERY PLAN " + sql)));
            std::string out;
            while (q.next()) {
                out += q.value(3).toString().toStdString() + "\n";
            }
            return out;
        };
        // What list_folder_files and list_unfiled_files ask.
        const auto in_folder = plan("SELECT f.filename FROM " + items + " i JOIN "
                                    + files + " f ON f.filename = i.filename "
                                    "WHERE i.folder_id = 1 "
                                    "ORDER BY i.sort_order, i.filename");
        const auto unfiled = plan("SELECT filename FROM " + files + " f WHERE library_visible != 0 "
                                  "AND NOT EXISTS (SELECT 1 FROM " + items
                                  + " i WHERE i.filename = f.filename)");
        // A plan line that reads a whole table: "SCAN i" (or, from an older
        // SQLite, "SCAN TABLE image_folder_items AS i").
        const auto scans = [](const std::string& lines, const std::string& alias) {
            std::size_t at = 0;
            while ((at = lines.find("SCAN", at)) != std::string::npos) {
                const auto end = lines.find('\n', at);
                const auto line = lines.substr(at, end - at);
                if (line == "SCAN " + alias || line.starts_with("SCAN " + alias + " ")
                    || line.find(" AS " + alias) != std::string::npos) {
                    return true;
                }
                at = end;
            }
            return false;
        };
        INFO(in_folder << unfiled);
        CHECK_FALSE(scans(in_folder, "i"));
        CHECK_FALSE(scans(in_folder, "f"));
        CHECK_FALSE(scans(unfiled, "i"));
    }
}
