#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "file_test_helpers.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/library/library.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

using seventhslide::library::LibraryRegistry;
using seventhslide::library::database_file;
using seventhslide::library::k_default_library_id;
using seventhslide::library::link_media;
using seventhslide::library::media_root;
using seventhslide::library::slugify;

using seventhslide::test::TempDir;
using seventhslide::test::read_file;
using seventhslide::test::write_file;

namespace {

/// A registry in ``data`` with its default library, loaded.
[[nodiscard]] LibraryRegistry filled_registry(const fs::path& data)
{
    LibraryRegistry registry(data);
    registry.load();
    registry.ensure_default();
    return registry;
}

}  // namespace

TEST_CASE("Library layout has one spelling", "[library]")
{
    const fs::path root{"/srv/worship"};
    REQUIRE(database_file(root) == root / "seventhslide.db");
    REQUIRE(media_root(root) == root / "media");
}

TEST_CASE("A staging name is one the sweep and sync both know", "[library]")
{
    using seventhslide::library::is_local_only;
    using seventhslide::library::is_staging_name;
    using seventhslide::library::staging_path;
    const fs::path dir{"/srv/worship/media/images"};
    const auto first = staging_path(dir);
    const auto second = staging_path(dir);
    CHECK(first.parent_path() == dir);
    CHECK(first != second);
    CHECK(is_staging_name(first.filename().string()));
    CHECK(is_local_only(fs::path("media/images") / first.filename()));
    // Its parts alone, or a name with only one of them, are not one.
    CHECK_FALSE(is_staging_name(".import-.part"));
    CHECK_FALSE(is_staging_name(".import-abc"));
    CHECK_FALSE(is_staging_name("abc.part"));
    CHECK_FALSE(is_staging_name("import-abc.part"));
}

TEST_CASE("slugify makes filesystem-safe ids", "[library]")
{
    REQUIRE(slugify("Second Campus") == "second-campus");
    REQUIRE(slugify("  Spanish / Español!  ") == "spanish-espa-ol");
    REQUIRE(slugify("---") .empty());
    REQUIRE(slugify("Kids").size() == 4);
    // Long names are truncated rather than rejected.
    REQUIRE(slugify(std::string(200, 'a')).size() == 48);
    // Cut at a dash, the dash goes too.
    REQUIRE(slugify(std::string(47, 'a') + " bc") == std::string(47, 'a'));
}

TEST_CASE("ensure_default creates the first library in its own folder", "[library]")
{
    TempDir tmp;
    LibraryRegistry registry(tmp.path);
    registry.load();
    REQUIRE(registry.entries().empty());
    // No file is a first run, not a refusal.
    REQUIRE(registry.load_error().empty());

    registry.ensure_default();
    REQUIRE(registry.entries().size() == 1);
    REQUIRE(registry.active_id() == std::string{k_default_library_id});
    REQUIRE(registry.active() != nullptr);
    // Never the data dir itself: that folder is shared with the retired
    // Electron app, whose media must not show up in this library.
    REQUIRE(registry.active()->root == tmp.path / "libraries" / "default");
    REQUIRE(fs::exists(registry.registry_file()));

    LibraryRegistry reloaded(tmp.path);
    reloaded.load();
    REQUIRE(reloaded.entries().size() == 1);
    REQUIRE(reloaded.active_id() == std::string{k_default_library_id});
    REQUIRE(reloaded.active()->root == tmp.path / "libraries" / "default");
}

TEST_CASE("A library owns only a folder the app made for it", "[library]")
{
    TempDir tmp;
    auto registry = filled_registry(tmp.path);

    const auto made = registry.create("Kids");
    REQUIRE(made.ok());
    CHECK(registry.owns_folder(made.id));
    CHECK_FALSE(registry.owns_folder("nobody"));

    // Added from elsewhere: whatever else is in the folder is not the app's.
    const auto elsewhere = registry.attach(tmp.path / "Downloads" / "Songs", "Songs");
    REQUIRE(elsewhere.ok());
    CHECK_FALSE(registry.owns_folder(elsewhere.id));

    // Deeper in the libraries folder, or the data folder itself (as an older
    // install's library is), with the computer's key and every other library.
    const auto deeper = registry.attach(tmp.path / "libraries" / "kids" / "older", "Older");
    REQUIRE(deeper.ok());
    CHECK_FALSE(registry.owns_folder(deeper.id));
    const auto data = registry.attach(tmp.path, "Data");
    REQUIRE(data.ok());
    CHECK_FALSE(registry.owns_folder(data.id));

    // Another library inside it: deleting it would take that one too.
    CHECK_FALSE(registry.owns_folder(made.id));
    REQUIRE(registry.remove(deeper.id).ok());
    CHECK(registry.owns_folder(made.id));

    // A link in the libraries folder, to a folder elsewhere.
    // (Windows makes none without Developer Mode or an administrator.)
    std::error_code ec;
    fs::create_directories(tmp.path / "Elsewhere");
    fs::create_directory_symlink(tmp.path / "Elsewhere", tmp.path / "libraries" / "linked", ec);
    if (ec) {
        return;
    }
    const auto linked = registry.attach(tmp.path / "libraries" / "linked", "Linked");
    REQUIRE(linked.ok());
    CHECK_FALSE(registry.owns_folder(linked.id));
}

TEST_CASE("create registers a directory under the data dir", "[library]")
{
    TempDir tmp;
    auto registry = filled_registry(tmp.path);

    const auto made = registry.create("Second Campus");
    REQUIRE(made.ok());
    REQUIRE(made.id == "second-campus");
    REQUIRE(registry.entries().size() == 2);
    // Switching is a separate decision from creating.
    REQUIRE(registry.active_id() == std::string{k_default_library_id});

    const auto* entry = registry.find("second-campus");
    REQUIRE(entry != nullptr);
    REQUIRE(entry->root == tmp.path / "libraries" / "second-campus");
    REQUIRE(fs::is_directory(media_root(entry->root)));

    // A duplicate display name gets its own id, not a collision.
    const auto again = registry.create("Second Campus");
    REQUIRE(again.ok());
    REQUIRE(again.id == "second-campus-2");

    REQUIRE_FALSE(registry.create("   ").ok());
}

TEST_CASE("A new library never takes the folder of one removed from the list", "[library]")
{
    TempDir tmp;
    auto registry = filled_registry(tmp.path);
    const auto first = registry.create("Kids");
    REQUIRE(first.ok());
    const auto old_root = registry.find(first.id)->root;
    // What the removed library leaves behind: its database, with its songs.
    std::ofstream(database_file(old_root)) << "the old library";
    REQUIRE(registry.remove(first.id).ok());
    REQUIRE(fs::exists(database_file(old_root)));

    const auto again = registry.create("Kids");
    REQUIRE(again.ok());
    CHECK(again.id == "kids-2");
    const auto* entry = registry.find(again.id);
    REQUIRE(entry != nullptr);
    CHECK(entry->root == tmp.path / "libraries" / "kids-2");
    CHECK_FALSE(fs::exists(database_file(entry->root)));
    // The old folder is left as it was, for "Add existing library".
    CHECK(read_file(database_file(old_root)) == "the old library");
}

TEST_CASE("create passes over a folder no library lists", "[library]")
{
    TempDir tmp;
    auto registry = filled_registry(tmp.path);
    fs::create_directories(tmp.path / "libraries" / "choir");
    // A link to nowhere is there too.
    std::error_code ec;
    fs::create_directory_symlink(tmp.path / "nowhere", tmp.path / "libraries" / "choir-2", ec);
    const bool linked = !ec;

    const auto made = registry.create("Choir");
    REQUIRE(made.ok());
    CHECK(made.id == (linked ? "choir-3" : "choir-2"));
    CHECK(fs::is_empty(tmp.path / "libraries" / "choir"));
}

#if !defined(_WIN32)
TEST_CASE("The library list is this computer's user's alone", "[library]")
{
    TempDir tmp;
    auto registry = filled_registry(tmp.path);
    const auto perms = fs::status(registry.registry_file()).permissions();
    CHECK((perms & fs::perms::group_all) == fs::perms::none);
    CHECK((perms & fs::perms::others_all) == fs::perms::none);
}
#endif

TEST_CASE("set_active and remove keep one usable library", "[library]")
{
    TempDir tmp;
    auto registry = filled_registry(tmp.path);
    const auto made = registry.create("Kids");
    REQUIRE(made.ok());

    REQUIRE_FALSE(registry.set_active("nope").ok());
    REQUIRE(registry.set_active("kids").ok());
    REQUIRE(registry.active_id() == "kids");

    // The active library cannot be pulled out from under the session.
    REQUIRE_FALSE(registry.remove("kids").ok());
    REQUIRE(registry.remove(std::string{k_default_library_id}).ok());
    REQUIRE(registry.entries().size() == 1);
    // Removing only forgets the entry - content stays on disk.
    REQUIRE(fs::exists(tmp.path));
    REQUIRE_FALSE(registry.remove("kids").ok());

    LibraryRegistry reloaded(tmp.path);
    reloaded.load();
    REQUIRE(reloaded.entries().size() == 1);
    REQUIRE(reloaded.active_id() == "kids");
}

TEST_CASE("rename persists and rejects empty names", "[library]")
{
    TempDir tmp;
    auto registry = filled_registry(tmp.path);

    REQUIRE(registry.rename(std::string{k_default_library_id}, "Main Campus").ok());
    REQUIRE_FALSE(registry.rename(std::string{k_default_library_id}, "  ").ok());
    REQUIRE_FALSE(registry.rename("ghost", "Whatever").ok());

    LibraryRegistry reloaded(tmp.path);
    reloaded.load();
    REQUIRE(reloaded.active()->name == "Main Campus");
    // The id is stable across renames so the active pointer survives.
    REQUIRE(reloaded.active()->id == std::string{k_default_library_id});
}

TEST_CASE("attach adopts an existing folder once", "[library]")
{
    TempDir tmp;
    TempDir other;
    auto registry = filled_registry(tmp.path);

    const auto attached = registry.attach(other.path, "Archive");
    REQUIRE(attached.ok());
    REQUIRE(fs::is_directory(media_root(other.path)));
    // The same folder cannot be registered twice, and a refused attach makes
    // no folders (it used to create <root>/media before checking).
    fs::remove(media_root(other.path));
    REQUIRE_FALSE(registry.attach(other.path, "Archive Again").ok());
    REQUIRE_FALSE(fs::exists(media_root(other.path)));
    REQUIRE_FALSE(registry.attach({}, "Nowhere").ok());
}

namespace {

/// ``bytes`` in the registry file are refused: no list, no default, nothing
/// written or made on disk, and the file just as it was. Returns why.
std::string require_refused(const std::string& bytes)
{
    TempDir tmp;
    const auto file = tmp.path / "libraries.json";
    write_file(file, bytes);

    LibraryRegistry registry(tmp.path);
    registry.load();
    REQUIRE(registry.entries().empty());
    REQUIRE(registry.load_error().find(file.string()) != std::string::npos);

    registry.ensure_default();
    REQUIRE(registry.entries().empty());
    REQUIRE(registry.active() == nullptr);
    REQUIRE_FALSE(registry.save());
    // Creating or attaching says why, and makes no folder first.
    const auto created = registry.create("Kids");
    REQUIRE_FALSE(created.ok());
    REQUIRE(created.error == registry.load_error());
    REQUIRE_FALSE(fs::exists(tmp.path / "libraries"));
    const auto own = tmp.path / "Own";
    fs::create_directories(own);
    REQUIRE(registry.attach(own, "Own").error == registry.load_error());
    REQUIRE(fs::is_empty(own));
    REQUIRE(read_file(file) == bytes);
    return registry.load_error();
}

}  // namespace

TEST_CASE("A registry that cannot be read is kept, not replaced", "[library]")
{
    SECTION("not JSON") { require_refused("{ this is not json"); }
    SECTION("not an object") { require_refused("[1, 2, 3]\n"); }
    SECTION("no version")
    {
        require_refused(R"({"active":"a","libraries":[{"id":"a","name":"A","path":"/tmp/a"}]})");
    }
    SECTION("no list")
    {
        require_refused(R"({"version":1,"active":"a","libraries":{"id":"a","path":"/tmp/a"}})");
    }
    // One entry dropped would be lost at the next save; all of them would
    // leave an empty list that the default library then replaced.
    SECTION("an entry without its folder")
    {
        const auto why = require_refused(R"({"version":1,"active":"a","libraries":[
            {"id":"a","name":"A","path":"/tmp/a"},
            {"id":"c","name":"No Path"}]})");
        REQUIRE(why.find("without its id or folder") != std::string::npos);
    }
    SECTION("every entry unreadable")
    {
        require_refused(R"({"version":1,"active":"a","libraries":[
            {"id":"a","name":"A","folder":"/tmp/a"},
            {"id":"b","name":"B","folder":"/tmp/b"}]})");
    }
    SECTION("an id twice")
    {
        const auto why = require_refused(R"({"version":1,"active":"a","libraries":[
            {"id":"a","name":"A","path":"/tmp/a"},
            {"id":"a","name":"Again","path":"/tmp/b"}]})");
        REQUIRE(why.find("\"a\" twice") != std::string::npos);
    }
}

TEST_CASE("A registry version this build does not know is refused", "[library]")
{
    const auto why = require_refused(
        R"({"version":2,"active":"a","libraries":[{"id":"a","name":"A","path":"/tmp/a"}]})");
    REQUIRE(why.find("version 2") != std::string::npos);
    // Moving it aside would hide it from the build that reads it.
    REQUIRE(why.find("newer SeventhSlide") != std::string::npos);
}

TEST_CASE("A registry read after a refused one is written again", "[library]")
{
    TempDir tmp;
    const auto file = tmp.path / "libraries.json";
    write_file(file, "garbage");
    LibraryRegistry registry(tmp.path);
    registry.load();
    REQUIRE_FALSE(registry.load_error().empty());

    write_file(file, R"({"version":1,"active":"a","libraries":[{"id":"a","name":"A","path":"/tmp/a"}]})");
    registry.load();
    REQUIRE(registry.load_error().empty());
    REQUIRE(registry.rename("a", "Archive").ok());
    LibraryRegistry reloaded(tmp.path);
    reloaded.load();
    REQUIRE(reloaded.find("a")->name == "Archive");
}

TEST_CASE("unique_id survives names that slugify to nothing", "[library]")
{
    // "create" only rejects a *blank* name, so a name made entirely of
    // punctuation reaches unique_id with an empty slug. Without the fallback the
    // library would be registered under an empty id and its folder would be the
    // libraries/ directory itself.
    TempDir tmp;
    auto registry = filled_registry(tmp.path);

    const auto first = registry.create("***");
    REQUIRE(first.ok());
    REQUIRE(first.id == "library");

    // Two more, to walk the suffix chain past the "-2" the create test reaches.
    const auto second = registry.create("!!!");
    REQUIRE(second.ok());
    REQUIRE(second.id == "library-2");

    const auto third = registry.create("///");
    REQUIRE(third.ok());
    REQUIRE(third.id == "library-3");

    // Every id is distinct and has its own directory, which is the property the
    // suffix exists to guarantee.
    REQUIRE(registry.find("library") != nullptr);
    REQUIRE(registry.find("library-2") != nullptr);
    REQUIRE(registry.find("library-3") != nullptr);
    REQUIRE(registry.find("library")->root != registry.find("library-2")->root);
    REQUIRE(registry.find("library-2")->root != registry.find("library-3")->root);
}

namespace {

/// Make the registry's saves fail: its file is a folder with a file in it,
/// which no rename can replace.
void block_registry_writes(const LibraryRegistry& registry)
{
    const auto file = registry.registry_file();
    fs::remove(file);
    fs::create_directories(file);
    std::ofstream(file / "blocked") << "x";
}

}  // namespace

// A failed save put the removed entry back at the end of the list,
// and create made its folders before refusing a duplicate, or left them
// behind when the registry could not be written.
TEST_CASE("A failed registry write leaves libraries as they were", "[library]")
{
    TempDir tmp;
    auto registry = filled_registry(tmp.path);
    REQUIRE(registry.create("Second").ok());
    REQUIRE(registry.create("Third").ok());
    const auto before = registry.entries();
    REQUIRE(before.size() == 3);

    block_registry_writes(registry);

    REQUIRE_FALSE(registry.set_active("second").ok());
    REQUIRE(registry.active_id() == k_default_library_id);

    REQUIRE_FALSE(registry.remove("second").ok());
    REQUIRE(registry.entries().size() == before.size());
    for (std::size_t i = 0; i < before.size(); ++i) {
        REQUIRE(registry.entries()[i].id == before[i].id);  // same order
    }

    REQUIRE_FALSE(registry.create("Fourth").ok());
    REQUIRE(registry.entries().size() == before.size());
    REQUIRE_FALSE(fs::exists(tmp.path / "libraries" / "fourth"));

    // An attached folder stays; the media folder made for it goes.
    TempDir other;
    REQUIRE_FALSE(registry.attach(other.path, "Archive").ok());
    REQUIRE(registry.entries().size() == before.size());
    REQUIRE(fs::is_directory(other.path));
    REQUIRE_FALSE(fs::exists(media_root(other.path)));
}

TEST_CASE("A library list held by another running copy is read and never written", "[library]")
{
    TempDir tmp;
    {
        LibraryRegistry registry(tmp.path);
        registry.load();
        registry.ensure_default();
        REQUIRE(registry.create("Second").ok());
    }
    const auto file = LibraryRegistry(tmp.path).registry_file();
    auto bytes = read_file(file);
    const bool active_gone = GENERATE(false, true);
    if (active_gone) {
        // What ensure_default would put right.
        bytes = R"({"version": 1, "active": "gone", "libraries": [{"id": "default", "name": "Main Library", "path": "a"},
                    {"id": "second", "name": "Second", "path": "b"}]})";
        write_file(file, bytes);
    }
    CAPTURE(active_gone);

    LibraryRegistry registry(tmp.path);
    registry.load();
    registry.hold("Another copy is running.");
    registry.ensure_default();
    REQUIRE(registry.active_id() == k_default_library_id);

    const auto refused = [](const auto& result) { return !result.ok() && result.error == "Another copy is running."; };
    TempDir other;
    CHECK(refused(registry.create("Third")));
    CHECK(refused(registry.attach(other.path, "Archive")));
    CHECK(refused(registry.rename("second", "Kids")));
    CHECK(refused(registry.remove("second")));
    REQUIRE(registry.entries().size() == 2);
    CHECK(registry.find("second")->name == "Second");
    CHECK_FALSE(fs::exists(tmp.path / "libraries" / "third"));
    CHECK_FALSE(fs::exists(media_root(other.path)));

    // Switched for this run, and not kept.
    CHECK(registry.set_active("second").ok());
    CHECK(registry.active_id() == "second");
    CHECK_FALSE(registry.save());
    CHECK(read_file(file) == bytes);
}

TEST_CASE("is_local_only names what stays on this computer", "[library][sync]")
{
    using seventhslide::library::is_local_only;

    // SQLite's working files.
    CHECK(is_local_only("seventhslide.db-wal"));
    CHECK(is_local_only("seventhslide.db-shm"));
    CHECK(is_local_only("seventhslide.db-journal"));
    // Thumbnails, at any depth under media/thumbs.
    CHECK(is_local_only("media/thumbs/160/3f2a.jpg"));
    CHECK(is_local_only("media/thumbs/freeform/3.stamp"));
    // A file an import is still copying, and a write's temp file, anywhere.
    CHECK(is_local_only("media/videos/.import-0123abcd.part"));
    CHECK(is_local_only("media/theme_backgrounds/.import-89abcdef.part"));
    CHECK(is_local_only("media/thumbs/160/a.jpg.4242-0.tmp"));
    CHECK(is_local_only("seventhslide.db.tmp"));
    // The sync folder, whose files the link trades on their own.
    CHECK(is_local_only("sync"));
    CHECK(is_local_only("sync/changes/0123456789abcdef/0000000001.json"));
    CHECK(is_local_only("sync/snapshots/0123456789abcdef/0000000040.json"));

    // The library itself.
    CHECK_FALSE(is_local_only("seventhslide.db"));
    CHECK_FALSE(is_local_only("media/images/3f2a.png"));
    CHECK_FALSE(is_local_only("media/videos/Welcome Loop.mp4"));
    CHECK_FALSE(is_local_only("media/theme_backgrounds/1a2b_bg_c3d4e5f6.png"));
    // Near misses: the names only count where the app puts them.
    CHECK_FALSE(is_local_only("media/images/thumbs"));
    CHECK_FALSE(is_local_only("thumbs/160/a.jpg"));
    CHECK_FALSE(is_local_only("media/sync/a.png"));
    CHECK_FALSE(is_local_only("media/videos/.import-notes.txt"));
    CHECK_FALSE(is_local_only("media/videos/.import-.part"));
    CHECK_FALSE(is_local_only("other.db-wal"));
    CHECK_FALSE(is_local_only(""));
}

TEST_CASE("A library's copy holds the media its links lead to, and leaves it as it was", "[library]")
{
    TempDir tmp;
    const auto library = tmp.path / "library";
    const auto disk = tmp.path / "disk";
    const auto copy = tmp.path / "copy";
    fs::create_directories(library);
    fs::create_directories(copy);
    write_file(disk / "images" / "a.png", "an image");
    write_file(disk / "images" / "b.png.part", "half of one");
    write_file(disk / "thumbs" / "160" / "a.jpg", "a thumbnail");
    write_file(tmp.path / "videos" / "a.png", "of the same name");
    write_file(tmp.path / "pictures" / "c.png", "a linked file");
    fs::create_directories(disk / "fonts");
    // Where no links can be made (Windows) there are none to follow.
    std::error_code ec;
    fs::create_directory_symlink(disk, media_root(library), ec);
    if (ec) {
        return;
    }
    fs::create_directory_symlink(tmp.path / "videos", disk / "videos");
    fs::create_symlink(fs::path("..") / ".." / "pictures" / "c.png", disk / "images" / "c.png");
    fs::create_symlink("nowhere.ttf", disk / "fonts" / "gone.ttf");
    // The original's other name tells it from a file written over it.
    fs::create_hard_link(disk / "images" / "a.png", tmp.path / "original");

    REQUIRE(link_media(library, copy));
    const auto media = media_root(copy);
    CHECK(read_file(media / "images" / "a.png") == "an image");
    CHECK(read_file(media / "videos" / "a.png") == "of the same name");
    CHECK(read_file(media / "images" / "c.png") == "a linked file");
    CHECK_FALSE(fs::is_symlink(media / "images" / "c.png"));
    CHECK_FALSE(fs::exists(media / "images" / "b.png.part"));
    CHECK_FALSE(fs::exists(media / "thumbs"));
    CHECK(fs::equivalent(disk / "images" / "a.png", tmp.path / "original"));

    fs::remove_all(copy);
    CHECK(read_file(disk / "images" / "a.png") == "an image");
    CHECK(read_file(tmp.path / "videos" / "a.png") == "of the same name");
    CHECK(read_file(tmp.path / "pictures" / "c.png") == "a linked file");

    // One that cannot be read is told: here a link to itself.
    fs::create_symlink("loop.png", disk / "images" / "loop.png");
    CHECK_FALSE(link_media(library, copy));
}
