#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/folder_tree.hpp>

#include "db_test_helpers.hpp"

using seventhslide::db::Database;
using seventhslide::db::FolderTree;
using seventhslide::test::memory_library;

TEST_CASE("A folder cannot move into itself or its own subtree", "[db][folders]")
{
    Database db = memory_library();
    FolderTree tree(db, "freeform_folders");
    const auto top = tree.create("Top", std::nullopt);
    const auto mid = tree.create("Mid", top);
    const auto leaf = tree.create("Leaf", mid);

    REQUIRE_FALSE(tree.move(top, top));
    REQUIRE_FALSE(tree.move(top, leaf));
    REQUIRE(tree.children(std::nullopt).size() == 1);

    // A legal move lands at the end of its new parent's children.
    const auto other = tree.create("Other", std::nullopt);
    REQUIRE(tree.move(leaf, other));
    REQUIRE(tree.children(other).front().id == leaf);
    REQUIRE(tree.subtree_ids(top).size() == 2);
}

TEST_CASE("Folder changes report a folder that does not exist", "[db][folders]")
{
    Database db = memory_library();
    FolderTree tree(db, "image_folders");
    REQUIRE_FALSE(tree.rename(999, "Nope"));
    REQUIRE_FALSE(tree.move(999, std::nullopt));
    REQUIRE_FALSE(tree.remove(999));
    // A missing parent is refused rather than tripping the foreign key.
    const auto real = tree.create("Real", std::nullopt);
    REQUIRE_FALSE(tree.move(real, 999));
    REQUIRE_FALSE(tree.get(real)->parent_id);
}

TEST_CASE("A folder is deleted however deep the folders in it go", "[db][folders]")
{
    Database db = memory_library();
    db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 1500) "
            "INSERT INTO web_folders (id, name, parent_id) SELECT i, 'Folder', nullif(i - 1, 0) FROM n");
    db.exec("INSERT INTO web_folders (id, name) VALUES (2000, 'Beside')");
    FolderTree tree(db, "web_folders");
    REQUIRE(tree.remove(2));
    CHECK(db.query_int("SELECT group_concat(id) = '1,2000' FROM web_folders", 0) == 1);
}

TEST_CASE("Reordering folders touches only that parent's children", "[db][folders]")
{
    Database db = memory_library();
    FolderTree tree(db, "video_folders");
    const auto a = tree.create("A", std::nullopt);
    const auto b = tree.create("B", std::nullopt);
    const auto inner = tree.create("Inner", a);

    tree.reorder_children(std::nullopt, {b, a, inner});
    const auto roots = tree.children(std::nullopt);
    REQUIRE(roots.size() == 2);
    REQUIRE(roots[0].id == b);
    REQUIRE(roots[1].id == a);
    // ``inner`` is not a root folder, so its place under ``a`` is unchanged.
    REQUIRE(db.query_int("SELECT sort_order FROM video_folders WHERE name = 'Inner'", -1) == 0);

    REQUIRE(tree.remove(a));
    CHECK_FALSE(tree.get(inner));  // it went with its parent
    REQUIRE(tree.children(std::nullopt).size() == 1);
}
