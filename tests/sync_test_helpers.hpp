#pragma once

// A library with one of everything that syncs, every reference set, for the
// sync tests, and a check that two libraries hold the same records.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/model/output_config.hpp>

#include <algorithm>

namespace seventhslide::test {

/// One of everything, every reference set.
inline void fill_library(db::Database& db)
{
    db.exec("INSERT INTO songs (id, title, lyrics, key) VALUES (1, 'Amazing Grace', '[V1]\nline', 'G')");
    db.exec("INSERT INTO songs (id, title, lyrics) VALUES (2, 'It Is Well', '[V1]\nline')");
    db.exec("INSERT INTO bibles (id, name, abbreviation) VALUES (1, 'King James', 'KJV')");
    db.exec("INSERT INTO verses (bible_id, book, chapter, verse_num, text) VALUES "
            "(1, 'John', 3, 16, 'For God so loved'), (1, 'Genesis', 1, 1, 'In the beginning')");
    db.exec(R"(INSERT INTO style_profiles (id, name, data) VALUES (1, 'Default',
            '{"songs":{"1":{"main":"t1"},"99":{"main":"gone"}},"song_verse_orders":{"2":"V1 C"}}'))");
    db::ConfigRepository config(db);
    config.set_setting("active_profile_id", 1);
    config.set_setting("songs_sort", "title");
    db.exec("INSERT INTO image_folders (id, name) VALUES (1, 'Backgrounds')");
    db.exec("INSERT INTO image_folders (id, name, parent_id) VALUES (2, 'Easter', 1)");
    db.exec("INSERT INTO video_folders (id, name) VALUES (1, 'Intros')");
    db.exec("INSERT INTO audio_folders (id, name) VALUES (1, 'Preludes')");
    db.exec("INSERT INTO freeform_folders (id, name) VALUES (1, 'Sermons')");
    db.exec("INSERT INTO services (id, name, tags) VALUES (1, 'Sabbath', '[\"Easter\"]')");
    db.exec(R"(INSERT INTO service_items (service_id, order_num, item_type, data)
            VALUES (1, 0, 'song', '{"title":"Amazing Grace","lyrics":"[V1]\nline","key":"G"}'))");
    db.exec(R"(INSERT INTO service_items (service_id, order_num, item_type, data)
            VALUES (1, 1, 'bible', '{"book":"John","chapter":3}'))");
    db.exec(R"(INSERT INTO service_items (service_id, order_num, item_type, data)
            VALUES (1, 2, 'image', '{"title":"Easter","actions":[{"play":1}]}'))");
    db.exec("INSERT INTO timers (name) VALUES ('Offering')");
    db.exec("INSERT INTO timers (service_id, name, kind, limit_s) VALUES (1, 'Sermon', 'elapsed', 1800)");
    db.exec("INSERT INTO freeform_items (name, folder_id, document) "
            "VALUES ('Sermon slides', 1, '{\"schema_version\":1}')");
    db.exec("INSERT INTO web_folders (id, name) VALUES (1, 'Screens')");
    db.exec("INSERT INTO web_pages (name, url, folder_id) "
            "VALUES ('Countdown', 'https://example.com/countdown', 1)");
    db.exec("INSERT INTO image_files (filename, display_name) VALUES ('ab12.png', 'Lilies')");
    db.exec("INSERT INTO video_files (filename, display_name) VALUES ('cd34.mp4', 'Welcome')");
    db.exec("INSERT INTO audio_files (filename, display_name) VALUES ('ef56.mp3', 'Prelude')");
    db.exec("INSERT INTO image_folder_items (folder_id, filename, sort_order) VALUES (2, 'ab12.png', 3)");
    db.exec("INSERT INTO video_folder_items (folder_id, filename) VALUES (1, 'cd34.mp4')");
    db.exec("INSERT INTO audio_folder_items (folder_id, filename) VALUES (1, 'ef56.mp3')");
    model::OutputConfig main;
    main.id = "main";
    main.name = "Main";
    model::OutputConfig foldback;
    foldback.id = "foldback";
    foldback.name = "Foldback";
    config.save_outputs({main, foldback});
    // A signage program, its output and an entry of its schedule.
    db.exec("INSERT INTO signage_programs (id, name, time_zone, auto_send) VALUES (1, 'Lobby', 'UTC', 1)");
    db.exec(R"(INSERT INTO signage_outputs (program_id, order_num, data, uid)
            VALUES (1, 0, '{"name":"Window"}', '0123456789abcdef0123456789abcdef'))");
    db.exec(R"(INSERT INTO signage_entries (program_id, order_num, item_type, data)
            VALUES (1, 0, 'image', '{"filename":"ab12.png","title":"Lilies"}'))");
    // A signage machine, its screen, the program's output on it, and a
    // source of its.
    db.exec(R"(INSERT INTO signage_machines (machine_id, name, hardware, reported_at)
            VALUES ('lobby', 'Lobby screen', '{"displays":[{"key":"serial:A1","label":"Screen 1"}]}',
                    '2026-11-30T09:00:00Z'))");
    db.exec(R"(INSERT INTO signage_destinations (machine_id, destination, data)
            VALUES ('lobby', 'd1', '{"id":"d1","type":"display","enabled":true,"key":"serial:A1",
                                     "name":"Screen 1","label":"Screen 1"}'))");
    db.exec(R"(INSERT INTO signage_routes (program_id, machine_id, destination, output_id)
            VALUES (1, 'lobby', 'd1', (SELECT id FROM signage_outputs WHERE program_id = 1)))");
    db.exec(R"sql(INSERT INTO signage_sources (program_id, machine_id, source, data)
            VALUES (1, 'lobby', 'a088ff7fc3d50451f597ed6c10f3442761536583200574dd73034a84032e3c68',
                    '{"source":"ndi:CAM (1)","shows":{"kind":"device","name":"USB Camera"}}'))sql");
    // A Send to it, as the row keeps it (its sealed text is not read here).
    db.exec(R"(INSERT INTO signage_sends (machine_id, sent_at, sender, send, edition, uid)
            VALUES ('lobby', '2026-11-30T09:00:00.000Z', 'church', 'a sealed Send', '',
                    'fedcba9876543210fedcba9876543210'))");
}

/// ``a`` and ``b`` hold the same records, each the same.
inline void check_same_records(db::Database& a, db::Database& b)
{
    for (const auto table : db::record_tables_in_order()) {
        INFO(table);
        auto keys = db::record_keys(a, table);
        auto others = db::record_keys(b, table);
        std::ranges::sort(keys);
        std::ranges::sort(others);
        CHECK(keys == others);
        for (const auto& key : keys) {
            INFO(key);
            CHECK(db::read_record(a, table, key).value_or(nullptr).dump()
                  == db::read_record(b, table, key).value_or(nullptr).dump());
        }
    }
}

}  // namespace seventhslide::test
