#pragma once

// A library and its editors' changes to it, worked out from a seed alone, for
// the sync tests that edit at random; the folder delete the media window
// makes; and a number a test reads from the environment.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/db/web_page_repository.hpp>

#include <QSqlQuery>
#include <QString>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace seventhslide::test {

/// ``name`` from the environment as a number, or ``otherwise`` when it is not
/// set: a seed, a count of seeds or steps. Set to anything but a whole
/// number, the test fails.
inline int env_number(const char* name, int otherwise)
{
    const char* env = std::getenv(name);
    if (env == nullptr) {
        return otherwise;
    }
    const std::string_view text(env);
    int n = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), n);
    INFO(name << "=" << text);
    REQUIRE((error == std::errc() && end == text.data() + text.size()));
    return n;
}

/// Delete ``kind``'s folder ``id`` with its files, from ``db`` and the media
/// folder ``media``, as ``MediaController::delete_folder`` does.
inline void delete_media_folder(db::Database& db, const std::filesystem::path& media, db::MediaKind kind,
                                std::int64_t id)
{
    db::MediaRepository files(db);
    std::vector<std::string> removed;
    {
        db::Transaction tx(db);
        const auto filenames = files.delete_folder_tree(kind, id);
        const auto still_linked = files.list_linked_filenames(kind);
        const auto shown = files.referenced_files(kind, filenames);
        for (const auto& name : filenames) {
            if (still_linked.contains(name)) {
                continue;
            }
            files.unlink_filename_from_folders(kind, name);
            if (shown.contains(name)) {
                files.set_file_visible(kind, name, false);
                continue;
            }
            files.remove_file(kind, name);
            removed.push_back(name);
        }
        tx.commit();
    }
    for (const auto& name : removed) {
        std::filesystem::remove(media / db::media_subdir(kind) / name);
    }
}

/// A library and its editors' changes to it, worked out from a seed alone:
/// the uids too, which decide the order changes are made and applied in, and
/// every synced time it writes. One draw of the generator for each
/// ``below``, so the same seed edits the same way for as long as the kinds
/// drawn from do not change. Which of two
/// draws comes first is never left to the compiler.
class RandomEdits {
public:
    /// What ``edit`` draws from: ``Today`` the kinds the first sync tests
    /// were written with (their seeds' edits stay as they were); ``Wider``
    /// those and the rest the window makes (``edit``), on a library with more
    /// in it (``fill_more``).
    enum class Kinds { Today, Wider };

    explicit RandomEdits(unsigned seed, Kinds kinds = Kinds::Today) : rng_(seed), kinds_(kinds) {}

    /// Off: each kind that deletes a record does something that deletes
    /// nothing instead (``edit``).
    bool deletes = true;
    /// Off: no list of words (a service's tags, a song's topics, a
    /// document's tags) changes; the song's text does instead.
    bool word_lists = true;

    int below(int n) { return static_cast<int>(rng_() % static_cast<unsigned>(n)); }

    std::string uid()
    {
        std::string out;
        for (int i = 0; i < 32; ++i) {
            out += "0123456789abcdef"[below(16)];
        }
        return out;
    }

    /// Folders of every kind, what is filed in them, songs, Bibles and a
    /// service holding copies of the songs, each with a uid of its own.
    void fill(db::Database& db)
    {
        for (int i = 0; i < 4; ++i) {
            const auto n = std::to_string(i);
            db.exec("INSERT INTO songs (title, lyrics, uid) VALUES ('Song " + n + "', 'x', '" + uid() + "')");
            for (const std::string kind : {"image", "video", "audio", "freeform", "web"}) {
                db.exec("INSERT INTO " + kind + "_folders (name, uid) VALUES ('" + n + "', '" + uid() + "')");
            }
            db.exec("INSERT INTO image_files (filename, display_name) VALUES ('p" + n + ".png', 'x')");
            db.exec("INSERT INTO freeform_items (name, document, folder_id, uid) VALUES ('d" + n + "', '{}', "
                    + std::to_string(i + 1) + ", '" + uid() + "')");
            db.exec("INSERT INTO web_pages (name, url, folder_id, uid) VALUES ('w" + n + "', 'https://example.com', "
                    + std::to_string(i + 1) + ", '" + uid() + "')");
            db.exec("INSERT INTO image_folder_items (folder_id, filename) VALUES (" + std::to_string(i + 1) + ", 'p" + n
                    + ".png')");
        }
        db.exec("INSERT INTO bibles (name, uid) VALUES ('KJV', '" + uid() + "')");
        db.exec("INSERT INTO services (name, uid) VALUES ('Sabbath', '" + uid() + "')");
        for (int i = 0; i < 4; ++i) {
            db.exec("INSERT INTO service_items (service_id, order_num, item_type, data, uid) SELECT 1, "
                    + std::to_string(i) + ", 'song', json_object('title', title, 'lyrics', lyrics), '" + uid()
                    + "' FROM songs WHERE id = " + std::to_string(i + 1));
        }
        db.exec("INSERT INTO style_profiles (name, data, uid) VALUES ('Default', "
                "'{\"songs\":{\"1\":{},\"2\":{}},\"song_verse_orders\":{}}', '" + uid() + "')");
    }

    /// What ``Wider`` edits find besides ``fill``'s, called right after it:
    /// tags on the service and the documents, topics on two songs, verses in
    /// the Bible, a second service holding copies of a song, a page, a folder
    /// and a passage of the Bible, and an image with its file in ``media``. Every time a row keeps
    /// is the same on every run (``k_created``), not the wall clock the
    /// schema would write.
    void fill_more(db::Database& db, const std::filesystem::path& media)
    {
        db::ServiceRepository(db).set_service_tags(1, {"Easter"});
        db::SongRepository songs(db);
        for (const std::int64_t id : {1, 2}) {
            auto song = songs.get(id);
            REQUIRE(song);
            song->topics = {"Praise"};
            songs.update(*song);
        }
        db::FreeformRepository freeform(db);
        for (std::int64_t id = 1; id <= 4; ++id) {
            auto item = freeform.get_item(id);
            REQUIRE(item);
            item->tags = {"Youth"};
            freeform.update_item(*item);
        }
        add_verses(db, 1);
        db.exec("INSERT INTO services (name, uid) VALUES ('Vespers', '" + uid() + "')");
        const auto vespers = std::to_string(db.query_int64("SELECT id FROM services WHERE name = 'Vespers'", -1));
        const std::vector<std::string> items = {
            "'song', (SELECT json_object('title', title, 'lyrics', lyrics) FROM songs WHERE id = 1)",
            "'web', (SELECT json_object('name', name, 'url', url) FROM web_pages WHERE id = 1)",
            "'image', (SELECT json_object('title', name) FROM image_folders WHERE id = 2)",
            "'bible', (SELECT json_object('book', 'John', 'chapter', 1, 'version', name) FROM bibles WHERE id = 1)"};
        for (std::size_t i = 0; i < items.size(); ++i) {
            db.exec("INSERT INTO service_items (service_id, order_num, item_type, data, uid) VALUES (" + vespers + ", "
                    + std::to_string(i) + ", " + items[i] + ", '" + uid() + "')");
        }
        add_image(db, media);
        db.exec(std::string("UPDATE services SET created_at = '") + k_created + "', service_at = '" + k_created + "'");
        db.exec(std::string("UPDATE bibles SET created_at = '") + k_created + "'");
    }

    /// One edit to ``db``, whose media folder is ``media``, as the app makes
    /// it.
    void edit(db::Database& db, const std::filesystem::path& media)
    {
        using db::MediaKind;
        db::MediaRepository files(db);
        db::FreeformRepository freeform(db);
        db::WebPageRepository pages(db);
        const int kind = below(3);  // images, documents, pages
        const std::string folders = kind == 0 ? "image_folders" : kind == 1 ? "freeform_folders" : "web_folders";
        auto tree = kind == 0 ? files.folders(MediaKind::Image) : kind == 1 ? freeform.folders() : pages.folders();
        const auto folder = pick(db, folders);
        const auto other = pick(db, folders);
        const auto song = pick(db, "songs");
        const auto item = pick(db, "service_items");
        const auto rename_folder = [&] {
            if (folder) {
                (void)tree.rename(*folder, "renamed " + std::to_string(below(100)));
            }
        };
        const auto add_song = [&] {
            db.exec("INSERT INTO songs (title, lyrics, uid) VALUES ('new', 'x', '" + uid() + "')");
        };
        const int what = below(kinds_ == Kinds::Wider ? k_today + k_wider : k_today);
        switch (what) {
        case 0:
        case 1:
            if (!deletes) {
                rename_folder();
            } else if (folder && kind == 0) {
                delete_media_folder(db, media, MediaKind::Image, *folder);
            } else if (folder && kind == 1) {
                (void)freeform.delete_folder_tree(*folder);
            } else if (folder) {
                (void)pages.delete_folder_tree(*folder);
            }
            break;
        case 2:
        case 3:
        case 4:
            if (folder) {
                (void)tree.move(*folder, below(3) == 0 ? std::nullopt : other);
            }
            break;
        case 5:
            db.exec("INSERT INTO " + folders + " (name, parent_id, uid) VALUES ('new', "
                    + (folder ? std::to_string(*folder) : "NULL") + ", '" + uid() + "')");
            break;
        case 6:
            rename_folder();
            break;
        case 7:
        case 8:
            if (folder && kind == 0) {
                db.exec("INSERT OR IGNORE INTO image_folder_items (folder_id, filename) SELECT "
                        + std::to_string(*folder) + ", filename FROM image_files WHERE filename = 'p"
                        + std::to_string(below(4)) + ".png'");
            } else if (const auto row = pick(db, kind == 1 ? "freeform_items" : "web_pages"); row && kind != 0) {
                (void)(kind == 1 ? freeform.move_item(*row, other) : pages.move_item(*row, other));
            }
            break;
        case 9:
            if (!deletes) {
                add_song();
            } else if (song) {
                REQUIRE(db::SongRepository(db).remove(*song));
            }
            break;
        case 10:
            add_song();
            break;
        case 11:
            if (song && item) {
                db.exec("UPDATE service_items SET data = (SELECT json_object('title', title, 'lyrics', lyrics) "
                        "FROM songs WHERE id = " + std::to_string(*song) + ") WHERE id = " + std::to_string(*item));
            }
            break;
        case 12:
            if (item && folder && kind != 1) {
                db::ServiceRepository services(db);
                auto data = services.get_item(*item)->data;
                if (kind == 0) {
                    data["title"] = "Folder " + std::to_string(*folder);
                } else if (const auto page = pick(db, "web_pages")) {
                    data["url"] = "https://example.com/" + std::to_string(*page);
                }
                services.replace_item_data(*item, data);
            }
            break;
        case 13:
            if (const auto page = pick(db, "web_pages"); page && below(2) == 0 && deletes) {
                (void)pages.remove_item(*page);
            } else if (song) {
                db.exec("UPDATE style_profiles SET data = '{\"songs\":{\"" + std::to_string(*song)
                        + "\":{}},\"song_verse_orders\":{}}'");
            }
            break;
        case 14:
            if (const auto bible = pick(db, "bibles"); bible && below(2) == 0 && deletes) {
                REQUIRE(db::BibleRepository(db).remove(*bible));
            } else if (kinds_ == Kinds::Wider) {
                db.exec("INSERT INTO bibles (name, created_at, uid) VALUES ('new', '" + std::string(k_created) + "', '"
                        + uid() + "')");
                add_verses(db, db.query_int64("SELECT MAX(id) FROM bibles", -1));
            } else {
                db.exec("INSERT INTO bibles (name, uid) VALUES ('new', '" + uid() + "')");
            }
            break;
        default:
            edit_wider(db, media, what - k_today);
            break;
        }
    }

private:
    /// How many kinds ``Today`` draws from, and how many more ``Wider`` does.
    static constexpr int k_today = 15;
    static constexpr int k_wider = 13;
    /// The time every row ``Wider`` makes was made at, and every service is
    /// held at.
    static constexpr const char* k_created = "2026-01-01T09:00:00";

    /// The kinds of edit only ``Wider`` draws.
    void edit_wider(db::Database& db, const std::filesystem::path& media, int what)
    {
        using db::MediaKind;
        db::ServiceRepository services(db);
        db::SongRepository songs(db);
        db::FreeformRepository freeform(db);
        db::MediaRepository files(db);
        if (!word_lists && what <= 2) {
            what = 3;  // the song's text, which is no list
        }
        switch (what) {
        case 0:
            if (const auto service = pick(db, "services")) {
                auto s = services.get_service(*service);
                REQUIRE(s);
                services.set_service_tags(*service, toggled(s->tags));
            }
            break;
        case 1:
            if (const auto id = pick(db, "songs")) {
                auto song = songs.get(*id);
                REQUIRE(song);
                song->topics = toggled(song->topics);
                songs.update(*song);
            }
            break;
        case 2:
            if (const auto id = pick(db, "freeform_items")) {
                auto document = freeform.get_item(*id);
                REQUIRE(document);
                document->tags = toggled(document->tags);
                freeform.update_item(*document);
            }
            break;
        case 3:
            if (const auto id = pick(db, "songs")) {
                auto song = songs.get(*id);
                REQUIRE(song);
                const int part = below(3);  // the text, the title (each keeps both), the playing key (latest wins)
                const auto n = std::to_string(below(100));
                if (part == 0) {
                    song->lyrics = "[V1]\nline " + n;
                } else if (part == 1) {
                    song->title = "Song " + n;
                } else {
                    song->transpose = below(7) - 3;
                }
                songs.update(*song);
            }
            break;
        case 4:
            if (const auto id = pick(db, "freeform_items")) {
                auto document = freeform.get_item(*id);
                REQUIRE(document);
                const auto n = std::to_string(below(100));
                if (below(2) == 0) {
                    document->document = nlohmann::json{{"note", "edit " + n}};
                } else {
                    document->name = "d " + n;
                }
                freeform.update_item(*document);
            }
            break;
        case 5:
            if (const auto service = pick(db, "services")) {
                if (deletes) {
                    (void)services.delete_service(*service);
                } else {
                    services.rename_service(*service, "renamed " + std::to_string(below(100)));
                }
            }
            break;
        case 6:
            add_service(db);
            break;
        case 7:
            if (const auto id = pick(db, "service_items")) {
                if (below(2) == 0 && deletes) {
                    (void)services.remove_item(*id);
                } else {
                    reorder(db, *id);
                }
            }
            break;
        case 8:
            if (below(2) == 0) {
                move_folder(db);
            } else if (const auto name = pick_name(db, "image_files", "filename"); name) {
                const auto folder = pick(db, "image_folders");
                if (deletes) {
                    files.move_filename_to_folder(MediaKind::Image, *name, folder);
                } else if (folder) {
                    db.exec("INSERT OR IGNORE INTO image_folder_items (folder_id, filename) VALUES ("
                            + std::to_string(*folder) + ", '" + *name + "')");
                }
            }
            break;
        case 9:
            if (const auto bible = pick(db, "bibles")) {
                (void)db::BibleRepository(db).rename(*bible, "Bible " + std::to_string(below(100)));
            }
            break;
        case 10:
            if (const auto id = pick(db, "service_items")) {
                if (const auto bible = pick(db, "bibles")) {
                    auto data = services.get_item(*id)->data;
                    data["version"] = "Bible " + std::to_string(*bible);
                    services.replace_item_data(*id, data);
                }
            }
            break;
        case 11:
            add_image(db, media);
            break;
        default:
            edit_timer(db);
            break;
        }
    }

    /// A timer made, for the library or a service, or one edited, deleted or
    /// put before the others of its list.
    void edit_timer(db::Database& db)
    {
        db::TimerRepository timers(db);
        const auto id = pick(db, "timers");
        const auto n = below(100);
        const int part = below(6);
        if (!id || part <= 1) {
            const auto service = below(3) == 0 ? std::nullopt : pick(db, "services");
            const auto order = std::to_string(below(4));
            db.exec("INSERT INTO timers (service_id, name, length_s, sort_order, uid) VALUES ("
                    + (service ? std::to_string(*service) : "NULL") + ", 'new', " + std::to_string(60 + n) + ", "
                    + order + ", '" + uid() + "')");
            return;
        }
        if (part == 2 && deletes) {
            (void)timers.remove(*id);
            return;
        }
        const auto all = timers.list_all();
        auto timer = *std::ranges::find(all, id, &model::Timer::id);
        if (part == 3) {
            std::vector<std::int64_t> ids{*id};
            for (const auto& other : all) {
                if (other.service_id == timer.service_id && other.id != id) {
                    ids.push_back(*other.id);
                }
            }
            timers.reorder(timer.service_id, ids);
            return;
        }
        if (part == 4) {
            timer.kind = static_cast<model::TimerKind>(below(3));
        } else {
            timer.name = "Timer " + std::to_string(n);
            timer.length_s = 60 + n;
        }
        (void)timers.update(timer);
    }

    /// ``words`` with one of four added, or taken out when it is there.
    std::vector<std::string> toggled(std::vector<std::string> words)
    {
        static const std::vector<std::string> some = {"Easter", "Advent", "Youth", "Choir"};
        const auto& word = some[static_cast<std::size_t>(below(static_cast<int>(some.size())))];
        if (const auto it = std::ranges::find(words, word); it != words.end()) {
            words.erase(it);
        } else {
            words.push_back(word);
        }
        return words;
    }

    /// One to three verses of Bible ``id``, their text from the seed.
    void add_verses(db::Database& db, std::int64_t id)
    {
        for (int v = 1 + below(3); v > 0; --v) {
            db.exec("INSERT INTO verses (bible_id, book, chapter, verse_num, text) VALUES (" + std::to_string(id)
                    + ", 'John', 1, " + std::to_string(v) + ", 'In the beginning " + std::to_string(below(1000))
                    + "')");
        }
    }

    /// A service of one to three items, each a copy of a song, a page, an
    /// image or a passage of a Bible.
    void add_service(db::Database& db)
    {
        const auto uid_of_service = uid();
        db.exec("INSERT INTO services (name, created_at, service_at, uid) VALUES ('new', '" + std::string(k_created)
                + "', '" + k_created + "', '" + uid_of_service + "')");
        const auto service =
            std::to_string(db.query_int64("SELECT id FROM services WHERE uid = '" + uid_of_service + "'", -1));
        for (int i = 0, n = 1 + below(3); i < n; ++i) {
            std::string values;
            // A copy of one of ``table``'s rows, as ``fields`` of it.
            const auto copied = [&](const std::string& table, const std::string& fields) {
                const auto id = pick(db, table);
                return "coalesce((SELECT json_object(" + fields + ") FROM " + table
                       + " WHERE id = " + (id ? std::to_string(*id) : std::string("null")) + "), '{}')";
            };
            switch (below(4)) {
            case 0:
                values = "'song', " + copied("songs", "'title', title, 'lyrics', lyrics");
                break;
            case 1:
                values = "'web', " + copied("web_pages", "'name', name, 'url', url");
                break;
            case 2:
                values = "'image', " + copied("image_folders", "'title', name");
                break;
            default:
                values = "'bible', " + copied("bibles", "'book', 'John', 'chapter', 1, 'version', name");
                break;
            }
            db.exec("INSERT INTO service_items (service_id, order_num, item_type, data, uid) VALUES (" + service
                    + ", " + std::to_string(i) + ", " + values + ", '" + uid() + "')");
        }
    }

    /// The items of item ``id``'s service in another order.
    void reorder(db::Database& db, std::int64_t id)
    {
        db::ServiceRepository services(db);
        const auto service =
            db.query_int64("SELECT service_id FROM service_items WHERE id = " + std::to_string(id), -1);
        std::vector<std::int64_t> ids;
        for (const auto& i : services.list_items(service)) {
            ids.push_back(*i.item_id);
        }
        if (ids.size() > 1) {
            std::ranges::rotate(ids, ids.begin() + 1 + below(static_cast<int>(ids.size()) - 1));
            services.reorder_items(service, ids);
        }
    }

    /// A folder of any of the five kinds moved, into another of its kind or
    /// to the top.
    void move_folder(db::Database& db)
    {
        using db::MediaKind;
        const int kind = below(5);
        static const std::vector<std::string> tables = {"image_folders", "video_folders", "audio_folders",
                                                        "freeform_folders", "web_folders"};
        const auto& table = tables[static_cast<std::size_t>(kind)];
        auto tree = kind < 3 ? db::MediaRepository(db).folders(kind == 0   ? MediaKind::Image
                                                               : kind == 1 ? MediaKind::Video
                                                                           : MediaKind::Audio)
                    : kind == 3 ? db::FreeformRepository(db).folders()
                                : db::WebPageRepository(db).folders();
        const auto folder = pick(db, table);
        const auto parent = pick(db, table);
        if (folder) {
            (void)tree.move(*folder, below(3) == 0 ? std::nullopt : parent);
        }
    }

    /// An image added to a random image folder, its file written to
    /// ``media``: named as the app names one, never twice, and its bytes
    /// decided by its name, so a name means one content.
    void add_image(db::Database& db, const std::filesystem::path& media)
    {
        const auto name = uid() + ".png";
        std::filesystem::create_directories(media / "images");
        std::ofstream(media / "images" / name, std::ios::binary) << "image " << name;
        db::MediaRepository files(db);
        files.upsert_file(db::MediaKind::Image, name, "Image " + std::to_string(below(100)));
        if (const auto folder = pick(db, "image_folders")) {
            (void)files.add_folder_item(db::MediaKind::Image, *folder, name);
        }
    }

    /// One of ``table``'s rows in ``db``.
    std::optional<std::int64_t> pick(db::Database& db, const std::string& table)
    {
        QSqlQuery q(db.handle());
        REQUIRE(q.exec(QString::fromStdString("SELECT id FROM " + table + " ORDER BY uid")));
        std::vector<std::int64_t> ids;
        while (q.next()) {
            ids.push_back(q.value(0).toLongLong());
        }
        return ids.empty() ? std::nullopt
                           : std::optional(ids[static_cast<std::size_t>(below(static_cast<int>(ids.size())))]);
    }

    /// One of the values of ``table``'s ``column``, a record's name, in
    /// ``db``.
    std::optional<std::string> pick_name(db::Database& db, const std::string& table, const std::string& column)
    {
        QSqlQuery q(db.handle());
        REQUIRE(q.exec(QString::fromStdString("SELECT " + column + " FROM " + table + " ORDER BY " + column)));
        std::vector<std::string> names;
        while (q.next()) {
            names.push_back(q.value(0).toString().toStdString());
        }
        return names.empty() ? std::nullopt
                             : std::optional(names[static_cast<std::size_t>(below(static_cast<int>(names.size())))]);
    }

    std::mt19937 rng_;
    Kinds kinds_;
};

}  // namespace seventhslide::test
