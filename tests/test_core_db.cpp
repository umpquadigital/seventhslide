#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/query.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/db/sync_outbox.hpp>
#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/content.hpp>

#include "db_test_helpers.hpp"
#include "test_qt_app.hpp"

#include <QDateTime>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QString>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

using seventhslide::db::ConfigRepository;
using seventhslide::db::Database;
using seventhslide::db::ServiceRepository;
using seventhslide::db::SongRepository;
using seventhslide::model::OutputConfig;
using seventhslide::model::Song;
using seventhslide::test::memory_library;

namespace {

/// Library song ``song_id`` copied into service ``service_id``, as a rundown
/// adds one; nullopt when there is no such song.
std::optional<std::int64_t> add_song(ServiceRepository& services,
                                     SongRepository& songs,
                                     std::int64_t service_id,
                                     std::int64_t song_id,
                                     std::optional<int> at_index = std::nullopt)
{
    const auto song = songs.get(song_id);
    if (!song) {
        return std::nullopt;
    }
    return services.add_item(service_id, seventhslide::model::k_item_type_song, song->to_json(),
                             at_index);
}

Song make_song(std::string title, std::string lyrics = "v1\nLine")
{
    return {.title = std::move(title), .lyrics = std::move(lyrics), .verse_order = "v1",
            .authors = {"Author"},
            .theme_map = {{"Main", {{"song", {{"theme", "t1"}, {"bg", "b1"}}}}}},
            .copyright = "© Test", .show_copyright = true, .key = "G"};
}

}  // namespace

TEST_CASE("Transaction commits once and nests with savepoints", "[db][core][tx]")
{
    Database db = memory_library();
    db.exec("CREATE TABLE t (n INTEGER)");
    const auto rows = [&db] { return db.query_int("SELECT COUNT(*) FROM t", -1); };

    {
        seventhslide::db::Transaction tx(db);
        db.exec("INSERT INTO t (n) VALUES (1)");
        tx.commit();
    }
    REQUIRE(rows() == 1);

    // Dropped without commit: the row goes with it.
    {
        seventhslide::db::Transaction tx(db);
        db.exec("INSERT INTO t (n) VALUES (2)");
    }
    REQUIRE(rows() == 1);

    // An inner transaction is a savepoint: rolling it back keeps the outer one.
    {
        seventhslide::db::Transaction outer(db);
        db.exec("INSERT INTO t (n) VALUES (3)");
        {
            seventhslide::db::Transaction inner(db);
            db.exec("INSERT INTO t (n) VALUES (4)");
        }
        REQUIRE(db.transaction_depth() == 1);
        outer.commit();
    }
    REQUIRE(db.transaction_depth() == 0);
    REQUIRE(rows() == 2);
    REQUIRE(db.query_int("SELECT COUNT(*) FROM t WHERE n = 4", -1) == 0);
}

TEST_CASE("SongRepository CRUD round-trip", "[db][core][songs]")
{
    Database db = memory_library();
    SongRepository songs(db);

    Song s = make_song("Holy Holy");
    const auto id = songs.insert(s);
    REQUIRE(id > 0);
    REQUIRE(s.id == id);

    auto loaded = songs.get(id);
    REQUIRE(loaded);
    REQUIRE(loaded->title == "Holy Holy");
    REQUIRE(loaded->lyrics == "v1\nLine");
    REQUIRE(loaded->authors == std::vector<seventhslide::model::Author>{"Author"});
    REQUIRE(loaded->show_copyright);
    REQUIRE(loaded->theme_map["Main"]["song"]["theme"] == "t1");
    REQUIRE(loaded->topics.empty());
    REQUIRE(loaded->comments.empty());

    loaded->title = "Holy Holy Holy";
    loaded->lyrics = "updated";
    loaded->topics = {"Advent", " advent ", "Hope"};
    loaded->comments = "Key of D for the youth band.";
    songs.update(*loaded);
    auto updated = songs.get(id);
    REQUIRE(updated->title == "Holy Holy Holy");
    REQUIRE(updated->lyrics == "updated");
    REQUIRE(updated->topics == std::vector<std::string>{"Advent", "Hope"});
    REQUIRE(updated->comments == "Key of D for the youth band.");

    Song other = make_song("A First");
    REQUIRE(songs.insert(other) > 0);
    const auto summaries = songs.list_summaries();
    REQUIRE(summaries.size() == 2);
    REQUIRE(summaries[0].title == "A First");
    REQUIRE(summaries[0].lyrics.empty());
    REQUIRE(summaries[1].title == "Holy Holy Holy");
    REQUIRE(summaries[1].topics == std::vector<std::string>{"Advent", "Hope"});
    REQUIRE(summaries[1].comments.empty());

    REQUIRE(songs.remove(id));
    REQUIRE_FALSE(songs.get(id));
}

TEST_CASE("A song keeps the key it is played in and its capo", "[db][core][songs]")
{
    using seventhslide::music::Spelling;
    Database db = memory_library();
    SongRepository songs(db);

    Song s = make_song("It Is Well");
    s.key = "C";
    s.transpose = 6;
    s.capo = 3;
    s.play_spelling = Spelling::Flats;
    const auto id = songs.insert(s);
    const auto loaded = songs.get(id);
    REQUIRE(loaded);
    CHECK(loaded->transpose == 6);
    CHECK(loaded->capo == 3);
    CHECK(loaded->play_spelling == Spelling::Flats);
    const auto summaries = songs.list_summaries();
    REQUIRE(summaries.size() == 1);
    CHECK(summaries[0].transpose == 6);
    CHECK(summaries[0].capo == 3);
    CHECK(summaries[0].play_spelling == Spelling::Flats);

    // A service plays the song as the library does, from its own copy.
    const auto snapshot = loaded->to_json();
    CHECK(Song::from_json(snapshot).transpose == 6);
    CHECK(Song::from_json(snapshot).capo == 3);

    Song changed = *loaded;
    changed.transpose = -2;
    changed.capo = 0;
    changed.play_spelling = Spelling::Auto;
    songs.update(changed);
    CHECK(songs.get(id)->transpose == -2);
    CHECK(songs.get(id)->capo == 0);
    CHECK(songs.get(id)->play_spelling == Spelling::Auto);

    // Whatever another computer wrote, a song reads as one it can keep.
    seventhslide::db::exec(db,
                           QStringLiteral("UPDATE songs SET transpose = 15, capo = 40, "
                                          "play_spelling = 'Flats' WHERE id = ?"),
                           {static_cast<qint64>(id)}, "write odd values");
    CHECK(songs.get(id)->transpose == 3);
    CHECK(songs.get(id)->capo == 11);
    CHECK(songs.get(id)->play_spelling == Spelling::Auto);
}

TEST_CASE("A service's copy of a song and the library's song are edited apart", "[db][core][snapshots]")
{
    Database db = memory_library();
    SongRepository songs(db);
    ServiceRepository services(db);

    Song s = make_song("Snapshot Song", "original lyrics");
    const auto song_id = songs.insert(s);
    const auto service_id = services.create_service("Sunday");

    const auto item_id = add_song(services, songs, service_id, song_id);
    REQUIRE(item_id);

    s.lyrics = "library changed";
    s.title = "Library Title";
    songs.update(s);

    auto items = services.list_items(service_id);
    REQUIRE(items.size() == 1);
    REQUIRE(items[0].title() == "Snapshot Song");
    REQUIRE(items[0].song().lyrics == "original lyrics");

    // An edit of the service's copy leaves the library's song as it is.
    auto snap = items[0].data;
    snap["lyrics"] = "service edit";
    services.replace_item_data(*item_id, snap);
    auto edited = services.get_item(*item_id);
    REQUIRE(edited->song().lyrics == "service edit");
    REQUIRE(songs.get(song_id)->lyrics == "library changed");
}

TEST_CASE("Deleting a song keeps the service items that copied it", "[db][core][snapshots]")
{
    Database db = memory_library();
    SongRepository songs(db);
    ServiceRepository services(db);

    Song s = make_song("Detach Me", "keep me");
    const auto song_id = songs.insert(s);
    const auto service_id = services.create_service("AM");
    const auto item_id = add_song(services, songs, service_id, song_id);
    REQUIRE(item_id);

    REQUIRE(songs.remove(song_id));

    auto item = services.get_item(*item_id);
    REQUIRE(item);
    REQUIRE(item->title() == "Detach Me");
    REQUIRE(item->song().lyrics == "keep me");
}

TEST_CASE("service items reorder, and go with their service", "[db][core][services]")
{
    Database db = memory_library();
    SongRepository songs(db);
    ServiceRepository services(db);

    const auto sid = services.create_service("Worship");
    REQUIRE(services.get_service(sid));

    Song a = make_song("A");
    Song b = make_song("B");
    Song c = make_song("C");
    const auto aid = songs.insert(a);
    const auto bid = songs.insert(b);
    const auto cid = songs.insert(c);

    const auto i1 = add_song(services, songs, sid, aid);
    const auto i2 = add_song(services, songs, sid, bid);
    const auto i3 = add_song(services, songs, sid, cid, /*at_index=*/0);
    REQUIRE(i1);
    REQUIRE(i2);
    REQUIRE(i3);

    auto items = services.list_items(sid);
    REQUIRE(items.size() == 3);
    REQUIRE(items[0].item_id == i3);
    REQUIRE(items[1].item_id == i1);
    REQUIRE(items[2].item_id == i2);

    services.reorder_items(sid, {*i2, *i3, *i1});
    items = services.list_items(sid);
    REQUIRE(items[0].item_id == i2);
    REQUIRE(items[1].item_id == i3);
    REQUIRE(items[2].item_id == i1);

    REQUIRE(services.add_item(sid, "divider", {{"title", "Break"}}) > 0);
    REQUIRE(services.list_items(sid).size() == 4);

    REQUIRE(services.delete_service(sid));
    // The items go with their service.
    REQUIRE_FALSE(services.get_service(sid));
    REQUIRE(services.list_items(sid).empty());
    REQUIRE_FALSE(services.delete_service(sid));
}

TEST_CASE("services keep tags and a date, and list newest first", "[db][core][services]")
{
    Database db = memory_library();
    ServiceRepository services(db);

    const auto a = services.create_service("Alpha");
    const auto b = services.create_service("Beta");
    const auto c = services.create_service("Gamma");
    auto svc = services.get_service(a);
    REQUIRE(svc);
    REQUIRE(svc->tags.empty());
    REQUIRE(svc->created_at.find('T') != std::string::npos);
    REQUIRE(svc->service_at == svc->created_at);

    services.set_service_tags(a, {" Communion ", "communion", "Youth  Group"});
    CHECK(services.get_service(a)->tags == std::vector<std::string>{"Communion", "Youth Group"});

    services.set_service_at(a, "2026-08-17T09:30:00");
    services.set_service_at(b, "2026-08-24T09:30:00");
    services.set_service_at(c, "");
    CHECK(services.get_service(a)->service_at == "2026-08-17T09:30:00");
    CHECK(services.get_service(c)->service_at.empty());
    REQUIRE_THROWS(services.set_service_at(a, "next Tuesday"));
    // A time with a zone is that moment on this computer's clock.
    const auto noon = QDateTime::fromString(QStringLiteral("2026-08-17T12:00:00Z"), Qt::ISODate)
                          .toLocalTime()
                          .toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"))
                          .toStdString();
    services.set_service_at(a, "2026-08-17T12:00:00Z");
    CHECK(services.get_service(a)->service_at == noon);
    services.set_service_at(a, "2026-08-17T17:45:00+05:45");
    CHECK(services.get_service(a)->service_at == noon);
    services.set_service_at(a, "2026-08-17T09:30:00");

    // Newest first; no date last.
    const auto listed = services.list_services();
    REQUIRE(listed.size() == 3);
    CHECK(listed[0].id == b);
    CHECK(listed[1].id == a);
    CHECK(listed[2].id == c);
}

TEST_CASE("service tag counts take each tag once, by name", "[db][services]")
{
    seventhslide::model::Service one;
    one.tags = {"Youth", "Communion"};
    seventhslide::model::Service two;
    two.tags = {"youth"};
    const auto counts = seventhslide::db::service_tag_counts({one, two});
    CHECK(counts == std::vector<seventhslide::db::TagCount>{{"Communion", 1}, {"Youth", 2}});

    // An accented letter stands with its plain one, and numbers by value.
    one.tags = {"zion", "set 10", "éclat", "set 2"};
    CHECK(seventhslide::db::service_tag_counts({one})
          == std::vector<seventhslide::db::TagCount>{{"éclat", 1}, {"set 2", 1}, {"set 10", 1}, {"zion", 1}});
}

TEST_CASE("ConfigRepository settings and outputs", "[db][core][config]")
{
    Database db = memory_library();
    ConfigRepository config(db);

    config.set_setting("ccli_licence_number", "12345");
    config.set_setting("theme_priority", nlohmann::json::array({"content", "service", "global"}));
    auto settings = config.load_settings();
    REQUIRE(settings["ccli_licence_number"] == "12345");
    REQUIRE(settings["theme_priority"].size() == 3);

    OutputConfig out;
    out.name = "Main";
    out.canvas_width = 1920;
    out.canvas_height = 1080;
    // Element switches ride on the text theme, not on the output row: only
    // structural + intrinsic fields are persisted per output.
    out.song_themes.push_back(seventhslide::model::ThemeEntry{
        .id = "t1",
        .name = "Base",
        .style = {{"show_lyrics", false}, {"video_enabled", false}}});
    config.save_outputs({out});

    auto loaded = config.load_outputs();
    REQUIRE(loaded.size() == 1);
    REQUIRE(loaded[0].name == "Main");
    REQUIRE(loaded[0].canvas_width == 1920);
    REQUIRE(loaded[0].song_themes.size() == 1);
    REQUIRE(loaded[0].song_themes[0].style.at("show_lyrics") == false);
    REQUIRE(loaded[0].song_themes[0].style.at("video_enabled") == false);

    OutputConfig foldback;
    foldback.name = "Foldback";
    config.save_outputs({foldback, out});
    loaded = config.load_outputs();
    REQUIRE(loaded.size() == 2);
    REQUIRE(loaded[0].name == "Foldback");
    REQUIRE(loaded[1].name == "Main");
}

TEST_CASE("Outputs in one place come in the same order in every library", "[db][core]")
{
    // Added on two computers at once, each has the other's row after its own.
    const auto ids_in = [](std::initializer_list<const char*> added) {
        auto db = memory_library();
        for (const auto* id : added) {
            db.exec("INSERT INTO outputs (order_num, data) VALUES (1, '{\"id\": \""
                    + std::string(id) + "\"}')");
        }
        db.exec("INSERT INTO outputs (order_num, data) VALUES (0, '{\"id\": \"main\"}')");
        std::vector<std::string> ids;
        for (const auto& output : ConfigRepository(db).load_outputs()) {
            ids.push_back(output.id);
        }
        return ids;
    };
    const std::vector<std::string> in_order{"main", "foyer", "stage"};
    CHECK(ids_in({"foyer", "stage"}) == in_order);
    CHECK(ids_in({"stage", "foyer"}) == in_order);
}

TEST_CASE("service snapshots carry author roles", "[db][core][snapshots]")
{
    using seventhslide::model::Author;
    using seventhslide::model::AuthorRole;
    using seventhslide::model::k_author_role_arrangement;
    using seventhslide::model::k_author_role_words;

    Song s = make_song("Credited");
    s.authors = {Author{"Ada", {AuthorRole{std::string(k_author_role_words), {}}}},
                 Author{"Bo", {AuthorRole{std::string(k_author_role_arrangement), {}}}}};

    seventhslide::model::ServiceItem item;
    item.item_type = std::string{seventhslide::model::k_item_type_song};
    item.data = s.to_json();
    REQUIRE(item.song().authors == s.authors);
}

TEST_CASE("a database that fails to open leaves no connection behind", "[db]")
{
    seventhslide::test::ensure_qt_application();
    const auto before = QSqlDatabase::connectionNames();
    REQUIRE_THROWS(Database::open_file("/nonexistent-dir/for/sure/library.db"));
    REQUIRE(QSqlDatabase::connectionNames() == before);
}

TEST_CASE("A service's first items are the first in its order of the kinds asked for", "[db][core][services]")
{
    using seventhslide::model::ContentKind;
    Database db = memory_library();
    ServiceRepository services(db);
    const auto sid = services.create_service("Sunday");
    const auto last = services.add_item(sid, "song", {{"title", "Last"}});
    (void)services.add_item(sid, "divider", {{"title", "Welcome"}}, 0);
    const auto first = services.add_item(sid, "image", {{"title", "First"}}, 1);
    (void)services.add_item(sid, "video", {{"title", "Between"}}, 2);
    (void)services.add_item(services.create_service("Another"), "song", {{"title", "Not its own"}});

    const auto shown = [](ContentKind kind) { return kind == ContentKind::Song || kind == ContentKind::Image; };
    const std::vector both{*services.get_item(first), *services.get_item(last)};
    CHECK(services.first_items(sid, 1, shown) == std::vector{both[0]});
    CHECK(services.first_items(sid, 2, shown) == both);
    CHECK(services.first_items(sid, 5, shown) == both);
    CHECK(services.first_items(sid, 5, [](ContentKind) { return false; }).empty());
}

TEST_CASE("Removing a rundown row drops the actions that play it", "[db][core][services]")
{
    using seventhslide::model::PlayAction;
    Database db = memory_library();
    ServiceRepository services(db);
    const auto sid = services.create_service("Sunday");
    const auto lead = services.add_item(sid, "divider", {{"title", "Lead"}});
    const auto played = services.add_item(sid, "divider", {{"title", "Played"}});
    const auto kept = services.add_item(sid, "divider", {{"title", "Kept"}});

    auto item = *services.get_item(lead);
    seventhslide::model::set_actions(item, {PlayAction{played}, PlayAction{kept}});
    services.replace_item_data(lead, item.data);

    REQUIRE(services.remove_item(played));
    const auto after = *services.get_item(lead);
    REQUIRE(seventhslide::model::actions_of(after) == std::vector<seventhslide::model::Action>{PlayAction{kept}});
    REQUIRE_FALSE(services.remove_item(played));
}

TEST_CASE("Rows removed together leave what removing one after another does", "[db][core][services]")
{
    using seventhslide::db::marked_records;
    using seventhslide::db::Transaction;
    using seventhslide::model::PlayAction;
    Database db = memory_library();
    ServiceRepository services(db);
    const auto sid = services.create_service("Sunday");
    std::vector<std::int64_t> rows;
    for (const char* title : {"A", "B", "C", "D", "E", "F"}) {
        rows.push_back(services.add_item(sid, "divider", {{"title", title}}));
    }
    const std::vector<std::int64_t> going{rows[4], rows[2], rows[1]};
    const auto other = services.create_service("Another");
    const auto beside = services.add_item(other, "divider", {{"title", "Beside"}});
    const auto play = [&](std::int64_t row, const std::vector<seventhslide::model::Action>& actions) {
        auto item = *services.get_item(row);
        seventhslide::model::set_actions(item, actions);
        services.replace_item_data(row, item.data);
    };
    play(rows[0], {PlayAction{rows[1]}, PlayAction{rows[3]}, PlayAction{rows[4]}});
    play(rows[1], {PlayAction{rows[2]}, PlayAction{rows[5]}});  // one that goes plays another
    play(rows[3], {PlayAction{rows[2]}});
    play(rows[5], {PlayAction{rows[0]}});
    play(beside, {PlayAction{rows[4]}});  // in another service: left as it is
    db.exec("DELETE FROM sync_outbox");

    const auto was = services.list_items(sid);
    const auto kept = services.get_item(beside);
    std::vector<seventhslide::model::ServiceItem> left;
    std::vector<seventhslide::db::MarkedRecord> marks;
    std::int64_t statements_for_one = 0;
    {
        const Transaction tried(db);  // rolled back
        for (const auto id : going) {
            const auto before = db.statements_prepared();
            REQUIRE(services.remove_item(id));
            statements_for_one = std::max(statements_for_one, db.statements_prepared() - before);
        }
        left = services.list_items(sid);
        marks = marked_records(db);
    }
    REQUIRE(left.size() == 3);
    REQUIRE(marks.size() == 5);  // the three gone, and the two that played them

    // One that is not there: none goes.
    CHECK_FALSE(services.remove_items({rows[4], 9999, rows[1]}));
    CHECK(services.list_items(sid) == was);
    CHECK(marked_records(db).empty());

    const auto before = db.statements_prepared();
    CHECK(services.remove_items(going));
    CHECK(db.statements_prepared() - before == statements_for_one);
    CHECK(services.list_items(sid) == left);
    CHECK(marked_records(db) == marks);
    CHECK(seventhslide::model::actions_of(left[0]) == std::vector<seventhslide::model::Action>{PlayAction{rows[3]}});
    CHECK(seventhslide::model::actions_of(left[1]).empty());
    CHECK(seventhslide::model::actions_of(left[2]) == std::vector<seventhslide::model::Action>{PlayAction{rows[0]}});
    CHECK(services.get_item(beside) == kept);
}

TEST_CASE("A service's copy has all it holds, its actions playing its own rows", "[db][core][services]")
{
    using seventhslide::model::PlayAction;
    Database db = memory_library();
    ServiceRepository services(db);
    const auto sid = services.create_service("Sunday");
    services.set_service_at(sid, "2026-03-01T10:30:00");
    services.set_service_tags(sid, {"Communion"});
    services.set_service_theme_map(sid, {{"out-Main", {{"text", "Big"}}}});
    services.set_service_audio_fades(sid, {{"out-Main", {{"fade_in_ms", 500}}}});
    const auto lead = services.add_item(sid, "song", {{"title", "Lead"}});
    const auto beside = services.add_item(sid, "image", {{"title", "Beside"}, {"stack_id", "lower"}});
    const auto first = services.add_item(sid, "divider", {{"title", "First"}}, 0);
    auto playing = *services.get_item(lead);
    seventhslide::db::TimerRepository timers(db);
    seventhslide::model::Timer welcome{.service_id = sid, .name = "Welcome", .length_s = 90};
    seventhslide::model::Timer library_own{.name = "Break"};
    timers.create(welcome);
    timers.create(library_own);
    // One of its actions names a row that is gone.
    seventhslide::model::set_actions(playing, {PlayAction{beside}, PlayAction{999}});
    services.replace_item_data(lead, playing.data);
    const auto before = services.list_items(sid);

    const auto copy = services.duplicate_service(sid, "Next Sunday");
    REQUIRE(copy);
    REQUIRE(*copy != sid);
    const auto made = *services.get_service(*copy);
    const auto from = *services.get_service(sid);
    CHECK(made.name == "Next Sunday");
    CHECK(made.tags == from.tags);
    CHECK(made.theme_map == from.theme_map);
    CHECK(made.audio_fades == from.audio_fades);
    REQUIRE_FALSE(from.audio_fades.empty());
    CHECK(made.service_at == made.created_at);  // now, as a new one's
    const auto own = timers.list(*copy);
    REQUIRE(own.size() == 1);
    CHECK(own[0].name == "Welcome");
    CHECK(own[0].length_s == 90);
    CHECK(own[0].uid != welcome.uid);
    CHECK(timers.list_all().size() == 3);

    const auto rows = services.list_items(*copy);
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].title() == "First");
    CHECK(rows[1].title() == "Lead");
    CHECK(rows[2].title() == "Beside");
    CHECK(rows[0].item_type == "divider");
    CHECK(rows[2].data == before[2].data);
    CHECK(seventhslide::model::actions_of(rows[1])
          == std::vector<seventhslide::model::Action>{PlayAction{*rows[2].item_id}});
    const std::vector<std::int64_t> originals{lead, beside, first};
    for (const auto& row : rows) {
        CHECK(std::ranges::find(originals, *row.item_id) == originals.end());
    }

    // The one it was made from is as it was.
    CHECK(services.list_items(sid) == before);
    CHECK_FALSE(services.duplicate_service(999, "Nothing"));
    CHECK(services.list_services().size() == 2);
}

TEST_CASE("query helpers bind in order and name the statement that failed", "[db]")
{
    using Catch::Matchers::StartsWith;
    using seventhslide::db::exec;
    using seventhslide::db::prepare;
    Database db = memory_library();

    exec(db, QStringLiteral("CREATE TABLE t (id INTEGER PRIMARY KEY, a TEXT, b INTEGER NOT NULL)"),
         {}, "create");
    // A prepared statement runs again with fresh values in every position.
    auto insert = prepare(db, QStringLiteral("INSERT INTO t (a, b) VALUES (?, ?)"), "insert");
    exec(insert, {QStringLiteral("one"), 1}, "insert");
    exec(insert, {QVariant(), 2}, "insert");

    auto rows = exec(db, QStringLiteral("SELECT a, b FROM t WHERE b >= ? ORDER BY b"), {1},
                     "select");
    REQUIRE(rows.next());
    REQUIRE(rows.value(0).toString() == QStringLiteral("one"));
    REQUIRE(rows.next());
    REQUIRE(rows.value(0).isNull());
    REQUIRE(rows.value(1).toInt() == 2);
    REQUIRE_FALSE(rows.next());

    // Not SQL: the statement does not compile.
    REQUIRE_THROWS_WITH(exec(db, QStringLiteral("SELEKT 1"), {}, "read things"),
                        StartsWith("prepare read things: "));
    // Compiles but fails when run: NOT NULL.
    REQUIRE_THROWS_WITH(exec(insert, {QStringLiteral("three"), QVariant()}, "insert"),
                        StartsWith("insert: "));
}
