#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/list_order.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/model/content.hpp>

#include "db_test_helpers.hpp"
#include "record_writes.hpp"

#include <nlohmann/json.hpp>

#include <QSqlQuery>

#include <functional>
#include <optional>
#include <unordered_set>
#include <stdexcept>
#include <string>
#include <vector>

using seventhslide::db::FreeformRepository;
using seventhslide::db::BibleRepository;
using seventhslide::db::Database;
using seventhslide::db::MediaKind;
using seventhslide::db::MediaRepository;
using seventhslide::db::ServiceRepository;
using seventhslide::freeform::make_document;
using seventhslide::model::FreeformItem;
using seventhslide::model::BibleVerse;
using seventhslide::test::memory_library;

TEST_CASE("A table's columns are read once", "[db][library]")
{
    Database db = memory_library();
    const auto& songs = db.table_columns("songs");
    REQUIRE_FALSE(songs.empty());
    CHECK(songs.front().name == "id");
    CHECK(songs.front().primary);
    const auto prepared = db.statements_prepared();
    (void)db.table_columns("songs");
    CHECK(db.statements_prepared() == prepared);
}

TEST_CASE("MediaRepository image upsert preserves library_visible", "[db][library][media]")
{
    Database db = memory_library();
    MediaRepository media(db);

    media.upsert_file(seventhslide::db::MediaKind::Image, "abc.jpg", "Alpha");
    auto f = media.get_file(seventhslide::db::MediaKind::Image, "abc.jpg");
    REQUIRE(f);
    REQUIRE(f->display_name == "Alpha");
    REQUIRE(f->library_visible);

    media.set_file_visible(seventhslide::db::MediaKind::Image, "abc.jpg", false);
    media.upsert_file(seventhslide::db::MediaKind::Image, "abc.jpg", "Alpha Renamed");
    f = media.get_file(seventhslide::db::MediaKind::Image, "abc.jpg");
    REQUIRE(f->display_name == "Alpha Renamed");
    REQUIRE_FALSE(f->library_visible);

    REQUIRE(media.list_unfiled_files(seventhslide::db::MediaKind::Image).empty());
    REQUIRE(media.list_files(seventhslide::db::MediaKind::Image).size() == 1);
}

namespace {

/// A library with ``n`` service items and ``n`` Freeform items that show
/// ``a.png``.
void add_image_users(Database& db, int n)
{
    ServiceRepository services(db);
    FreeformRepository freeforms(db);
    const auto sid = services.create_service("S");
    for (int i = 0; i < n; ++i) {
        (void)services.add_item(sid, "image", {{"filename", "a.png"}});
        auto doc = make_document("Promo", {"Main"});
        seventhslide::freeform::Object img;
        img.id = seventhslide::freeform::alloc_id(doc, 'o');
        img.type = seventhslide::freeform::ObjectType::Image;
        img.filename = "a.png";
        doc.decks.front().slides.front().objects.push_back(img);
        FreeformItem item{.name = "Promo", .document = doc.to_json()};
        (void)freeforms.create_item(item);
    }
}

/// How many rows name ``a.png`` (service items and Freeform documents).
int rows_naming_a_png(Database& db)
{
    return db.query_int("SELECT (SELECT COUNT(*) FROM service_items WHERE data LIKE '%a.png%')"
                        " + (SELECT COUNT(*) FROM freeform_items WHERE document LIKE '%a.png%')",
                        -1);
}

/// Make every write to a Freeform item fail, as a full disk would.
void refuse_freeform_writes(Database& db)
{
    QSqlQuery q(db.handle());
    REQUIRE(q.exec("CREATE TEMP TRIGGER refuse BEFORE UPDATE ON freeform_items "
                   "BEGIN SELECT RAISE(ABORT, 'refused'); END"));
}

/// How many statements ``run`` prepares on ``db``.
template <class Run>
std::int64_t statements_for(Database& db, Run&& run)
{
    const auto before = db.statements_prepared();
    run();
    return db.statements_prepared() - before;
}

}  // namespace

TEST_CASE("retarget_file prepares each statement once, however many rows change",
          "[db][library][media]")
{
    const auto prepared_for = [](int rows) {
        Database db = memory_library();
        add_image_users(db, rows);
        MediaRepository media(db);
        const auto prepared = statements_for(
            db, [&] { media.retarget_file(MediaKind::Image, "a.png", "b.png"); });
        CHECK(rows_naming_a_png(db) == 0);
        return prepared;
    };
    CHECK(prepared_for(1) == prepared_for(6));
}

TEST_CASE("retarget_file changes everything or nothing", "[db][library][media]")
{
    Database db = memory_library();
    add_image_users(db, 2);
    MediaRepository media(db);
    refuse_freeform_writes(db);
    SECTION("on its own")
    {
        // The service items are written before the Freeform items fail.
        REQUIRE_THROWS(media.retarget_file(MediaKind::Image, "a.png", "b.png"));
        CHECK(db.transaction_depth() == 0);
        CHECK(rows_naming_a_png(db) == 4);
    }
    SECTION("inside the caller's transaction, which goes on")
    {
        {
            seventhslide::db::Transaction tx(db);
            media.upsert_file(MediaKind::Image, "b.png", "B");
            REQUIRE_THROWS(media.retarget_file(MediaKind::Image, "a.png", "b.png"));
            CHECK(db.transaction_depth() == 1);
            tx.commit();
        }
        CHECK(rows_naming_a_png(db) == 4);
        CHECK(db.query_int("SELECT COUNT(*) FROM image_files WHERE filename = 'b.png'", 0) == 1);
    }
}

TEST_CASE("A Bible too large to sync is refused at import, adding nothing", "[db][library][bible]")
{
    Database db = memory_library();
    BibleRepository bibles(db);
    // Some 16 MB of verses: larger than any record syncs.
    std::vector<BibleVerse> verses;
    for (int i = 0; i < 40000; ++i) {
        verses.push_back({.book = "Psalms", .chapter = i / 100 + 1, .verse_num = i % 100 + 1,
                          .text = std::string(400, 'a')});
    }
    try {
        (void)bibles.import_bible("Long Study Bible", "", verses);
        FAIL("imported");
    } catch (const std::runtime_error& ex) {
        CHECK_THAT(ex.what(), Catch::Matchers::Matches(
                                  R"(This Bible is too large to sync \([0-9]+ MB; the most is 12 MB\)\.)"));
    }
    CHECK(bibles.list_all().empty());
    CHECK(db.query_int("SELECT COUNT(*) FROM verses", -1) == 0);

    // One a little smaller goes in.
    verses.resize(25000);
    CHECK(bibles.import_bible("Shorter Bible", "", verses) > 0);
}

TEST_CASE("A song or a Freeform document too large to sync is refused as it is written, and what was there stays",
          "[db][library]")
{
    using seventhslide::db::k_largest_record;
    Database db = memory_library();
    // Saves ``text`` as the first record of ``table``, or as a new one.
    std::string table;
    std::string column;
    std::function<void(const std::string& text, bool as_new)> save;

    // Its quotes, which a document has many of, are escaped in the record.
    const auto card = [](const std::string& text) {
        auto document = make_document("Long One", {"main"}).to_json();
        document["pad"] = text;
        document["quoted"] = nlohmann::json(std::vector<std::string>(100000, "word"));
        return document;
    };
    seventhslide::db::SongRepository songs(db);
    FreeformRepository freeforms(db);
    ServiceRepository services(db);
    seventhslide::db::SignageRepository signage(db);
    SECTION("a song")
    {
        table = "songs";
        column = "lyrics";
        save = [&](const std::string& text, bool as_new) {
            seventhslide::model::Song song;
            song.title = "Long One";
            song.lyrics = "[V1]\n" + text;
            song.verse_order = "v1";
            if (as_new) {
                (void)songs.insert(song);
            } else {
                song.id = 1;
                songs.update(song);
            }
        };
    }
    SECTION("a Freeform item")
    {
        table = "freeform_items";
        column = "document";
        save = [&](const std::string& text, bool as_new) {
            FreeformItem item;
            item.name = "Long One";
            item.document = card(text);
            if (as_new) {
                (void)freeforms.create_item(item);
            } else {
                item.id = 1;
                freeforms.update_item(item);
            }
        };
    }
    SECTION("a service's copy")
    {
        table = "service_items";
        column = "data";
        const auto service = services.create_service("Sunday");
        save = [&, service](const std::string& text, bool as_new) {
            const nlohmann::json data{{"name", "Long One"}, {"document", card(text)}};
            if (as_new) {
                (void)services.add_item(service, "freeform", data);
            } else {
                services.replace_item_data(1, data);
            }
        };
    }
    SECTION("a program's copy")
    {
        table = "signage_entries";
        column = "data";
        const auto program = signage.create_program({}).id;
        save = [&, program](const std::string& text, bool as_new) {
            seventhslide::model::SignageEntry entry;
            entry.item_type = "freeform";
            entry.data = {{"name", "Long One"}, {"document", card(text)}};
            if (as_new) {
                (void)signage.add_entry(program, entry);
            } else {
                signage.replace_entry_data(1, entry.data);
            }
        };
    }

    save("", true);
    const auto uid = seventhslide::db::record_keys(db, table).front();
    const auto size = [&] { return seventhslide::db::read_record(db, table, uid)->dump().size(); };
    const auto refused = Catch::Matchers::Equals("“Long One” was not saved: it is too large to sync "
                                                 "(13 MB; the most is 12 MB). Make it smaller or split it into several.");
    const std::string most(k_largest_record - size(), 'a');
    save(most, false);
    CHECK(size() == k_largest_record);
    CHECK_THROWS_WITH(save(most + "a", false), refused);
    CHECK(size() == k_largest_record);
    CHECK_THROWS_WITH(save(most + std::string(1000, 'a'), true), refused);
    CHECK(seventhslide::db::record_keys(db, table).size() == 1);

    // One larger already, from before this was checked: it may be made
    // smaller step by step, and does not grow.
    auto record = *seventhslide::db::read_record(db, table, uid);
    auto& text = record[column].get_ref<std::string&>();
    text.insert(text.find("aaaa"), 1000, 'a');
    seventhslide::test::write_record(db, table, uid, record);
    REQUIRE(size() == k_largest_record + 1000);
    save(most + std::string(500, 'a'), false);
    CHECK(size() == k_largest_record + 500);
    CHECK_THROWS_WITH(save(most + std::string(501, 'a'), false), refused);
    CHECK(size() == k_largest_record + 500);
}

TEST_CASE("A Bible import told to stop adds nothing", "[db][library][bible]")
{
    Database db = memory_library();
    BibleRepository bibles(db);
    std::vector<BibleVerse> verses;
    for (int i = 0; i < 2500; ++i) {
        verses.push_back({.book = "Psalms", .chapter = i / 100 + 1, .verse_num = i % 100 + 1,
                          .text = "Praise."});
    }
    // Asked every thousand verses: it stops at the second ask.
    int asked = 0;
    CHECK_THROWS_AS(bibles.import_bible("Stopped", "", verses, [&asked] { return ++asked < 2; }),
                    seventhslide::db::ImportStopped);
    CHECK(asked == 2);
    CHECK(bibles.list_all().empty());
    CHECK(db.query_int("SELECT COUNT(*) FROM verses", -1) == 0);

    asked = 0;
    CHECK(bibles.import_bible("Went on", "", verses, [&asked] { return ++asked > 0; }) > 0);
    // Twice in the verses, and once before the size is checked.
    CHECK(asked == 3);
    CHECK(db.query_int("SELECT COUNT(*) FROM verses", -1) == 2500);
}

TEST_CASE("A Bible keeps its abbreviation and whether it is offered", "[db][library][bible]")
{
    Database db = memory_library();
    BibleRepository bibles(db);
    const auto id = bibles.import_bible("King James Version", "", {});

    auto fresh = bibles.get(id);
    REQUIRE(fresh);
    REQUIRE(fresh->abbreviation.empty());
    REQUIRE(fresh->enabled);

    REQUIRE(bibles.set_abbreviation(id, "  KJV\n 1611 extra words "));
    REQUIRE(bibles.set_enabled(id, false));
    const auto all = bibles.list_all();
    REQUIRE(all.size() == 1);
    REQUIRE(all[0].abbreviation == "KJV 1611 ext");
    REQUIRE_FALSE(all[0].enabled);

    REQUIRE_FALSE(bibles.set_abbreviation(id + 1, "NIV"));
    REQUIRE_FALSE(bibles.set_enabled(id + 1, true));
}

// list_books is kept per bible after the first read; these are the ways a kept
// list could go stale.
TEST_CASE("BibleRepository book lists follow imports and removals", "[db][library][bible]")
{
    Database db = memory_library();
    BibleRepository bibles(db);
    const auto kjv = bibles.import_bible(
        "KJV", "", {{.book = "John", .chapter = 3, .verse_num = 16, .text = "For God"},
                    {.book = "Genesis", .chapter = 1, .verse_num = 1, .text = "In the"}});
    const std::vector<std::string> kjv_books{"John", "Genesis"};
    REQUIRE(bibles.list_books(kjv) == kjv_books);
    REQUIRE(bibles.list_books(kjv) == kjv_books);

    // Asked about before it exists (a remote with a stale id), then imported.
    const auto next = kjv + 1;
    REQUIRE(bibles.list_books(next).empty());
    const auto web = bibles.import_bible(
        "WEB", "", {{.book = "Ruth", .chapter = 1, .verse_num = 1, .text = "In the days"}});
    REQUIRE(web == next);
    REQUIRE(bibles.list_books(web) == std::vector<std::string>{"Ruth"});

    REQUIRE(bibles.remove(kjv));
    REQUIRE(bibles.list_books(kjv).empty());
    REQUIRE(bibles.list_books(web) == std::vector<std::string>{"Ruth"});
}

TEST_CASE("A Freeform item keeps its document and tags, and the output and key of its thumbnail",
          "[db][library][freeform]")
{
    Database db = memory_library();
    FreeformRepository repo(db);

    const auto folder = repo.folders().create("General");
    FreeformItem item{.name = "Welcome Slide", .folder_id = folder,
                      .document = make_document("Welcome Slide", {"Main"}).to_json(),
                      .tags = {"service"}};
    const auto iid = repo.create_item(item);
    REQUIRE(iid > 0);

    auto stored = repo.get_item(iid);
    REQUIRE(stored);
    REQUIRE(stored->document == item.document);
    REQUIRE(stored->tags == std::vector<std::string>{"service"});
    REQUIRE(stored->thumb_output_id == "Main");
    REQUIRE_FALSE(stored->thumb_key.empty());
    const auto rows = repo.list_browser_rows(folder);
    REQUIRE(rows.size() == 1);
    REQUIRE(rows[0].id == iid);
    REQUIRE(rows[0].thumb_key == stored->thumb_key);

    stored->name = "Renamed";
    repo.update_item(*stored);
    REQUIRE(repo.get_item(iid)->name == "Renamed");
}

TEST_CASE("Moving rows into a folder prepares each statement once, however many move",
          "[db][library][folders]")
{
    const auto moved = [](int rows) {
        Database db = memory_library();
        FreeformRepository freeforms(db);
        std::vector<std::int64_t> ids;
        for (int i = 0; i < rows; ++i) {
            FreeformItem item{.name = "Promo " + std::to_string(i),
                              .document = make_document("Promo", {"Main"}).to_json()};
            ids.push_back(freeforms.create_item(item));
        }
        const auto folder = freeforms.folders().create("Kept");
        const auto prepared = statements_for(db, [&] { freeforms.move_items(ids, folder); });
        // Each at the folder's end in turn, as moving them one by one puts them.
        const auto listed = freeforms.list_items_in_folder(folder);
        REQUIRE(listed.size() == ids.size());
        for (std::size_t i = 0; i < ids.size(); ++i) {
            CHECK(listed[i].id == ids[i]);
            CHECK(db.query_int64("SELECT sort_order FROM freeform_items WHERE id = " + std::to_string(ids[i]))
                  == static_cast<std::int64_t>(i) * seventhslide::db::k_order_gap);
        }
        return prepared;
    };
    CHECK(moved(1) == moved(6));
}

TEST_CASE("Moving media files into a folder prepares each statement once, however many move",
          "[db][library][media]")
{
    const auto moved = [](int files) {
        Database db = memory_library();
        MediaRepository media(db);
        const auto from = media.folders(MediaKind::Image).create("From");
        const auto to = media.folders(MediaKind::Image).create("To");
        std::vector<std::string> names;
        for (int i = 0; i < files; ++i) {
            names.push_back("p" + std::to_string(i) + ".png");
            media.upsert_file(MediaKind::Image, names.back(), names.back());
            (void)media.add_folder_item(MediaKind::Image, from, names.back());
        }
        db.exec("DELETE FROM sync_outbox");
        const auto prepared = statements_for(
            db, [&] { media.move_filenames_to_folder(MediaKind::Image, names, to); });
        // Nothing of the files themselves is changed: another computer may
        // hide one meanwhile.
        CHECK(db.query_int("SELECT COUNT(*) FROM sync_outbox WHERE record_table = 'image_files'", -1) == 0);
        CHECK(media.list_folder_filenames(MediaKind::Image, from).empty());
        CHECK(media.list_folder_filenames(MediaKind::Image, to) == names);
        // Out of every folder, into none.
        media.move_filenames_to_folder(MediaKind::Image, names, std::nullopt);
        CHECK(media.list_folder_filenames(MediaKind::Image, to).empty());
        return prepared;
    };
    CHECK(moved(1) == moved(6));
}

TEST_CASE("Saving settings prepares the statement once, however many there are",
          "[db][library][settings]")
{
    const auto saved = [](int keys) {
        Database db = memory_library();
        seventhslide::db::ConfigRepository config(db);
        auto settings = nlohmann::json::object();
        for (int i = 0; i < keys; ++i) {
            settings["key" + std::to_string(i)] = i;
        }
        const auto prepared = statements_for(db, [&] { config.save_settings(settings); });
        CHECK(config.load_settings() == settings);
        return prepared;
    };
    CHECK(saved(1) == saved(6));
}

TEST_CASE("unlist_files removes the files, hides those kept, and prepares each statement once",
          "[db][library][media]")
{
    const auto unlisted = [](int files) {
        Database db = memory_library();
        MediaRepository media(db);
        const auto folder = media.folders(MediaKind::Image).create("F");
        std::vector<std::string> names;
        // One registered, one in a folder only.
        const std::unordered_set<std::string> kept{"p0.png", "loose.png"};
        for (int i = 0; i < files; ++i) {
            const auto name = "p" + std::to_string(i) + ".png";
            names.push_back(name);
            media.upsert_file(MediaKind::Image, name, "Shown " + name);
            (void)media.add_folder_item(MediaKind::Image, folder, name);
        }
        (void)media.add_folder_item(MediaKind::Image, folder, "loose.png");
        names.push_back("loose.png");

        std::vector<std::string> removed;
        const auto prepared = statements_for(
            db, [&] { removed = media.unlist_files(MediaKind::Image, names, kept); });
        std::vector<std::string> expected(names.begin() + 1, names.end() - 1);
        CHECK(removed == expected);
        CHECK(media.list_folder_filenames(MediaKind::Image, folder).empty());
        for (const auto& name : expected) {
            CHECK_FALSE(media.get_file(MediaKind::Image, name));
        }
        const auto p0 = media.get_file(MediaKind::Image, "p0.png");
        REQUIRE(p0);
        CHECK_FALSE(p0->library_visible);
        CHECK(p0->display_name == "Shown p0.png");
        const auto loose = media.get_file(MediaKind::Image, "loose.png");
        REQUIRE(loose);
        CHECK_FALSE(loose->library_visible);
        CHECK(loose->display_name == "loose.png");
        return prepared;
    };
    CHECK(unlisted(1) == unlisted(6));
}
