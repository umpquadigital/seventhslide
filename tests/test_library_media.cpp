// The media files a library's records own (library_media.hpp), where no sync
// of two computers shows what these say.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/sync/library_media.hpp>

#include "db_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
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
