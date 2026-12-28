// Lists in the operator's order (list_order.hpp): rows a gap apart, so a row
// added or moved changes only its own number, and the order syncs row by row.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/sync_outbox.hpp>
#include <seventhslide/db/web_page_repository.hpp>

#include "db_test_helpers.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using seventhslide::db::Database;
using seventhslide::db::ServiceRepository;
using seventhslide::test::memory_library;

namespace {

/// The service's items, by their "n" in their data, in order.
std::vector<int> listed(ServiceRepository& services, std::int64_t service)
{
    std::vector<int> out;
    for (const auto& item : services.list_items(service)) {
        out.push_back(item.data.value("n", -1));
    }
    return out;
}

std::int64_t add(ServiceRepository& services, std::int64_t service, int n,
                 std::optional<int> at = std::nullopt)
{
    return services.add_item(service, "divider", nlohmann::json{{"n", n}}, at);
}

std::size_t marked_in(Database& db, const std::string& table)
{
    std::size_t n = 0;
    for (const auto& mark : seventhslide::db::marked_records(db)) {
        n += mark.table == table ? 1 : 0;
    }
    return n;
}

/// A library in memory, and a service in it.
struct Sabbath {
    Database db = memory_library();
    ServiceRepository services{db};
    std::int64_t service = services.create_service("Sabbath");
};

}  // namespace

TEST_CASE_METHOD(Sabbath, "An item added between two changes no other item", "[db][service]")
{
    for (int n = 0; n < 3; ++n) {
        add(services, service, n);
    }
    db.exec("DELETE FROM sync_outbox");
    add(services, service, 9, 1);
    add(services, service, 8, 0);
    CHECK(listed(services, service) == std::vector<int>{8, 0, 9, 1, 2});
    CHECK(marked_in(db, "service_items") == 2);
}

TEST_CASE_METHOD(Sabbath, "A service's item count leaves out its dividers", "[db][service]")
{
    const auto other = services.create_service("Vespers");
    CHECK(services.item_count(service) == 0);
    // (``add`` makes dividers: they keep this file's lists plain.)
    const auto freeform = [this](std::int64_t into) {
        (void)services.add_item(into, seventhslide::model::k_item_type_freeform,
                                nlohmann::json{{"title", "Welcome"}});
    };
    for (int n = 0; n < 3; ++n) {
        freeform(service);
    }
    add(services, service, 0);
    add(services, service, 1);
    freeform(other);
    CHECK(services.item_count(service) == 3);
    CHECK(services.item_count(other) == 1);
    CHECK(services.item_count(9999) == 0);
}

TEST_CASE_METHOD(Sabbath, "Reordering moves only the items that move", "[db][service]")
{
    std::vector<std::int64_t> ids;
    for (int n = 0; n < 5; ++n) {
        ids.push_back(add(services, service, n));
    }
    db.exec("DELETE FROM sync_outbox");
    services.reorder_items(service, {ids[4], ids[0], ids[1], ids[2], ids[3]});
    CHECK(listed(services, service) == std::vector<int>{4, 0, 1, 2, 3});
    CHECK(marked_in(db, "service_items") == 1);

    db.exec("DELETE FROM sync_outbox");
    services.reorder_items(service, {ids[4], ids[2], ids[0], ids[1], ids[3]});
    CHECK(listed(services, service) == std::vector<int>{4, 2, 0, 1, 3});
    CHECK(marked_in(db, "service_items") == 1);
}

TEST_CASE_METHOD(Sabbath, "A gap filled up is spaced out again, in order", "[db][service]")
{
    add(services, service, 0);
    add(services, service, 1);
    std::vector<int> expected = {0, 1};
    // Each goes in just after the first: the gap halves every time.
    for (int n = 2; n < 40; ++n) {
        add(services, service, n, 1);
        expected.insert(expected.begin() + 1, n);
    }
    CHECK(listed(services, service) == expected);
}

TEST_CASE_METHOD(Sabbath, "Items with the same number are listed by uid", "[db][service]")
{
    db.exec("INSERT INTO service_items (service_id, order_num, item_type, data, uid) VALUES ("
            + std::to_string(service) + R"(, 5, 'divider', '{"n":1}', 'bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb'))");
    db.exec("INSERT INTO service_items (service_id, order_num, item_type, data, uid) VALUES ("
            + std::to_string(service) + R"(, 5, 'divider', '{"n":0}', 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa'))");
    CHECK(listed(services, service) == std::vector<int>{0, 1});
}

TEST_CASE("Folders, Freeform documents and a folder's files move one row at a time",
          "[db][service]")
{
    Database db = memory_library();
    seventhslide::db::MediaRepository media(db);
    auto folders = media.folders(seventhslide::db::MediaKind::Image);
    std::vector<std::int64_t> folder_ids;
    for (const auto* name : {"A", "B", "C", "D"}) {
        folder_ids.push_back(folders.create(name));
    }
    std::vector<std::int64_t> files;
    for (const auto* name : {"a.png", "b.png", "c.png", "d.png"}) {
        files.push_back(media.add_folder_item(seventhslide::db::MediaKind::Image, folder_ids[0], name));
    }
    seventhslide::db::FreeformRepository freeform(db);
    std::vector<std::int64_t> documents;
    for (const auto* name : {"One", "Two", "Three"}) {
        seventhslide::model::FreeformItem item{.name = name};
        documents.push_back(freeform.create_item(item));
    }
    db.exec("DELETE FROM sync_outbox");

    folders.reorder_children(std::nullopt, {folder_ids[3], folder_ids[0], folder_ids[1], folder_ids[2]});
    std::vector<std::string> names;
    for (const auto& f : folders.children(std::nullopt)) {
        names.push_back(f.name);
    }
    CHECK(names == std::vector<std::string>{"D", "A", "B", "C"});
    CHECK(marked_in(db, "image_folders") == 1);

    media.reorder_folder_items(seventhslide::db::MediaKind::Image, folder_ids[0],
                               {files[1], files[0], files[2], files[3]});
    CHECK(media.list_folder_filenames(seventhslide::db::MediaKind::Image, folder_ids[0])
          == std::vector<std::string>{"b.png", "a.png", "c.png", "d.png"});
    CHECK(marked_in(db, "image_folder_items") == 1);

    freeform.reorder_items(std::nullopt, {documents[2], documents[0], documents[1]});
    std::vector<std::string> titled;
    for (const auto& item : freeform.list_items_in_folder(std::nullopt)) {
        titled.push_back(item.name);
    }
    CHECK(titled == std::vector<std::string>{"Three", "One", "Two"});
    CHECK(marked_in(db, "freeform_items") == 1);
}

TEST_CASE("A folder or an item goes to a place, and it alone is written", "[db][service]")
{
    Database db = memory_library();
    seventhslide::db::FreeformRepository freeform(db);
    auto folders = freeform.folders();
    using Parent = std::optional<std::int64_t>;
    struct List {
        const char* table;
        std::function<std::int64_t(const char*, Parent)> add;
        std::function<bool(std::int64_t, Parent, std::optional<int>)> move;
        std::function<std::string(Parent)> names;
    };
    const auto joined = [](const auto& rows) {
        std::string out;
        for (const auto& row : rows) {
            out += row.name;
        }
        return out;
    };
    const List lists[] = {
        {"freeform_folders", [&](const char* name, Parent in) { return folders.create(name, in); },
         [&](std::int64_t id, Parent in, std::optional<int> at) { return folders.move(id, in, at); },
         [&](Parent in) { return joined(folders.children(in)); }},
        {"freeform_items",
         [&](const char* name, Parent in) {
             seventhslide::model::FreeformItem item{.name = name, .folder_id = in};
             return freeform.create_item(item);
         },
         [&](std::int64_t id, Parent in, std::optional<int> at) { return freeform.move_item(id, in, at); },
         [&](Parent in) { return joined(freeform.list_items_in_folder(in)); }},
    };
    const auto here = folders.create("here");
    const auto there = folders.create("there");
    for (const auto& list : lists) {
        INFO(list.table);
        std::vector<std::int64_t> ids;
        for (const char* name : {"A", "B", "C", "D"}) {
            ids.push_back(list.add(name, here));
        }
        (void)list.add("X", there);
        // The list after a move, and how many rows it wrote.
        const auto after = [&](std::int64_t id, Parent in, std::optional<int> at) {
            db.exec("DELETE FROM sync_outbox");
            REQUIRE(list.move(id, in, at));
            return list.names(in) + std::to_string(marked_in(db, list.table));
        };
        CHECK(after(ids[3], here, 1) == "ADBC1");
        CHECK(after(ids[0], here, 2) == "DBAC1");
        CHECK(after(ids[1], here, 1) == "DBAC0");  // there already
        CHECK(after(ids[3], here, 99) == "BACD1");
        CHECK(after(ids[3], here, std::nullopt) == "BACD0");
        CHECK(after(ids[2], there, 0) == "CX1");
        CHECK(list.names(here) == "BAD");
        CHECK_FALSE(list.move(9999, here, 0));

        // No room between A and B: the list is spaced out.
        db.exec(std::string("UPDATE ") + list.table + " SET sort_order = id");
        CHECK(after(ids[3], here, 1) == "ADB3");
    }
    CHECK_FALSE(folders.move(here, here, 0));
}

TEST_CASE("A file goes to a place among those its folder lists", "[db][service]")
{
    Database db = memory_library();
    seventhslide::db::MediaRepository media(db);
    constexpr auto kind = seventhslide::db::MediaKind::Image;
    const auto here = media.folders(kind).create("Here");
    const auto there = media.folders(kind).create("There");
    // No file has the first name: the folder does not list it.
    for (const char* name : {"gone.png", "a.png", "b.png", "c.png"}) {
        (void)media.add_folder_item(kind, here, name);
        if (std::string_view(name) != "gone.png") {
            media.upsert_file(kind, name, name);
        }
    }
    (void)media.add_folder_item(kind, there, "c.png");
    const auto listed_in = [&](std::int64_t folder) {
        std::vector<std::string> names;
        for (const auto& listed : media.list_folder_files(kind, folder)) {
            names.push_back(listed.file.filename);
        }
        return names;
    };
    using Names = std::vector<std::string>;
    // The files whose rows a move writes.
    const auto written_by = [&](const char* name, std::int64_t folder, int at) {
        db.exec("DELETE FROM sync_outbox");
        media.place_in_folder(kind, name, folder, at);
        std::set<std::string> written;
        for (const auto& mark : seventhslide::db::marked_records(db)) {
            written.insert(mark.key.substr(mark.key.find('/') + 1));
        }
        return written;
    };
    using Written = std::set<std::string>;
    CHECK(written_by("b.png", here, 1).empty());  // there already

    // In order in one folder, it stays in the other.
    CHECK(written_by("c.png", here, 1) == Written{"c.png"});
    CHECK(listed_in(here) == Names{"a.png", "c.png", "b.png"});
    CHECK(listed_in(there) == Names{"c.png"});

    // Into a folder it is not in, it leaves the ones it was in.
    CHECK(written_by("a.png", there, 0) == Written{"a.png"});
    CHECK(listed_in(there) == Names{"a.png", "c.png"});
    CHECK(listed_in(here) == Names{"c.png", "b.png"});
    media.place_in_folder(kind, "a.png", there, 99);
    CHECK(listed_in(there) == Names{"c.png", "a.png"});
}

TEST_CASE_METHOD(Sabbath, "A list numbered past what 32 bits hold still adds at its end", "[db][service]")
{
    // Each row added last takes a gap past the largest: about 520,000 adds
    // to one list reach 2^31. Past it, a number cut to 32 bits went negative
    // and the new row was listed first.
    constexpr std::int64_t high = std::int64_t{1} << 31;  // one past INT32_MAX

    add(services, service, 0);
    db.exec("UPDATE service_items SET order_num = " + std::to_string(high));
    add(services, service, 1);
    CHECK(listed(services, service) == std::vector<int>{0, 1});
    CHECK(db.query_int64("SELECT MAX(order_num) FROM service_items") > high);

    seventhslide::db::MediaRepository media(db);
    auto folders = media.folders(seventhslide::db::MediaKind::Image);
    const auto first = folders.create("First");
    db.exec("UPDATE image_folders SET sort_order = " + std::to_string(high));
    (void)folders.create("Second");
    const auto made = folders.children(std::nullopt);
    REQUIRE(made.size() == 2);
    CHECK(made.back().name == "Second");
    CHECK(db.query_int64("SELECT MAX(sort_order) FROM image_folders") > high);

    (void)media.add_folder_item(seventhslide::db::MediaKind::Image, first, "a.png");
    db.exec("UPDATE image_folder_items SET sort_order = " + std::to_string(high));
    (void)media.add_folder_item(seventhslide::db::MediaKind::Image, first, "b.png");
    const auto filed = media.list_folder_filenames(seventhslide::db::MediaKind::Image, first);
    REQUIRE(filed.size() == 2);
    CHECK(filed.back() == "b.png");
    CHECK(db.query_int64("SELECT MAX(sort_order) FROM image_folder_items") > high);

    seventhslide::db::FreeformRepository freeform(db);
    seventhslide::model::FreeformItem one{.name = "One"};
    (void)freeform.create_item(one);
    db.exec("UPDATE freeform_items SET sort_order = " + std::to_string(high));
    seventhslide::model::FreeformItem two{.name = "Two"};
    (void)freeform.create_item(two);
    const auto placed = db.query_int64("SELECT MAX(sort_order) FROM freeform_items");
    CHECK(placed > high);
    const auto titled = freeform.list_items_in_folder(std::nullopt);
    REQUIRE(titled.size() == 2);
    CHECK(titled.back().name == "Two");
    // Saved again, its number stays as it was.
    freeform.update_item(titled.back());
    CHECK(db.query_int64("SELECT MAX(sort_order) FROM freeform_items") == placed);
    // And one moved since it was read stays where it is.
    const auto folder = freeform.folders().create("Kept");
    REQUIRE(freeform.move_item(titled.back().id.value_or(-1), folder));
    freeform.update_item(titled.back());
    CHECK(freeform.list_items_in_folder(folder).size() == 1);
    CHECK(db.query_int64("SELECT sort_order FROM freeform_items WHERE name = 'Two'", -1) == 0);

    seventhslide::db::WebPageRepository pages(db);
    seventhslide::model::WebPage home{.name = "Home", .url = "https://example.org/"};
    (void)pages.create_item(home);
    db.exec("UPDATE web_pages SET sort_order = " + std::to_string(high));
    seventhslide::model::WebPage news{.name = "News", .url = "https://example.org/news"};
    (void)pages.create_item(news);
    const auto shown = pages.list_items_in_folder(std::nullopt);
    REQUIRE(shown.size() == 2);
    CHECK(shown.back().name == "News");
    CHECK(db.query_int64("SELECT MAX(sort_order) FROM web_pages") > high);
}
