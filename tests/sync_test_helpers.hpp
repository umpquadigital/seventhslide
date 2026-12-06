#pragma once

// A library with one of everything that syncs, every reference set, for the
// sync tests; a check that two libraries hold the same records; the media
// files a library misses; a snapshot written or read whole; and a store that
// counts what is done to it.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/snapshot.hpp>
#include <seventhslide/sync/sync_engine.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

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
    db.exec("INSERT INTO service_items (service_id, song_id, order_num, item_type) "
            "VALUES (1, 1, 0, 'song')");
    db.exec(R"(INSERT INTO service_items (service_id, order_num, item_type, data)
            VALUES (1, 1, 'bible', '{"bible_id":1,"book":"John","chapter":3}'))");
    db.exec(R"(INSERT INTO service_items (service_id, order_num, item_type, data)
            VALUES (1, 2, 'image_folder', '{"folder_id":2,"folder_name":"Easter","also_play":[1]}'))");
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
            CHECK(db::read_record(a, table, key) == db::read_record(b, table, key));
        }
    }
}

/// The media files records in ``engine``'s library own that are not on the
/// disk (``SyncEngine::missing_media``).
inline std::vector<db::MediaDigest> missing_media(sync::SyncEngine& engine)
{
    return engine.missing_media(engine.media_use());
}

/// A snapshot put together whole: its index's label and every part's
/// entries, in order.
struct Snapshot {
    int format = sync::k_snapshot_format;
    int schema = db::k_schema_version;
    std::string library;
    std::string machine;
    std::string computer;
    std::string time;
    std::int64_t counter = 0;
    std::map<std::string, std::int64_t> files;
    std::map<std::string, std::string> stamps;
    std::vector<sync::SnapshotRecord> records;
    std::vector<db::HeldChange> held;
    std::vector<db::MediaDigest> media;
};

/// Write ``snapshot``, its entries in order, to ``store`` as ``name``: its
/// parts (of about ``part_bytes``), then its index, signed with ``key``.
/// What it was written as.
inline sync::SnapshotIndex write_snapshot(sync::SyncStore& store, const sync::SnapshotName& name,
                                          const Snapshot& snapshot, const crypto::SigningKey& key,
                                          std::int64_t part_bytes = sync::k_snapshot_part_bytes)
{
    sync::PartWriter parts(
        [&](const sync::SnapshotPartRef& part, std::string_view bytes) { store.write_part(part.sha256, bytes); },
        part_bytes);
    for (const auto& r : snapshot.records) {
        parts.add(r);
    }
    for (const auto& h : snapshot.held) {
        parts.add(h);
    }
    for (const auto& m : snapshot.media) {
        parts.add(m);
    }
    auto index = parts.finish();
    index.format = snapshot.format;
    index.schema = snapshot.schema;
    index.library = snapshot.library;
    index.machine = snapshot.machine;
    index.computer = snapshot.computer;
    index.time = snapshot.time;
    index.counter = snapshot.counter;
    index.files = snapshot.files;
    index.stamps = snapshot.stamps;
    store.write_snapshot(name, sync::seal(sync::snapshot_index_to_json(index), {{sync::k_signed_as_computer, &key}}));
    return index;
}

/// The index of snapshot ``name`` in ``store``.
inline sync::SnapshotIndex read_index(sync::SyncStore& store, const sync::SnapshotName& name)
{
    return sync::snapshot_index_from_json(sync::unseal(store.read_snapshot(name), "A test").body);
}

/// Snapshot ``name`` in ``store``, its parts put together.
inline Snapshot read_snapshot(sync::SyncStore& store, const sync::SnapshotName& name)
{
    const auto index = read_index(store, name);
    Snapshot out{index.format, index.schema, index.library, index.machine, index.computer,
                 index.time,   index.counter, index.files,   index.stamps, {}, {}, {}};
    sync::PartReader reader(index);
    for (const auto& ref : index.parts) {
        auto part = reader.next(store.read_part(ref.sha256));
        std::ranges::move(part.records, std::back_inserter(out.records));
        std::ranges::move(part.held, std::back_inserter(out.held));
        std::ranges::move(part.media, std::back_inserter(out.media));
    }
    reader.finish();
    return out;
}

/// A store on a folder that counts the member list entries and change files
/// read from it, the listings of it and the parts written to it: from any
/// thread, as the link's. It can hold the reads of whole files too.
class CountingStore final : public sync::SyncStore {
public:
    explicit CountingStore(std::filesystem::path root) : folder_(std::move(root)) {}

    std::atomic<int> member_reads = 0;
    std::atomic<int> change_reads = 0;
    std::atomic<int> listings = 0;
    std::atomic<int> part_writes = 0;
    /// While set, it cannot be listed, as a folder that will not open.
    std::atomic<bool> unlisted = false;
    /// How many change files, snapshots and parts may be read: a read past
    /// that waits, on the thread reading, until this is raised.
    std::atomic<int> files_let = std::numeric_limits<int>::max();
    /// The change files, snapshots and parts read, or failed to be.
    std::atomic<int> files_read = 0;

    std::vector<std::string> machines(sync::Numbered kind) override
    {
        ++listings;
        if (unlisted) {
            throw sync::StoreUnreadable("The folder could not be read");
        }
        return folder_.machines(kind);
    }
    std::vector<std::int64_t> sequences(sync::Numbered kind, std::string_view machine) override
    {
        return folder_.sequences(kind, machine);
    }
    std::string read(sync::Numbered kind, std::string_view machine, std::int64_t sequence) override
    {
        member_reads += kind == sync::Numbered::Members ? 1 : 0;
        change_reads += kind == sync::Numbered::Changes ? 1 : 0;
        if (kind != sync::Numbered::Changes) {
            return folder_.read(kind, machine, sequence);
        }
        return whole_file([&] { return folder_.read(kind, machine, sequence); });
    }
    void write(sync::Numbered kind, std::string_view machine, std::int64_t sequence,
               std::string_view contents) override
    {
        folder_.write(kind, machine, sequence, contents);
    }
    void set_aside(sync::Numbered kind, std::string_view machine, std::int64_t sequence) override
    {
        folder_.set_aside(kind, machine, sequence);
    }
    void set_aside_snapshot(const sync::SnapshotName& name) override
    {
        folder_.set_aside_snapshot(name);
    }
    void drop_changes_through(std::string_view machine, std::int64_t sequence) override
    {
        folder_.drop_changes_through(machine, sequence);
    }
    std::int64_t dropped_through(std::string_view machine) override
    {
        return folder_.dropped_through(machine);
    }
    std::vector<sync::SnapshotName> snapshots() override { return folder_.snapshots(); }
    std::string read_snapshot(const sync::SnapshotName& name) override
    {
        return whole_file([&] { return folder_.read_snapshot(name); });
    }
    void write_snapshot(const sync::SnapshotName& name, std::string_view contents) override
    {
        folder_.write_snapshot(name, contents);
    }
    bool remove_snapshot(const sync::SnapshotName& name) override
    {
        return folder_.remove_snapshot(name);
    }
    std::vector<sync::PartFile> parts() override { return folder_.parts(); }
    bool keep_part(std::string_view sha256) override { return folder_.keep_part(sha256); }
    std::string read_part(std::string_view sha256) override
    {
        return whole_file([&] { return folder_.read_part(sha256); });
    }
    void write_part(std::string_view sha256, std::string_view contents) override
    {
        folder_.write_part(sha256, contents);
    }
    void write_checked_part(std::string_view sha256, std::string_view contents) override
    {
        ++part_writes;
        folder_.write_checked_part(sha256, contents);
    }
    bool remove_part(std::string_view sha256, std::filesystem::file_time_type touched_before) override
    {
        return folder_.remove_part(sha256, touched_before);
    }
    void set_aside_part(std::string_view sha256) override { folder_.set_aside_part(sha256); }
    std::vector<std::string> admin_keys() override { return folder_.admin_keys(); }
    std::string read_admin_key(std::string_view fingerprint) override
    {
        return folder_.read_admin_key(fingerprint);
    }
    void write_admin_key(std::string_view fingerprint, std::string_view contents) override
    {
        folder_.write_admin_key(fingerprint, contents);
    }

private:
    /// ``read``, once ``files_let`` lets it; counted when done, whether or
    /// not it throws, so the next in turn is let by the next one let.
    template <class Read>
    std::string whole_file(Read&& read)
    {
        const int turn = ++files_begun_;
        while (turn > files_let.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        try {
            auto text = std::forward<Read>(read)();
            ++files_read;
            return text;
        } catch (...) {
            ++files_read;
            throw;
        }
    }

    sync::FolderStore folder_;
    std::atomic<int> files_begun_ = 0;
};


}  // namespace seventhslide::test
