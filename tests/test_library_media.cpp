// The media files a library's records own (library_media.hpp), their hashes
// (media_pieces.hpp) and how they are declared, where no sync of two computers
// shows what these say.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/sync/library_media.hpp>
#include <seventhslide/sync/media_pieces.hpp>

#include "db_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

using seventhslide::db::Database;
using seventhslide::db::SyncBookkeeping;
using namespace seventhslide::sync;

TEST_CASE("The size limit takes the files declared first, then those not sent yet, and says what is over by its title",
          "[sync][limit]")
{
    seventhslide::test::ensure_qt_application();
    Database db = Database::open_memory();
    seventhslide::db::ensure_schema(db);
    const seventhslide::test::TempDir dir;
    const auto put = [&](const std::string& path, const std::string& bytes) {
        std::filesystem::create_directories((dir.path / path).parent_path());
        std::ofstream(dir.path / path, std::ios::binary) << bytes;
    };
    db.exec("INSERT INTO image_files (filename, display_name) VALUES "
            "('a1.png', 'Not sent'), ('b2.png', 'Second'), ('c3.png', 'First')");
    // Named before the others, and not declared: the last to be taken.
    put("images/a1.png", "1234");
    SyncBookkeeping book(db);
    const std::string root(64, 'a');
    // Not on this disk: as large as they were declared.
    book.set_media_digest({"images/b2.png", 10, root, {{2, "church"}}});
    book.set_media_digest({"images/c3.png", 20, root, {{1, "church"}}});

    const auto use = [&](std::int64_t limit) { return media_use(db, dir.path, media_here(db), limit); };
    CHECK(use(0).used == 34);
    CHECK(use(0).over.empty());

    const auto room_for_two = use(30);
    CHECK(room_for_two.limit == 30);
    CHECK(room_for_two.used == 30);
    REQUIRE(room_for_two.over.size() == 1);
    CHECK(room_for_two.over[0].path == "images/a1.png");
    CHECK(room_for_two.over[0].size == 4);
    CHECK(room_for_two.over[0].title == "Not sent");
    CHECK(room_for_two.over[0].here);

    // The second does not fit, and a smaller one after it does.
    const auto room_for_first = use(25);
    CHECK(room_for_first.used == 24);
    REQUIRE(room_for_first.over.size() == 1);
    CHECK(room_for_first.over[0].title == "Second");
    CHECK_FALSE(room_for_first.over[0].here);
    // What does not fit is not missing: it is not fetched.
    const auto missing = missing_media(dir.path, media_here(db), room_for_first);
    REQUIRE(missing.size() == 1);
    CHECK(missing[0].path == "images/c3.png");
    CHECK(missing[0].root == root);
}

TEST_CASE("A media file is named by the root of its pieces' hashes, kept once worked out", "[sync][media]")
{
    seventhslide::test::TempDir dir;
    const auto write = [&](const std::string& name, const std::string& bytes) {
        std::ofstream(dir.path / name, std::ios::binary) << bytes;
        return dir.path / name;
    };
    CHECK(piece_count(0) == 1);
    CHECK(piece_count(1) == 1);
    CHECK(piece_count(k_media_piece_bytes) == 1);
    CHECK(piece_count(k_media_piece_bytes + 1) == 2);

    // An empty file is one empty piece.
    const auto empty = hash_media_file(write("empty", ""));
    REQUIRE(empty);
    CHECK(*empty == piece_hash(""));
    CHECK(media_root(*empty) == media_root(piece_hash("")));
    // Pieces of 4 MiB, the last one shorter.
    std::string bytes(static_cast<std::size_t>(2 * k_media_piece_bytes + 5), 'a');
    bytes[static_cast<std::size_t>(k_media_piece_bytes)] = 'b';
    const auto file = write("video", bytes);
    const auto hashes = hash_media_file(file);
    REQUIRE(hashes);
    CHECK(*hashes
          == piece_hash(std::string_view(bytes).substr(0, k_media_piece_bytes))
                 + piece_hash(std::string_view(bytes).substr(k_media_piece_bytes, k_media_piece_bytes))
                 + piece_hash(std::string_view(bytes).substr(2 * k_media_piece_bytes)));
    CHECK_FALSE(hash_media_file(dir.path / "not there"));

    // Kept by path once worked out, and read back only for a file of the
    // size they are for.
    const PieceHashes kept(dir.path / "pieces");
    CHECK_FALSE(kept.load("videos/cd34.mp4", static_cast<std::int64_t>(bytes.size())));
    CHECK(kept.of("videos/cd34.mp4", file) == hashes);
    CHECK(kept.load("videos/cd34.mp4", static_cast<std::int64_t>(bytes.size())) == hashes);
    CHECK_FALSE(kept.load("videos/cd34.mp4", 10));
    // Not used for a file of another size, even of as many pieces, or one
    // written since.
    const auto shorter = write("shorter", bytes.substr(0, bytes.size() - 1));
    CHECK(kept.of("images/ab12.png", shorter) == hash_media_file(shorter));
    std::string same_size = bytes;
    same_size[0] = 'z';
    write("video", same_size);
    std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now() + std::chrono::hours(1));
    CHECK(kept.of("videos/cd34.mp4", file) == hash_media_file(file));
    CHECK(*hash_media_file(file) != *hashes);
    kept.forget("videos/cd34.mp4");
    CHECK_FALSE(kept.load("videos/cd34.mp4", static_cast<std::int64_t>(bytes.size())));
    // Only under the folder, and none kept without one.
    CHECK_FALSE(kept.save("../../escape", 1, *hashes));
    CHECK_FALSE(PieceHashes({}).save("videos/cd34.mp4", 1, *hashes));
    CHECK(PieceHashes({}).of("videos/cd34.mp4", file) == hash_media_file(file));
}

TEST_CASE("The first declaration of a file stands, under the earliest version", "[sync][media]")
{
    auto db = seventhslide::test::memory_library();
    SyncBookkeeping book(db);
    const std::string path = "images/ab12.png";
    const std::string first(64, 'a');
    const std::string other(64, 'b');
    book.set_media_digest({path, 6, first, {{5, "church"}}});
    // Later: its bytes do not stand, nor its version.
    book.set_media_digest({path, 1, other, {{6, "ada"}}});
    CHECK(book.media_digest(path) == seventhslide::db::MediaDigest{path, 6, first, {{5, "church"}}});
    // Earlier (it reached this computer late): its version is the file's.
    book.set_media_digest({path, 1, other, {{5, "ada"}}});
    CHECK(book.media_digest(path) == seventhslide::db::MediaDigest{path, 6, first, {{5, "ada"}}});
}
