// The sync engine (sync_engine.hpp): libraries on several computers trading
// changes, each through the sync folder of its own, linked as the link will
// link them.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/db/style_profile_repository.hpp>
#include <seventhslide/db/style_profiles.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_outbox.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/signage/edition.hpp>
#include <seventhslide/signage/program.hpp>
#include <seventhslide/theme/theme_library.hpp>
#include <seventhslide/crypto/password_box.hpp>
#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/sync/change_file.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/gate.hpp>
#include <seventhslide/sync/housekeeping.hpp>
#include <seventhslide/sync/identity.hpp>
#include <seventhslide/sync/media_pieces.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/snapshot.hpp>
#include <seventhslide/sync/sync_engine.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "../src/core/sync/sync_engine_internal.hpp"
#include "fault_store.hpp"
#include "member_test_helpers.hpp"
#include "random_edits.hpp"
#include "sync_order.hpp"
#include "sync_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <QByteArray>
#include <QDateTime>
#include <QElapsedTimer>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QString>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using nlohmann::json;
using seventhslide::db::Database;
using seventhslide::db::MediaDigest;
using seventhslide::crypto::SigningKey;
using seventhslide::sync::FolderStore;
using seventhslide::sync::Gate;
using seventhslide::sync::Identity;
using seventhslide::test::machine_of;
using seventhslide::test::MemberLog;
using seventhslide::test::moved_machine_of;
using seventhslide::sync::Members;
using seventhslide::sync::Numbered;
using seventhslide::sync::Role;
using seventhslide::sync::SnapshotName;
using seventhslide::sync::SyncEngine;
using seventhslide::sync::SyncStore;
using seventhslide::test::Fault;
using seventhslide::test::FaultPlan;
using seventhslide::test::FaultStore;
using seventhslide::test::StoreOp;
using seventhslide::test::missing_media;

namespace {

/// A new library in memory, or on the disk at ``file``, as the app has it,
/// for a test that edits it from a second connection, as the window does.
Database new_library(const std::filesystem::path& file = {})
{
    seventhslide::test::ensure_qt_application();
    Database db = file.empty() ? Database::open_memory() : Database::open_file(file);
    seventhslide::db::ensure_schema(db);
    return db;
}

/// The root a file of ``bytes`` (one piece) is declared by.
std::string root_of(const std::string& bytes)
{
    return seventhslide::sync::media_root(seventhslide::sync::piece_hash(bytes));
}

/// ``media`` without the versions that declared them.
std::vector<MediaDigest> unversioned(std::vector<MediaDigest> media)
{
    for (auto& m : media) {
        m.version.reset();
    }
    return media;
}

std::vector<std::string> paths_of(const std::vector<MediaDigest>& media)
{
    std::vector<std::string> out;
    for (const auto& m : media) {
        out.push_back(m.path);
    }
    return out;
}

/// The admin password of every library here, and an invite's expiry no test
/// outlives.
constexpr const char* k_passphrase = "lilies of the field";
constexpr const char* k_expires = "2999-01-01T00:00:00Z";

/// A computer's identity, the same key and machine id for its name each time: a
/// computer whose library was lost joins again as itself.
Identity identity(const std::string& machine, const std::string& name = {})
{
    return {machine_of(machine), name, seventhslide::test::named(machine).key};
}

/// The newest snapshot in ``store``, when computer ``me`` is apart from the
/// others there (``sync::apart``) by what it applied and what it heard.
std::optional<SnapshotName> apart_in(SyncStore& store, const std::string& me,
                                     const std::map<std::string, std::int64_t>& applied,
                                     const std::map<std::string, seventhslide::sync::Progress>& heard = {})
{
    const auto all = store.snapshots();
    const auto newest = std::ranges::max_element(all, seventhslide::sync::older);
    if (newest == all.end() || newest->machine == me) {
        return std::nullopt;
    }
    const auto label = seventhslide::sync::snapshot_index_label(
        seventhslide::sync::unseal(store.read_snapshot(*newest), "A test").body);
    if (!seventhslide::sync::apart(store, *newest, label.files, seventhslide::sync::gone_here(store, applied), heard)) {
        return std::nullopt;
    }
    return *newest;
}

/// ``body`` as ``who`` would write it to the store.
std::string sealed(const Identity& who, const json& body)
{
    return seventhslide::sync::seal(body, {{seventhslide::sync::k_signed_as_computer, &who.key}});
}

/// Change file ``file`` as ``who`` would write it to the store: stamped, and
/// sealed.
std::string written(const Identity& who, seventhslide::sync::ChangeFile file)
{
    file.stamp = seventhslide::sync::stamp_file(who.key, file.library, file.machine, file.sequence);
    return sealed(who, seventhslide::sync::change_file_to_json(file));
}

/// The number a store's path ends in (``changes/church/3``: 3).
std::int64_t number_in(const std::string& path)
{
    return std::stoll(path.substr(path.rfind('/') + 1));
}

/// The name a store's path of a part ends in (``snapshot_parts/<sha256>``).
std::string part_in(const std::string& path)
{
    return path.substr(path.rfind('/') + 1);
}

/// Where ``store`` keeps ``machine``'s change file ``n`` on the disk.
std::filesystem::path change_file_at(const FaultStore& store, const std::string& machine, std::int64_t n)
{
    return store.root() / "changes" / machine / seventhslide::test::numbered_file_name(n);
}

/// A computer with a library and the sync engine on it. Its store fails as
/// ``faults`` says; with no rule, it is its folder's.
struct Computer {
    seventhslide::test::TempDir root;
    std::filesystem::path media{root.path / "media"};
    std::shared_ptr<FaultPlan> faults{std::make_shared<FaultPlan>()};
    FaultStore store{root.path / "sync", faults};
    Identity me;
    std::string machine{me.machine};
    Database db;
    SyncEngine engine;

    /// ``on_disk``: its library is a file, which a second connection, as
    /// the window's, may open (``db.path()``).
    explicit Computer(const std::string& machine_id, const std::string& name = {}, bool on_disk = false)
        : me(identity(machine_id, name)), db(new_library(on_disk ? root.path / "library.db" : std::filesystem::path())),
          engine(db, store, media, me)
    {
    }
    Computer(const Computer&) = delete;
    Computer& operator=(const Computer&) = delete;
    Computer(Computer&&) = delete;
    Computer& operator=(Computer&&) = delete;
    ~Computer() { faults->clear(); }

    std::string text(const std::string& sql)
    {
        QSqlQuery q(db.handle());
        REQUIRE(q.exec(QString::fromStdString(sql)));
        REQUIRE(q.next());
        return q.value(0).toString().toStdString();
    }
    std::int64_t count(const std::string& sql) { return db.query_int64(sql, -1); }

    /// This computer's view of ``library``'s member list, and its pen.
    MemberLog members(const std::string& library) { return {store, me, library}; }

    /// Put a media file in this computer's media folder ("images/<name>").
    void put_file(const std::string& path, const std::string& bytes)
    {
        std::filesystem::create_directories((media / path).parent_path());
        std::ofstream(media / path, std::ios::binary) << bytes;
    }
    /// A media file's bytes; empty when it is not there.
    std::string file(const std::string& path)
    {
        std::ifstream in(media / path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
    bool has_file(const std::string& path) { return std::filesystem::exists(media / path); }
    /// The change file this computer's store holds from ``machine``.
    seventhslide::sync::ChangeFile change_file(const std::string& from, std::int64_t sequence)
    {
        return seventhslide::sync::change_file_from_json(
            seventhslide::sync::unseal(store.read(Numbered::Changes, from, sequence), "A test").body);
    }
    /// The snapshot this computer's store holds under ``name``.
    seventhslide::test::Snapshot snapshot(const SnapshotName& name)
    {
        return seventhslide::test::read_snapshot(store, name);
    }
};

/// The link between computers' stores, as the real one will be: whatever one
/// has and another lacks is checked at the gate and copied, member list
/// entries first, then the locked admin key (not to a viewer), change files
/// (their media first) and snapshots (their parts first).
struct Link {
    std::vector<Computer*> computers;
    /// A computer whose change files are not passed on, for a while.
    std::string hidden;
    /// The library the stores are of.
    std::string library;
    /// Why each file the gate refused was refused.
    std::vector<std::string> refused;
    /// Files stored by the passes so far.
    int stored = 0;

    void copy(Computer& from, Computer& to, const std::string& path, const std::string& root)
    {
        if (!from.has_file(path) || to.has_file(path)) {
            return;
        }
        if (!root.empty()) {
            REQUIRE(root_of(from.file(path)) == root);
        }
        to.put_file(path, from.file(path));
    }
    void fetch(Computer& from, Computer& to, const std::vector<MediaDigest>& media)
    {
        for (const auto& m : media) {
            copy(from, to, m.path, m.root);
        }
    }
    /// ``check``, or note why it was refused; whether it passed.
    template <typename Check>
    bool passes(Check check)
    {
        try {
            check();
            return true;
        } catch (const std::runtime_error& ex) {
            refused.emplace_back(ex.what());
            return false;
        }
    }
    /// Everything ``from`` has that ``to`` lacks.
    void pass(Computer& from, Computer& to)
    {
        for (const auto& machine : from.store.machines(Numbered::Members)) {
            const auto have = to.store.sequences(Numbered::Members, machine);
            for (const auto n : from.store.sequences(Numbered::Members, machine)) {
                if (std::ranges::find(have, n) == have.end()) {
                    const auto contents = from.store.read(Numbered::Members, machine, n);
                    // Each entry may change who the next is from.
                    const Gate gate(seventhslide::sync::read_members(to.store, library));
                    if (passes([&] { gate.member_entry(machine, n, contents); })) {
                        to.store.write(Numbered::Members, machine, n, contents);
                        ++stored;
                    }
                }
            }
        }
        seventhslide::sync::Vouches vouches(to.store);
        vouches.refresh();
        const Gate gate(seventhslide::sync::read_members(to.store, library), &vouches);
        const auto* receiver = gate.members().find(to.machine);
        if (receiver == nullptr || receiver->role != Role::Viewer) {
            const auto have = to.store.admin_keys();
            for (const auto& fingerprint : from.store.admin_keys()) {
                if (std::ranges::find(have, fingerprint) == have.end()) {
                    const auto contents = from.store.read_admin_key(fingerprint);
                    if (passes([&] { gate.admin_key(fingerprint, contents); })) {
                        to.store.write_admin_key(fingerprint, contents);
                        ++stored;
                    }
                }
            }
        }
        for (const auto& machine : from.store.machines(Numbered::Changes)) {
            if (machine == hidden) {
                continue;
            }
            const auto have = to.store.sequences(Numbered::Changes, machine);
            const auto dropped = to.store.dropped_through(machine);  // old, let go of there
            for (const auto n : from.store.sequences(Numbered::Changes, machine)) {
                if (n > dropped && std::ranges::find(have, n) == have.end()) {
                    const auto contents = from.store.read(Numbered::Changes, machine, n);
                    seventhslide::sync::ChangeFile file;
                    if (passes([&] { file = gate.change_file(machine, n, contents); })) {
                        fetch(from, to, file.media);
                        to.store.write(Numbered::Changes, machine, n, contents);
                        vouches.refresh();
                        ++stored;
                    }
                }
            }
        }
        // Only a snapshot newer than any there.
        const auto there = to.store.snapshots();
        const auto newest = std::ranges::max_element(there, seventhslide::sync::older);
        for (const auto& name : from.store.snapshots()) {
            if (newest != there.end() && !seventhslide::sync::older(*newest, name)) {
                continue;
            }
            const auto contents = from.store.read_snapshot(name);
            seventhslide::sync::SnapshotIndex index;
            if (!passes([&] { index = gate.snapshot(name, contents); })) {
                continue;
            }
            // Stored only once its parts are.
            const bool whole = std::ranges::all_of(index.parts, [&](const auto& part) {
                return to.store.keep_part(part.sha256) || passes([&] {
                           const auto text = from.store.read_part(part.sha256);
                           Gate::snapshot_part(part.sha256, text);
                           to.store.write_part(part.sha256, text);
                       });
            });
            if (whole) {
                to.store.write_snapshot(name, contents);
                ++stored;
            }
        }
        for (const auto& m : missing_media(to.engine)) {
            copy(from, to, m.path, m.root);
        }
    }
    /// Every computer passes to every other, again while anything moves: a
    /// file arriving may let in one refused for now, as the link asks again
    /// whenever its store changes.
    void all()
    {
        for (int before = -1; before != stored;) {
            before = stored;
            for (auto* a : computers) {
                for (auto* b : computers) {
                    if (a != b) {
                        pass(*a, *b);
                    }
                }
            }
        }
    }
};

/// A library put online on the computer "church", which founded it with the
/// admin password, and joined by "laptop" on an invite.
struct Shared {
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    std::string library{seventhslide::db::library_uid(church.db)};
    Link link{{&church, &laptop}, {}, library, {}};
    std::string recovery_code;

    /// ``laptop_on_disk``: the laptop's library is a file (``Computer``).
    /// ``fill``: what the library holds.
    explicit Shared(bool laptop_on_disk = false,
                    const std::function<void(Database&)>& fill = seventhslide::test::fill_library)
        : laptop("laptop", "Laptop", laptop_on_disk)
    {
        fill(church.db);
        // The files of the media fill_library registers.
        church.put_file("images/ab12.png", "lilies");
        church.put_file("videos/cd34.mp4", "welcome");
        church.put_file("audio/ef56.mp3", "prelude");
        auto founded = church.members(library).found(k_passphrase,
                                                     seventhslide::crypto::k_box_params_quick);
        admin_ = std::move(founded.admin);
        recovery_code = std::move(founded.recovery_code);
        church.engine.share_everything();
        REQUIRE(sync(church).changes_sent > 0);
        invite(laptop);
        laptop.engine.join(library);
        REQUIRE(sync(laptop).files_applied == 1);
    }

    /// The admin key, as an operator who typed the password holds it.
    const SigningKey& admin() const { return *admin_; }
    /// The member list as the church has it.
    Members members() { return seventhslide::sync::read_members(church.store, library); }

    /// Invite ``c`` as ``role``: it joins, and its entry reaches the others.
    void invite(Computer& c, Role role = Role::Editor)
    {
        admit(c.me, c.store, role);
    }
    /// ``who`` joins through ``store`` (its own, or another's standing in).
    void admit(const Identity& who, SyncStore& store, Role role = Role::Editor)
    {
        const auto code = church.members(library).invite(role, k_expires, admin());
        MemberLog(store, who, library).join(seventhslide::sync::read_invite(code));
        link.all();
    }
    /// Link ``c`` with the others: invited as ``role`` unless it is a member
    /// already, it gets what they have.
    void add(Computer& c, Role role = Role::Editor)
    {
        link.computers.push_back(&c);
        if (members().find(c.machine) == nullptr) {
            invite(c, role);
        }
        link.all();
    }
    /// ``c`` syncs, and what it sent reaches the others.
    seventhslide::sync::SyncResult sync(Computer& c)
    {
        auto result = c.engine.sync(true, heard_by(c));
        link.all();
        return result;
    }
    /// What the computers linked with ``c`` say over a connection they have
    /// applied (``Peer::have``).
    std::map<std::string, seventhslide::sync::Progress> heard_by(const Computer& c) const
    {
        std::map<std::string, seventhslide::sync::Progress> heard;
        for (auto* other : link.computers) {
            if (other != &c) {
                heard[other->machine] = {seventhslide::db::SyncBookkeeping(other->db).applied(), "2026-01-01T00:00:00Z"};
            }
        }
        return heard;
    }
    /// ``c`` writes a snapshot, which reaches the others.
    bool snapshot(Computer& c)
    {
        const bool written = c.engine.snapshot();
        link.all();
        return written;
    }
    /// Each computer syncs until both have everything.
    void settle()
    {
        sync(church);
        sync(laptop);
        sync(church);
    }

private:
    std::optional<SigningKey> admin_;
};

}  // namespace

TEST_CASE("A media file is named by the root of its pieces' hashes, kept once worked out", "[sync]")
{
    using namespace seventhslide::sync;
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
    CHECK(media_root(*empty) == root_of(""));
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

TEST_CASE("A library put online arrives whole on a computer that joins it", "[sync]")
{
    Shared s;
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM verses") == 2);
    // With its media files, declared by the change file that brought them.
    CHECK(s.church.change_file("church", 1).media
          == std::vector<MediaDigest>{{"audio/ef56.mp3", 7, root_of("prelude")},
                                      {"images/ab12.png", 6, root_of("lilies")},
                                      {"videos/cd34.mp4", 7, root_of("welcome")}});
    CHECK(s.laptop.file("images/ab12.png") == "lilies");
    CHECK(s.laptop.file("videos/cd34.mp4") == "welcome");
    CHECK(s.laptop.file("audio/ef56.mp3") == "prelude");
    CHECK(missing_media(s.laptop.engine).empty());

    // What arrived is not sent back, and there is nothing more to bring.
    const auto again = s.sync(s.laptop);
    CHECK(again.changes_sent == 0);
    CHECK(again.files_applied == 0);
    CHECK(again.media_missing.empty());
    CHECK(s.sync(s.church).files_applied == 0);
    CHECK(s.church.store.sequences(Numbered::Changes, machine_of("laptop")).empty());
}

TEST_CASE("Changes to different fields of a record both arrive", "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE songs SET title = 'Amazing Grace (Chris Tomlin)' WHERE id = 1");
    s.laptop.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.laptop.text("SELECT title || ' in ' || key FROM songs WHERE key = 'A'")
          == "Amazing Grace (Chris Tomlin) in A");
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs") == 2);  // no copy: no disagreement
}

TEST_CASE("JSON held as text nested deeper than any file arrives as text, and is read as none", "[sync]")
{
    Shared s;
    // As a computer bent on mischief could write it: six hundred kilobytes
    // of brackets in a column the song's looks are read from.
    const std::string deep = R"({"main":)" + std::string(200000, '[') + std::string(200000, ']') + "}";
    s.laptop.db.exec("UPDATE songs SET theme_map = '" + deep + "' WHERE title = 'Amazing Grace'");
    s.settle();
    REQUIRE(s.church.text("SELECT theme_map FROM songs WHERE title = 'Amazing Grace'") == deep);
    const auto id = std::stoll(s.church.text("SELECT id FROM songs WHERE title = 'Amazing Grace'"));
    const auto song = seventhslide::db::SongRepository(s.church.db).get(id);
    REQUIRE(song.has_value());
    CHECK(song->theme_map == nlohmann::json::object());
}

TEST_CASE("The same field changed on two computers: the one sent last wins everywhere",
          "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE services SET name = 'Sabbath Worship'");
    s.laptop.db.exec("UPDATE services SET name = 'Divine Service'");
    SECTION("the church sends first")
    {
        s.sync(s.church);
        s.sync(s.laptop);  // takes the church's, keeps its own, and sends it
        s.sync(s.church);
        CHECK(s.church.text("SELECT name FROM services") == "Divine Service");
    }
    SECTION("the laptop sends first")
    {
        s.sync(s.laptop);
        s.sync(s.church);
        s.sync(s.laptop);
        CHECK(s.church.text("SELECT name FROM services") == "Sabbath Worship");
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A save that changed nothing sends nothing", "[sync]")
{
    Shared s;
    seventhslide::db::ConfigRepository config(s.church.db);
    config.save_outputs(config.load_outputs());
    config.set_setting("songs_sort", "title");
    s.church.db.exec("UPDATE songs SET title = title");
    REQUIRE_FALSE(seventhslide::db::marked_records(s.church.db).empty());
    CHECK(s.sync(s.church).changes_sent == 0);
    CHECK(seventhslide::db::marked_records(s.church.db).empty());
}

TEST_CASE("Capturing the style profile writes it only when the live state differs", "[sync]")
{
    Shared s;
    seventhslide::db::StyleProfileRepository profiles(s.church.db);
    seventhslide::db::SongRepository songs(s.church.db);
    seventhslide::db::ConfigRepository config(s.church.db);
    auto outputs = config.load_outputs();
    seventhslide::db::StyleProfileService service(profiles, songs, config, outputs);
    const auto profile_uid = s.church.text("SELECT uid FROM style_profiles WHERE id = 1");
    const std::vector<seventhslide::db::MarkedRecord> profile_marked{{"style_profiles", profile_uid}};

    // fill_library's profile is not what is live (it names a song that is
    // gone): written, and sent.
    service.capture_active();
    CHECK(seventhslide::db::marked_records(s.church.db) == profile_marked);
    CHECK(s.sync(s.church).changes_sent == 1);

    // Nothing has changed since: nothing is written.
    service.capture_active();
    CHECK(seventhslide::db::marked_records(s.church.db).empty());

    // A song's theme set: written, and it reaches the laptop.
    songs.set_theme_maps({{1, {{"main", {{"song", {{"theme", "t2"}}}}}}}});
    s.sync(s.church);
    REQUIRE(seventhslide::db::marked_records(s.church.db).empty());
    service.capture_active();
    CHECK(seventhslide::db::marked_records(s.church.db) == profile_marked);
    CHECK(s.sync(s.church).changes_sent == 1);
    s.sync(s.laptop);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(profiles.get(1)->data["songs"]["1"]["main"]["song"]["theme"] == "t2");
}

TEST_CASE("Records added, changed and deleted arrive, outputs among them", "[sync]")
{
    Shared s;
    s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Be Thou My Vision', '[V1]\nline')");
    s.church.db.exec("DELETE FROM songs WHERE id = 2");
    seventhslide::db::ConfigRepository config(s.church.db);
    auto outputs = config.load_outputs();
    outputs.erase(outputs.begin() + 1);
    outputs.front().name = "Sanctuary";
    seventhslide::model::OutputConfig lobby;
    lobby.id = "lobby";
    lobby.name = "Lobby";
    outputs.push_back(lobby);
    config.save_outputs(outputs);

    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'It Is Well'") == 0);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Be Thou My Vision'") == 1);
    CHECK(seventhslide::db::record_keys(s.laptop.db, "outputs")
          == std::vector<std::string>{"main", "lobby"});
}

TEST_CASE("Signage programs arrive with their outputs and schedules, and settings changed on two "
          "computers at once both stand",
          "[sync][signage]")
{
    using seventhslide::db::SignageRepository;
    Shared s;
    SignageRepository church(s.church.db);
    SignageRepository laptop(s.laptop.db);
    const auto entry = [](const std::string& title) {
        seventhslide::model::SignageEntry e;
        e.item_type = "image";
        e.data = {{"filename", "ab12.png"}, {"title", title}};
        e.speed_ms = 10000;
        return e;
    };
    // The row of the program whose uid is ``uid`` in ``repo``'s library; 0
    // for none.
    const auto row_in = [](SignageRepository& repo, const std::string& uid) -> std::int64_t {
        for (const auto& row : repo.list_programs()) {
            if (row.uid == uid) {
                return row.id;
            }
        }
        return 0;
    };
    auto made = seventhslide::signage::new_program("Front lobby", "UTC");
    made.entries = {entry("Welcome"), entry("Notices")};
    made.entries[1].starts_at = "2026-12-01T09:00:00";
    const auto program = church.create_program(made);
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);

    const auto there = row_in(laptop, program.uid);
    REQUIRE(there != 0);
    auto arrived = laptop.get_program(there);
    REQUIRE(arrived);
    CHECK(arrived->name == "Front lobby");
    REQUIRE(arrived->outputs.size() == 1);
    CHECK(arrived->outputs.front().id == program.outputs.front().id);
    CHECK(arrived->outputs.front().to_persist_dict() == program.outputs.front().to_persist_dict());
    REQUIRE(arrived->entries.size() == 2);
    CHECK(arrived->entries[1].uid == program.entries[1].uid);
    CHECK(arrived->entries[1].starts_at == "2026-12-01T09:00:00");

    // At once: the church moves the program to London and adds an entry; the
    // laptop stops its stack looping, and adds an output and an entry.
    const auto stack = arrived->stacks.front().id;
    church.set_time_zone(program.id, "Europe/London");
    (void)church.add_entry(program.id, entry("From the church"));
    laptop.set_stack_loops(arrived->id, {{stack, false}});
    auto outputs = arrived->outputs;
    auto side = seventhslide::theme::new_output("Side", outputs);
    side.id = seventhslide::model::new_program_output_id();
    outputs.push_back(side);
    laptop.save_outputs(arrived->id, outputs);
    (void)laptop.add_entry(arrived->id, entry("From the laptop"));
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    for (auto* repo : {&church, &laptop}) {
        const auto now = repo->get_program(row_in(*repo, program.uid));
        REQUIRE(now);
        CHECK(now->time_zone == "Europe/London");
        CHECK_FALSE(seventhslide::model::stack_loops(*now, stack));
        CHECK(now->outputs.size() == 2);
        CHECK(now->entries.size() == 4);
    }

    // A signage machine's hardware, its screen, which output of the program
    // drives it, and a source of the program's there: kept by the machine's
    // id and the program's rows.
    seventhslide::model::SignageMachine hall;
    hall.machine_id = "hall";
    hall.name = "Hall screen";
    hall.hardware.displays = {{"serial:A1", "Screen 1", 1920, 1080}};
    hall.reported_at = "2026-11-30T09:00:00Z";
    REQUIRE(church.record_machine(hall));
    church.save_machine_destination(
        "hall", {{"id", "d1"}, {"type", "display"}, {"enabled", true}, {"key", "serial:A1"}, {"label", "Screen 1"}});
    church.set_routes(program.id, "hall", {{"d1", program.outputs.front().id}});
    church.set_source(program.id, "hall", "ndi:CAM (1)", {{"kind", "device"}, {"name", "USB Camera"}});
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(laptop.machine("hall") == hall);
    CHECK(laptop.load_machine_destinations("hall").size() == 1);
    CHECK(laptop.load_destinations(there, "hall").size() == 1);
    CHECK(laptop.load_sources(there, "hall").at("ndi:CAM (1)").value("name", "") == "USB Camera");

    // Deleted, it goes everywhere, with everything of its.
    REQUIRE(church.delete_program(program.id));
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(row_in(laptop, program.uid) == 0);
    // Its routes and sources on the machine with it; the machine stays, and
    // its destinations, which are the machine's.
    CHECK(s.laptop.count("SELECT COUNT(*) FROM signage_routes WHERE machine_id = 'hall'") == 0);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM signage_sources WHERE machine_id = 'hall'") == 0);
    CHECK(laptop.machine("hall").has_value());
    CHECK(laptop.load_machine_destinations("hall").size() == 1);
    // A machine forgotten goes everywhere too.
    church.forget_machine("hall");
    s.settle();
    CHECK_FALSE(laptop.machine("hall").has_value());
    CHECK(laptop.load_machine_destinations("hall").empty());
    CHECK(s.laptop.count("SELECT COUNT(*) FROM signage_outputs WHERE program_id NOT IN "
                         "(SELECT id FROM signage_programs)")
          == 0);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM signage_entries") == 1);  // fill_library's
}

TEST_CASE("An edit made meanwhile wins over a delete", "[sync]")
{
    Shared s;
    // "It Is Well" is in no service: what a delete takes with it comes later.
    s.church.db.exec("DELETE FROM songs WHERE title = 'It Is Well'");
    s.laptop.db.exec("UPDATE songs SET lyrics = '[V1]\nWhen peace like a river' "
                     "WHERE title = 'It Is Well'");
    SECTION("the delete is sent first")
    {
        s.sync(s.church);
        s.sync(s.laptop);  // keeps its edit, and sends the song whole
        s.sync(s.church);
    }
    SECTION("the edit is sent first")
    {
        s.sync(s.laptop);
        s.sync(s.church);  // the delete it had not sent is undone
        s.sync(s.laptop);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.church.text("SELECT lyrics FROM songs WHERE title = 'It Is Well'")
          == "[V1]\nWhen peace like a river");
}

TEST_CASE("A file waits for the file it was made on top of", "[sync]")
{
    Shared s;
    s.laptop.db.exec("UPDATE songs SET title = 'Amazing Grace!' WHERE title = 'Amazing Grace'");
    s.sync(s.laptop);  // made on top of the church's first file

    // The office gets the laptop's file, and not yet the church's.
    s.link.hidden = "church";
    Computer office{"office"};
    s.add(office);
    office.engine.join(seventhslide::db::library_uid(s.church.db));
    const auto early = s.sync(office);
    CHECK(early.files_applied == 0);
    CHECK(early.files_waiting == 1);
    CHECK(office.count("SELECT COUNT(*) FROM songs") == 0);

    s.link.hidden.clear();
    s.link.all();
    CHECK(s.sync(office).files_applied == 2);
    seventhslide::test::check_same_records(office.db, s.laptop.db);
}

TEST_CASE("A Bible's verses arrive with it, and stay when it is renamed", "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE bibles SET name = 'Authorized Version'");
    CHECK(s.sync(s.church).changes_sent == 1);
    s.sync(s.laptop);
    CHECK(s.laptop.text("SELECT name FROM bibles") == "Authorized Version");
    CHECK(s.laptop.count("SELECT COUNT(*) FROM verses") == 2);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("New folders sent together find their new parents", "[sync]")
{
    Shared s;
    // The child sorts before its parent, so it is written first.
    s.church.db.exec("INSERT INTO image_folders (id, name, uid) "
                     "VALUES (10, 'Seasons', 'ffffffffffffffffffffffffffffffff')");
    s.church.db.exec("INSERT INTO image_folders (name, parent_id, uid) "
                     "VALUES ('Advent', 10, '00000000000000000000000000000000')");
    s.sync(s.church);
    const auto result = s.sync(s.laptop);
    CHECK(result.held.empty());
    CHECK(s.laptop.text("SELECT p.name FROM image_folders c JOIN image_folders p "
                        "ON p.id = c.parent_id WHERE c.name = 'Advent'")
          == "Seasons");
}

TEST_CASE("Nothing is lost when a change file cannot be sent", "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE songs SET key = 'D' WHERE id = 1");

    const auto unwritten = change_file_at(s.church.store, "church", 2);
    SECTION("before the file is written")
    {
        auto full = s.church.faults->scoped({.ops = {StoreOp::Write}, .fault = Fault::WriteFails});
        CHECK_THROWS_WITH(s.sync(s.church), "A sync change file could not be written: " + unwritten.string());
        CHECK_FALSE(seventhslide::db::marked_records(s.church.db).empty());
        full.end();
        CHECK(s.sync(s.church).changes_sent == 1);
    }
    SECTION("after the file is written, before this computer knows")
    {
        auto full = s.church.faults->scoped({.ops = {StoreOp::Write}, .fault = Fault::LandedThenFails});
        CHECK_THROWS_WITH(s.sync(s.church), "A sync change file could not be written: " + unwritten.string());
        full.end();
        // Sent again in a file of its own; the first is not replaced.
        CHECK(s.sync(s.church).changes_sent == 1);
        CHECK(s.church.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1, 2, 3});
    }
    s.sync(s.laptop);
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "D");
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("An edit in the window never waits while a library is sent, and none is lost", "[sync]")
{
    // On the disk, as the app has them: the sync's connection and the
    // window's, to one file. The window's waits for no lock at all.
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    const auto file = dir.path / "library.db";
    auto db = Database::open_file(file);
    seventhslide::db::ensure_schema(db);
    seventhslide::test::fill_library(db);
    db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 2000) "
            "INSERT INTO songs (id, title, lyrics) SELECT 1000 + i, 'Hymn ' || i, "
            "'[V1]\n' || substr(replace(hex(randomblob(1000)), '0', ' '), 1, 2000) FROM n");
    auto window = Database::open_file(file);
    window.exec("PRAGMA busy_timeout = 0");
    FaultStore store(dir.path / "sync");
    const auto me = identity("church", "Church PC");
    SyncEngine engine(db, store, dir.path / "media", me);
    engine.share_everything();

    // While each file is signed and written, the window edits every song.
    // Those that file holds were read already: they stay marked, as they are
    // now; those the next files hold go as they are now.
    std::vector<std::int64_t> edited_at;
    const int writing = store.plan().add({.ops = {StoreOp::Write},
                                          .under = "changes/",
                                          .before = [&](StoreOp, const std::string& path) {
                                              const auto sequence = number_in(path);
                                              window.exec("UPDATE songs SET key = 'K" + std::to_string(sequence)
                                                          + "'");
                                              edited_at.push_back(sequence);
                                          }});
    const auto first = engine.sync();
    store.plan().remove(writing);
    const auto files = store.sequences(Numbered::Changes, "church");
    REQUIRE(files.size() >= 2);
    CHECK(edited_at == files);
    CHECK_FALSE(seventhslide::db::marked_records(db).empty());
    const auto again = engine.sync();
    CHECK(again.changes_sent > 0);
    CHECK(again.changes_sent < first.changes_sent);
    CHECK(seventhslide::db::marked_records(db).empty());
    CHECK(engine.sync().changes_sent == 0);

    // Another computer taking every file has the library as it is here.
    auto laptop_db = new_library();
    FaultStore laptop_store(dir.path / "laptop" / "sync");
    for (const auto n : store.sequences(Numbered::Changes, "church")) {
        laptop_store.write(Numbered::Changes, "church", n, store.read(Numbered::Changes, "church", n));
    }
    SyncEngine laptop(laptop_db, laptop_store, dir.path / "laptop" / "media", identity("laptop"));
    laptop.join(seventhslide::db::library_uid(db));
    laptop.sync();
    seventhslide::test::check_same_records(laptop_db, db);
    CHECK(laptop_db.query_int64("SELECT COUNT(*) FROM songs WHERE key != 'K"
                                + std::to_string(files.back()) + "'")
          == 0);
}

TEST_CASE("A change file from another library or a newer SeventhSlide is not applied, and holds up only its writer's",
          "[sync]")
{
    Shared s;
    const auto office = identity("office");
    seventhslide::sync::ChangeFile file;
    file.library = seventhslide::db::library_uid(s.church.db);
    file.machine = machine_of("office");
    file.sequence = 1;
    file.counter = 1;
    std::string said;
    SECTION("another library")
    {
        file.library = "00000000000000000000000000000000";
        s.laptop.store.write(Numbered::Changes, machine_of("office"), 1,
                             written(office, file));
        said = "another library";
    }
    SECTION("a newer SeventhSlide")
    {
        file.format = seventhslide::sync::k_change_format + 1;
        s.laptop.store.write(Numbered::Changes, machine_of("office"), 1,
                             written(office, file));
        said = "newer version of SeventhSlide";
    }
    SECTION("an envelope of a newer SeventhSlide")
    {
        const auto text = written(office, file);
        const auto end_of_head = text.find('\n');
        auto head = json::parse(text.substr(0, end_of_head));
        head["format"] = seventhslide::sync::k_envelope_format + 1;
        s.laptop.store.write(Numbered::Changes, machine_of("office"), 1, head.dump() + text.substr(end_of_head));
        said = "newer version of SeventhSlide";
    }
    SECTION("a library of a newer schema")
    {
        file.schema = seventhslide::db::k_schema_version + 1;
        s.laptop.store.write(Numbered::Changes, machine_of("office"), 1,
                             written(office, file));
        said = "newer version of SeventhSlide";
    }
    s.church.db.exec("UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'");
    s.sync(s.church);
    seventhslide::sync::SyncResult result;
    REQUIRE_NOTHROW(result = s.sync(s.laptop));
    REQUIRE(result.not_applied.size() == 1);
    CHECK(result.not_applied.front().machine == machine_of("office"));
    CHECK_THAT(result.not_applied.front().why, Catch::Matchers::ContainsSubstring(said));
    // The others' files are applied; it is kept, to be applied once this
    // computer is updated.
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "B");
    CHECK(s.laptop.store.sequences(Numbered::Changes, machine_of("office")) == std::vector<std::int64_t>{1});
}

TEST_CASE("Only a new, empty library joins a synced library", "[sync]")
{
    Computer full{"full"};
    seventhslide::test::fill_library(full.db);
    CHECK_THROWS_AS(full.engine.join("00000000000000000000000000000000"), std::logic_error);
}

namespace {

/// A change file from the computer "office", an editor that joined after the
/// church's first file and sends what a test needs, as the church receives it.
void send_from_office(Shared& s, std::int64_t sequence, std::vector<seventhslide::sync::Change> changes)
{
    const auto office = identity("office");
    if (s.members().find(machine_of("office")) == nullptr) {
        s.admit(office, s.church.store);
    }
    seventhslide::sync::ChangeFile file;
    file.library = s.library;
    file.machine = machine_of("office");
    file.sequence = sequence;
    file.counter = 100 + sequence;
    file.seen = {{"church", 1}};
    file.changes = std::move(changes);
    s.church.store.write(Numbered::Changes, machine_of("office"), sequence,
                         written(office, file));
    s.link.all();
}

const std::string k_new_song = "5050505050505050505050505050505a";
const std::string k_new_page = "6060606060606060606060606060606b";
const std::string k_new_folder = "7070707070707070707070707070707c";

/// A web page filed in a folder no other computer has yet.
seventhslide::sync::Change new_page()
{
    return {"web_pages", k_new_page, false,
            {{"name", std::nullopt}, {"url", std::nullopt}, {"folder_id", std::nullopt}},
            json{{"name", "Prayer wall"}, {"url", "https://example.com/prayer"}, {"folder_id", k_new_folder}}};
}

/// The folder ``new_page`` is filed in.
seventhslide::sync::Change new_folder()
{
    return {"web_folders", k_new_folder, false, {{"name", std::nullopt}}, json{{"name", "Lobby"}}};
}

seventhslide::sync::Change new_song()
{
    return {"songs", k_new_song, false, {{"title", std::nullopt}, {"lyrics", std::nullopt}},
            json{{"title", "Be Thou My Vision"}, {"lyrics", "[V1]\nline"}}};
}

/// Style profile ``profile`` gives song ``title`` a theme of its own, which
/// names the song by its id.
void theme_song(Database& db, const std::string& profile, const std::string& title)
{
    db.exec("UPDATE style_profiles SET data = json_set(data, '$.songs.\"' || (SELECT id FROM songs WHERE title = '"
            + title + "') || '\"', json('{\"main\":\"t2\"}')) WHERE name = '" + profile + "'");
}

/// The titles of the songs ``c``'s style profile ``profile`` gives a theme,
/// in order.
std::string themed_songs(Computer& c, const std::string& profile = "Default")
{
    return c.text("SELECT coalesce(group_concat(title, ', '), '') FROM (SELECT g.title FROM style_profiles p, "
                  "json_each(p.data, '$.songs') e JOIN songs g ON CAST(g.id AS TEXT) = e.key WHERE p.name = '"
                  + profile + "' ORDER BY g.title)");
}

}  // namespace

TEST_CASE("A large send never makes the window's saves wait", "[sync]")
{
    // The window saves through a connection of its own, which waits at most
    // its busy timeout for the write lock. Putting a library online sends it
    // all, in several files: none may be built, signed or written while the
    // lock is held.
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir root;
    FaultStore store{root.path / "sync"};
    const auto me = identity("church", "Church PC");
    const auto file = root.path / "seventhslide.db";
    Database db = Database::open_file(file);
    seventhslide::db::ensure_schema(db);
    const std::string verse(500 * 1024, 'x');
    for (int i = 0; i < 12; ++i) {
        db.exec("INSERT INTO songs (title, lyrics) VALUES ('Song " + std::to_string(i) + "', '[V1]\n"
                + verse + "')");
    }
    const auto library = seventhslide::db::library_uid(db);
    SyncEngine engine(db, store, root.path / "media", me);
    (void)MemberLog(store, me, library).found(k_passphrase, seventhslide::crypto::k_box_params_quick);
    engine.share_everything();

    Database window = Database::open_file(file);
    window.exec("PRAGMA busy_timeout = 100");
    int saved = 0;
    // Song 0 changes as each file is written, the last time after every
    // file has read it, whichever file that was (keys are random).
    const int writing = store.plan().add({.ops = {StoreOp::Write},
                                          .under = "changes/",
                                          .before = [&](StoreOp, const std::string&) {
                                              ++saved;
                                              window.exec("UPDATE songs SET copyright = 'Saved "
                                                          + std::to_string(saved) + "' WHERE title = 'Song 0'");
                                          }});
    const auto first = engine.sync();
    CHECK(saved >= 2);
    CHECK(first.changes_sent >= 12);

    // Song 0, saved after its file read it, goes in the next send.
    store.plan().remove(writing);
    CHECK(engine.sync().changes_sent == 1);
    CHECK(engine.sync().changes_sent == 0);
}

TEST_CASE("A change waits for what it needs, then gets through", "[sync]")
{
    Shared s;
    send_from_office(s, 1, {new_page()});
    const auto early = s.sync(s.laptop);
    CHECK(early.files_applied == 1);
    CHECK(early.held == std::vector<std::string>{"web_pages " + k_new_page});
    CHECK(s.laptop.count("SELECT COUNT(*) FROM web_pages WHERE name = 'Prayer wall'") == 0);
    CHECK(s.sync(s.laptop).held.size() == 1);  // still waiting, and kept

    send_from_office(s, 2, {new_folder()});
    const auto later = s.sync(s.laptop);
    CHECK(later.held.empty());
    CHECK(s.laptop.text("SELECT f.name FROM web_pages p JOIN web_folders f ON f.id = p.folder_id "
                        "WHERE p.name = 'Prayer wall'")
          == "Lobby");
    // What arrived is the other computers' already: nothing goes back.
    CHECK(later.changes_sent == 0);
}

TEST_CASE("A delete made on top of a waiting change takes it away", "[sync]")
{
    Shared s;
    send_from_office(s, 1, {new_page()});
    s.sync(s.laptop);
    send_from_office(s, 2,
                     {{"web_pages", k_new_page, true,
                       {{"name", seventhslide::db::SyncVersion{101, machine_of("office")}},
                        {"url", seventhslide::db::SyncVersion{101, machine_of("office")}},
                        {"folder_id", seventhslide::db::SyncVersion{101, machine_of("office")}}},
                       json()}});
    send_from_office(s, 3, {new_folder()});
    CHECK(s.sync(s.laptop).held.empty());
    CHECK(s.laptop.count("SELECT COUNT(*) FROM web_pages WHERE name = 'Prayer wall'") == 0);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM web_folders WHERE name = 'Lobby'") == 1);
}

TEST_CASE("A service deleted while another computer edits one of its items comes back whole",
          "[sync]")
{
    Shared s;
    s.church.db.exec("DELETE FROM services");
    s.laptop.db.exec(R"(UPDATE service_items SET data = '{"book":"Psalms"}' WHERE order_num = 1)");
    SECTION("the delete is sent first")
    {
        s.sync(s.church);
        s.sync(s.laptop);  // keeps the service, and sends it whole
        s.sync(s.church);
    }
    SECTION("the edit is sent first")
    {
        s.sync(s.laptop);
        // The item uses its service, deleted on the church PC and not sent: it
        // comes back there at once, with its items, and the delete is never sent.
        const auto back = s.sync(s.church);
        CHECK(back.held.empty());
        CHECK(back.changes_sent == 0);
        CHECK(s.church.count("SELECT COUNT(*) FROM services") == 1);
        s.sync(s.laptop);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.church.count("SELECT COUNT(*) FROM service_items") == 3);
    CHECK(s.church.text("SELECT data FROM service_items WHERE order_num = 1") == R"({"book":"Psalms"})");
}

TEST_CASE("A file a sync applies reads nothing again of what is marked here that it does not touch", "[sync]")
{
    // The statements the laptop prepares to apply ``files`` of the church's,
    // each adding a song and deleting the one before, with 300 records of its
    // own marked and not sent: songs, or style profiles, which name songs.
    const bool profiles = GENERATE(false, true);
    CAPTURE(profiles);
    const auto applying = [&](int files) {
        Shared s;
        s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('New 0', '')");
        s.sync(s.church);
        s.sync(s.laptop);
        const std::string three_hundred =
            "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 300) ";
        if (profiles) {
            s.laptop.db.exec(three_hundred
                             + "INSERT INTO style_profiles (name, data) SELECT 'Laptop ' || i, "
                               "'{\"songs\":{\"' || (SELECT id FROM songs WHERE title = 'Amazing Grace') "
                               "|| '\":{\"main\":\"t1\"}}}' FROM n");
        } else {
            s.laptop.db.exec(three_hundred + "INSERT INTO songs (title, lyrics) SELECT 'Laptop ' || i, '' FROM n");
        }
        for (int i = 1; i <= files; ++i) {
            s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('New " + std::to_string(i) + "', '')");
            s.church.db.exec("DELETE FROM songs WHERE title = 'New " + std::to_string(i - 1) + "'");
            s.sync(s.church);
        }
        const auto before = s.laptop.db.statements_prepared();
        REQUIRE(s.sync(s.laptop).files_applied == files);
        CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title LIKE 'New %'") == 1);
        return s.laptop.db.statements_prepared() - before;
    };
    const auto one = applying(1);
    const auto eleven = applying(11);
    CAPTURE(one, eleven);
    // Ten more files cost what ten files do, not ten times what is marked.
    CHECK(eleven - one < 10 * 100);
}

TEST_CASE("What the files a sync applies mark costs the files after them nothing", "[sync]")
{
    // The statements the laptop prepares to apply ``files`` of the church's,
    // each adding a service of 12 items and a song, and deleting the song
    // before. Each record the engine writes stays marked until the laptop
    // sends, so each file finds more marked than the one before.
    const auto applying = [](int files) {
        Shared s;
        s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('New 0', '')");
        s.sync(s.church);
        s.sync(s.laptop);
        for (int i = 1; i <= files; ++i) {
            const auto n = std::to_string(i);
            s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('New " + n + "', '')");
            s.church.db.exec("DELETE FROM songs WHERE title = 'New " + std::to_string(i - 1) + "'");
            s.church.db.exec("INSERT INTO services (name) VALUES ('Week " + n + "')");
            s.church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 12) "
                             "INSERT INTO service_items (service_id, order_num, item_type) "
                             "SELECT (SELECT id FROM services WHERE name = 'Week "
                             + n + "'), i, 'song' FROM n");
            s.sync(s.church);
        }
        const auto before = s.laptop.db.statements_prepared();
        REQUIRE(s.sync(s.laptop).files_applied == files);
        CHECK(s.laptop.count("SELECT COUNT(*) FROM service_items") == 3 + 12 * files);
        return s.laptop.db.statements_prepared() - before;
    };
    const auto one = applying(1);
    const auto eleven = applying(11);
    const auto twenty_one = applying(21);
    CAPTURE(one, eleven, twenty_one);
    // The second ten files cost what the first ten do.
    CHECK(twenty_one - eleven < (eleven - one) + 50);
}

TEST_CASE("What the window writes between two files a sync applies is read for the second", "[sync]")
{
    // The church gives a song a theme in its second file, which the window
    // deletes on the laptop as that file is read: it comes back.
    Shared s(true);
    s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Be Still', '')");
    s.settle();
    s.church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    s.sync(s.church);
    theme_song(s.church.db, "Default", "Be Still");
    s.sync(s.church);
    const auto second = s.church.store.sequences(Numbered::Changes, "church").back();
    auto window = Database::open_file(s.laptop.db.path());
    bool deleted = false;
    const int reading = s.laptop.faults->add({.ops = {StoreOp::Read},
                                              .under = "changes/church/",
                                              .before = [&](StoreOp, const std::string& path) {
                                                  if (number_in(path) == second && !std::exchange(deleted, true)) {
                                                      window.exec("DELETE FROM songs WHERE title = 'Be Still'");
                                                  }
                                              }});
    const auto result = s.sync(s.laptop);
    s.laptop.faults->remove(reading);
    REQUIRE(deleted);
    CHECK(result.files_applied == 2);
    CHECK(result.held.empty());
    CHECK(themed_songs(s.laptop) == "Amazing Grace, Be Still");
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("What a delete in one file a sync applies takes with it is read for the next", "[sync]")
{
    // A service item marked on the laptop, as it was shared, plays an item
    // of another service. The church's first file deletes its service,
    // and the item with it; the second deletes the item it played, which
    // nothing names now.
    Shared s;
    s.church.db.exec("INSERT INTO service_items (service_id, order_num, item_type) VALUES (1, 9, 'divider')");
    s.church.db.exec("INSERT INTO services (name) VALUES ('Vespers')");
    s.church.db.exec("INSERT INTO service_items (service_id, order_num, item_type, data) "
                     "SELECT (SELECT id FROM services WHERE name = 'Vespers'), 0, 'song', "
                     "json_object('actions', json_array(json_object('play', id))) FROM service_items WHERE order_num = 9");
    s.settle();
    s.laptop.db.exec("UPDATE service_items SET order_num = 0 "
                     "WHERE service_id = (SELECT id FROM services WHERE name = 'Vespers')");
    s.church.db.exec("DELETE FROM services WHERE name = 'Vespers'");
    s.sync(s.church);
    s.church.db.exec("DELETE FROM service_items WHERE order_num = 9");
    s.sync(s.church);
    CHECK(s.sync(s.laptop).files_applied == 2);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM service_items WHERE order_num = 9") == 0);
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A record one file a sync applies writes is read again for the next", "[sync]")
{
    // A style profile marked on the laptop, as it was shared, names a song.
    // The church's first file moves its theme to another song (and deletes
    // one, so what each mark names is read before it is applied); the second
    // deletes the first song, which nothing names now.
    Shared s;
    s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Be Still', ''), ('Abide', '')");
    s.church.db.exec(R"(INSERT INTO style_profiles (name, data) VALUES ('Evening', '{"songs":{}}'))");
    theme_song(s.church.db, "Evening", "Be Still");
    s.settle();
    s.laptop.db.exec("UPDATE style_profiles SET name = 'Evening' WHERE name = 'Evening'");
    s.church.db.exec(R"(UPDATE style_profiles SET data = '{"songs":{}}' WHERE name = 'Evening')");
    theme_song(s.church.db, "Evening", "Abide");
    s.church.db.exec("DELETE FROM songs WHERE title = 'It Is Well'");
    s.sync(s.church);
    s.church.db.exec("DELETE FROM songs WHERE title = 'Be Still'");
    s.sync(s.church);
    CHECK(s.sync(s.laptop).files_applied == 2);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Be Still'") == 0);
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A song deleted while another computer gives it a theme comes back", "[sync]")
{
    Shared s;
    s.church.db.exec("DELETE FROM songs WHERE title = 'It Is Well'");
    theme_song(s.laptop.db, "Default", "It Is Well");
    SECTION("the delete is sent first")
    {
        s.sync(s.church);
        s.sync(s.laptop);
        s.sync(s.church);
    }
    SECTION("the theme is sent first")
    {
        s.sync(s.laptop);
        // The style profile uses the song, deleted on the church PC and not
        // sent: it comes back there at once.
        const auto back = s.sync(s.church);
        CHECK(back.held.empty());
        CHECK(back.changes_sent == 0);
        s.sync(s.laptop);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(themed_songs(s.church) == "Amazing Grace, It Is Well");
    // The song took back its id, so the style profile still finds its verse order.
    CHECK(s.church.text("SELECT data FROM style_profiles").find("V1 C") != std::string::npos);
}

TEST_CASE("A song deleted while another computer adds it to a service stays deleted, and the service keeps its words",
          "[sync]")
{
    Shared s;
    s.church.db.exec("DELETE FROM songs WHERE title = 'It Is Well'");
    const auto song =
        seventhslide::db::SongRepository(s.laptop.db).get(s.laptop.count("SELECT id FROM songs WHERE title = 'It Is Well'"));
    REQUIRE(song);
    (void)seventhslide::db::ServiceRepository(s.laptop.db)
        .add_item(s.laptop.count("SELECT id FROM services"), "song", song->to_json());
    const auto item = s.laptop.text("SELECT uid FROM service_items WHERE data LIKE '%It Is Well%'");
    SECTION("the delete is sent first")
    {
        s.sync(s.church);
        s.sync(s.laptop);
        s.sync(s.church);
    }
    SECTION("the service item is sent first")
    {
        s.sync(s.laptop);
        CHECK(s.sync(s.church).held.empty());
        s.sync(s.laptop);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    for (auto* c : {&s.church, &s.laptop}) {
        CAPTURE(c->machine);
        CHECK(c->count("SELECT COUNT(*) FROM songs WHERE title = 'It Is Well'") == 0);
        const auto data = json::parse(c->text("SELECT data FROM service_items WHERE uid = '" + item + "'"));
        CHECK(data.at("title") == "It Is Well");
        CHECK(data.at("lyrics") == "[V1]\nline");
    }
}

TEST_CASE("A Freeform document deleted from the library while a service's copy of it changes stays deleted, and the "
          "copy keeps its files",
          "[sync]")
{
    Shared s;
    // Its own picture is kept under its uid, and named so in the document and
    // in the service's copy of it.
    s.church.db.exec("INSERT INTO freeform_items (name, document) VALUES ('Welcome', '{}')");
    const auto owner = s.church.text("SELECT uid FROM freeform_items WHERE name = 'Welcome'");
    const auto place = "freeform_media/" + owner + "/0a1b2c3d-cross.png";
    const json document{{"schema_version", 4},
                        {"objects", json::array({{{"type", "image"}, {"src", "/static/" + place}}})}};
    s.church.db.exec("UPDATE freeform_items SET document = '" + document.dump() + "' WHERE uid = '" + owner + "'");
    s.church.put_file(place, "cross");
    const json data{{"name", "Welcome"}, {"document", document}};
    const auto row = seventhslide::db::ServiceRepository(s.church.db).add_item(1, "freeform", data);
    const auto row_uid = s.church.text("SELECT uid FROM service_items WHERE id = " + std::to_string(row));
    s.settle();
    REQUIRE(s.laptop.has_file(place));

    s.church.db.exec("DELETE FROM freeform_items WHERE uid = '" + owner + "'");
    s.laptop.db.exec("UPDATE service_items SET order_num = 9 WHERE uid = '" + row_uid + "'");
    SECTION("the delete is sent first")
    {
        s.sync(s.church);
        s.sync(s.laptop);
        s.sync(s.church);
    }
    SECTION("the service's copy is sent first")
    {
        s.sync(s.laptop);
        CHECK(s.sync(s.church).held.empty());
        s.sync(s.laptop);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    for (auto* c : {&s.church, &s.laptop}) {
        CAPTURE(c->machine);
        CHECK(c->count("SELECT COUNT(*) FROM freeform_items WHERE uid = '" + owner + "'") == 0);
        CHECK(json::parse(c->text("SELECT data FROM service_items WHERE uid = '" + row_uid + "'")) == data);
        CHECK(c->has_file(place));
    }
}

TEST_CASE("A computer that holds the library for the others writes none of it, and they all agree",
          "[sync]")
{
    Shared s;
    Computer server{"server", "Church server"};
    server.engine.set_holds_only(true);
    server.engine.set_snapshot_after(1);  // it would write one at every turn
    s.add(server, Role::Viewer);
    server.engine.join(s.library);
    REQUIRE(s.sync(server).files_applied == 1);
    seventhslide::test::check_same_records(s.church.db, server.db);

    // The merge rules keep a record here and would send it again; its
    // keeping is the computers' that kept it.
    s.church.db.exec("DELETE FROM songs WHERE title = 'It Is Well'");
    theme_song(s.laptop.db, "Default", "It Is Well");
    for (int turn = 0; turn < 3; ++turn) {
        s.sync(s.church);
        s.sync(server);
        s.sync(s.laptop);
    }
    s.sync(server);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    seventhslide::test::check_same_records(s.church.db, server.db);
    CHECK(themed_songs(s.church) == "Amazing Grace, It Is Well");
    CHECK(s.link.refused.empty());

    // It wrote nothing, and has nothing left to write.
    CHECK(server.store.sequences(Numbered::Changes, machine_of("server")).empty());
    CHECK_FALSE(server.engine.snapshot());
    CHECK(std::ranges::none_of(server.store.snapshots(),
                               [](const SnapshotName& name) { return name.machine == machine_of("server"); }));
    CHECK(seventhslide::db::marked_records(server.db).empty());
}

TEST_CASE("A delete goes through when nothing that belongs to it changed meanwhile", "[sync]")
{
    Shared s;
    // The folder takes its folder and the files filed in it.
    s.church.db.exec("DELETE FROM image_folders WHERE parent_id IS NULL");
    s.laptop.db.exec("UPDATE songs SET key = 'F' WHERE title = 'It Is Well'");
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_folders") == 0);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_folder_items") == 0);
}

TEST_CASE("A song changed differently on two computers keeps both versions", "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE songs SET lyrics = '[V1]\nchurch words' WHERE id = 1");
    s.laptop.db.exec("UPDATE songs SET lyrics = '[V1]\nlaptop words' "
                     "WHERE title = 'Amazing Grace'");
    std::string winner;
    std::string copy;
    SECTION("the church sends first: the laptop's, sent last, wins")
    {
        s.sync(s.church);
        s.sync(s.laptop);
        s.sync(s.church);
        winner = "laptop words";
        copy = "Amazing Grace (from Church PC)|[V1]\nchurch words";
    }
    SECTION("the laptop sends first: the church's, sent last, wins")
    {
        s.sync(s.laptop);
        s.sync(s.church);
        s.sync(s.laptop);
        winner = "church words";
        copy = "Amazing Grace (from Laptop)|[V1]\nlaptop words";
    }
    SECTION("both send before seeing the other's: the later version wins")
    {
        s.link.hidden = "church";
        s.sync(s.church);
        s.sync(s.laptop);  // sends without the church's
        s.link.hidden.clear();
        s.sync(s.church);  // its sent change lost: it makes the copy
        s.sync(s.laptop);
        // Same counter on both; "laptop" sorts after "church".
        winner = "laptop words";
        copy = "Amazing Grace (from Church PC)|[V1]\nchurch words";
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.church.text("SELECT lyrics FROM songs WHERE title = 'Amazing Grace'")
          == "[V1]\n" + winner);
    CHECK(s.church.text("SELECT title || '|' || lyrics FROM songs WHERE title LIKE '%(from %'")
          == copy);
    CHECK(s.church.count("SELECT COUNT(*) FROM songs") == 3);

    // A third computer joining has the same, once.
    Computer office{"office"};
    s.add(office);
    office.engine.join(seventhslide::db::library_uid(s.church.db));
    s.sync(office);
    seventhslide::test::check_same_records(office.db, s.church.db);
}

TEST_CASE("A song played in different keys on two computers takes the later key", "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE songs SET transpose = 2, capo = 1 WHERE id = 1");
    s.laptop.db.exec("UPDATE songs SET transpose = -3, play_spelling = 'flats' "
                     "WHERE title = 'Amazing Grace'");
    int winner = 0;
    SECTION("the church sends first: the laptop's, sent last, wins")
    {
        s.sync(s.church);
        s.sync(s.laptop);
        s.sync(s.church);
        winner = -3;
    }
    SECTION("the laptop sends first: the church's, sent last, wins")
    {
        s.sync(s.laptop);
        s.sync(s.church);
        s.sync(s.laptop);
        winner = 2;
    }
    SECTION("both send before seeing the other's: the later version wins")
    {
        s.link.hidden = "church";
        s.sync(s.church);
        s.sync(s.laptop);  // sends without the church's
        s.link.hidden.clear();
        s.sync(s.church);
        s.sync(s.laptop);
        // Same counter on both; "laptop" sorts after "church".
        winner = -3;
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.church.count("SELECT transpose FROM songs WHERE title = 'Amazing Grace'") == winner);
    // What only one of them changed is kept as it changed it.
    CHECK(s.church.count("SELECT capo FROM songs WHERE title = 'Amazing Grace'") == 1);
    CHECK(s.church.text("SELECT play_spelling FROM songs WHERE title = 'Amazing Grace'") == "flats");
    // One song, not a copy of it in another key.
    CHECK(s.church.count("SELECT COUNT(*) FROM songs") == 2);
    CHECK(s.church.count("SELECT COUNT(*) FROM songs WHERE title LIKE '%(from %'") == 0);
}

TEST_CASE("A song whose words differ too keeps both, each in its own key", "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE songs SET lyrics = '[V1]\nchurch words', transpose = 2 WHERE id = 1");
    s.laptop.db.exec("UPDATE songs SET lyrics = '[V1]\nlaptop words', transpose = -3 "
                     "WHERE title = 'Amazing Grace'");
    s.sync(s.church);
    s.sync(s.laptop);
    s.sync(s.church);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.church.text("SELECT lyrics || '|' || transpose FROM songs WHERE title = 'Amazing Grace'")
          == "[V1]\nlaptop words|-3");
    CHECK(s.church.text("SELECT lyrics || '|' || transpose FROM songs "
                        "WHERE title = 'Amazing Grace (from Church PC)'")
          == "[V1]\nchurch words|2");
    CHECK(s.church.count("SELECT COUNT(*) FROM songs") == 3);
}

TEST_CASE("The same change made on two computers is no disagreement", "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE songs SET key = 'Bb' WHERE id = 1");
    s.laptop.db.exec("UPDATE songs SET key = 'Bb' WHERE title = 'Amazing Grace'");
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.church.count("SELECT COUNT(*) FROM songs") == 2);
}

TEST_CASE("A Freeform document changed differently on two computers keeps both", "[sync]")
{
    Shared s;
    s.church.db.exec(R"(UPDATE freeform_items SET document = '{"schema_version":1,"by":"church"}')");
    s.laptop.db.exec(R"(UPDATE freeform_items SET document = '{"schema_version":1,"by":"laptop"}')");
    s.sync(s.church);
    s.sync(s.laptop);
    s.sync(s.church);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.church.text("SELECT document FROM freeform_items WHERE name = 'Sermon slides'")
          == R"({"schema_version":1,"by":"laptop"})");
    CHECK(s.church.text("SELECT document FROM freeform_items "
                        "WHERE name = 'Sermon slides (from Church PC)'")
          == R"({"schema_version":1,"by":"church"})");
}

TEST_CASE("Anything else changed differently on two computers takes the later change", "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE bibles SET name = 'KJV 1611'");
    s.laptop.db.exec("UPDATE bibles SET name = 'KJV 1769'");
    s.sync(s.church);
    s.sync(s.laptop);
    s.sync(s.church);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.church.count("SELECT COUNT(*) FROM bibles") == 1);
    CHECK(s.church.text("SELECT name FROM bibles") == "KJV 1769");
}

namespace {

/// A service of four items, n 0 to 3, on both computers.
std::int64_t four_item_service(Shared& s)
{
    seventhslide::db::ServiceRepository services(s.church.db);
    const auto id = services.create_service("Vespers");
    for (int n = 0; n < 4; ++n) {
        (void)services.add_item(id, "divider", json{{"n", n}});
    }
    s.sync(s.church);
    s.sync(s.laptop);
    return id;
}

std::vector<int> order_of(Computer& c, const std::string& service = "Vespers")
{
    seventhslide::db::ServiceRepository services(c.db);
    const auto id = c.count("SELECT id FROM services WHERE name = '" + service + "'");
    std::vector<int> out;
    for (const auto& item : services.list_items(id)) {
        out.push_back(item.data.value("n", -1));
    }
    return out;
}

std::vector<std::int64_t> item_ids(Computer& c)
{
    seventhslide::db::ServiceRepository services(c.db);
    std::vector<std::int64_t> out;
    for (const auto& item :
         services.list_items(c.count("SELECT id FROM services WHERE name = 'Vespers'"))) {
        out.push_back(*item.item_id);
    }
    return out;
}

}  // namespace

TEST_CASE("Items added to one service on two computers are all there, in one order", "[sync]")
{
    Shared s;
    four_item_service(s);
    seventhslide::db::ServiceRepository church(s.church.db);
    seventhslide::db::ServiceRepository laptop(s.laptop.db);
    (void)church.add_item(s.church.count("SELECT id FROM services WHERE name = 'Vespers'"), "divider",
                    json{{"n", 10}});
    (void)laptop.add_item(s.laptop.count("SELECT id FROM services WHERE name = 'Vespers'"), "divider",
                    json{{"n", 20}}, 2);
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(order_of(s.church) == order_of(s.laptop));
    CHECK(order_of(s.church) == std::vector<int>{0, 1, 20, 2, 3, 10});
}

TEST_CASE("An item moved on one computer stays moved when another adds one", "[sync]")
{
    Shared s;
    four_item_service(s);
    auto ids = item_ids(s.church);
    seventhslide::db::ServiceRepository church(s.church.db);
    church.reorder_items(s.church.count("SELECT id FROM services WHERE name = 'Vespers'"),
                         {ids[3], ids[0], ids[1], ids[2]});
    seventhslide::db::ServiceRepository laptop(s.laptop.db);
    (void)laptop.add_item(s.laptop.count("SELECT id FROM services WHERE name = 'Vespers'"), "divider",
                    json{{"n", 20}}, 2);
    SECTION("the move is sent first") { s.settle(); }
    SECTION("the addition is sent first")
    {
        s.sync(s.laptop);
        s.sync(s.church);
        s.sync(s.laptop);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(order_of(s.church) == order_of(s.laptop));
    CHECK(order_of(s.church) == std::vector<int>{3, 0, 1, 20, 2});
}

TEST_CASE("Two computers moving different items keep both moves", "[sync]")
{
    Shared s;
    four_item_service(s);
    auto ids = item_ids(s.church);
    const auto church_service = s.church.count("SELECT id FROM services WHERE name = 'Vespers'");
    const auto laptop_service = s.laptop.count("SELECT id FROM services WHERE name = 'Vespers'");
    auto laptop_ids = item_ids(s.laptop);
    seventhslide::db::ServiceRepository(s.church.db)
        .reorder_items(church_service, {ids[3], ids[0], ids[1], ids[2]});  // 3 to the top
    seventhslide::db::ServiceRepository(s.laptop.db)
        .reorder_items(laptop_service,
                       {laptop_ids[1], laptop_ids[2], laptop_ids[0], laptop_ids[3]});  // 0 down
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(order_of(s.church) == order_of(s.laptop));
    CHECK(order_of(s.church) == std::vector<int>{3, 1, 2, 0});
}

TEST_CASE("Tags added and removed on two computers at once all count", "[sync]")
{
    Shared s;
    // The service is tagged Easter on both.
    SECTION("each adds one")
    {
        s.church.db.exec(R"(UPDATE services SET tags = '["Easter","Youth"]')");
        s.laptop.db.exec(R"(UPDATE services SET tags = '["Easter","Choir"]')");
        s.settle();
        CHECK(s.church.text("SELECT tags FROM services") == R"(["Choir","Easter","Youth"])");
    }
    SECTION("one takes one away while the other adds one")
    {
        s.church.db.exec(R"(UPDATE services SET tags = '[]')");
        s.laptop.db.exec(R"(UPDATE services SET tags = '["Easter","Choir"]')");
        s.settle();
        CHECK(s.church.text("SELECT tags FROM services") == R"(["Choir"])");
    }
    SECTION("both send before seeing the other's")
    {
        s.church.db.exec(R"(UPDATE services SET tags = '["Easter","Youth"]')");
        s.laptop.db.exec(R"(UPDATE services SET tags = '["Choir"]')");
        s.link.hidden = "church";
        s.sync(s.church);
        s.sync(s.laptop);
        s.link.hidden.clear();
        s.sync(s.church);
        s.sync(s.laptop);
        CHECK(s.church.text("SELECT tags FROM services") == R"(["Choir","Youth"])");
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("Topics added to a song on two computers combine, with no copy", "[sync]")
{
    Shared s;
    s.church.db.exec(R"(UPDATE songs SET topics = '["grace"]' WHERE id = 1)");
    s.laptop.db.exec(R"(UPDATE songs SET topics = '["hope"]' WHERE title = 'Amazing Grace')");
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.church.text("SELECT topics FROM songs WHERE title = 'Amazing Grace'")
          == R"(["grace","hope"])");
    CHECK(s.church.count("SELECT COUNT(*) FROM songs") == 2);
}

TEST_CASE("Tags changed on one computer arrive as they are", "[sync]")
{
    Shared s;
    s.church.db.exec(R"(UPDATE services SET tags = '["Youth","Easter"]')");
    s.settle();
    CHECK(s.laptop.text("SELECT tags FROM services") == R"(["Youth","Easter"])");
}

// Snapshots and joining.

namespace {

void remove_change_file(Computer& c, const std::string& machine, const std::string& name)
{
    std::filesystem::remove(c.root.path / "sync" / "changes" / machine / name);
}

/// ``n`` songs of 2,000 characters each, about 2 MB a thousand: a library of
/// several snapshot parts.
void add_songs(Computer& c, int n)
{
    c.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < " + std::to_string(n)
              + ") INSERT INTO songs (id, title, lyrics) SELECT 1000 + i, 'Hymn ' || i, "
                "'[V1]\n' || substr(replace(hex(randomblob(1000)), '0', ' '), 1, 2000) FROM n");
}

/// The SHA-256 of each of ``parts``, sorted.
std::vector<std::string> part_names(const std::vector<seventhslide::sync::SnapshotPartRef>& parts)
{
    std::vector<std::string> out;
    for (const auto& p : parts) {
        out.push_back(p.sha256);
    }
    std::ranges::sort(out);
    return out;
}

}  // namespace

TEST_CASE("A computer joining starts from the newest snapshot, and replays only what came after",
          "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE songs SET key = 'D' WHERE id = 1");
    s.settle();
    REQUIRE(s.snapshot(s.church));
    CHECK_FALSE(s.snapshot(s.church));  // it would hold nothing more
    CHECK(s.laptop.store.snapshots() == std::vector<SnapshotName>{{"church", 2}});
    s.church.db.exec("UPDATE songs SET title = 'It Is Well With My Soul' WHERE id = 2");
    s.sync(s.church);

    // The files the snapshot holds are not needed (old ones may go one day).
    for (auto* c : {&s.church, &s.laptop}) {
        remove_change_file(*c, "church", "0000000001.json");
        remove_change_file(*c, "church", "0000000002.json");
    }
    Computer office{"office"};
    s.add(office);  // the snapshot
    office.engine.join(seventhslide::db::library_uid(s.church.db));
    CHECK(office.count("SELECT COUNT(*) FROM verses") == 2);
    // Its media follows the join.
    CHECK(missing_media(office.engine).size() == 3);
    s.link.all();
    CHECK(missing_media(office.engine).empty());
    const auto first = s.sync(office);
    CHECK(first.files_applied == 1);
    CHECK(first.changes_sent == 0);  // what it has is shared, not its own to send
    CHECK(first.media_missing.empty());
    CHECK(office.file("images/ab12.png") == "lilies");
    seventhslide::test::check_same_records(office.db, s.church.db);
    s.sync(s.laptop);
    seventhslide::test::check_same_records(office.db, s.laptop.db);

    // And it syncs on from there.
    office.db.exec("UPDATE songs SET key = 'E' WHERE title = 'Amazing Grace'");
    CHECK(s.sync(office).changes_sent == 1);
    s.settle();
    CHECK(s.church.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "E");
}

namespace {

/// Each of ``machine``'s ``kind`` files ``from`` has and ``to`` lacks, put in
/// by no gate.
void copy_unchecked(Computer& from, Computer& to, Numbered kind, const std::string& machine)
{
    const auto have = to.store.sequences(kind, machine);
    for (const auto n : from.store.sequences(kind, machine)) {
        if (std::ranges::find(have, n) == have.end()) {
            to.store.write(kind, machine, n, from.store.read(kind, machine, n));
        }
    }
}

}  // namespace

TEST_CASE("Files from a computer the member list turns away now hold up no one: an editor's "
          "next file or snapshot carries them",
          "[sync]")
{
    Shared s;
    // "fedora" joined by an invite the laptop withdrew, neither having heard
    // of the other. The church took its file in before the withdrawal came.
    Computer fedora{"fedora", "Fedora"};
    const auto code = seventhslide::sync::read_invite(
        s.church.members(s.library).invite(Role::Editor, k_expires, s.admin()));
    s.link.all();
    for (const auto kind : {Numbered::Members, Numbered::Changes}) {
        for (const auto& machine : s.church.store.machines(kind)) {
            copy_unchecked(s.church, fedora, kind, machine);
        }
    }
    fedora.members(s.library).join(code);
    s.laptop.members(s.library).withdraw_invite(code.invite.id, s.admin());
    copy_unchecked(fedora, s.church, Numbered::Members, machine_of("fedora"));
    fedora.engine.join(s.library);
    REQUIRE(fedora.engine.sync().files_applied == 1);
    fedora.db.exec("UPDATE songs SET key = 'F' WHERE title = 'Amazing Grace'");
    REQUIRE(fedora.engine.sync().changes_sent == 1);
    copy_unchecked(fedora, s.church, Numbered::Changes, machine_of("fedora"));
    REQUIRE(s.church.engine.sync().files_applied == 1);
    s.link.all();
    REQUIRE(s.laptop.store.sequences(Numbered::Changes, machine_of("fedora")).empty());

    SECTION("its next file, made on top of them: the others let them in")
    {
        s.church.db.exec("UPDATE songs SET title = 'It Is Well With My Soul' WHERE id = 2");
        REQUIRE(s.sync(s.church).changes_sent == 1);
        CHECK(s.laptop.store.sequences(Numbered::Changes, machine_of("fedora")) == std::vector<std::int64_t>{1});
        const auto result = s.sync(s.laptop);
        CHECK(result.files_applied == 2);
        CHECK(result.files_waiting == 0);
        CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'It Is Well With My Soul'") == 1);
    }
    SECTION("its snapshot, written once: the others take them by it")
    {
        CHECK_FALSE(s.sync(s.laptop).caught_up);
        CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") != "F");
        s.church.engine.set_refused_by_others({{machine_of("fedora"), 1}});
        CHECK(s.sync(s.church).snapshot_written);
        CHECK_FALSE(s.sync(s.church).snapshot_written);
        CHECK_FALSE(s.church.engine.snapshot_refused());
        s.sync(s.laptop);
    }
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "F");
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);

    // From there on the two sync as before, and the fedora's next file is
    // still refused.
    s.laptop.db.exec("UPDATE songs SET key = 'G' WHERE title = 'Amazing Grace'");
    s.settle();
    CHECK(s.church.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "G");
    fedora.db.exec("UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'");
    REQUIRE(fedora.engine.sync().changes_sent == 1);
    s.link.computers.push_back(&fedora);
    s.link.all();
    for (auto* computer : {&s.church, &s.laptop}) {
        const auto taken = computer->store.sequences(Numbered::Changes, machine_of("fedora"));
        CHECK(std::ranges::find(taken, 2) == taken.end());
    }
}

TEST_CASE("A snapshot holds what was shared, not what is unsent here", "[sync]")
{
    Shared s;
    s.laptop.db.exec("UPDATE songs SET key = 'C' WHERE title = 'Amazing Grace'");
    // The church's file, as it left the song.
    REQUIRE(s.snapshot(s.laptop));
    REQUIRE(s.church.store.snapshots() == std::vector<SnapshotName>{{machine_of("laptop"), 1}});
    const auto key_in = [&](const SnapshotName& name) {
        const auto snapshot = s.church.snapshot(name);
        const auto song = std::ranges::find_if(snapshot.records, [](const auto& r) {
            return r.table == "songs" && r.document && r.document->value("title", "") == "Amazing Grace";
        });
        REQUIRE(song != snapshot.records.end());
        return song->document->value("key", "");
    };
    CHECK(key_in({machine_of("laptop"), 1}) == "G");
    // Sent, it is in the next.
    s.sync(s.laptop);
    CHECK(s.snapshot(s.laptop));
    CHECK(key_in({machine_of("laptop"), 2}) == "C");
}

TEST_CASE("A snapshot is written once enough change files have come since the newest", "[sync]")
{
    Shared s;
    s.church.engine.set_snapshot_after(3);
    std::vector<bool> written;
    for (int i = 2; i <= 6; ++i) {
        s.church.db.exec("UPDATE songs SET key = '" + std::to_string(i) + "' WHERE id = 1");
        written.push_back(s.sync(s.church).snapshot_written);
    }
    // Files 2 to 6: due at the third file since none, and the third since that.
    CHECK(written == std::vector<bool>{false, true, false, false, true});
    CHECK(s.laptop.store.snapshots()
          == std::vector<SnapshotName>{{"church", 3}, {"church", 6}});
    CHECK_FALSE(s.sync(s.laptop).snapshot_written);  // 200 by default
}

TEST_CASE("A snapshot is due at once when there is none and change files were let go of", "[sync]")
{
    Shared s;
    CHECK_FALSE(s.sync(s.laptop).snapshot_written);  // none, and nothing let go of
    // As once snapshots of an earlier format are no more: old files went, and
    // no snapshot here holds them.
    s.laptop.store.drop_changes_through("church", 1);
    SECTION("an editor writes one")
    {
        CHECK(s.sync(s.laptop).snapshot_written);
        CHECK_FALSE(s.sync(s.laptop).snapshot_written);  // one is there now
        CHECK(s.church.store.snapshots() == std::vector<SnapshotName>{{machine_of("laptop"), 1}});
    }
    SECTION("once what is here is sent")
    {
        s.laptop.db.exec("UPDATE songs SET key = 'C' WHERE title = 'Amazing Grace'");
        const auto result = s.sync(s.laptop);
        CHECK(result.changes_sent == 1);
        CHECK(result.snapshot_written);
        CHECK(s.church.store.snapshots() == std::vector<SnapshotName>{{machine_of("laptop"), 2}});
    }
    SECTION("nor by a viewer, nor when snapshots are never due")
    {
        s.laptop.engine.set_writes_snapshots(false);
        CHECK_FALSE(s.sync(s.laptop).snapshot_written);
        s.laptop.engine.set_writes_snapshots(true);
        s.laptop.engine.set_snapshot_after(0);
        CHECK_FALSE(s.sync(s.laptop).snapshot_written);
    }
}

TEST_CASE("A change file let go of here is there already to whoever writes it again", "[sync]")
{
    seventhslide::test::TempDir dir;
    FolderStore store(dir.path / "sync");
    store.write(Numbered::Changes, "church", 1, "first");
    store.drop_changes_through("church", 1);
    CHECK_THROWS_AS(store.write(Numbered::Changes, "church", 1, "first"), seventhslide::sync::AlreadyThere);
    // A later one is taken.
    store.write(Numbered::Changes, "church", 2, "second");
    CHECK(store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{2});
}

TEST_CASE("A second snapshot writes only the parts that changed, and touches the rest", "[sync]")
{
    Shared s;
    // Parts of some 32 KiB: about 60 of them, whatever the songs' random uids.
    s.church.engine.set_part_bytes(32 * 1024);
    add_songs(s.church, 1000);
    s.settle();
    REQUIRE(s.snapshot(s.church));
    const auto first = seventhslide::test::read_index(s.church.store, s.church.store.snapshots().back());
    REQUIRE(first.parts.size() >= 20);
    // Last wanted long ago.
    const auto long_ago = std::filesystem::file_time_type::clock::now() - std::chrono::days(30);
    for (const auto& part : s.church.store.parts()) {
        std::filesystem::last_write_time(s.church.root.path / "sync" / "snapshot_parts" / (part.sha256 + ".json"),
                                         long_ago);
    }

    s.church.db.exec("UPDATE songs SET key = 'E' WHERE id = 1500");
    s.settle();
    REQUIRE(s.snapshot(s.church));
    const auto second = seventhslide::test::read_index(s.church.store, s.church.store.snapshots().back());
    std::vector<std::string> made;
    for (const auto& part : second.parts) {
        if (std::ranges::find(first.parts, part) == first.parts.end()) {
            made.push_back(part.sha256);
        }
    }
    CHECK(!made.empty());
    CHECK(made.size() <= 2);  // the song's part, or it and the next
    // Each part it names was written or touched just now; one only the first
    // named was not.
    for (const auto& part : s.church.store.parts()) {
        const bool named = std::ranges::find(second.parts, part.sha256, &seventhslide::sync::SnapshotPartRef::sha256)
                           != second.parts.end();
        CHECK((part.touched > long_ago + std::chrono::days(1)) == named);
    }
    CHECK(s.laptop.store.parts().size() == s.church.store.parts().size());
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);
}

TEST_CASE("Two computers with the same records write the same parts, byte for byte", "[sync]")
{
    Shared s;
    s.church.engine.set_part_bytes(16 * 1024);
    s.laptop.engine.set_part_bytes(16 * 1024);
    add_songs(s.church, 300);
    // A Bible from the laptop, a part of its own.
    s.laptop.db.exec("INSERT INTO bibles (id, name) VALUES (2, 'Long Bible')");
    s.laptop.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 3000) "
                     "INSERT INTO verses (bible_id, book, chapter, verse_num, text) SELECT 2, 'Book ' || (i / 1000), "
                     "(i / 30) % 150 + 1, i % 30 + 1, 'In the beginning ' || i FROM n");
    s.laptop.db.exec("UPDATE songs SET key = 'G' WHERE id = 1005");
    s.settle();
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);

    // Each writes its own, neither having the other's.
    REQUIRE(s.church.engine.snapshot());
    REQUIRE(s.laptop.engine.snapshot());
    const auto index_of = [](Computer& c) {
        const auto names = c.store.snapshots();
        const auto own = std::ranges::find(names, c.machine, &SnapshotName::machine);
        REQUIRE(own != names.end());
        return seventhslide::test::read_index(c.store, *own);
    };
    const auto church = index_of(s.church);
    const auto laptop = index_of(s.laptop);
    CHECK(church.parts.size() > 10);
    CHECK(church.parts == laptop.parts);
    CHECK(church.records == laptop.records);
    CHECK(church.held == laptop.held);
    CHECK(church.media == laptop.media);
    for (const auto& part : church.parts) {
        CHECK(s.church.store.read_part(part.sha256) == s.laptop.store.read_part(part.sha256));
    }
    const auto snapshot = s.laptop.snapshot({machine_of("laptop"), laptop.file_count()});
    const auto bible = std::ranges::find_if(snapshot.records, [](const seventhslide::sync::SnapshotRecord& r) {
        return r.table == "bibles" && r.document && r.document->at("name") == "Long Bible";
    });
    REQUIRE(bible != snapshot.records.end());
    CHECK(bible->document->at("verses").at("rows").size() == 3000);
}

TEST_CASE("A change still waiting goes in a snapshot, and gets through after joining from it",
          "[sync]")
{
    Shared s;
    send_from_office(s, 1, {new_page()});
    REQUIRE(s.sync(s.laptop).held.size() == 1);
    REQUIRE(s.snapshot(s.laptop));

    Computer pew{"pew"};
    s.add(pew);
    pew.engine.join(seventhslide::db::library_uid(s.church.db));
    const auto early = s.sync(pew);
    CHECK(early.files_applied == 0);
    CHECK(early.held == std::vector<std::string>{"web_pages " + k_new_page});

    send_from_office(s, 2, {new_folder()});
    CHECK(s.sync(pew).held.empty());
    CHECK(pew.count("SELECT COUNT(*) FROM web_pages WHERE name = 'Prayer wall'") == 1);
    s.sync(s.laptop);
    seventhslide::test::check_same_records(pew.db, s.laptop.db);
}

TEST_CASE("A computer joining again gets back what it sent that no snapshot holds", "[sync]")
{
    Shared s;
    s.laptop.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    s.settle();
    std::int64_t replayed = 0;
    SECTION("from a snapshot")
    {
        REQUIRE(s.snapshot(s.church));
        replayed = 1;  // its second file
    }
    SECTION("with no snapshot")
    {
        replayed = 3;  // the church's file and both of its own
    }
    // The laptop sends a change, and loses its library before anyone sees it.
    s.laptop.db.exec("UPDATE songs SET title = 'It Is Well With My Soul' "
                     "WHERE title = 'It Is Well'");
    s.sync(s.laptop);

    Computer again{"laptop", "Laptop"};
    s.add(again);
    again.engine.join(seventhslide::db::library_uid(s.church.db));
    const auto back = s.sync(again);
    CHECK(back.files_applied == replayed);
    CHECK(back.changes_sent == 0);
    CHECK(again.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "A");
    CHECK(again.count("SELECT COUNT(*) FROM songs WHERE title = 'It Is Well With My Soul'") == 1);

    // Its next file comes after the ones it sent before.
    again.db.exec("UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'");
    CHECK(s.sync(again).changes_sent == 1);
    CHECK(again.store.sequences(Numbered::Changes, machine_of("laptop")) == std::vector<std::int64_t>{1, 2, 3});
    s.sync(s.church);
    seventhslide::test::check_same_records(again.db, s.church.db);
    CHECK(s.church.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "B");
}

TEST_CASE("A computer joining again sends nothing until it has back what it sent", "[sync]")
{
    Shared s;
    send_from_office(s, 1, {new_song()});
    s.sync(s.laptop);
    s.laptop.db.exec("UPDATE songs SET key = 'F' WHERE title = 'Be Thou My Vision'");
    REQUIRE(s.sync(s.laptop).changes_sent == 1);  // made on top of the office's file

    // It joins again without the office's file, which its own was made on
    // top of.
    s.link.hidden = machine_of("office");
    Computer again{"laptop", "Laptop"};
    s.add(again);
    again.engine.join(seventhslide::db::library_uid(s.church.db));
    s.sync(again);  // its own file waits for the office's
    again.db.exec("UPDATE songs SET key = 'Bb' WHERE title = 'Amazing Grace'");
    CHECK(s.sync(again).changes_sent == 0);
    CHECK(again.store.sequences(Numbered::Changes, machine_of("laptop")) == std::vector<std::int64_t>{1});

    s.link.hidden.clear();
    s.link.all();
    const auto caught_up = s.sync(again);
    CHECK(caught_up.files_applied == 2);
    CHECK(caught_up.changes_sent == 1);
    CHECK(again.store.sequences(Numbered::Changes, machine_of("laptop")) == std::vector<std::int64_t>{1, 2});
    CHECK(again.text("SELECT key FROM songs WHERE title = 'Be Thou My Vision'") == "F");
    s.sync(s.church);
    CHECK(s.church.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "Bb");
}

TEST_CASE("A copy made before joining again is not made twice", "[sync]")
{
    Shared s;
    s.church.db.exec("UPDATE songs SET lyrics = '[V1]\nchurch words' WHERE id = 1");
    s.laptop.db.exec("UPDATE songs SET lyrics = '[V1]\nlaptop words' "
                     "WHERE title = 'Amazing Grace'");
    s.link.hidden = "church";
    s.sync(s.church);
    s.sync(s.laptop);
    s.link.hidden.clear();
    s.sync(s.church);  // its sent change lost: it makes the copy, and sends it
    s.sync(s.laptop);
    REQUIRE(s.laptop.count("SELECT COUNT(*) FROM songs") == 3);

    // Replaying, the church comes to the same disagreement, and the same copy.
    Computer again{"church", "Church PC"};
    s.add(again);
    again.engine.join(seventhslide::db::library_uid(s.church.db));
    CHECK(s.sync(again).changes_sent == 0);
    CHECK(again.count("SELECT COUNT(*) FROM songs") == 3);
    seventhslide::test::check_same_records(again.db, s.laptop.db);
}

TEST_CASE("A snapshot from another library is passed over, and one from a newer SeventhSlide refused", "[sync]")
{
    Shared s;
    seventhslide::test::Snapshot snapshot;
    snapshot.library = seventhslide::db::library_uid(s.church.db);
    snapshot.machine = machine_of("office");
    SECTION("another library")
    {
        snapshot.library = "00000000000000000000000000000000";
        snapshot.files = {{machine_of("office"), 9}};
        Computer pew{"pew"};
        seventhslide::test::write_snapshot(pew.store, {machine_of("office"), 9}, snapshot, identity("office").key);
        const auto before = seventhslide::db::library_uid(pew.db);
        // With the change files it says it holds not here, there is nothing
        // to join from yet.
        CHECK_THROWS_WITH(pew.engine.join(seventhslide::db::library_uid(s.church.db)),
                          Catch::Matchers::ContainsSubstring("another library"));
        CHECK(seventhslide::db::library_uid(pew.db) == before);
        CHECK(pew.store.snapshots() == std::vector<SnapshotName>{{machine_of("office"), 9}});
    }
    SECTION("a newer SeventhSlide")
    {
        snapshot.schema = seventhslide::db::k_schema_version + 1;
        Computer pew{"pew"};
        seventhslide::test::write_snapshot(pew.store, {machine_of("office"), 9}, snapshot, identity("office").key);
        CHECK_THROWS_WITH(pew.engine.join(snapshot.library),
                          Catch::Matchers::ContainsSubstring("newer version of SeventhSlide"));
    }
}

TEST_CASE("A snapshot without what every one says is set aside, not a crash", "[sync]")
{
    Shared s;
    REQUIRE(s.snapshot(s.church));
    Computer office{"office", "Office"};
    s.add(office);
    const auto name = office.store.snapshots().front();
    const auto index_file = office.root.path / "sync" / "snapshot_index" / name.machine
                            / (std::string(10 - std::to_string(name.files).size(), '0') + std::to_string(name.files)
                               + ".json");
    REQUIRE(std::filesystem::exists(index_file));
    auto j = seventhslide::sync::unseal(office.store.read_snapshot(name), "A test").body;
    const auto part = j.at("parts").at(0).at("sha256").get<std::string>();
    const auto part_file = office.root.path / "sync" / "snapshot_parts" / (part + ".json");
    const auto rewrite = [&] {
        std::ofstream(index_file, std::ios::binary | std::ios::trunc) << sealed(identity(name.machine), j);
    };
    bool part_set_aside = false;
    SECTION("no schema")
    {
        j.erase("schema");
        CHECK_THROWS_AS(seventhslide::sync::snapshot_index_from_json(j), std::runtime_error);
        rewrite();
    }
    SECTION("no computer")
    {
        j.erase("computer");
        rewrite();
    }
    SECTION("no time")
    {
        j.erase("time");
        rewrite();
    }
    SECTION("counts that are not what its parts hold")
    {
        j["records"] = j.at("records").get<std::int64_t>() + 1;
        rewrite();
    }
    SECTION("a part not what it names")
    {
        std::ofstream(part_file, std::ios::binary | std::ios::app) << " ";
        part_set_aside = true;
    }
    SECTION("a part gone")
    {
        std::filesystem::remove(part_file);
    }
    // One joining takes the files instead.
    REQUIRE_NOTHROW(office.engine.join(s.library));
    CHECK(office.store.snapshots().empty());
    CHECK(std::filesystem::exists(office.root.path / "sync" / "damaged" / ("part-" + part)) == part_set_aside);
    s.sync(office);
    seventhslide::test::check_same_records(office.db, s.church.db);
}

TEST_CASE("A snapshot holding a record this library cannot take says so", "[sync]")
{
    Shared s;
    REQUIRE(s.snapshot(s.church));
    const auto name = s.church.store.snapshots().back();
    auto snapshot = s.church.snapshot(name);
    const auto song = std::ranges::find_if(snapshot.records, [](const auto& r) { return r.table == "songs"; });
    REQUIRE(song != snapshot.records.end());
    REQUIRE(song->document);
    (*song->document)["no_such_field"] = 1;
    Computer pew{"pew"};
    seventhslide::test::write_snapshot(pew.store, name, snapshot, identity(name.machine).key);
    using Catch::Matchers::ContainsSubstring;
    CHECK_THROWS_WITH(pew.engine.join(snapshot.library),
                      ContainsSubstring("could not be applied: a record in it is not one this library can take")
                          && ContainsSubstring("songs has no field no_such_field")
                          && !ContainsSubstring("needs a record"));
}

TEST_CASE("A viewer's changes go nowhere, and a removed computer's stop", "[sync]")
{
    Shared s;
    Computer pew{"pew", "Pew tablet"};
    s.link.computers.push_back(&pew);
    s.invite(pew, Role::Viewer);
    pew.engine.join(s.library);
    REQUIRE(s.sync(pew).files_applied == 1);
    seventhslide::test::check_same_records(pew.db, s.church.db);
    // It got everything but the locked admin key.
    CHECK(pew.store.admin_keys().empty());
    CHECK(s.laptop.store.admin_keys().size() == 1);

    // A change it makes anyway (the app opens its library read-only) reaches
    // nobody.
    pew.db.exec("UPDATE songs SET key = 'Z' WHERE title = 'Amazing Grace'");
    CHECK(s.sync(pew).changes_sent == 1);
    CHECK(s.church.store.sequences(Numbered::Changes, machine_of("pew")).empty());
    REQUIRE_FALSE(s.link.refused.empty());
    CHECK_THAT(s.link.refused.front(), Catch::Matchers::ContainsSubstring("may not change"));
    s.sync(s.church);
    CHECK(s.church.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "G");

    SECTION("a removed laptop's later files")
    {
        s.laptop.db.exec("UPDATE songs SET key = 'E' WHERE title = 'Amazing Grace'");
        REQUIRE(s.sync(s.laptop).changes_sent == 1);
        const auto before = s.church.store.sequences(Numbered::Changes, machine_of("laptop"));
        s.church.members(s.library).remove(machine_of("laptop"), s.admin());
        s.link.all();
        s.link.refused.clear();
        CHECK(s.laptop.members(s.library).members().find(machine_of("laptop"))->removed);

        s.laptop.db.exec("UPDATE songs SET key = 'F' WHERE title = 'Amazing Grace'");
        REQUIRE(s.sync(s.laptop).changes_sent == 1);
        CHECK(s.church.store.sequences(Numbered::Changes, machine_of("laptop")) == before);
        CHECK(pew.store.sequences(Numbered::Changes, machine_of("laptop")) == before);
        CHECK_FALSE(s.link.refused.empty());
        s.sync(s.church);
        CHECK(s.church.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "E");
    }
    SECTION("a forged file")
    {
        // A computer on the network that is no member, offering a file under
        // the laptop's name and one under its own.
        Computer forger{"forger"};
        s.link.computers.push_back(&forger);
        auto j = seventhslide::sync::change_file_to_json(s.church.change_file("church", 1));
        j["machine"] = machine_of("laptop");
        j["sequence"] = 7;
        forger.store.write(Numbered::Changes, machine_of("laptop"), 7, sealed(forger.me, j));
        j["machine"] = machine_of("forger");
        j["sequence"] = 1;
        forger.store.write(Numbered::Changes, machine_of("forger"), 1, sealed(forger.me, j));
        s.link.refused.clear();
        s.link.all();
        CHECK(s.church.store.sequences(Numbered::Changes, machine_of("laptop")).empty());
        CHECK(s.church.store.sequences(Numbered::Changes, machine_of("forger")).empty());
        // (The pew's file is refused again on every pass, among these.)
        const auto refused_for = [&](const std::string& why) {
            return std::ranges::any_of(s.link.refused, [&](const std::string& message) {
                return message.find(why) != std::string::npos;
            });
        };
        CHECK(refused_for("not that computer's"));
        CHECK(refused_for("does not know as a member"));
    }
}

TEST_CASE("A computer demoted while another built on its files: every computer takes them",
          "[sync]")
{
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    REQUIRE(s.sync(office).files_applied == 1);

    // The laptop's change reaches the office, not the church, and the
    // office builds on it.
    s.link.hidden = machine_of("laptop");
    s.laptop.db.exec("UPDATE songs SET key = 'E' WHERE title = 'Amazing Grace'");
    REQUIRE(s.laptop.engine.sync().changes_sent == 1);
    office.store.write(Numbered::Changes, machine_of("laptop"), 1,
                       s.laptop.store.read(Numbered::Changes, machine_of("laptop"), 1));
    REQUIRE(office.engine.sync().files_applied == 1);
    office.db.exec("UPDATE services SET name = 'Vespers'");
    REQUIRE(office.engine.sync().changes_sent == 1);
    CHECK(office.change_file(machine_of("office"), 1).seen.at(machine_of("laptop")) == 1);

    // Meanwhile the church, which has none of the laptop's files, makes it
    // a viewer: no file of its counts by the list.
    s.church.members(s.library).set_role(machine_of("laptop"), Role::Viewer, s.admin());
    REQUIRE(s.members().find(machine_of("laptop"))->files_kept == 0);
    s.link.hidden.clear();
    s.link.all();

    // The office built on the laptop's file, so it counts everywhere: the
    // church takes it, and nothing waits.
    CHECK(s.church.store.sequences(Numbered::Changes, machine_of("laptop")) == std::vector<std::int64_t>{1});
    const auto result = s.sync(s.church);
    CHECK(result.files_waiting == 0);
    CHECK(s.church.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "E");
    CHECK(s.church.text("SELECT name FROM services") == "Vespers");
    seventhslide::test::check_same_records(s.church.db, office.db);

    // A file of the laptop's that nobody built on stays out.
    s.laptop.db.exec("UPDATE songs SET key = 'F' WHERE title = 'Amazing Grace'");
    REQUIRE(s.sync(s.laptop).changes_sent == 1);
    CHECK(s.church.store.sequences(Numbered::Changes, machine_of("laptop")) == std::vector<std::int64_t>{1});
}

TEST_CASE("A change file with values of the wrong kind is refused, not a crash", "[sync]")
{
    Shared s;
    auto j = seventhslide::sync::change_file_to_json(s.church.change_file("church", 1));
    j["machine"] = machine_of("office");
    SECTION("a name that is not text")
    {
        j["computer"] = 5;
    }
    SECTION("a name longer than a computer may go by")
    {
        j["computer"] = std::string(seventhslide::sync::k_longest_computer_name + 1, 'a');
    }
    SECTION("a name with a line break")
    {
        j["computer"] = "Church\nPC";
    }
    SECTION("a name that turns the text around")
    {
        j["computer"] = "Church \xE2\x80\xAE" "CP";  // U+202E
    }
    SECTION("a counter that would overflow")
    {
        j["counter"] = std::numeric_limits<std::int64_t>::max();
    }
    SECTION("a seen naming no computer")
    {
        j["seen"] = {{"../..", 1}};
    }
    SECTION("deleted that is not true or false")
    {
        j["changes"][0]["deleted"] = "yes";
    }
    SECTION("no schema")
    {
        j.erase("schema");
    }
    SECTION("no computer")
    {
        j.erase("computer");
    }
    SECTION("no time")
    {
        j.erase("time");
    }
    CHECK_THROWS_AS(seventhslide::sync::change_file_from_json(j), std::runtime_error);
    s.laptop.store.write(Numbered::Changes, machine_of("office"), 1, sealed(identity("office"), j));
    // Never applied: set aside as damaged, to be fetched whole (the gate keeps
    // such a file out of a store; one here was damaged on the disk).
    seventhslide::sync::SyncResult result;
    REQUIRE_NOTHROW(result = s.laptop.engine.sync());
    CHECK(result.files_applied == 0);
    CHECK(s.laptop.store.sequences(Numbered::Changes, machine_of("office")).empty());
}

TEST_CASE("A change file names its computer as a computer may go by, or not at all", "[sync][hardening]")
{
    using seventhslide::sync::k_longest_computer_name;
    Shared s;
    auto j = seventhslide::sync::change_file_to_json(s.church.change_file("church", 1));
    const auto read_as = [&](const std::string& name) {
        j["computer"] = name;
        return seventhslide::sync::change_file_from_json(j).computer;
    };
    // Counted in characters, not bytes.
    std::string longest;
    for (std::size_t i = 0; i < k_longest_computer_name; ++i) {
        longest += "\xC3\xA9";  // é
    }
    CHECK(read_as(longest) == longest);
    CHECK(read_as("").empty());
    CHECK_THROWS_AS(read_as(longest + "\xC3\xA9"), std::runtime_error);

    // A computer called by a longer name writes it as it may go by.
    Computer office{"office", std::string(k_longest_computer_name + 6, 'o')};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    office.db.exec("UPDATE services SET name = 'Vespers'");
    REQUIRE(s.sync(office).changes_sent == 1);
    CHECK(s.church.change_file(machine_of("office"), 1).computer == std::string(k_longest_computer_name, 'o'));
}

TEST_CASE("The password changes on one computer, and the others follow", "[sync]")
{
    Shared s;
    CHECK(s.laptop.members(s.library).unlock_admin(k_passphrase) == s.admin());
    const auto changed = s.laptop.members(s.library)
                             .replace_admin("roses of sharon", s.admin(),
                                            seventhslide::crypto::k_box_params_quick);
    s.link.all();
    CHECK(s.church.store.admin_keys().size() == 2);
    CHECK(*s.members().admin == changed.admin.public_key());
    CHECK(s.church.members(s.library).unlock_admin("roses of sharon") == changed.admin);
    CHECK_FALSE(s.church.members(s.library).unlock_admin(k_passphrase).has_value());

    // An invite made with the old password admits nobody now.
    Computer stage{"stage"};
    s.link.computers.push_back(&stage);
    stage.members(s.library).join(seventhslide::sync::read_invite(
        s.church.members(s.library).invite(Role::Editor, k_expires, s.admin())));
    s.link.all();
    CHECK(s.members().find(machine_of("stage")) == nullptr);
    // One made with the new one does.
    Computer office{"office"};
    s.link.computers.push_back(&office);
    office.members(s.library).join(seventhslide::sync::read_invite(
        s.church.members(s.library).invite(Role::Editor, k_expires, changed.admin)));
    s.link.all();
    REQUIRE(s.members().find(machine_of("office")) != nullptr);
    office.engine.join(s.library);
    CHECK(s.sync(office).files_applied == 1);
}

// Media files.

TEST_CASE("A font arrives with its record, and goes with it", "[sync]")
{
    Shared s;
    s.church.db.exec("INSERT INTO font_files (filename, display_name, family, style, bold, added_at) "
                     "VALUES ('abcd.ttf', 'Lato Bold', 'Lato', 'Bold', 1, 1000)");
    s.church.put_file("fonts/abcd.ttf", "a font");
    s.sync(s.church);
    CHECK(s.church.change_file("church", 2).media
          == std::vector<MediaDigest>{{"fonts/abcd.ttf", 6, root_of("a font")}});
    // The link brought the file before the change naming it.
    CHECK(s.laptop.file("fonts/abcd.ttf") == "a font");
    CHECK(s.sync(s.laptop).files_applied == 1);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM font_files WHERE family = 'Lato' AND bold = 1 "
                         "AND added_at = 1000")
          == 1);

    s.church.db.exec("DELETE FROM font_files WHERE filename = 'abcd.ttf'");
    std::filesystem::remove(s.church.media / "fonts/abcd.ttf");
    s.settle();
    CHECK_FALSE(s.laptop.has_file("fonts/abcd.ttf"));
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A media file added later arrives with its record, and goes with it", "[sync]")
{
    Shared s;
    s.church.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('gh78.png', 'Cross')");
    s.church.put_file("images/gh78.png", "cross");
    s.sync(s.church);
    CHECK(s.church.change_file("church", 2).media
          == std::vector<MediaDigest>{{"images/gh78.png", 5, root_of("cross")}});
    // The link brought the file before the change naming it.
    CHECK(s.laptop.file("images/gh78.png") == "cross");
    CHECK(s.sync(s.laptop).files_applied == 1);

    // Deleted on the church PC, as the library deletes one: the row, then the
    // file.
    s.church.db.exec("DELETE FROM image_files WHERE filename = 'gh78.png'");
    std::filesystem::remove(s.church.media / "images/gh78.png");
    s.settle();
    CHECK_FALSE(s.laptop.has_file("images/gh78.png"));
    CHECK(s.laptop.has_file("images/ab12.png"));
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A theme's background arrives with its output, and the one it replaced goes",
          "[sync]")
{
    Shared s;
    const auto set_background = [&](const std::string& name) {
        s.church.db.exec("UPDATE outputs SET data = json_set(data, '$.bg', "
                         "'/static/theme_backgrounds/" + name + "') WHERE data LIKE '%\"main\"%'");
    };
    s.church.put_file("theme_backgrounds/main.bg.11111111.png", "dawn");
    set_background("main.bg.11111111.png");
    s.settle();
    CHECK(s.church.change_file("church", 2).media
          == std::vector<MediaDigest>{{"theme_backgrounds/main.bg.11111111.png", 4,
                                       root_of("dawn")}});
    CHECK(s.laptop.file("theme_backgrounds/main.bg.11111111.png") == "dawn");

    s.church.put_file("theme_backgrounds/main.bg.22222222.png", "dusk");
    set_background("main.bg.22222222.png");
    std::filesystem::remove(s.church.media / "theme_backgrounds/main.bg.11111111.png");
    s.settle();
    CHECK(s.laptop.file("theme_backgrounds/main.bg.22222222.png") == "dusk");
    CHECK_FALSE(s.laptop.has_file("theme_backgrounds/main.bg.11111111.png"));
    CHECK(missing_media(s.laptop.engine).empty());
}

TEST_CASE("A file lost before it was ever sent is missing, and arrives once someone has it",
          "[sync]")
{
    Shared s;
    // Registered on the church PC with its file already lost: nothing can
    // declare it.
    s.church.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('ij90.png', 'Lost')");
    CHECK(s.sync(s.church).media_missing
          == std::vector<MediaDigest>{{"images/ij90.png", 0, ""}});
    CHECK(s.church.change_file("church", 2).media.empty());
    const auto first = s.sync(s.laptop);
    CHECK(first.files_applied == 1);  // the record still arrives
    CHECK(paths_of(first.media_missing) == std::vector<std::string>{"images/ij90.png"});

    // The church PC gets the file back (from a backup); the link brings it.
    s.church.put_file("images/ij90.png", "found");
    s.link.all();
    CHECK(s.laptop.file("images/ij90.png") == "found");
    CHECK(s.sync(s.laptop).media_missing.empty());
}

TEST_CASE("A picture deleted while another computer puts it in a service comes back", "[sync]")
{
    Shared s;
    s.church.db.exec("DELETE FROM image_folder_items WHERE filename = 'ab12.png'");
    s.church.db.exec("DELETE FROM image_files WHERE filename = 'ab12.png'");
    std::filesystem::remove(s.church.media / "images/ab12.png");
    s.laptop.db.exec(R"(INSERT INTO service_items (service_id, order_num, item_type, data)
                        VALUES (1, 40960, 'image', '{"filename":"ab12.png","title":"Lilies"}'))");
    SECTION("the delete is sent first") { s.settle(); }
    SECTION("the service item is sent first")
    {
        s.sync(s.laptop);
        s.sync(s.church);
        s.sync(s.laptop);
        s.sync(s.church);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.church.count("SELECT COUNT(*) FROM image_files WHERE filename = 'ab12.png'") == 1);
    CHECK(s.church.file("images/ab12.png") == "lilies");
    CHECK(s.laptop.file("images/ab12.png") == "lilies");
}

TEST_CASE("A song titled as a picture's file does not keep the picture from a delete", "[sync]")
{
    Shared s;
    // A title is text, not a use of the file it reads as.
    s.church.db.exec("UPDATE songs SET title = 'ab12.png' WHERE id = 1");
    s.settle();
    // Changed on the church and not sent, while the laptop deletes the picture.
    s.church.db.exec("UPDATE songs SET key = 'D' WHERE id = 1");
    s.laptop.db.exec("DELETE FROM image_folder_items WHERE filename = 'ab12.png'");
    s.laptop.db.exec("DELETE FROM image_files WHERE filename = 'ab12.png'");
    s.sync(s.laptop);
    s.sync(s.church);
    CHECK(s.church.count("SELECT COUNT(*) FROM image_files WHERE filename = 'ab12.png'") == 0);
    CHECK_FALSE(s.church.has_file("images/ab12.png"));
    CHECK(s.church.text("SELECT key FROM songs WHERE id = 1") == "D");
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A snapshot declares every file declared to the computer that wrote it", "[sync]")
{
    Shared s;
    // A deleted record's file stays declared: an edit elsewhere may bring the
    // record back, and a computer joining from the snapshot must know the file.
    s.church.db.exec("DELETE FROM audio_folder_items WHERE filename = 'ef56.mp3'");
    s.church.db.exec("DELETE FROM audio_files WHERE filename = 'ef56.mp3'");
    s.settle();
    REQUIRE(s.snapshot(s.laptop));
    const auto snapshot = s.laptop.snapshot({machine_of("laptop"), 2});
    // Each with the version of the church's first file, which declared it.
    const auto first = s.church.change_file("church", 1).version();
    CHECK(std::ranges::all_of(snapshot.media, [&](const MediaDigest& m) { return m.version == first; }));
    CHECK(unversioned(snapshot.media)
          == std::vector<MediaDigest>{{"audio/ef56.mp3", 7, root_of("prelude")},
                                      {"images/ab12.png", 6, root_of("lilies")},
                                      {"videos/cd34.mp4", 7, root_of("welcome")}});
}

TEST_CASE("The first declaration of a file stands, under the earliest version", "[sync]")
{
    Shared s;
    seventhslide::db::SyncBookkeeping book(s.laptop.db);
    const auto first = s.church.change_file("church", 1).version();
    // Later: its bytes do not stand, nor its version.
    book.set_media_digest({"images/ab12.png", 1, root_of("not lilies"), {{first.counter + 5, machine_of("office")}}});
    CHECK(book.media_digest("images/ab12.png") == MediaDigest{"images/ab12.png", 6, root_of("lilies"), first});
    // Earlier (it reached this computer late): its version is the file's.
    const seventhslide::db::SyncVersion earlier{first.counter - 1, machine_of("office")};
    book.set_media_digest({"images/ab12.png", 1, root_of("not lilies"), earlier});
    CHECK(book.media_digest("images/ab12.png") == MediaDigest{"images/ab12.png", 6, root_of("lilies"), earlier});
}

TEST_CASE("A change file declaring a file it cannot is refused", "[sync]")
{
    Shared s;
    auto j = seventhslide::sync::change_file_to_json(s.church.change_file("church", 1));
    j["machine"] = machine_of("office");
    SECTION("a path that leaves the folder")
    {
        j["media"] = json::array({{{"path", "images/../../seventhslide.db"},
                                   {"size", 1},
                                   {"root", root_of("x")}}});
    }
    SECTION("a fingerprint that is not one")
    {
        j["media"] = json::array({{{"path", "images/zz99.png"}, {"size", 1}, {"root", ""}}});
    }
    s.laptop.store.write(Numbered::Changes, machine_of("office"), 1, sealed(identity("office"), j));
    seventhslide::sync::SyncResult result;
    REQUIRE_NOTHROW(result = s.laptop.engine.sync());
    CHECK(result.files_applied == 0);
    CHECK(s.laptop.store.sequences(Numbered::Changes, machine_of("office")).empty());  // set aside
}

namespace {

/// The paths of ``use``'s files over the limit.
std::vector<std::string> over_paths(const seventhslide::sync::MediaUse& use)
{
    std::vector<std::string> out;
    for (const auto& o : use.over) {
        out.push_back(o.path);
    }
    return out;
}

/// ``limit`` set on the list by the admin, and taken by both computers'
/// engines (as LibrarySync takes it from the list at each sync).
void limit_to(Shared& s, std::int64_t limit)
{
    s.church.members(s.library).set_size_limit(limit, s.admin());
    s.link.all();
    REQUIRE(s.members().size_limit == limit);
    s.church.engine.set_size_limit(limit);
    s.laptop.engine.set_size_limit(limit);
}

}  // namespace

TEST_CASE("A file imported over the size limit stays here, with what names it, until there is room",
          "[sync][limit]")
{
    Shared s;
    limit_to(s, 25);  // the library's three files take 20 bytes
    CHECK(s.church.engine.media_use().used == 20);
    CHECK(s.church.engine.media_use().over.empty());

    // 10 bytes more would be 30.
    s.church.put_file("images/gh78.png", "lilies two");
    s.church.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('gh78.png', 'Lilies 2')");
    s.church.db.exec("INSERT INTO image_folder_items (folder_id, filename, sort_order) VALUES (2, 'gh78.png', 9)");
    s.church.db.exec("UPDATE songs SET key = 'A' WHERE id = 1");  // and something that fits
    const auto sent = s.sync(s.church);
    CHECK(sent.changes_sent == 1);
    const auto use = sent.media;
    REQUIRE(use.over.size() == 1);
    CHECK(use.over.front().path == "images/gh78.png");
    CHECK(use.over.front().title == "Lilies 2");
    CHECK(use.over.front().here);
    CHECK(use.used == 20);
    s.sync(s.laptop);
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "A");
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_files WHERE filename = 'gh78.png'") == 0);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_folder_items WHERE filename = 'gh78.png'") == 0);
    CHECK_FALSE(s.laptop.has_file("images/gh78.png"));
    // Still marked here: it goes once there is room.
    CHECK_FALSE(seventhslide::db::marked_records(s.church.db).empty());

    limit_to(s, 40);
    CHECK(s.sync(s.church).changes_sent == 2);
    s.sync(s.laptop);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_folder_items WHERE filename = 'gh78.png'") == 1);
    CHECK(s.laptop.file("images/gh78.png") == "lilies two");
    CHECK(s.laptop.engine.media_use().used == 30);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("Every computer takes the same files under the size limit, in the order they were declared",
          "[sync][limit]")
{
    Shared s;
    limit_to(s, 26);  // 20 used: one more 4-byte file fits, not two
    // Each imports one while apart: each fits as each computer sees it.
    s.church.put_file("images/aa11.png", "aaaa");
    s.church.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('aa11.png', 'A')");
    s.laptop.put_file("images/bb22.png", "bbbb");
    s.laptop.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('bb22.png', 'B')");
    s.link.hidden = "church";  // the church's file reaches no one yet
    CHECK(s.sync(s.church).changes_sent == 1);
    CHECK(s.sync(s.laptop).changes_sent == 1);
    s.link.hidden.clear();
    s.settle();

    // Together they go over: both records are kept, and the file declared
    // later is the one over, on both computers alike.
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    const auto church = s.church.engine.media_use();
    const auto laptop = s.laptop.engine.media_use();
    REQUIRE(church.over.size() == 1);
    CHECK(over_paths(church) == over_paths(laptop));
    CHECK(church.used == 24);
    CHECK(laptop.used == 24);
    // Not fetched by the one without it.
    for (auto* c : {&s.church, &s.laptop}) {
        CHECK(std::ranges::none_of(missing_media(c->engine),
                                   [&](const MediaDigest& m) { return m.path == church.over.front().path; }));
    }

    // A snapshot keeps the order: each file with the version that declared it.
    REQUIRE(s.snapshot(s.church));
    const auto snapshot = s.church.snapshot(s.church.store.snapshots().front());
    CHECK(std::ranges::all_of(snapshot.media, [](const MediaDigest& m) { return m.version.has_value(); }));
}

TEST_CASE("A computer away while old files went catches up from the newest snapshot, keeping what "
          "it had not sent",
          "[sync][catchup]")
{
    Shared s;
    limit_to(s, 25);
    const auto amazing = s.laptop.text("SELECT id FROM songs WHERE title = 'Amazing Grace'");

    // The laptop goes away: nothing passes either way.
    s.link.computers = {&s.church};
    s.laptop.db.exec("UPDATE songs SET key = 'E' WHERE title = 'It Is Well'");
    s.laptop.db.exec("UPDATE services SET name = 'Vespers'");
    // A file the size limit keeps here, and its folder entry.
    s.laptop.put_file("images/gh78.png", "lilies two");
    s.laptop.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('gh78.png', 'Lilies 2')");
    s.laptop.db.exec("INSERT INTO image_folder_items (folder_id, filename, sort_order) VALUES (2, 'gh78.png', 9)");

    // Meanwhile at church: changes, and a delete of a song the laptop edits.
    s.church.db.exec("UPDATE songs SET title = 'Amazing Grace (My Chains)' WHERE title = 'Amazing Grace'");
    s.sync(s.church);
    s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('How Great Thou Art', '[V1]\nline')");
    s.church.db.exec("UPDATE services SET name = 'Divine Service'");
    s.sync(s.church);
    s.church.db.exec("DELETE FROM songs WHERE title = 'It Is Well'");
    s.sync(s.church);
    // In one part, and in a part for each record, nearly.
    const auto part_bytes = GENERATE(seventhslide::sync::k_snapshot_part_bytes, std::int64_t{64});
    CAPTURE(part_bytes);
    s.church.engine.set_part_bytes(part_bytes);
    REQUIRE(s.snapshot(s.church));
    // The files the snapshot holds go, as old files do once every member
    // has them: the laptop, not heard from for long, holds nothing up.
    const auto old = seventhslide::sync::old_files(
        s.church.store, s.members(), "church", seventhslide::db::SyncBookkeeping(s.church.db).applied(),
        seventhslide::db::SyncBookkeeping(s.church.db).counter(),
        {{machine_of("laptop"), {{{"church", 1}}, "2026-01-01T00:00:00Z"}}}, "2026-06-01T00:00:00Z");
    REQUIRE(old.changes_through.contains("church"));
    seventhslide::sync::let_go(s.church.store, old);
    REQUIRE(s.church.store.sequences(Numbered::Changes, "church").empty());
    // And one after the snapshot, which the laptop takes as a file.
    s.church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'How Great Thou Art'");
    s.sync(s.church);

    // The laptop is back. Having let go of nothing, it is not apart: what it
    // has not sent is merged.
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();
    CHECK_FALSE(apart_in(s.laptop.store, machine_of("laptop"),
                         seventhslide::db::SyncBookkeeping(s.laptop.db).applied()));
    const auto back = s.sync(s.laptop);
    CHECK(back.caught_up);
    s.settle();
    s.settle();

    // What came while it was away, under the ids it had.
    CHECK(s.laptop.text("SELECT id FROM songs WHERE title = 'Amazing Grace (My Chains)'") == amazing);
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'How Great Thou Art'") == "D");
    // What it had not sent: its edit brought the deleted song back, on both.
    CHECK(s.church.text("SELECT key FROM songs WHERE title = 'It Is Well'") == "E");
    // A name changed on both: one wins, the same on both.
    CHECK(s.church.text("SELECT name FROM services") == s.laptop.text("SELECT name FROM services"));
    // What the size limit keeps here is still here, and still waits.
    CHECK(s.church.count("SELECT COUNT(*) FROM image_files WHERE filename = 'gh78.png'") == 0);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_folder_items WHERE filename = 'gh78.png'") == 1);
    CHECK(s.laptop.has_file("images/gh78.png"));
    CHECK(s.laptop.file("images/ab12.png") == "lilies");  // nothing it still owns was let go
    limit_to(s, 40);
    s.settle();
    CHECK(s.church.count("SELECT COUNT(*) FROM image_folder_items WHERE filename = 'gh78.png'") == 1);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

namespace {

/// The laptop goes away for more than 90 days (``k_stale_days``) while
/// ``meanwhile`` changes the church's library; the church writes a snapshot
/// in parts of about ``part_bytes`` and lets go of the files it holds; the
/// laptop is back, and what it missed is only in the snapshot.
void away_while(Shared& s, const std::function<void()>& meanwhile, std::int64_t part_bytes)
{
    s.link.computers = {&s.church};
    meanwhile();
    s.sync(s.church);
    s.church.engine.set_part_bytes(part_bytes);
    REQUIRE(s.snapshot(s.church));
    const auto old = seventhslide::sync::old_files(
        s.church.store, s.members(), "church", seventhslide::db::SyncBookkeeping(s.church.db).applied(),
        seventhslide::db::SyncBookkeeping(s.church.db).counter(),
        {{machine_of("laptop"), {{{"church", 1}}, "2026-01-01T00:00:00Z"}}}, "2026-04-15T00:00:00Z");
    REQUIRE(old.changes_through.contains("church"));
    seventhslide::sync::let_go(s.church.store, old);
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();
}

/// Where among the parts of ``c``'s newest snapshot ``table``'s record
/// ``key`` is.
std::size_t part_holding(Computer& c, const std::string& table, const std::string& key)
{
    const auto names = c.store.snapshots();
    const auto index = seventhslide::test::read_index(c.store, names.back());
    for (std::size_t i = 0; i < index.parts.size(); ++i) {
        const auto part = seventhslide::sync::read_snapshot_part(c.store.read_part(index.parts[i].sha256),
                                                                 index.parts[i].sha256);
        if (std::ranges::any_of(part.records, [&](const auto& r) { return r.table == table && r.key == key; })) {
            return i;
        }
    }
    FAIL("no part holds " << table << " " << key);
    return 0;
}

/// Every record in ``db``, and all it keeps about syncing: what a write
/// that is rolled back leaves as it was.
std::string everything(Computer& c)
{
    std::string out;
    for (const auto table : seventhslide::db::record_tables_in_order()) {
        auto keys = seventhslide::db::record_keys(c.db, table);
        std::ranges::sort(keys);
        for (const auto& key : keys) {
            out += std::string(table) + " " + key + " " + seventhslide::db::read_record(c.db, table, key)->dump()
                   + "\n";
        }
    }
    for (const char* table : {"sync_shared", "sync_applied", "sync_state", "sync_outbox", "sync_held", "sync_media"}) {
        QSqlQuery q(c.db.handle());
        REQUIRE(q.exec(QStringLiteral("SELECT * FROM %1 ORDER BY 1, 2").arg(QString::fromLatin1(table))));
        while (q.next()) {
            out += table;
            for (int i = 0; i < q.record().count(); ++i) {
                out += " " + q.value(i).toString().toStdString();
            }
            out += "\n";
        }
    }
    return out;
}

const std::string k_parent_folder = "ffffffffffffffffffffffffffffff01";
const std::string k_child_folder = "00000000000000000000000000000003";
const std::string k_grandchild_folder = "00000000000000000000000000000002";

/// A folder, a folder in it and one in that, whose keys put each before the
/// folder it is in, with a picture in the last; and a service item that
/// plays after one whose key comes after it.
void add_folders_backwards(Computer& c)
{
    c.db.exec("INSERT INTO image_folders (id, name, uid) VALUES (10, 'Seasons', '" + k_parent_folder + "')");
    c.db.exec("INSERT INTO image_folders (id, name, parent_id, uid) VALUES (11, 'Spring', 10, '" + k_child_folder
              + "')");
    c.db.exec("INSERT INTO image_folders (id, name, parent_id, uid) VALUES (12, 'April', 11, '"
              + k_grandchild_folder + "')");
    c.db.exec("INSERT INTO image_folder_items (folder_id, filename, sort_order) VALUES (12, 'ab12.png', 1)");
    c.db.exec("INSERT INTO service_items (id, service_id, order_num, item_type, uid) VALUES (20, 1, 5, 'song', "
              "'fffffffffffffffffffffffffffffff4')");
    c.db.exec(R"(INSERT INTO service_items (service_id, order_num, item_type, data, uid) VALUES
              (1, 6, 'image', '{"actions":[{"play":20}]}', '00000000000000000000000000000005'))");
}

/// The name of ``c``'s image folder ``uid``'s parent; empty for none.
std::string parent_of(Computer& c, const std::string& uid)
{
    return c.text("SELECT coalesce((SELECT p.name FROM image_folders f JOIN image_folders p ON p.id = f.parent_id "
                  "WHERE f.uid = '" + uid + "'), '')");
}

}  // namespace

TEST_CASE("A computer joining from a snapshot in parts takes a folder before the folder it is in",
          "[sync][parts]")
{
    Shared s;
    add_folders_backwards(s.church);
    s.settle();
    s.church.engine.set_part_bytes(64);  // a part for each record, nearly
    REQUIRE(s.snapshot(s.church));
    // Each folder comes in a part before the one it is in.
    CHECK(part_holding(s.church, "image_folders", k_grandchild_folder)
          < part_holding(s.church, "image_folders", k_child_folder));
    CHECK(part_holding(s.church, "image_folders", k_child_folder)
          < part_holding(s.church, "image_folders", k_parent_folder));

    Computer office{"office"};
    s.add(office);
    office.engine.join(s.library);
    CHECK(parent_of(office, k_grandchild_folder) == "Spring");
    CHECK(parent_of(office, k_child_folder) == "Seasons");
    CHECK(office.count("SELECT COUNT(*) FROM image_folder_items i JOIN image_folders f ON f.id = i.folder_id "
                       "WHERE f.name = 'April'")
          == 1);
    CHECK(office.text("SELECT json_extract(data, '$.actions[0].play') FROM service_items WHERE order_num = 6")
          == office.text("SELECT id FROM service_items WHERE order_num = 5"));
    seventhslide::test::check_same_records(office.db, s.church.db);
    // Nothing is left to send: every record took its shared copy.
    CHECK(s.sync(office).changes_sent == 0);
}

TEST_CASE("A computer behind the newest snapshot while files are on their way says so, and writes no snapshot "
          "until it has caught up",
          "[sync][catchup]")
{
    Shared s;
    // The laptop goes away, and writes files of its own meanwhile.
    s.link.computers = {&s.church};
    s.laptop.db.exec("UPDATE services SET name = 'Vespers'");
    s.sync(s.laptop);
    s.laptop.db.exec("UPDATE songs SET key = 'E' WHERE title = 'It Is Well'");
    s.sync(s.laptop);
    s.laptop.db.exec("UPDATE services SET name = 'Compline'");
    s.sync(s.laptop);
    // At church: a snapshot, and the files it holds let go of.
    s.church.db.exec("UPDATE songs SET title = 'Amazing Grace (My Chains)' WHERE title = 'Amazing Grace'");
    s.sync(s.church);
    s.church.db.exec("UPDATE services SET name = 'Divine Service'");
    s.sync(s.church);
    REQUIRE(s.snapshot(s.church));
    const auto old = seventhslide::sync::old_files(
        s.church.store, s.members(), "church", seventhslide::db::SyncBookkeeping(s.church.db).applied(),
        seventhslide::db::SyncBookkeeping(s.church.db).counter(),
        {{machine_of("laptop"), {{{"church", 1}}, "2026-01-01T00:00:00Z"}}}, "2026-06-01T00:00:00Z");
    seventhslide::sync::let_go(s.church.store, old);
    REQUIRE(s.church.store.sequences(Numbered::Changes, "church").empty());

    // Back, with files still on their way: a snapshot is due by the count of
    // files here, more than the newest holds, but what is here holds less
    // than the others have.
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();
    s.laptop.engine.set_snapshot_after(1);
    const auto before = s.laptop.store.snapshots();
    const auto busy = s.laptop.engine.sync(false, s.heard_by(s.laptop));
    CHECK(busy.behind);
    CHECK_FALSE(busy.caught_up);
    CHECK_FALSE(busy.snapshot_written);
    CHECK(s.laptop.store.snapshots() == before);

    const auto quiet = s.sync(s.laptop);
    CHECK(quiet.caught_up);
    CHECK_FALSE(quiet.behind);
}

TEST_CASE("A computer catching up from a snapshot in parts takes a new folder before the new folder it is in",
          "[sync][parts][catchup]")
{
    Shared s;
    const auto easter = s.church.text("SELECT uid FROM image_folders WHERE name = 'Easter'");
    away_while(
        s,
        [&] {
            add_folders_backwards(s.church);
            // And a folder the laptop has moves into the new ones.
            s.church.db.exec("UPDATE image_folders SET parent_id = 12 WHERE name = 'Easter'");
        },
        64);
    REQUIRE(part_holding(s.church, "image_folders", k_child_folder)
            < part_holding(s.church, "image_folders", k_parent_folder));
    CHECK(s.sync(s.laptop).caught_up);
    CHECK(parent_of(s.laptop, k_grandchild_folder) == "Spring");
    CHECK(parent_of(s.laptop, k_child_folder) == "Seasons");
    CHECK(parent_of(s.laptop, easter) == "April");
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_folder_items WHERE filename = 'ab12.png'") == 2);
    CHECK(s.laptop.text("SELECT json_extract(data, '$.actions[0].play') FROM service_items WHERE order_num = 6")
          == s.laptop.text("SELECT id FROM service_items WHERE order_num = 5"));
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);
    CHECK(s.sync(s.laptop).changes_sent == 0);
}

TEST_CASE("An edit in the window while catching up is worked out is kept, and the lock is not held meanwhile",
          "[sync][parts][catchup]")
{
    Shared s(true);
    away_while(s, [&] { s.church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'"); }, 64);
    // The window waits for no lock: planning holds none.
    auto window = Database::open_file(s.laptop.db.path());
    window.exec("PRAGMA busy_timeout = 0");
    const auto parts = seventhslide::test::read_index(s.laptop.store, s.laptop.store.snapshots().back()).parts.size();
    // Whether the window could take the lock now, as an edit would.
    const auto lock_free = [&] {
        try {
            window.exec("BEGIN IMMEDIATE");
            window.exec("ROLLBACK");
            return true;
        } catch (const std::exception&) {
            return false;
        }
    };
    // Each plan reads every part once. Halfway through each of the first
    // ``edits`` the window edits; halfway through each, and the one after,
    // it takes the lock, but in the fourth, which holds it.
    constexpr std::size_t k_plans_unlocked = 3;
    std::size_t edits = 0;
    std::string title = "Amazing Grace";
    SECTION("an edit during the first plan")
    {
        edits = 1;
    }
    SECTION("an edit during each of the first three")
    {
        edits = k_plans_unlocked;
    }
    std::size_t reads = 0;
    bool locked = false;
    const int reading = s.laptop.faults->add({.ops = {StoreOp::ReadPart}, .before = [&](StoreOp, const std::string&) {
                                                  const auto plan = reads / parts;
                                                  if (reads++ % parts != parts / 2 || plan > edits) {
                                                      return;
                                                  }
                                                  if (plan < k_plans_unlocked) {
                                                      locked = locked || !lock_free();
                                                  }
                                                  if (plan < edits) {
                                                      const auto next =
                                                          "Amazing Grace (" + std::to_string(plan + 1) + ")";
                                                      window.exec("UPDATE songs SET title = '" + next
                                                                  + "' WHERE title = '" + title + "'");
                                                      title = next;
                                                  }
                                              }});
    CHECK(s.sync(s.laptop).caught_up);
    s.laptop.faults->remove(reading);
    // Worked out again, from a new read each time, once it found an edit;
    // after three, once more under the lock.
    CHECK(reads >= (edits + 1) * parts);
    CHECK_FALSE(locked);
    s.settle();
    for (auto* c : {&s.church, &s.laptop}) {
        CHECK(c->text("SELECT key FROM songs WHERE title = '" + title + "'") == "A");
    }
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);
}

TEST_CASE("A part changed, or not read, after catching up is worked out stops it, with nothing applied",
          "[sync][parts][catchup]")
{
    Shared s;
    away_while(s, [&] { s.church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'"); }, 64);
    const auto before = everything(s.laptop);
    const bool unread = GENERATE(false, true);
    CAPTURE(unread);
    // The second read of each part: one a virus scanner holds, or one with a
    // byte changed since it was read to plan, its length kept, so only its
    // hash tells.
    const int second_read = s.laptop.faults->add({.ops = {StoreOp::ReadPart},
                                                  .skip = 1,
                                                  .times = 1,
                                                  .each_path = true,
                                                  .fault = unread ? Fault::Unreadable : Fault::MisRead});
    const auto stopped = s.laptop.engine.sync(true, s.heard_by(s.laptop));
    CHECK(s.laptop.faults->fired(second_read) > 0);
    CHECK_FALSE(stopped.caught_up);
    CHECK(stopped.not_applied.empty());
    CHECK(everything(s.laptop) == before);
    // Read whole again, it catches up.
    s.laptop.faults->remove(second_read);
    CHECK(s.sync(s.laptop).caught_up);
    s.settle();
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);
}

TEST_CASE("A computer catching up from a snapshot in parts keeps the changes it holds and the files it declares",
          "[sync][parts][catchup]")
{
    Shared s;
    away_while(
        s,
        [&] {
            // Held at church: its folder is not there.
            send_from_office(s, 1, {new_page()});
            s.church.put_file("images/gh90.png", "palms");
            s.church.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('gh90.png', 'Palms')");
        },
        64);
    REQUIRE(s.church.count("SELECT COUNT(*) FROM sync_held") == 1);
    // Each in a part with no record in it.
    const auto index = seventhslide::test::read_index(s.church.store, s.church.store.snapshots().back());
    bool held = false;
    bool declared = false;
    for (const auto& ref : index.parts) {
        const auto part = seventhslide::sync::read_snapshot_part(s.church.store.read_part(ref.sha256), ref.sha256);
        const bool palms = std::ranges::any_of(part.media, [](const auto& m) { return m.path == "images/gh90.png"; });
        if (!part.held.empty() || palms) {
            CHECK(part.records.empty());
        }
        held = held || !part.held.empty();
        declared = declared || palms;
    }
    REQUIRE(held);
    REQUIRE(declared);

    const auto back = s.sync(s.laptop);
    CHECK(back.caught_up);
    CHECK(back.held == std::vector<std::string>{"web_pages " + k_new_page});
    CHECK(s.laptop.count("SELECT COUNT(*) FROM sync_held WHERE record_key = '" + k_new_page + "'") == 1);
    for (const char* sql : {"SELECT group_concat(path || size || sha256, ' ') FROM (SELECT * FROM sync_media ORDER BY path)",
                            "SELECT group_concat(change, ' ') FROM sync_held"}) {
        CHECK(s.laptop.text(sql) == s.church.text(sql));
    }
    CHECK(s.laptop.file("images/gh90.png") == "palms");
    // The held change gets through once its folder comes.
    send_from_office(s, 2, {new_folder()});
    s.settle();
    for (auto* c : {&s.church, &s.laptop}) {
        CHECK(c->count("SELECT COUNT(*) FROM web_pages WHERE name = 'Prayer wall'") == 1);
        CHECK(c->count("SELECT COUNT(*) FROM sync_held") == 0);
    }
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);
}

TEST_CASE("A record deleted here and changed there is kept, changed, after catching up", "[sync][parts][catchup]")
{
    Shared s(true);
    const auto delete_here = [&](Database& db) { db.exec("DELETE FROM songs WHERE title = 'It Is Well'"); };
    std::optional<Database> window;
    bool deleted = false;
    SECTION("deleted while away, and sent before catching up")
    {
        away_while(
            s,
            [&] {
                delete_here(s.laptop.db);
                s.church.db.exec("UPDATE songs SET key = 'C' WHERE title = 'It Is Well'");
            },
            64);
    }
    SECTION("deleted in the window while catching up is worked out, so not sent")
    {
        away_while(s, [&] { s.church.db.exec("UPDATE songs SET key = 'C' WHERE title = 'It Is Well'"); }, 64);
        window = Database::open_file(s.laptop.db.path());
        (void)s.laptop.faults->add({.ops = {StoreOp::ReadPart}, .before = [&](StoreOp, const std::string&) {
                                        if (!std::exchange(deleted, true)) {
                                            delete_here(*window);
                                        }
                                    }});
    }
    CHECK(s.sync(s.laptop).caught_up);
    s.laptop.faults->clear();
    s.settle();
    for (auto* c : {&s.church, &s.laptop}) {
        CHECK(c->text("SELECT key FROM songs WHERE title = 'It Is Well'") == "C");
    }
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);
}

TEST_CASE("A record deleted there that something unsent here uses comes back after catching up",
          "[sync][parts][catchup]")
{
    Shared s;
    s.church.db.exec("INSERT INTO image_folders (name, parent_id) VALUES ('Lent', 1)");
    s.settle();
    limit_to(s, 25);
    away_while(
        s,
        [&] {
            // A file the size limit keeps here, in the folder.
            s.laptop.put_file("images/gh78.png", "lilies two");
            s.laptop.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('gh78.png', 'Lilies 2')");
            s.laptop.db.exec("INSERT INTO image_folder_items (folder_id, filename, sort_order) "
                             "SELECT id, 'gh78.png', 1 FROM image_folders WHERE name = 'Lent'");
            s.church.db.exec("DELETE FROM image_folders WHERE name = 'Lent'");
        },
        64);
    CHECK(s.sync(s.laptop).caught_up);
    s.settle();
    for (auto* c : {&s.church, &s.laptop}) {
        CHECK(c->count("SELECT COUNT(*) FROM image_folders WHERE name = 'Lent'") == 1);
    }
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_folder_items WHERE filename = 'gh78.png'") == 1);
    limit_to(s, 40);
    s.settle();
    CHECK(s.church.count("SELECT COUNT(*) FROM image_folder_items i JOIN image_folders f ON f.id = i.folder_id "
                         "WHERE f.name = 'Lent' AND i.filename = 'gh78.png'")
          == 1);
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);
}

TEST_CASE("A join that fails partway leaves the library empty", "[sync][parts]")
{
    Shared s;
    s.church.engine.set_part_bytes(64);
    REQUIRE(s.snapshot(s.church));
    // The change files it holds are gone: there is nothing else to join from.
    const auto files = s.church.store.sequences(Numbered::Changes, "church");
    for (auto* c : {&s.church, &s.laptop}) {
        c->store.drop_changes_through("church", files.back());
    }
    Computer office{"office"};
    s.add(office);
    REQUIRE(office.store.sequences(Numbered::Changes, "church").empty());
    const auto library = seventhslide::db::library_uid(office.db);
    const auto name = office.store.snapshots().back();
    const auto parts = seventhslide::test::read_index(office.store, name).parts.size();
    REQUIRE(parts >= 10);
    // Each part is read once, and written: this is partway through writing.
    const auto partway = static_cast<int>(parts / 2);
    bool set_aside = true;
    using Catch::Matchers::ContainsSubstring;
    SECTION("a part that cannot be read")
    {
        const int failing = office.faults->add(
            {.ops = {StoreOp::ReadPart}, .skip = partway, .times = 1, .fault = Fault::Unreadable});
        CHECK_THROWS_WITH(office.engine.join(s.library), ContainsSubstring("damaged, and set aside"));
        CHECK(office.faults->fired(failing) == 1);
    }
    SECTION("a part damaged")
    {
        // A byte changed, its length kept: only its hash tells.
        const int failing = office.faults->add(
            {.ops = {StoreOp::ReadPart}, .skip = partway, .times = 1, .fault = Fault::MisRead});
        CHECK_THROWS_WITH(office.engine.join(s.library), ContainsSubstring("damaged, and set aside"));
        CHECK(office.faults->fired(failing) == 1);
    }
    SECTION("a record in a later part this library cannot take")
    {
        auto snapshot = s.church.snapshot(name);
        const auto last = std::ranges::find_if(snapshot.records | std::views::reverse,
                                               [](const auto& r) { return r.document.has_value(); });
        REQUIRE(last != (snapshot.records | std::views::reverse).end());
        (*last->document)["no_such_field"] = 1;
        office.store.remove_snapshot(name);
        seventhslide::test::write_snapshot(office.store, name, snapshot, identity(name.machine).key, 64);
        CHECK_THROWS_WITH(office.engine.join(s.library), Catch::Matchers::ContainsSubstring("no_such_field"));
        set_aside = false;
    }
    office.faults->clear();
    CHECK(seventhslide::db::library_uid(office.db) == library);
    for (const auto table : seventhslide::db::record_tables_in_order()) {
        if (table != "library_meta") {
            CHECK(seventhslide::db::record_keys(office.db, table).empty());
        }
    }
    CHECK(office.count("SELECT COUNT(*) FROM sync_shared") == 0);
    CHECK(office.count("SELECT COUNT(*) FROM sync_media") == 0);
    CHECK(office.count("SELECT COUNT(*) FROM sync_applied") == 0);
    if (set_aside) {
        // Set aside, to be fetched again; then it joins.
        CHECK(office.store.snapshots().empty());
        s.link.all();
        office.engine.join(s.library);
        s.sync(office);
        seventhslide::test::check_same_records(office.db, s.church.db);
    }
}

TEST_CASE("A join that finds a part of the newest snapshot damaged takes the next-newest at once, reading each "
          "part once",
          "[sync][parts]")
{
    Shared s;
    s.church.engine.set_part_bytes(64);
    REQUIRE(s.snapshot(s.church));
    // The pew has only the older snapshot.
    Computer pew{"pew"};
    s.add(pew);
    s.link.computers.pop_back();
    s.church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    s.church.db.exec("UPDATE songs SET key = 'E' WHERE title = 'It Is Well'");
    s.sync(s.church);
    REQUIRE(s.snapshot(s.church));
    Computer office{"office"};
    s.add(office);
    auto names = office.store.snapshots();
    std::ranges::sort(names, {}, &SnapshotName::files);
    REQUIRE(names.size() == 2);
    const auto older = seventhslide::test::read_index(office.store, names[0]);
    const auto newer = seventhslide::test::read_index(office.store, names[1]);
    // The last of the newer's own parts is damaged, after the others are
    // written.
    std::vector<std::size_t> own;
    for (std::size_t i = 0; i < newer.parts.size(); ++i) {
        if (std::ranges::none_of(older.parts, [&](const auto& p) { return p.sha256 == newer.parts[i].sha256; })) {
            own.push_back(i);
        }
    }
    REQUIRE(own.size() >= 2);
    const auto damaged = newer.parts[own.back()].sha256;
    const auto read_before = office.faults->calls(StoreOp::ReadPart);
    // A byte of it changed as it is read, its length kept: only its hash
    // tells.
    const int misread = office.faults->add(
        {.ops = {StoreOp::ReadPart}, .under = "snapshot_parts/" + damaged, .fault = Fault::MisRead});
    office.engine.join(s.library);
    office.faults->remove(misread);
    // The newer's parts up to the damaged one, then the older's, each once.
    CHECK(static_cast<std::size_t>(office.faults->calls(StoreOp::ReadPart) - read_before)
          == own.back() + 1 + older.parts.size());
    CHECK(office.store.snapshots() == std::vector<SnapshotName>{names[0]});
    // As one joining from the older alone: what the newer wrote is undone.
    // Each notes its own files, of which it has none yet, and that it sends
    // as itself.
    pew.engine.join(s.library);
    auto as_pew = everything(office);
    for (const auto& [office_line, pew_line] : {std::pair{"sync_applied " + office.machine + " 0 \n",
                                                           "sync_applied " + pew.machine + " 0 \n"},
                                                 std::pair{"sync_state sender " + office.machine + "\n",
                                                           "sync_state sender " + pew.machine + "\n"}}) {
        REQUIRE(as_pew.find(office_line) != std::string::npos);
        as_pew.replace(as_pew.find(office_line), office_line.size(), pew_line);
    }
    CHECK(as_pew == everything(pew));
    // The files after it bring the rest.
    s.sync(office);
    seventhslide::test::check_same_records(office.db, s.church.db);
}

TEST_CASE("A computer back after more than 90 days, with little changed, reads again and writes only what differs",
          "[sync][parts][catchup]")
{
    Shared s;
    add_songs(s.church, 300);
    s.settle();
    std::vector<std::string> changed;
    for (const auto* title : {"Hymn 5", "Hymn 250", "Hymn 99"}) {
        changed.push_back(s.church.text(std::string("SELECT uid FROM songs WHERE title = '") + title + "'"));
    }
    away_while(
        s,
        [&] {
            s.church.db.exec("UPDATE songs SET key = 'A' WHERE title IN ('Hymn 5', 'Hymn 250')");
            s.church.db.exec("DELETE FROM songs WHERE title = 'Hymn 99'");
        },
        16 * 1024);
    const auto parts = seventhslide::test::read_index(s.laptop.store, s.laptop.store.snapshots().back()).parts.size();
    REQUIRE(parts >= 20);
    std::set<std::size_t> holding;
    for (const auto& uid : changed) {
        holding.insert(part_holding(s.church, "songs", uid));
    }

    // What is written to the library and to the shared copies.
    s.laptop.db.exec("CREATE TEMP TABLE written (what TEXT)");
    for (const char* table : {"songs", "sync_shared"}) {
        for (const char* how : {"INSERT", "UPDATE", "DELETE"}) {
            s.laptop.db.exec(std::string("CREATE TEMP TRIGGER written_") + table + "_" + how + " AFTER " + how
                             + " ON main." + table + " BEGIN INSERT INTO written VALUES ('" + table + "'); END");
        }
    }
    std::map<std::string, int> reads;
    const int reading = s.laptop.faults->add(
        {.ops = {StoreOp::ReadPart}, .before = [&](StoreOp, const std::string& path) { ++reads[part_in(path)]; }});
    CHECK(s.sync(s.laptop).caught_up);
    s.laptop.faults->remove(reading);
    // Every part read to work it out; only those holding what changed read
    // again, to write it.
    CHECK(reads.size() == parts);
    CHECK(std::ranges::count_if(reads, [](const auto& r) { return r.second == 2; })
          == static_cast<std::ptrdiff_t>(holding.size()));
    CHECK(s.laptop.count("SELECT COUNT(*) FROM written WHERE what = 'songs'") == 3);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM written WHERE what = 'sync_shared'") == 3);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE key = 'A'") == 2);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Hymn 99'") == 0);
    s.settle();
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);
}


namespace {

/// What ``c`` has applied, as it would say it over a connection.
std::map<std::string, std::int64_t> applied_by(Computer& c)
{
    return seventhslide::db::SyncBookkeeping(c.db).applied();
}

/// The highest version counter ``c`` holds.
std::int64_t counter_of(Computer& c)
{
    return seventhslide::db::SyncBookkeeping(c.db).counter();
}

constexpr const char* k_now = "2026-06-01T00:00:00Z";

}  // namespace

TEST_CASE("Old files go once a snapshot holds them and every member has applied them",
          "[sync][housekeeping]")
{
    Shared s;
    for (const auto* key : {"A", "B", "C"}) {
        s.church.db.exec(std::string("UPDATE songs SET key = '") + key + "' WHERE id = 1");
        s.sync(s.church);
    }
    s.settle();
    REQUIRE(s.church.store.sequences(Numbered::Changes, "church").size() == 4);
    const auto church_applied = applied_by(s.church);
    const auto old = [&](const std::map<std::string, seventhslide::sync::Progress>& heard) {
        return seventhslide::sync::old_files(s.church.store, s.members(), "church", church_applied,
                                             counter_of(s.church), heard, k_now);
    };
    const seventhslide::sync::Progress laptop_now{applied_by(s.laptop), k_now};

    // No snapshot holds them yet: nothing goes.
    CHECK(old({{machine_of("laptop"), laptop_now}}).empty());
    REQUIRE(s.snapshot(s.church));

    // A member never heard from holds everything up.
    CHECK(old({}).changes_through.empty());
    // One behind holds up what it has not applied.
    CHECK(old({{machine_of("laptop"), {{{"church", 2}}, k_now}}}).changes_through
          == std::map<std::string, std::int64_t>{{"church", 2}});
    // A signage machine, never heard from, holds nothing up: it applies
    // nothing.
    s.admit(seventhslide::test::named("sign", "Lobby screen"), s.church.store, Role::Signage);
    REQUIRE(s.members().find(machine_of("sign")) != nullptr);
    // Every member has them: they go, and are not taken back.
    const auto all = old({{machine_of("laptop"), laptop_now}});
    CHECK(all.changes_through == std::map<std::string, std::int64_t>{{"church", 4}});
    seventhslide::sync::let_go(s.church.store, all);
    CHECK(s.church.store.sequences(Numbered::Changes, "church").empty());
    CHECK(s.church.store.dropped_through("church") == 4);
    s.link.all();  // the laptop still has them
    CHECK(s.church.store.sequences(Numbered::Changes, "church").empty());
    CHECK_THROWS(s.church.store.write(Numbered::Changes, "church", 2, "{}"));

    // Syncing goes on after them.
    s.church.db.exec("UPDATE songs SET key = 'D' WHERE id = 1");
    CHECK(s.sync(s.church).changes_sent == 1);
    CHECK(s.church.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{5});
    s.sync(s.laptop);
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "D");

    // One not heard from for long holds nothing up; heard lately, it does.
    s.church.db.exec("UPDATE songs SET key = 'E' WHERE id = 1");
    s.sync(s.church);
    REQUIRE(s.snapshot(s.church));
    const auto applied_now = applied_by(s.church);
    const auto since = [&](const char* at) {
        return seventhslide::sync::old_files(s.church.store, s.members(), "church", applied_now,
                                             counter_of(s.church),
                                             {{machine_of("laptop"), {{{"church", 4}}, at}}}, k_now);
    };
    CHECK(since("2026-05-20T00:00:00Z").changes_through.empty());
    CHECK(since("2026-02-01T00:00:00Z").changes_through == std::map<std::string, std::int64_t>{{"church", 6}});
    // And the older snapshot goes: the newest holds what it did.
    const auto newest = since("2026-02-01T00:00:00Z");
    REQUIRE(newest.snapshots.size() == 1);
    CHECK(newest.snapshots.front().files == 4);
}

TEST_CASE("A part goes once no snapshot that stays names it, and no one has wanted it for a while",
          "[sync][housekeeping]")
{
    Shared s;
    add_songs(s.church, 4000);
    s.settle();
    REQUIRE(s.snapshot(s.church));
    const auto first_name = s.church.store.snapshots().back();
    const auto first = seventhslide::test::read_index(s.church.store, first_name);
    s.church.db.exec("UPDATE songs SET key = 'E' WHERE id = 3000");
    s.settle();
    REQUIRE(s.snapshot(s.church));
    const auto second = seventhslide::test::read_index(s.church.store, s.church.store.snapshots().back());
    std::vector<std::string> only_first;
    std::ranges::set_difference(part_names(first.parts), part_names(second.parts), std::back_inserter(only_first));
    REQUIRE_FALSE(only_first.empty());
    // A part a writer stopped part way left: no snapshot names it.
    const std::string stray_text = R"({"format":4,"records":[],"held":[],"media":[]})";
    const auto stray = seventhslide::crypto::sha256_hex(stray_text);
    s.church.store.write_part(stray, stray_text);

    const auto days_on = [](int days) {
        return QDateTime::currentDateTimeUtc().addDays(days).toString(Qt::ISODate).toStdString();
    };
    const auto old = [&](const std::string& now) {
        return seventhslide::sync::old_files(s.church.store, s.members(), "church", applied_by(s.church),
                                             counter_of(s.church),
                                             {{machine_of("laptop"), {applied_by(s.laptop), now}}}, now);
    };
    // Within the grace, every part stays; the older snapshot goes.
    const auto soon = old(days_on(1));
    CHECK(soon.snapshots == std::vector<SnapshotName>{first_name});
    CHECK(soon.parts.empty());
    // After it, what only the older one named goes, and the stray; what both
    // named stays with the newer.
    const auto later = old(days_on(seventhslide::sync::k_part_grace_days + 1));
    CHECK(later.snapshots == std::vector<SnapshotName>{first_name});
    auto going = later.parts;
    std::ranges::sort(going);
    auto expected = only_first;
    expected.push_back(stray);
    std::ranges::sort(expected);
    CHECK(going == expected);
    seventhslide::sync::let_go(s.church.store, later);
    std::vector<std::string> kept;
    for (const auto& part : s.church.store.parts()) {
        kept.push_back(part.sha256);
    }
    CHECK(kept == part_names(second.parts));
    // The snapshot left is whole.
    Computer office{"office"};
    s.add(office);
    office.engine.join(s.library);
    CHECK(s.sync(office).files_applied == 0);
    seventhslide::test::check_same_records(office.db, s.church.db);

    SECTION("with no snapshot to go by, a stray part still goes")
    {
        Computer pew{"pew"};
        pew.store.write_part(stray, stray_text);
        const auto now = days_on(seventhslide::sync::k_part_grace_days + 1);
        CHECK(seventhslide::sync::old_files(pew.store, s.members(), machine_of("pew"), {}, 0, {}, now).parts
              == std::vector<std::string>{stray});
    }
}

namespace {

/// ``days`` from now, ISO 8601 UTC.
std::string days_from_now(int days)
{
    return QDateTime::currentDateTimeUtc().addDays(days).toString(Qt::ISODate).toStdString();
}

/// Where ``c`` keeps the part ``sha256``.
std::filesystem::path part_file(Computer& c, const std::string& sha256)
{
    return c.root.path / "sync" / "snapshot_parts" / (sha256 + ".json");
}

/// Two snapshots the church wrote of a library in many parts, the second
/// after a song changed, and the parts only each names.
struct TwoSnapshots {
    SnapshotName first;
    SnapshotName second;
    std::vector<std::string> only_first;
    std::vector<std::string> only_second;
};

TwoSnapshots two_snapshots(Shared& s)
{
    s.church.engine.set_part_bytes(16 * 1024);
    add_songs(s.church, 300);
    s.settle();
    TwoSnapshots out;
    REQUIRE(s.snapshot(s.church));
    out.first = s.church.store.snapshots().back();
    s.church.db.exec("UPDATE songs SET key = 'E' WHERE title = 'Hymn 150'");
    s.settle();
    REQUIRE(s.snapshot(s.church));
    out.second = s.church.store.snapshots().back();
    const auto first = part_names(seventhslide::test::read_index(s.church.store, out.first).parts);
    const auto second = part_names(seventhslide::test::read_index(s.church.store, out.second).parts);
    std::ranges::set_difference(first, second, std::back_inserter(out.only_first));
    std::ranges::set_difference(second, first, std::back_inserter(out.only_second));
    REQUIRE_FALSE(out.only_first.empty());
    REQUIRE_FALSE(out.only_second.empty());
    return out;
}

}  // namespace

TEST_CASE("A part a snapshot arriving wants as it is let go of stays", "[sync][housekeeping]")
{
    Shared s;
    const std::string stray_text = R"({"format":4,"records":[],"held":[],"media":[]})";
    const auto stray = seventhslide::crypto::sha256_hex(stray_text);
    s.church.store.write_part(stray, stray_text);
    std::filesystem::last_write_time(part_file(s.church, stray),
                                     std::filesystem::file_time_type::clock::now() - std::chrono::days(30));
    const auto now = days_from_now(0);
    const auto old = seventhslide::sync::old_files(s.church.store, s.members(), "church", applied_by(s.church),
                                                   counter_of(s.church),
                                                   {{machine_of("laptop"), {applied_by(s.laptop), now}}}, now);
    REQUIRE(old.parts == std::vector<std::string>{stray});
    // Meanwhile the link, for an index arriving that names it, keeps it.
    const int keeping = s.church.faults->add(
        {.ops = {StoreOp::RemovePart}, .before = [&](StoreOp, const std::string& path) {
             CHECK(s.church.store.keep_part(part_in(path)));
         }});
    seventhslide::sync::let_go(s.church.store, old);
    CHECK(s.church.faults->fired(keeping) == 1);
    CHECK(s.church.store.read_part(stray) == stray_text);

    // Not wanted again, it goes.
    s.church.faults->remove(keeping);
    std::filesystem::last_write_time(part_file(s.church, stray),
                                     std::filesystem::file_time_type::clock::now() - std::chrono::days(30));
    seventhslide::sync::let_go(s.church.store, old);
    CHECK(s.church.store.parts().empty());
}

TEST_CASE("Old files go only by a snapshot whose parts are all here", "[sync][housekeeping]")
{
    Shared s;
    const auto two = two_snapshots(s);
    const auto old = [&] {
        return seventhslide::sync::old_files(s.church.store, s.members(), "church", applied_by(s.church),
                                             counter_of(s.church),
                                             {{machine_of("laptop"), {applied_by(s.laptop), k_now}}}, k_now);
    };
    const auto first_files = seventhslide::test::read_index(s.church.store, two.first).files;
    const auto second_files = seventhslide::test::read_index(s.church.store, two.second).files;
    REQUIRE(first_files.at("church") < second_files.at("church"));
    // Both whole: the newer is gone by, and the older goes.
    CHECK(old().snapshots == std::vector<SnapshotName>{two.first});
    CHECK(old().changes_through.at("church") == second_files.at("church"));

    // A part of the newer lost here: the older is gone by, and stays.
    std::filesystem::remove(part_file(s.church, two.only_second.front()));
    SECTION("lost") {}
    SECTION("damaged, of another size")
    {
        std::ofstream(part_file(s.church, two.only_second.front()), std::ios::binary) << "{}";
    }
    const auto now = old();
    CHECK(now.snapshots.empty());
    CHECK(now.changes_through.at("church") == first_files.at("church"));
}

TEST_CASE("The parts of a snapshot that will not go stay with it", "[sync][housekeeping]")
{
    Shared s;
    const auto two = two_snapshots(s);
    const auto later = days_from_now(seventhslide::sync::k_part_grace_days + 1);
    const auto old = seventhslide::sync::old_files(s.church.store, s.members(), "church", applied_by(s.church),
                                                   counter_of(s.church),
                                                   {{machine_of("laptop"), {applied_by(s.laptop), later}}}, later);
    REQUIRE(old.snapshots == std::vector<SnapshotName>{two.first});
    auto going = old.parts;
    std::ranges::sort(going);
    REQUIRE(going == two.only_first);

    auto kept = s.church.faults->scoped({.ops = {StoreOp::RemoveSnapshot}, .fault = Fault::WriteFails});
    seventhslide::sync::let_go(s.church.store, old);
    CHECK(s.church.store.snapshots() == std::vector<SnapshotName>{two.first, two.second});
    for (const auto& part : seventhslide::test::read_index(s.church.store, two.first).parts) {
        CHECK(std::filesystem::exists(part_file(s.church, part.sha256)));
    }
    // It is still whole: one joining from it would take it.
    REQUIRE_NOTHROW(seventhslide::test::read_snapshot(s.church.store, two.first));

    // Once it goes, they go.
    kept.end();
    seventhslide::sync::let_go(s.church.store, old);
    CHECK(s.church.store.snapshots() == std::vector<SnapshotName>{two.second});
    for (const auto& part : two.only_first) {
        CHECK_FALSE(std::filesystem::exists(part_file(s.church, part)));
    }
}

TEST_CASE("No part goes while a snapshot here cannot be read", "[sync][housekeeping]")
{
    Shared s;
    const std::string stray_text = R"({"format":4,"records":[],"held":[],"media":[]})";
    const auto stray = seventhslide::crypto::sha256_hex(stray_text);
    s.church.store.write_part(stray, stray_text);
    const auto later = days_from_now(seventhslide::sync::k_part_grace_days + 1);
    const auto old = [&] {
        return seventhslide::sync::old_files(s.church.store, s.members(), "church", applied_by(s.church),
                                             counter_of(s.church),
                                             {{machine_of("laptop"), {applied_by(s.laptop), later}}}, later)
            .parts;
    };
    REQUIRE(old() == std::vector<std::string>{stray});
    const auto index = s.church.root.path / "sync" / "snapshot_index" / "office" / "0000000099.json";
    std::filesystem::create_directories(index.parent_path());
    SECTION("damaged")
    {
        std::ofstream(index, std::ios::binary) << "{";
    }
    SECTION("a newer SeventhSlide's")
    {
        std::ofstream(index, std::ios::binary) << R"({"format":99,"signatures":[]})" << "\n{}";
    }
    REQUIRE(s.church.store.snapshots().size() == 1);
    CHECK(old().empty());
    seventhslide::sync::let_go(s.church.store, seventhslide::sync::old_files(
                                                   s.church.store, s.members(), "church", applied_by(s.church),
                                                   counter_of(s.church),
                                                   {{machine_of("laptop"), {applied_by(s.laptop), later}}}, later));
    CHECK(s.church.store.read_part(stray) == stray_text);
}

TEST_CASE("A computer removed after its old files went keeps every file it wrote", "[sync][housekeeping]")
{
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    office.db.exec("UPDATE songs SET key = 'F' WHERE id = 1");
    s.sync(office);
    office.db.exec("UPDATE songs SET key = 'G' WHERE id = 1");
    s.sync(office);
    s.settle();
    REQUIRE(s.snapshot(s.church));
    seventhslide::sync::let_go(
        s.church.store,
        seventhslide::sync::old_files(s.church.store, s.members(), "church", applied_by(s.church),
                                      counter_of(s.church),
                                      {{machine_of("laptop"), {applied_by(s.laptop), k_now}},
                                       {machine_of("office"), {applied_by(office), k_now}}},
                                      k_now));
    REQUIRE(s.church.store.sequences(Numbered::Changes, machine_of("office")).empty());

    s.church.members(s.library).remove(machine_of("office"), s.admin());
    s.link.all();
    // members() is a fresh copy: kept, so the pointer into it stays good.
    const auto members = s.members();
    const auto* removed = members.find(machine_of("office"));
    REQUIRE(removed != nullptr);
    CHECK(removed->removed);
    CHECK(removed->files_kept == 2);
}

// Hidden: how big a library's first change file and its snapshot are, and how
// long they take, with full-size Bibles and a hymnal (SEVENTHSLIDE_BIBLES,
// default 3).
TEST_CASE("Measure a large library", "[.measure]")
{
    const char* env = std::getenv("SEVENTHSLIDE_BIBLES");
    const int bibles = env != nullptr ? std::atoi(env) : 3;
    Computer church{"church", "Church PC"};
    const auto uid = seventhslide::db::library_uid(church.db);
    for (int b = 1; b <= bibles; ++b) {
        church.db.exec("INSERT INTO bibles (id, name) VALUES (" + std::to_string(b) + ", 'Bible " + std::to_string(b) + "')");
        // 31,102 verses of about 130 characters, as a whole Bible has.
        church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 31102) "
                       "INSERT INTO verses (bible_id, book, chapter, verse_num, text) SELECT "
                       + std::to_string(b)
                       + ", 'Book ' || (i / 1000), (i / 30) % 150 + 1, i % 30 + 1, "
                         "substr(replace(hex(randomblob(70)), '0', ' '), 1, 130) FROM n");
    }
    church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 2000) "
                   "INSERT INTO songs (title, lyrics) SELECT 'Hymn ' || i, "
                   "'[V1]\n' || substr(replace(hex(randomblob(1000)), '0', ' '), 1, 2000) FROM n");
    (void)church.members(uid).found(k_passphrase, seventhslide::crypto::k_box_params_quick);
    church.engine.share_everything();
    QElapsedTimer timer;
    timer.start();
    const auto sent = church.engine.sync();
    const auto send_ms = timer.restart();
    std::int64_t largest = 0;
    std::int64_t total = 0;
    for (const auto n : church.store.sequences(Numbered::Changes, "church")) {
        const auto size = static_cast<std::int64_t>(church.store.read(Numbered::Changes, "church", n).size());
        largest = std::max(largest, size);
        total += size;
    }
    REQUIRE(church.engine.snapshot());
    const auto snapshot_ms = timer.restart();
    std::int64_t snapshot_size = 0;
    for (const auto& part : church.store.parts()) {
        snapshot_size += part.size;
    }
    std::cout << bibles << " Bibles, 2000 songs: " << sent.changes_sent << " changes in "
              << church.store.sequences(Numbered::Changes, "church").size() << " file(s), largest "
              << largest / 1'000'000 << " MB, all " << total / 1'000'000 << " MB, in " << send_ms
              << " ms; snapshot " << snapshot_size / 1'000'000 << " MB in " << snapshot_ms << " ms\n";
}

TEST_CASE("A computer back after months, while the password changed, a computer joined and old "
          "files went, catches up and goes on",
          "[sync][catchup][hardening]")
{
    Shared s;
    Computer office{"office", "Office"};
    // The laptop goes away for months, with an edit not yet sent.
    s.link.computers = {&s.church};
    s.laptop.db.exec("UPDATE songs SET key = 'F' WHERE title = 'It Is Well'");

    // Meanwhile: a new password (so a new admin key), a computer joins, and
    // the library changes a good deal.
    const auto changed = s.church.members(s.library).replace_admin("roses of sharon", s.admin(),
                                                                    seventhslide::crypto::k_box_params_quick);
    const auto code = s.church.members(s.library).invite(Role::Editor, k_expires, changed.admin);
    s.link.computers.push_back(&office);
    MemberLog(office.store, office.me, s.library).join(seventhslide::sync::read_invite(code));
    s.link.all();
    office.engine.join(s.library);
    s.sync(office);
    for (int i = 0; i < 5; ++i) {
        s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Psalm " + std::to_string(i) + "', '[V1]\nline')");
        s.sync(s.church);
        office.db.exec("UPDATE services SET name = 'Week " + std::to_string(i) + "'");
        s.sync(office);
    }
    s.sync(s.church);
    REQUIRE(s.snapshot(s.church));
    // Old files go everywhere but the laptop, not heard from since January.
    const std::map<std::string, seventhslide::sync::Progress> heard{
        {machine_of("laptop"), {{{"church", 1}}, "2026-01-01T00:00:00Z"}},
        {machine_of("office"), {seventhslide::db::SyncBookkeeping(office.db).applied(), "2026-06-01T00:00:00Z"}}};
    for (auto* c : {&s.church, &office}) {
        seventhslide::sync::let_go(
            c->store, seventhslide::sync::old_files(c->store, s.members(), c->machine,
                                                    seventhslide::db::SyncBookkeeping(c->db).applied(),
                                                    seventhslide::db::SyncBookkeeping(c->db).counter(), heard,
                                                    "2026-06-01T00:00:00Z"));
    }
    REQUIRE(s.church.store.sequences(Numbered::Changes, "church").empty());

    // Back.
    s.link.computers = {&s.church, &s.laptop, &office};
    s.link.all();
    CHECK(s.sync(s.laptop).caught_up);
    for (int round = 0; round < 3; ++round) {
        s.sync(s.church);
        s.sync(office);
        s.sync(s.laptop);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    seventhslide::test::check_same_records(office.db, s.laptop.db);
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'It Is Well'") == "F");
    CHECK(office.text("SELECT key FROM songs WHERE title = 'It Is Well'") == "F");
    // It knows the new member and the new admin key, and the new password
    // works there; the old one does not.
    const auto list = seventhslide::sync::read_members(s.laptop.store, s.library);
    CHECK(list.find(machine_of("office")) != nullptr);
    CHECK(*list.admin == changed.admin.public_key());
    CHECK(s.laptop.members(s.library).unlock_admin("roses of sharon").has_value());
    CHECK_FALSE(s.laptop.members(s.library).unlock_admin(k_passphrase).has_value());
    // And it goes on: an edit there reaches the others.
    s.laptop.db.exec("UPDATE songs SET key = 'G' WHERE title = 'Psalm 4'");
    s.sync(s.laptop);
    s.sync(office);
    CHECK(office.text("SELECT key FROM songs WHERE title = 'Psalm 4'") == "G");
}

namespace {

/// Each change file ``c`` sent is at most ``k_change_file_bytes`` as written,
/// or holds one record alone.
void check_change_file_sizes(Computer& c)
{
    for (const auto n : c.store.sequences(Numbered::Changes, c.machine)) {
        const auto size = c.store.read(Numbered::Changes, c.machine, n).size();
        const auto changes = c.change_file(c.machine, n).changes.size();
        INFO("file " << n << ": " << size << " bytes, " << changes << " changes");
        CHECK(static_cast<std::int64_t>(size) <= seventhslide::sync::k_largest_store_file);
        if (changes > 1) {
            CHECK(size <= seventhslide::sync::k_change_file_bytes);
        }
    }
}

}  // namespace

TEST_CASE("A library too large for one change file goes in several, each of a size to pass on",
          "[sync][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto uid = seventhslide::db::library_uid(church.db);
    church.db.exec("INSERT INTO bibles (id, name) VALUES (1, 'King James')");
    church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 31102) "
                   "INSERT INTO verses (bible_id, book, chapter, verse_num, text) SELECT 1, 'Book ' || (i / 1000), "
                   "(i / 30) % 150 + 1, i % 30 + 1, substr(replace(hex(randomblob(70)), '0', ' '), 1, 130) FROM n");
    church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 3000) "
                   "INSERT INTO songs (title, lyrics) SELECT 'Hymn ' || i, "
                   "'[V1]\n' || substr(replace(hex(randomblob(1000)), '0', ' '), 1, 2000) FROM n");
    const auto founded = church.members(uid).found(k_passphrase, seventhslide::crypto::k_box_params_quick);
    church.engine.share_everything();
    const auto sent = church.engine.sync();
    CHECK(sent.changes_sent == 3002);
    const auto files = church.store.sequences(Numbered::Changes, "church");
    REQUIRE(files.size() >= 3);
    check_change_file_sizes(church);
    Link link{{&church, &laptop}, {}, uid, {}};
    MemberLog(laptop.store, laptop.me, uid)
        .join(seventhslide::sync::read_invite(church.members(uid).invite(Role::Editor, k_expires, founded.admin)));
    link.all();
    laptop.engine.join(uid);
    CHECK(laptop.engine.sync().files_applied == static_cast<int>(files.size()));
    seventhslide::test::check_same_records(church.db, laptop.db);
}

TEST_CASE("A record that would take a change file past its size starts the next", "[sync][hardening]")
{
    Shared s;
    // Each some 1.5 MB: two to a file, where a third would pass 4 MB.
    s.church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 5) "
                     "INSERT INTO songs (title, lyrics) SELECT 'Long Hymn ' || i, "
                     "'[V1]\n' || substr(hex(randomblob(800000)), 1, 1500000) FROM n");
    const auto before = s.church.store.sequences(Numbered::Changes, "church").size();
    CHECK(s.sync(s.church).changes_sent == 5);
    CHECK(s.church.store.sequences(Numbered::Changes, "church").size() == before + 3);
    check_change_file_sizes(s.church);
    s.sync(s.laptop);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A record too large to sync stays here, says so, and snapshots leave it out meanwhile",
          "[sync][hardening]")
{
    Shared s;
    s.church.engine.set_snapshot_after(1);
    // Some 13 MB of lyrics: past the largest record.
    s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Psalm 119', "
                     "'[V1]\n' || substr(hex(randomblob(6600000)), 1, 13000000))");
    s.church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    const auto key = s.church.text("SELECT uid FROM songs WHERE title = 'Psalm 119'");
    auto result = s.sync(s.church);
    CHECK(result.changes_sent == 1);
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.too_large.front().table == "songs");
    CHECK(result.too_large.front().key == key);
    CHECK(result.too_large.front().title == "Psalm 119");
    CHECK(result.too_large.front().bytes > static_cast<std::int64_t>(seventhslide::db::k_largest_record));
    // A snapshot of what was shared, without it.
    CHECK(result.snapshot_written);
    CHECK(result.snapshot_problem.empty());
    s.sync(s.laptop);
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "A");
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Psalm 119'") == 0);
    // Still marked here, and said again at the next sync.
    CHECK_FALSE(seventhslide::db::marked_records(s.church.db).empty());
    result = s.sync(s.church);
    CHECK(result.too_large.size() == 1);
    // One joining from the snapshot has what the laptop has.
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    CHECK(s.sync(office).files_applied == 0);
    seventhslide::test::check_same_records(office.db, s.laptop.db);

    // Made smaller, it goes, and a snapshot can be written.
    s.church.db.exec("UPDATE songs SET lyrics = '[V1]\nGreat peace' WHERE title = 'Psalm 119'");
    result = s.sync(s.church);
    CHECK(result.too_large.empty());
    CHECK(result.changes_sent == 1);
    CHECK(result.snapshot_written);
    s.sync(s.laptop);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Psalm 119'") == 1);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

namespace {

/// Some 13 MB of lyrics: past the largest record.
constexpr const char* k_too_large_lyrics = "'[V1]\n' || substr(hex(randomblob(6600000)), 1, 13000000)";
/// Some 13 MB of a name: past the largest record.
constexpr const char* k_too_large_name = "substr(hex(randomblob(6600000)), 1, 13000000)";
/// A service whose name is too large to sync.
const std::string k_large_service = "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";

}  // namespace

TEST_CASE("A style profile naming a song too large to sync stays here with it, and goes when the song does",
          "[sync][hardening]")
{
    Shared s;
    s.church.engine.set_snapshot_after(1);
    s.church.db.exec(std::string("INSERT INTO songs (title, lyrics) VALUES ('Psalm 119', ") + k_too_large_lyrics
                     + ")");
    s.church.db.exec(R"(INSERT INTO style_profiles (name, data) VALUES ('Evening', '{"songs":{}}'))");
    theme_song(s.church.db, "Evening", "Psalm 119");
    s.church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    auto result = s.sync(s.church);
    CHECK(result.changes_sent == 1);
    // The song alone says so.
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.too_large.front().title == "Psalm 119");
    CHECK(result.snapshot_written);
    s.sync(s.laptop);
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "A");
    CHECK(s.laptop.count("SELECT COUNT(*) FROM style_profiles WHERE name = 'Evening'") == 0);
    CHECK(s.laptop.engine.sync().held.empty());
    // Both still marked here.
    CHECK(seventhslide::db::marked_records(s.church.db).size() == 2);
    result = s.sync(s.church);
    CHECK(result.changes_sent == 0);
    CHECK(result.too_large.size() == 1);
    // A snapshot left them out.
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    seventhslide::test::check_same_records(office.db, s.laptop.db);

    // Made smaller, the song goes, and the style profile with it.
    s.church.db.exec("UPDATE songs SET lyrics = '[V1]\nGreat peace' WHERE title = 'Psalm 119'");
    result = s.sync(s.church);
    CHECK(result.too_large.empty());
    CHECK(result.changes_sent == 2);
    CHECK(result.snapshot_written);
    s.sync(s.laptop);
    CHECK(themed_songs(s.laptop, "Evening") == "Psalm 119");
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A service item that plays one that waits for a service too large to sync waits too",
          "[sync][hardening]")
{
    Shared s;
    s.church.db.exec(std::string("INSERT INTO services (uid, name) VALUES ('") + k_large_service + "', "
                     + k_too_large_name + ")");
    // The one that plays it comes first, by its uid.
    s.church.db.exec("INSERT INTO service_items (uid, service_id, order_num, item_type) "
                     "SELECT 'ffffffffffffffffffffffffffffffff', id, 3, 'song' "
                     "FROM services WHERE uid = '" + k_large_service + "'");
    s.church.db.exec("INSERT INTO service_items (uid, service_id, order_num, item_type, data) "
                     "SELECT '00000000000000000000000000000000', (SELECT id FROM services), 4, 'audio', "
                     "json_object('actions', json_array(json_object('play', id))) FROM service_items "
                     "WHERE uid = 'ffffffffffffffffffffffffffffffff'");
    const auto items = s.laptop.count("SELECT COUNT(*) FROM service_items");
    auto result = s.sync(s.church);
    CHECK(result.changes_sent == 0);
    CHECK(result.too_large.size() == 1);
    s.sync(s.laptop);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM service_items") == items);

    s.church.db.exec("UPDATE services SET name = 'Psalms' WHERE uid = '" + k_large_service + "'");
    result = s.sync(s.church);
    CHECK(result.changes_sent == 3);
    s.sync(s.laptop);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM service_items") == items + 2);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A record naming one too large to sync is sent when an older version of it was shared",
          "[sync][hardening]")
{
    Shared s;
    s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Psalm 119', '[V1]\nBlessed are the undefiled')");
    s.sync(s.church);
    s.sync(s.laptop);
    REQUIRE(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Psalm 119'") == 1);

    // Grown past the largest record, then given a theme.
    s.church.db.exec(std::string("UPDATE songs SET lyrics = ") + k_too_large_lyrics
                     + " WHERE title = 'Psalm 119'");
    theme_song(s.church.db, "Default", "Psalm 119");
    const auto result = s.sync(s.church);
    CHECK(result.changes_sent == 1);
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.too_large.front().title == "Psalm 119");
    s.sync(s.laptop);
    CHECK(themed_songs(s.laptop) == "Amazing Grace, Psalm 119");
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Psalm 119' AND lyrics LIKE '%undefiled'") == 1);
    CHECK(s.laptop.engine.sync().held.empty());
}

namespace {

using Kept = std::vector<std::pair<std::string, std::string>>;

}  // namespace

TEST_CASE("An item naming one kept with a service too large to sync is sent, as that one's older version was shared",
          "[sync][hardening]")
{
    Shared s;
    // C plays A; C comes first, by its uid.
    const std::string a = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const std::string c = "00000000000000000000000000000000";
    s.church.db.exec("INSERT INTO service_items (uid, service_id, order_num, item_type) "
                     "VALUES ('" + a + "', (SELECT id FROM services), 5, 'song')");
    s.church.db.exec("INSERT INTO service_items (uid, service_id, order_num, item_type, data) "
                     "SELECT '" + c + "', (SELECT id FROM services), 6, 'audio', "
                     "json_object('actions', json_array(json_object('play', id))) FROM service_items WHERE uid = '" + a + "'");
    s.sync(s.church);
    s.sync(s.laptop);
    REQUIRE(s.laptop.count("SELECT COUNT(*) FROM service_items WHERE uid IN ('" + a + "', '" + c + "')") == 2);

    // A now moves to a service too large to sync, and C is moved.
    s.church.db.exec(std::string("INSERT INTO services (uid, name) VALUES ('") + k_large_service + "', "
                     + k_too_large_name + ")");
    s.church.db.exec("UPDATE service_items SET service_id = (SELECT id FROM services WHERE uid = '" + k_large_service
                     + "') WHERE uid = '" + a + "'");
    s.church.db.exec("UPDATE service_items SET order_num = 7 WHERE uid = '" + c + "'");
    const auto result = s.sync(s.church);
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.too_large.front().key == k_large_service);
    // A stays here; the others have its older version, which C names.
    CHECK(result.kept_with_too_large == Kept{{"service_items", a}});
    CHECK(result.changes_sent == 1);
    s.sync(s.laptop);
    CHECK(s.laptop.count("SELECT order_num FROM service_items WHERE uid = '" + c + "'") == 7);
    CHECK(s.laptop.text("SELECT v.name FROM service_items i JOIN services v ON v.id = i.service_id WHERE i.uid = '"
                        + a + "'")
          == "Sabbath");
    CHECK(s.laptop.engine.sync().held.empty());
}

TEST_CASE("Folders naming a folder too large to sync stay with it, but not those in a folder shared before",
          "[sync][hardening]")
{
    Shared s;
    // In uid order: R, Q, G, P.
    const std::string r = "00000000000000000000000000000000";
    const std::string q = "11111111111111111111111111111111";
    const std::string g = "22222222222222222222222222222222";
    const std::string p = "ffffffffffffffffffffffffffffffff";
    const auto id_of = [](const std::string& uid) {
        return "(SELECT id FROM freeform_folders WHERE uid = '" + uid + "')";
    };
    s.church.db.exec("INSERT INTO freeform_folders (uid, name) VALUES ('" + q + "', 'Easter')");
    s.sync(s.church);
    s.sync(s.laptop);

    // P, new, is too large to sync. Q, shared, moves into it; G, new, is made
    // in it, and R, new, in Q. An item new in each of Q and G.
    s.church.db.exec("INSERT INTO freeform_folders (uid, name) VALUES ('" + p
                     + "', substr(hex(randomblob(6600000)), 1, 13000000))");
    s.church.db.exec("UPDATE freeform_folders SET parent_id = " + id_of(p) + " WHERE uid = '" + q + "'");
    s.church.db.exec("INSERT INTO freeform_folders (uid, name, parent_id) VALUES ('" + g + "', 'Lent', "
                     + id_of(p) + ")");
    s.church.db.exec("INSERT INTO freeform_folders (uid, name, parent_id) VALUES ('" + r + "', 'Palm Sunday', "
                     + id_of(q) + ")");
    s.church.db.exec("INSERT INTO freeform_items (uid, name, folder_id) VALUES "
                     "('33333333333333333333333333333333', 'Welcome', " + id_of(q) + "), "
                     "('44444444444444444444444444444444', 'Ash Wednesday', " + id_of(g) + ")");
    auto result = s.sync(s.church);
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.too_large.front().key == p);
    // Q stays, but the others have it; G stays, and what is in it.
    CHECK(result.kept_with_too_large
          == Kept{{"freeform_folders", q}, {"freeform_folders", g},
                  {"freeform_items", "44444444444444444444444444444444"}});
    CHECK(result.changes_sent == 2);
    s.sync(s.laptop);
    CHECK(s.laptop.text("SELECT p.name FROM freeform_folders f JOIN freeform_folders p ON p.id = f.parent_id "
                        "WHERE f.uid = '" + r + "'")
          == "Easter");
    CHECK(s.laptop.text("SELECT f.name FROM freeform_items i JOIN freeform_folders f ON f.id = i.folder_id "
                        "WHERE i.name = 'Welcome'")
          == "Easter");
    CHECK(s.laptop.count("SELECT COUNT(*) FROM freeform_folders WHERE uid IN ('" + g + "', '" + p + "')") == 0);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM freeform_items WHERE name = 'Ash Wednesday'") == 0);
    CHECK(s.laptop.engine.sync().held.empty());

    // Renamed shorter, all of it goes.
    s.church.db.exec("UPDATE freeform_folders SET name = 'Holy Week' WHERE uid = '" + p + "'");
    result = s.sync(s.church);
    CHECK(result.too_large.empty());
    CHECK(result.changes_sent == 4);
    s.sync(s.laptop);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A record naming one too large to sync, with nothing to send, is not kept marked", "[sync][hardening]")
{
    Shared s;
    // C plays A; both shared. A goes, and is sent as gone; C still names
    // it.
    const std::string a = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const std::string c = "00000000000000000000000000000000";
    s.church.db.exec("INSERT INTO service_items (id, uid, service_id, order_num, item_type) "
                     "VALUES (900, '" + a + "', (SELECT id FROM services), 5, 'song')");
    s.church.db.exec("INSERT INTO service_items (uid, service_id, order_num, item_type, data) "
                     "VALUES ('" + c + "', (SELECT id FROM services), 6, 'audio', '{\"actions\":[{\"play\":900}]}')");
    s.sync(s.church);
    s.church.db.exec("DELETE FROM service_items WHERE uid = '" + a + "'");
    s.sync(s.church);

    // A comes back, never shared since, in a service too large to sync. C
    // is written again as it was.
    s.church.db.exec(std::string("INSERT INTO services (uid, name) VALUES ('") + k_large_service + "', "
                     + k_too_large_name + ")");
    s.church.db.exec("INSERT INTO service_items (id, uid, service_id, order_num, item_type) "
                     "SELECT 900, '" + a + "', id, 5, 'song' FROM services WHERE uid = '" + k_large_service + "'");
    s.church.db.exec("UPDATE service_items SET order_num = order_num WHERE uid = '" + c + "'");
    const auto result = s.sync(s.church);
    CHECK(result.changes_sent == 0);
    CHECK(result.too_large.size() == 1);
    CHECK(result.kept_with_too_large == Kept{{"service_items", a}});
    // The service and A stay marked; C's mark goes.
    CHECK(seventhslide::db::marked_records(s.church.db).size() == 2);
}

TEST_CASE("A record too large to sync, never shared, deleted, lets go of what waited for it", "[sync][hardening]")
{
    Shared s;
    s.church.db.exec(std::string("INSERT INTO web_folders (name) VALUES (") + k_too_large_name + ")");
    s.church.db.exec("INSERT INTO web_pages (uid, name, url, folder_id) "
                     "SELECT 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa', 'Prayer wall', 'https://example.com/prayer', id "
                     "FROM web_folders WHERE length(name) > 1000");
    auto result = s.sync(s.church);
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.kept_with_too_large.size() == 1);
    CHECK(result.changes_sent == 0);

    s.church.db.exec("DELETE FROM web_folders WHERE length(name) > 1000");
    result = s.sync(s.church);
    CHECK(result.too_large.empty());
    CHECK(result.kept_with_too_large.empty());
    CHECK(result.changes_sent == 1);
    CHECK(seventhslide::db::marked_records(s.church.db).empty());
    s.sync(s.laptop);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM web_pages WHERE uid = 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa' "
                         "AND folder_id IS NULL")
          == 1);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A change that would make a file too large to pass on is not written, and stays marked",
          "[sync][hardening]")
{
    Shared s;
    // Some 10 MB of topics, under the largest record. A change to them holds
    // them as they were too, past what a file may be.
    const std::string topics = "UPDATE songs SET topics = (WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 "
                               "FROM n WHERE i < 300000) SELECT json_group_array('t' || hex(randomblob(12)) || i) "
                               "FROM n) WHERE title = 'Amazing Grace'";
    s.church.db.exec(topics);
    REQUIRE(s.sync(s.church).changes_sent == 1);
    s.church.db.exec(topics);
    const auto files = s.church.store.sequences(Numbered::Changes, "church");
    auto result = s.sync(s.church);
    CHECK(result.changes_sent == 0);
    CHECK(s.church.store.sequences(Numbered::Changes, "church") == files);
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.too_large.front().title == "Amazing Grace");
    CHECK(result.too_large.front().bytes > seventhslide::sync::k_largest_store_file);
    CHECK(seventhslide::db::marked_records(s.church.db).size() == 1);

    // Fewer, it goes.
    s.church.db.exec("UPDATE songs SET topics = '[\"peace\"]' WHERE title = 'Amazing Grace'");
    result = s.sync(s.church);
    CHECK(result.too_large.empty());
    CHECK(result.changes_sent == 1);
    check_change_file_sizes(s.church);
    s.sync(s.laptop);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A computer joining again says what is too large to sync while it waits to send", "[sync][hardening]")
{
    Shared s;
    send_from_office(s, 1, {new_song()});
    s.sync(s.laptop);
    s.laptop.db.exec("UPDATE songs SET key = 'F' WHERE title = 'Be Thou My Vision'");
    REQUIRE(s.sync(s.laptop).changes_sent == 1);  // made on top of the office's file

    // It joins again without the office's file, so it sends nothing yet.
    s.link.hidden = machine_of("office");
    Computer again{"laptop", "Laptop"};
    s.add(again);
    again.engine.join(seventhslide::db::library_uid(s.church.db));
    s.sync(again);
    again.db.exec(std::string("INSERT INTO songs (title, lyrics) VALUES ('Psalm 119', ") + k_too_large_lyrics + ")");
    auto result = s.sync(again);
    CHECK(result.changes_sent == 0);
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.too_large.front().title == "Psalm 119");

    // And once it has back what it sent.
    s.link.hidden.clear();
    s.link.all();
    result = s.sync(again);
    CHECK(result.files_applied == 2);
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.too_large.front().title == "Psalm 119");
}

TEST_CASE("A snapshot that cannot be written is said, and the sync it was due at stands", "[sync][hardening]")
{
    Shared s;
    s.church.engine.set_part_bytes(1024);
    s.church.engine.set_snapshot_after(3);
    // The disk fills partway through the snapshot's parts.
    auto full = s.church.faults->scoped({.ops = {StoreOp::WritePart}, .skip = 2, .fault = Fault::WriteFails});
    s.laptop.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    s.sync(s.laptop);
    s.church.db.exec("UPDATE services SET name = 'Divine Service'");
    seventhslide::sync::SyncResult result;
    REQUIRE_NOTHROW(result = s.sync(s.church));
    CHECK(result.files_applied == 1);
    CHECK(result.changes_sent == 1);
    CHECK(result.sent.size() == 1);
    CHECK_FALSE(result.changed.empty());
    CHECK(s.church.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "D");
    CHECK_FALSE(result.snapshot_written);
    CHECK_THAT(result.snapshot_problem,
               Catch::Matchers::ContainsSubstring("A snapshot's part could not be written: "
                                                  + (s.church.store.root() / "snapshot_parts").string()));
    CHECK(s.church.store.snapshots().empty());
    s.sync(s.laptop);
    CHECK(s.laptop.text("SELECT name FROM services") == "Divine Service");

    // Not tried again at every sync, though it would go now: once as many
    // files have come again.
    full.end();
    for (const auto* key : {"E", "F"}) {
        s.church.db.exec(std::string("UPDATE songs SET key = '") + key + "' WHERE id = 2");
        result = s.sync(s.church);
        CHECK(result.changes_sent == 1);
        CHECK_FALSE(result.snapshot_written);
        CHECK_THAT(result.snapshot_problem, Catch::Matchers::ContainsSubstring("A snapshot's part could not be written"));
    }
    s.church.db.exec("UPDATE songs SET key = 'G' WHERE id = 2");
    result = s.sync(s.church);
    CHECK(result.snapshot_written);
    CHECK(result.snapshot_problem.empty());
}

TEST_CASE("A record merged from two computers' changes too large for a snapshot is named, and the sync stands",
          "[sync][hardening]")
{
    Shared s;
    // Some 7.5 MB in a field each: each change small enough to send, the two
    // together not.
    const std::string half = "substr(hex(randomblob(3750000)), 1, 7500000)";
    s.church.db.exec("UPDATE songs SET lyrics = '[V1]\n' || " + half + " WHERE title = 'Amazing Grace'");
    s.laptop.db.exec("UPDATE songs SET comments = " + half + " WHERE title = 'Amazing Grace'");
    s.church.db.exec("UPDATE services SET name = 'Divine Service'");
    // Each sends before it has the other's.
    REQUIRE(s.church.engine.sync().changes_sent == 2);
    REQUIRE(s.laptop.engine.sync().changes_sent == 1);
    s.link.all();
    s.church.engine.set_snapshot_after(1);
    seventhslide::sync::SyncResult result;
    REQUIRE_NOTHROW(result = s.church.engine.sync());
    CHECK(result.files_applied == 1);
    CHECK(result.changed.keys("songs").contains(s.church.text("SELECT uid FROM songs WHERE title = 'Amazing Grace'")));
    CHECK(result.too_large.empty());  // nothing here to send
    CHECK(seventhslide::db::marked_records(s.church.db).empty());
    CHECK_FALSE(result.snapshot_written);
    CHECK_THAT(result.snapshot_problem, Catch::Matchers::ContainsSubstring("“Amazing Grace”")
                                            && Catch::Matchers::ContainsSubstring("too large to sync"));
    CHECK(s.church.store.snapshots().empty());
    CHECK(s.church.count("SELECT length(comments) FROM songs WHERE title = 'Amazing Grace'") == 7500000);
}

TEST_CASE("A Bible shared, then made too large to sync here, keeps snapshots from being written until it goes",
          "[sync][hardening]")
{
    Shared s;
    s.church.engine.set_snapshot_after(1);
    // Some 13 MB of verses: its verses as the others have them are not here.
    s.church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 2000) "
                     "INSERT INTO verses (bible_id, book, chapter, verse_num, text) "
                     "SELECT 1, 'Psalms', 119, i, substr(hex(randomblob(3300)), 1, 6500) FROM n");
    s.church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    auto result = s.sync(s.church);
    CHECK(result.changes_sent == 1);
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.too_large.front().table == "bibles");
    CHECK_FALSE(result.snapshot_written);
    CHECK_THAT(result.snapshot_problem, Catch::Matchers::ContainsSubstring("“King James”"));
    CHECK_FALSE(s.snapshot(s.church));
    CHECK(s.church.store.snapshots().empty());

    // Made smaller, it goes, and a snapshot with it.
    s.church.db.exec("DELETE FROM verses WHERE book = 'Psalms' AND verse_num > 10");
    result = s.sync(s.church);
    CHECK(result.too_large.empty());
    CHECK(result.snapshot_written);
    CHECK(result.snapshot_problem.empty());
}

TEST_CASE("A Bible too large to sync whose verses are as shared goes in a snapshot as shared", "[sync][hardening]")
{
    Shared s;
    s.church.engine.set_snapshot_after(1);
    s.church.db.exec("UPDATE bibles SET copyright = substr(hex(randomblob(6600000)), 1, 13000000)");
    s.church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    const auto result = s.sync(s.church);
    REQUIRE(result.too_large.size() == 1);
    CHECK(result.too_large.front().table == "bibles");
    CHECK(result.snapshot_written);
    CHECK(result.snapshot_problem.empty());
    // As the others have it: its verses, and not the copyright made here.
    const auto snapshot = s.church.snapshot(s.church.store.snapshots().back());
    const auto bible = std::ranges::find(snapshot.records, std::string("bibles"), &seventhslide::sync::SnapshotRecord::table);
    REQUIRE(bible != snapshot.records.end());
    REQUIRE(bible->document);
    CHECK(bible->document->value("copyright", json()).is_null());
    CHECK(bible->document->at("verses").size() == 2);
    s.sync(s.laptop);
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    CHECK(s.sync(office).files_applied == 0);
    seventhslide::test::check_same_records(office.db, s.laptop.db);
}

TEST_CASE("A file damaged on the disk is set aside and fetched again", "[sync][hardening]")
{
    Shared s;
    s.church.db.exec("UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'");
    s.link.hidden = "church";
    s.sync(s.church);
    s.link.hidden.clear();
    s.link.all();
    REQUIRE(s.laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1, 2});
    // Cut short, as a failing disk might leave it.
    const auto path = s.laptop.root.path / "sync" / "changes" / "church" / "0000000002.json";
    const auto whole = s.laptop.store.read(Numbered::Changes, "church", 2);
    std::ofstream(path, std::ios::binary | std::ios::trunc) << whole.substr(0, whole.size() / 2);

    // The sync goes on without it, and it is set aside...
    seventhslide::sync::SyncResult result;
    REQUIRE_NOTHROW(result = s.laptop.engine.sync());
    CHECK(result.files_applied == 0);
    CHECK(s.laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(std::filesystem::exists(s.laptop.root.path / "sync" / "damaged" / "change-church-2"));
    // ...to be fetched again, whole.
    s.link.all();
    CHECK(s.laptop.engine.sync().files_applied == 1);
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "B");

    SECTION("a damaged snapshot: one joining takes the files instead")
    {
        REQUIRE(s.snapshot(s.church));
        Computer office{"office", "Office"};
        s.add(office);
        const auto name = office.store.snapshots().front();
        const auto digits = std::to_string(name.files);
        std::ofstream(office.root.path / "sync" / "snapshot_index" / name.machine
                          / (std::string(10 - digits.size(), '0') + digits + ".json"),
                      std::ios::binary | std::ios::trunc)
            << "{";
        REQUIRE_NOTHROW(office.engine.join(s.library));
        CHECK(office.store.snapshots().empty());
        s.sync(office);
        seventhslide::test::check_same_records(office.db, s.church.db);
    }
}

namespace {

/// Long after anything here was written: every computer not heard from is
/// away for long (``k_stale_days``).
constexpr const char* k_much_later = "2099-01-01T00:00:00Z";

/// ``c`` writes a snapshot, then lets go of what it holds as housekeeping does
/// with every other member away for long.
void snapshot_and_let_go(Shared& s, Computer& c)
{
    REQUIRE(c.engine.snapshot());
    const auto members = seventhslide::sync::read_members(c.store, s.library);
    std::map<std::string, seventhslide::sync::Progress> heard;
    for (const auto& [machine, m] : members.members) {
        heard[machine] = {{}, "2026-01-01T00:00:00Z"};
    }
    const auto applied = seventhslide::db::SyncBookkeeping(c.db).applied();
    seventhslide::sync::let_go(c.store,
                               seventhslide::sync::old_files(c.store, members, c.machine, applied, counter_of(c), heard,
                                                             k_much_later));
}

/// The newest snapshot, when ``c`` is apart from the others.
std::optional<SnapshotName> apart(const Shared& s, Computer& c)
{
    return apart_in(c.store, c.machine, seventhslide::db::SyncBookkeeping(c.db).applied(), s.heard_by(c));
}

/// ``c`` adds a song titled ``title`` and sends it.
void add_song(Shared& s, Computer& c, const std::string& title)
{
    c.db.exec("INSERT INTO songs (title, lyrics) VALUES ('" + title + "', '[V1]\nline')");
    REQUIRE(c.engine.sync().changes_sent > 0);
    s.link.all();
}

/// ``engine``, on ``store``, counts another's change file as the gate does
/// (``link::LibrarySync`` sets it so).
void count_as_gate(SyncEngine& engine, SyncStore& store, const std::string& library)
{
    engine.set_counts([&store, library](const std::string& machine, std::int64_t n) {
        seventhslide::sync::Vouches vouches(store);
        vouches.refresh();
        return Gate(seventhslide::sync::read_members(store, library), &vouches).may_count(machine, n);
    });
}

/// Whether ``machine``'s change file ``n`` counts at ``c`` (``Gate::may_count``).
bool counts_at(Computer& c, const std::string& library, const std::string& machine, std::int64_t n)
{
    seventhslide::sync::Vouches vouches(c.store);
    vouches.refresh();
    return Gate(seventhslide::sync::read_members(c.store, library), &vouches).may_count(machine, n);
}

/// ``c``'s library, apart, taken as the others have it as its host does
/// (``link::SyncNode::refresh``): the move to machine id ``to`` first, then the
/// newest snapshot. The engine that syncs it from then on.
std::unique_ptr<SyncEngine> refreshed(Shared& s, Computer& c, const std::string& to)
{
    const auto newest = apart(s, c);
    REQUIRE(newest);
    CHECK(c.engine.sync(true, s.heard_by(c)).apart);
    const auto held = seventhslide::test::read_index(c.store, *newest).files;
    const Identity moved{to, c.me.computer, c.me.key};
    MemberLog(c.store, moved, s.library).move(c.machine, held.contains(c.machine) ? held.at(c.machine) : 0);
    REQUIRE(c.engine.refresh(to, *newest));
    CHECK(c.engine.taken_as_another());
    CHECK(c.engine.sync(true, s.heard_by(c)).apart);
    auto engine = std::make_unique<SyncEngine>(c.db, c.store, c.media, moved);
    count_as_gate(*engine, c.store, s.library);
    CHECK_FALSE(engine->taken_as_another());
    return engine;
}

/// The digest of each media file of ``c``, read from the disk.
seventhslide::signage::DigestOf digests_of(const Computer& c)
{
    return [&c](const std::string& path) -> std::optional<seventhslide::db::MediaDigest> {
        const auto hashes = seventhslide::sync::hash_media_file(c.media / path);
        if (!hashes) {
            return std::nullopt;
        }
        return seventhslide::db::MediaDigest{
            path, static_cast<std::int64_t>(std::filesystem::file_size(c.media / path)),
            seventhslide::sync::media_root(*hashes), std::nullopt};
    };
}

/// The edition of ``c``'s program ``uid`` for ``machine``.
seventhslide::signage::Edition edition_of(Computer& c, const std::string& library, const std::string& uid,
                                          const std::string& machine, std::int64_t part_bytes = 64)
{
    seventhslide::db::SignageRepository repo(c.db);
    for (const auto& row : repo.list_programs()) {
        if (row.uid == uid) {
            const auto content = seventhslide::signage::read_edition_content(c.db, row.id, machine);
            REQUIRE(content.has_value());
            return seventhslide::signage::make_edition(*content, library, machine, digests_of(c), part_bytes);
        }
    }
    FAIL("no such program");
    return {};
}

}  // namespace

TEST_CASE("Snapshots are newer by the change files they hold, then by the machine id that wrote them", "[sync]")
{
    using seventhslide::sync::older;
    CHECK(older({"zz", 3}, {"aa", 4}));
    CHECK_FALSE(older({"aa", 4}, {"zz", 3}));
    CHECK(older({"church", 4}, {machine_of("laptop"), 4}));
    CHECK_FALSE(older({machine_of("laptop"), 4}, {"church", 4}));
    CHECK_FALSE(older({machine_of("laptop"), 4}, {machine_of("laptop"), 4}));
}

TEST_CASE("A laptop away past the time old files go, with changes of its own, is apart from the church: the "
          "library goes on as the side holding more has it, nothing of either overwritten",
          "[sync][apart]")
{
    Shared s;
    s.settle();
    const auto shared_song = s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'");

    // Apart: each side changes the library, writes a snapshot and lets go of
    // its files. ``church_files`` and ``laptop_files`` decide whose holds more.
    const auto [church_files, laptop_files, carries_on] = GENERATE(table<int, int, std::string>(
        {{2, 1, "church"}, {1, 2, machine_of("laptop")}, {1, 1, machine_of("laptop")}}));
    CAPTURE(church_files, laptop_files);
    s.link.computers = {&s.church};
    for (int i = 0; i < church_files; ++i) {
        add_song(s, s.church, "Church " + std::to_string(i));
    }
    snapshot_and_let_go(s, s.church);
    s.link.computers = {&s.laptop};
    for (int i = 0; i < laptop_files; ++i) {
        add_song(s, s.laptop, "Laptop " + std::to_string(i));
    }
    snapshot_and_let_go(s, s.laptop);
    CHECK_FALSE(apart(s, s.church));
    CHECK_FALSE(apart(s, s.laptop));

    // Back together. Two snapshots holding as many files are told apart by
    // their machine ids, so each side fetches the same one, not neither.
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();
    auto& on = carries_on == "church" ? s.church : s.laptop;
    auto& off = carries_on == "church" ? s.laptop : s.church;
    CHECK_FALSE(apart(s, on));
    const auto at = apart(s, off);
    REQUIRE(at);
    CHECK(at->machine == on.machine);
    // Apart, each sync does nothing, and reads no snapshot again while what
    // it went by is the same.
    CHECK(off.engine.sync(true, s.heard_by(off)).apart);
    const auto reads = off.faults->calls(StoreOp::ReadSnapshot);
    CHECK(off.engine.sync(true, s.heard_by(off)).apart);
    CHECK(off.faults->calls(StoreOp::ReadSnapshot) == reads);

    // Changes made on the side apart and not sent go with what it sent: an
    // edit of a record the others have, and a record they never had.
    off.db.exec("UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'");
    off.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Unsent', '[V1]\nline')");
    const auto engine = refreshed(s, off, seventhslide::test::moving(off.me).machine);
    CHECK_FALSE(apart(s, off));
    engine->sync();
    s.link.all();
    s.sync(on);
    engine->sync();
    s.link.all();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    const auto theirs = on.machine == "church" ? "Church 0" : "Laptop 0";
    const auto mine = on.machine == "church" ? "Laptop 0" : "Church 0";
    CHECK(off.count("SELECT COUNT(*) FROM songs WHERE title = '" + std::string(theirs) + "'") == 1);
    CHECK(off.count("SELECT COUNT(*) FROM songs WHERE title = '" + std::string(mine) + "'") == 0);
    CHECK(off.count("SELECT COUNT(*) FROM songs WHERE title = 'Unsent'") == 0);
    CHECK(off.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == shared_song);

    // On the list, the id it left is off it, its files counting, and the new
    // one in its place.
    const auto members = s.members();
    CHECK(members.find(off.machine)->removed);
    REQUIRE(members.find(seventhslide::test::moving(off.me).machine) != nullptr);
    CHECK_FALSE(members.find(seventhslide::test::moving(off.me).machine)->removed);

    // From then on, what each changes reaches the other.
    off.db.exec("INSERT INTO songs (title, lyrics) VALUES ('After, apart', '[V1]\nline')");
    engine->sync();
    s.link.all();
    s.sync(on);
    on.db.exec("INSERT INTO songs (title, lyrics) VALUES ('After, on', '[V1]\nline')");
    s.sync(on);
    engine->sync();
    s.link.all();
    CHECK(on.count("SELECT COUNT(*) FROM songs WHERE title = 'After, apart'") == 1);
    CHECK(off.count("SELECT COUNT(*) FROM songs WHERE title = 'After, on'") == 1);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A church split in two for long: each computer of the side holding less is apart, the one holding "
          "only its partner's work too, and all four come together",
          "[sync][apart]")
{
    Shared s;
    Computer office("office", "Office");
    Computer pew("pew", "Pew");
    for (auto* c : {&office, &pew}) {
        s.add(*c);
        c->engine.join(s.library);
        s.sync(*c);
    }
    for (auto* c : {&s.church, &office, &s.laptop, &pew}) {
        s.sync(*c);
    }

    // The church and the office on one side, the laptop and the pew on the
    // other: the office and the laptop change the library, and each side's
    // computers let go of what both of them have.
    s.link.computers = {&s.church, &office};
    add_song(s, office, "Office 0");
    add_song(s, office, "Office 1");
    s.sync(s.church);
    snapshot_and_let_go(s, s.church);
    snapshot_and_let_go(s, office);
    s.link.computers = {&s.laptop, &pew};
    add_song(s, s.laptop, "Laptop 0");
    s.sync(pew);
    snapshot_and_let_go(s, s.laptop);
    snapshot_and_let_go(s, pew);

    s.link.computers = {&s.church, &office, &s.laptop, &pew};
    s.link.all();
    CHECK_FALSE(apart(s, s.church));
    CHECK_FALSE(apart(s, office));
    const auto laptop = apart(s, s.laptop);
    const auto at_pew = apart(s, pew);
    // The pew sent nothing of its own, but holds the laptop's work, which
    // the others never had: it is apart too.
    REQUIRE(laptop);
    REQUIRE(at_pew);

    const auto laptop_engine = refreshed(s, s.laptop, moved_machine_of("laptop"));
    const auto pew_engine = refreshed(s, pew, moved_machine_of("pew"));
    for (int round = 0; round < 2; ++round) {
        for (auto* c : {&s.church, &office}) {
            s.sync(*c);
        }
        laptop_engine->sync();
        pew_engine->sync();
        s.link.all();
    }
    for (auto* c : {&office, &s.laptop, &pew}) {
        seventhslide::test::check_same_records(s.church.db, c->db);
        CHECK(c->count("SELECT COUNT(*) FROM songs WHERE title = 'Office 1'") == 1);
        CHECK(c->count("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'") == 0);
        CHECK_FALSE(apart(s, *c));
    }
    pew.db.exec("INSERT INTO songs (title, lyrics) VALUES ('From the pew', '[V1]\nline')");
    pew_engine->sync();
    s.link.all();
    s.sync(office);
    CHECK(office.count("SELECT COUNT(*) FROM songs WHERE title = 'From the pew'") == 1);
}

TEST_CASE("A library whose move was written and whose taking then failed to commit is as it was, and is taken "
          "later under the id it moved to, with no move again",
          "[sync][apart]")
{
    Shared s;
    s.settle();
    s.link.computers = {&s.church};
    add_song(s, s.church, "Church 0");
    add_song(s, s.church, "Church 1");
    snapshot_and_let_go(s, s.church);
    s.link.computers = {&s.laptop};
    add_song(s, s.laptop, "Laptop 0");
    snapshot_and_let_go(s, s.laptop);
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();
    const auto newest = apart(s, s.laptop);
    REQUIRE(newest);
    const auto held = seventhslide::test::read_index(s.laptop.store, *newest).files;
    const Identity moved{moved_machine_of("laptop"), s.laptop.me.computer, s.laptop.me.key};

    // The move written, then a row the database refuses only as it commits.
    CHECK_THROWS(s.laptop.engine.refresh(moved_machine_of("laptop"), *newest, [&] {
        MemberLog(s.laptop.store, moved, s.library)
            .move(machine_of("laptop"), held.contains(machine_of("laptop")) ? held.at(machine_of("laptop")) : 0);
        s.laptop.db.exec("PRAGMA defer_foreign_keys = ON");
        s.laptop.db.exec("INSERT INTO service_items (service_id, order_num) VALUES (999999, 0)");
    }));
    CHECK(s.laptop.text("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'") == "1");
    CHECK(s.laptop.text("SELECT COUNT(*) FROM songs WHERE title = 'Church 1'") == "0");
    CHECK(s.laptop.text("SELECT COUNT(*) FROM service_items WHERE service_id = 999999") == "0");
    CHECK(s.laptop.engine.sends_as() == std::optional<std::string>(machine_of("laptop")));
    const auto read = seventhslide::sync::member_list(s.laptop.store, s.library);
    REQUIRE(read.now() != nullptr);
    CHECK(seventhslide::sync::moved_from(*read.now(), moved_machine_of("laptop"))
          == std::optional<std::string>(machine_of("laptop")));

    // As the id it moved to: apart, then taken, with no move again.
    SyncEngine engine(s.laptop.db, s.laptop.store, s.laptop.media, moved);
    count_as_gate(engine, s.laptop.store, s.library);
    CHECK(engine.taken_as_another());
    CHECK(engine.sync(true, s.heard_by(s.laptop)).apart);
    REQUIRE(engine.refresh(moved_machine_of("laptop"), *newest));
    CHECK_FALSE(engine.taken_as_another());
    CHECK(s.laptop.store.sequences(Numbered::Members, moved_machine_of("laptop")).size() == 1);
    CHECK(s.laptop.text("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'") == "0");
    CHECK(s.laptop.text("SELECT COUNT(*) FROM songs WHERE title = 'Church 1'") == "1");
}

TEST_CASE("Taken as the others have it, a computer's files past what the snapshot held count nowhere, and hold no "
          "snapshot due",
          "[sync][apart]")
{
    Shared s;
    s.settle();
    count_as_gate(s.church.engine, s.church.store, s.library);
    s.link.computers = {&s.church};
    add_song(s, s.church, "Church 0");
    add_song(s, s.church, "Church 1");
    snapshot_and_let_go(s, s.church);
    // The laptop's first file goes with its snapshot; two after it stay.
    s.link.computers = {&s.laptop};
    add_song(s, s.laptop, "Laptop 0");
    snapshot_and_let_go(s, s.laptop);
    add_song(s, s.laptop, "Laptop 1");
    add_song(s, s.laptop, "Laptop 2");

    // Back together, the church takes the two, which wait on the one gone.
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();
    REQUIRE(s.church.store.sequences(Numbered::Changes, machine_of("laptop")).size() == 2);
    const auto engine = refreshed(s, s.laptop, moved_machine_of("laptop"));
    engine->sync();
    s.link.all();
    for (std::int64_t n = 1; n <= 3; ++n) {
        CHECK_FALSE(counts_at(s.church, s.library, machine_of("laptop"), n));
        CHECK_FALSE(counts_at(s.laptop, s.library, machine_of("laptop"), n));
    }
    // They stay where they are, and no change at the church makes a snapshot
    // due by them.
    CHECK(s.church.store.sequences(Numbered::Changes, machine_of("laptop")).size() == 2);
    s.church.engine.set_snapshot_after(2);
    s.church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Church 2', '[V1]\nline')");
    const auto after = s.sync(s.church);
    CHECK(after.changes_sent > 0);
    CHECK_FALSE(after.snapshot_written);
    CHECK(s.church.store.snapshots().size() == 1);
}

TEST_CASE("What both computers of a side apart wrote on top of each other after the snapshot taken counts nowhere: "
          "neither keeps the other's counting",
          "[sync][apart]")
{
    Shared s;
    Computer office("office", "Office");
    Computer pew("pew", "Pew");
    for (auto* c : {&office, &pew}) {
        s.add(*c);
        c->engine.join(s.library);
        s.sync(*c);
    }
    for (auto* c : {&s.church, &office}) {
        count_as_gate(c->engine, c->store, s.library);
    }
    s.link.computers = {&s.church, &office};
    add_song(s, office, "Office 0");
    add_song(s, office, "Office 1");
    s.sync(s.church);
    snapshot_and_let_go(s, s.church);
    snapshot_and_let_go(s, office);
    // The laptop and the pew: a snapshot, then files on top of each other's.
    s.link.computers = {&s.laptop, &pew};
    add_song(s, s.laptop, "Laptop 0");
    s.sync(pew);
    snapshot_and_let_go(s, s.laptop);
    snapshot_and_let_go(s, pew);
    add_song(s, s.laptop, "Laptop 1");
    s.sync(pew);
    add_song(s, pew, "Pew 0");
    s.sync(s.laptop);
    add_song(s, s.laptop, "Laptop 2");
    REQUIRE(pew.change_file(machine_of("pew"), 1).seen.at(machine_of("laptop")) == 2);
    REQUIRE(s.laptop.change_file(machine_of("laptop"), 3).seen.at(machine_of("pew")) == 1);

    s.link.computers = {&s.church, &office, &s.laptop, &pew};
    s.link.all();
    const auto laptop = refreshed(s, s.laptop, moved_machine_of("laptop"));
    const auto at_pew = refreshed(s, pew, moved_machine_of("pew"));
    for (int round = 0; round < 2; ++round) {
        s.sync(s.church);
        s.sync(office);
        laptop->sync();
        at_pew->sync();
        s.link.all();
    }
    for (auto* c : {&s.church, &office, &s.laptop, &pew}) {
        INFO(c->machine);
        CHECK_FALSE(counts_at(*c, s.library, machine_of("laptop"), 2));
        CHECK_FALSE(counts_at(*c, s.library, machine_of("laptop"), 3));
        CHECK_FALSE(counts_at(*c, s.library, machine_of("pew"), 1));
        seventhslide::test::check_same_records(s.church.db, c->db);
        CHECK(c->count("SELECT COUNT(*) FROM songs WHERE title IN ('Laptop 1', 'Laptop 2', 'Pew 0')") == 0);
    }
}

TEST_CASE("A computer that let go of files the newest snapshot's writer holds fewer of is not apart when that writer "
          "said it has them",
          "[sync][apart]")
{
    Shared s;
    s.settle();
    // The laptop writes a snapshot before the church's last file reaches it,
    // and applies that file after: its snapshot is the newest, holding less
    // of the church's files than the laptop has.
    add_song(s, s.church, "Church 0");
    s.link.computers = {&s.church};
    add_song(s, s.church, "Church 1");
    s.link.computers = {&s.laptop};
    add_song(s, s.laptop, "Laptop 0");
    add_song(s, s.laptop, "Laptop 1");
    REQUIRE(s.laptop.engine.snapshot());
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();
    s.sync(s.laptop);
    // The church lets go of its files, the laptop having said it has them.
    const auto applied = seventhslide::db::SyncBookkeeping(s.church.db).applied();
    seventhslide::sync::let_go(s.church.store, {{{"church", applied.at("church")}}, {}, {}, {}});
    // Not having heard the laptop say what it applied, it would be apart.
    const auto newest = apart_in(s.church.store, "church", applied);
    REQUIRE(newest);
    CHECK(newest->machine == machine_of("laptop"));
    CHECK(seventhslide::test::read_index(s.church.store, *newest).files.at("church") < applied.at("church"));
    // What the laptop said over a connection rescues it.
    CHECK_FALSE(apart_in(s.church.store, "church", applied,
                         {{machine_of("laptop"),
                           {seventhslide::db::SyncBookkeeping(s.laptop.db).applied(), "2026-01-01T00:00:00Z"}}}));
}

TEST_CASE("A church in three parts for long: the two holding less are apart, and all three come together",
          "[sync][apart]")
{
    Shared s;
    Computer pew("pew", "Pew");
    s.add(pew);
    pew.engine.join(s.library);
    for (auto* c : {&pew, &s.church, &s.laptop, &pew}) {
        s.sync(*c);
    }
    const std::vector<std::pair<Computer*, int>> parts{{&s.church, 3}, {&s.laptop, 2}, {&pew, 1}};
    for (const auto& [c, songs] : parts) {
        s.link.computers = {c};
        for (int i = 0; i < songs; ++i) {
            add_song(s, *c, c->machine + " " + std::to_string(i));
        }
        snapshot_and_let_go(s, *c);
    }
    s.link.computers = {&s.church, &s.laptop, &pew};
    s.link.all();
    CHECK_FALSE(apart(s, s.church));
    REQUIRE(apart(s, s.laptop));
    REQUIRE(apart(s, pew));
    const auto laptop = refreshed(s, s.laptop, moved_machine_of("laptop"));
    const auto at_pew = refreshed(s, pew, moved_machine_of("pew"));
    for (int round = 0; round < 2; ++round) {
        s.sync(s.church);
        laptop->sync();
        at_pew->sync();
        s.link.all();
    }
    for (auto* c : {&s.laptop, &pew}) {
        seventhslide::test::check_same_records(s.church.db, c->db);
        CHECK(c->count("SELECT COUNT(*) FROM songs WHERE title = 'church 2'") == 1);
        CHECK(c->count("SELECT COUNT(*) FROM songs WHERE title LIKE 'laptop %' OR title LIKE 'pew %'") == 0);
    }
}

TEST_CASE("An editor stamping far more files of its own than it wrote hides only its own later files: the others "
          "catch up, keep what they have not sent, and go on",
          "[sync][apart]")
{
    Shared s;
    Computer office("office", "Office");
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    s.settle();
    // An edit on the laptop, not sent yet.
    s.laptop.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Laptop unsent', '[V1]\nline')");
    // The office's snapshot, as it is, but for a count of its own files far
    // past what it wrote, which it stamps: its word, which the gate takes.
    REQUIRE(office.engine.snapshot());
    const auto real = office.store.snapshots().back();
    auto snapshot = seventhslide::test::read_snapshot(office.store, real);
    constexpr std::int64_t k_claimed = 1'000'000;
    snapshot.files[machine_of("office")] = k_claimed;
    snapshot.stamps[machine_of("office")] = seventhslide::sync::stamp_file(office.me.key, s.library,
                                                                           machine_of("office"), k_claimed);
    std::int64_t count = 0;
    for (const auto& [machine, n] : snapshot.files) {
        count += n;
    }
    const SnapshotName name{machine_of("office"), count};
    seventhslide::test::write_snapshot(office.store, name, snapshot, office.me.key);
    s.link.refused.clear();
    s.link.all();
    const auto at_laptop = s.laptop.store.snapshots();
    REQUIRE(std::ranges::find(at_laptop, name) != at_laptop.end());

    const auto result = s.sync(s.laptop);
    CHECK(result.caught_up);
    CHECK_FALSE(result.apart);
    CHECK(seventhslide::db::SyncBookkeeping(s.laptop.db).applied().at(machine_of("office")) == k_claimed);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Laptop unsent'") == 1);
    // The church's next file comes through as ever, and the laptop's edit
    // reaches the church.
    add_song(s, s.church, "Church later");
    s.sync(s.laptop);
    s.sync(s.church);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Church later'") == 1);
    CHECK(s.church.count("SELECT COUNT(*) FROM songs WHERE title = 'Laptop unsent'") == 1);
}

TEST_CASE("A snapshot counting change files their computers did not stamp is refused at the gate, and the files "
          "after it still come",
          "[sync][apart]")
{
    Shared s;
    Computer office("office", "Office");
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    s.settle();
    // The laptop let go of the church's files, which its snapshot holds.
    snapshot_and_let_go(s, s.laptop);
    // The office writes snapshots counting files no computer has, and is
    // off: far more of the church's than there are, with the church's stamp
    // of its last real one; as many stamped by the office's own key in the
    // church's name; and those of a computer never on the list.
    const auto church_files = seventhslide::db::SyncBookkeeping(office.db).applied().at("church");
    const auto church_stamp = seventhslide::db::SyncBookkeeping(office.db).applied_stamps().at("church");
    REQUIRE(church_files > 0);
    std::vector<SnapshotName> made_up;
    const auto write = [&](std::map<std::string, std::int64_t> files, std::map<std::string, std::string> stamps) {
        seventhslide::test::Snapshot snapshot;
        snapshot.library = s.library;
        snapshot.machine = machine_of("office");
        snapshot.files = std::move(files);
        snapshot.stamps = std::move(stamps);
        std::int64_t count = 0;
        for (const auto& [machine, n] : snapshot.files) {
            count += n;
        }
        made_up.push_back({machine_of("office"), count});
        seventhslide::test::write_snapshot(office.store, made_up.back(), snapshot, office.me.key);
    };
    write({{"church", 1'000'000'000'000}}, {{"church", church_stamp}});
    write({{"church", 1'000'000'000'001}},
          {{"church", seventhslide::sync::stamp_file(office.me.key, s.library, "church", 1'000'000'000'001)}});
    write({{"church", church_files}, {"ghost", 1'000'000'000'002}},
          {{"church", church_stamp},
           {"ghost", seventhslide::sync::stamp_file(office.me.key, s.library, "ghost", 1'000'000'000'002)}});
    s.link.refused.clear();
    s.link.all();
    for (const auto& name : made_up) {
        const auto at_laptop = s.laptop.store.snapshots();
        CHECK(std::ranges::find(at_laptop, name) == at_laptop.end());
        const auto at_church = s.church.store.snapshots();
        CHECK(std::ranges::find(at_church, name) == at_church.end());
    }
    CHECK(std::ranges::count_if(s.link.refused, [](const std::string& why) {
              return why.find("did not stamp them") != std::string::npos;
          })
          >= 2);
    s.link.computers = {&s.church, &s.laptop};

    CHECK_FALSE(apart(s, s.laptop));
    CHECK_FALSE(apart(s, s.church));
    const auto result = s.sync(s.laptop);
    CHECK_FALSE(result.apart);
    CHECK_FALSE(result.caught_up);
    // The office is back with a change of its own: it is taken in.
    s.link.computers = {&s.church, &s.laptop, &office};
    add_song(s, office, "Office 0");
    s.sync(s.laptop);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Office 0'") == 1);
    CHECK(seventhslide::db::SyncBookkeeping(s.laptop.db).applied().at(machine_of("office")) == 1);
}

TEST_CASE("Two computers make one edition of a program from the same records, each for one machine",
          "[sync][signage][edition]")
{
    using seventhslide::signage::read_edition;
    Shared s;
    s.settle();
    seventhslide::db::SignageRepository church(s.church.db);
    const auto program = church.list_programs().front();
    // The laptop's own entry first: the same entries have other row ids there.
    {
        seventhslide::db::SignageRepository laptop(s.laptop.db);
        auto own = laptop.create_program(seventhslide::signage::new_program("Laptop's own", "UTC"));
        seventhslide::model::SignageEntry e;
        e.item_type = "image";
        e.data = {{"filename", "ab12.png"}, {"title", "Its own"}};
        (void)laptop.add_entry(own.id, e);
    }
    // A schedule long enough to be in several parts.
    for (int i = 0; i < 12; ++i) {
        seventhslide::model::SignageEntry e;
        e.item_type = "image";
        e.data = {{"filename", "ab12.png"}, {"title", "Lilies " + std::to_string(i)}};
        e.speed_ms = 8000;
        (void)church.add_entry(program.id, e);
    }
    s.settle();
    {
        seventhslide::db::SignageRepository laptop(s.laptop.db);
        const auto rows = laptop.list_programs();
        const auto at_laptop = std::ranges::find(rows, program.uid, &seventhslide::db::SignageProgramRow::uid);
        REQUIRE(at_laptop != rows.end());
        const auto there = laptop.list_entries(at_laptop->id);
        const auto here = church.list_entries(program.id);
        REQUIRE(there.size() == here.size());
        CHECK_FALSE(std::ranges::equal(there, here, {}, &seventhslide::model::SignageEntry::id,
                                       &seventhslide::model::SignageEntry::id));
    }

    const auto here = edition_of(s.church, s.library, program.uid, "lobby");
    const auto there = edition_of(s.laptop, s.library, program.uid, "lobby");
    CHECK(here.hash == there.hash);
    CHECK(here.parts == there.parts);
    CHECK(here.index.parts.size() > 3);
    // What it uses, by digest; nothing of the computer that made it.
    REQUIRE(here.index.files.size() == 1);
    CHECK(here.index.files.front().path == "images/ab12.png");
    CHECK_FALSE(here.index.files.front().version.has_value());
    const auto text = seventhslide::signage::edition_index_to_json(here.index).dump();
    CHECK(text.find("church") == std::string::npos);

    // Read back as it was made, its entries known by their uids.
    const auto read = read_edition(here.index, [&](const std::string& sha) { return here.parts.at(sha); });
    const auto made = *seventhslide::signage::read_edition_content(s.church.db, program.id, "lobby");
    CHECK(read.program.name == made.program.name);
    REQUIRE(read.program.entries.size() == made.program.entries.size());
    for (std::size_t i = 0; i < made.program.entries.size(); ++i) {
        CHECK(read.program.entries[i].uid == made.program.entries[i].uid);
        CHECK(read.program.entries[i].data == made.program.entries[i].data);
        CHECK(read.program.entries[i].id == seventhslide::signage::entry_id_of(made.program.entries[i].uid));
    }
    REQUIRE(read.program.outputs.size() == 1);
    CHECK(read.program.outputs.front().to_persist_dict() == made.program.outputs.front().to_persist_dict());
    CHECK(read.destinations == made.destinations);
    CHECK(read.sources == made.sources);
    CHECK(read.destinations.size() == 1);

    // Each machine its own destinations: another machine is sent none of
    // the lobby's.
    const auto hall = edition_of(s.church, s.library, program.uid, "hall");
    CHECK(hall.hash != here.hash);
    const auto hall_read = read_edition(hall.index, [&](const std::string& sha) { return hall.parts.at(sha); });
    CHECK(hall_read.destinations.empty());
    CHECK(hall_read.sources.empty());

    // An edit not sent yet is in what this computer would send, and changes
    // only the part it is in.
    auto entries = church.list_entries(program.id);
    church.set_entry_speed(entries.at(6).id, 9000);
    const auto edited = edition_of(s.church, s.library, program.uid, "lobby");
    CHECK(edited.hash != there.hash);
    std::size_t shared = 0;
    for (const auto& ref : edited.index.parts) {
        shared += here.parts.contains(ref.sha256) ? 1 : 0;
    }
    CHECK(shared + 2 >= edited.index.parts.size());
    const auto edited_read =
        read_edition(edited.index, [&](const std::string& sha) { return edited.parts.at(sha); });
    CHECK(edited_read.program.entries.at(6).speed_ms == 9000);

    // A part that is not what the index names is no edition.
    CHECK_THROWS_AS(read_edition(here.index, [&](const std::string&) { return std::string("{}"); }),
                    std::runtime_error);
    // Nor one of another schema.
    auto newer = seventhslide::signage::edition_index_to_json(here.index);
    newer["schema"] = seventhslide::db::k_schema_version + 1;
    CHECK_THROWS_AS(seventhslide::signage::edition_index_from_json(newer), std::runtime_error);
    CHECK(seventhslide::signage::edition_index_from_json(seventhslide::signage::edition_index_to_json(here.index))
          == here.index);
}

TEST_CASE("A change naming no record of a table that syncs is refused at the gate; a field is the engine's to find",
          "[sync][hardening]")
{
    Shared s;
    const auto song = s.church.text("SELECT uid FROM songs WHERE title = 'Amazing Grace'");
    const auto folder = s.church.text("SELECT uid FROM image_folders WHERE name = 'Easter'");
    // The laptop's first file, holding one change.
    const auto offered = [&](const std::string& table, const std::string& key,
                             int schema = seventhslide::db::k_schema_version) {
        seventhslide::sync::ChangeFile file;
        file.schema = schema;
        file.library = s.library;
        file.machine = machine_of("laptop");
        file.computer = "Laptop";
        file.sequence = 1;
        file.counter = 5;
        file.stamp = seventhslide::sync::stamp_file(s.laptop.me.key, s.library, machine_of("laptop"), 1);
        auto j = seventhslide::sync::change_file_to_json(file);
        j["changes"] = json::array({json{{"table", table},
                                         {"key", key},
                                         {"base", {{"title", nullptr}}},
                                         {"document", {{"title", "x"}, {"no_such_field", 1}}}}});
        return Gate(s.members()).read_change_file(machine_of("laptop"), 1, sealed(s.laptop.me, j));
    };
    const auto refused = Catch::Matchers::ContainsSubstring("names no record of a table that syncs");
    CHECK_THROWS_WITH(offered("nope", song), refused);
    CHECK_THROWS_WITH(offered("verses", song), refused);
    CHECK_THROWS_WITH(offered("sync_state", song), refused);
    CHECK_THROWS_WITH(offered("songs", "x"), refused);
    CHECK_THROWS_WITH(offered("songs", "ABCDEF0123456789ABCDEF0123456789"), refused);
    CHECK_THROWS_WITH(offered("image_files", "../x.png"), refused);
    CHECK_THROWS_WITH(offered("image_files", "C:x.png"), refused);
    CHECK_THROWS_WITH(offered("image_files", ""), refused);
    CHECK_THROWS_WITH(offered("image_folder_items", folder + "/../x.png"), refused);
    CHECK_THROWS_WITH(offered("image_folder_items", "x/ab12.png"), refused);
    CHECK_THROWS_WITH(offered("app_settings", "songs\nsort"), refused);
    CHECK_THROWS_WITH(offered("app_settings", std::string(seventhslide::db::k_longest_sync_key + 1, 'a')), refused);
    // As the tables name their records, whatever the fields: whether each is
    // one this library has is the engine's to find.
    CHECK_NOTHROW(offered("songs", song));
    CHECK_NOTHROW(offered("image_files", "ab12.png"));
    CHECK_NOTHROW(offered("image_folder_items", folder + "/ab12.png"));
    CHECK_NOTHROW(offered("app_settings", "songs_sort"));
    CHECK_NOTHROW(offered("outputs", "main"));
    // A file of an earlier schema may name a table dropped since, keyed as
    // anything; one this schema has, keyed as its records are.
    CHECK_NOTHROW(offered("nope", "x", seventhslide::db::k_schema_version - 1));
    CHECK_THROWS_WITH(offered("songs", "x", seventhslide::db::k_schema_version - 1), refused);
}

TEST_CASE("A snapshot's part holding a held change that is not one a change file could hold is refused",
          "[sync][hardening]")
{
    using seventhslide::sync::Change;
    const std::string item = "0123456789abcdef0123456789abcdef";
    auto change = seventhslide::sync::change_to_json(
        Change{"service_items", item, false, {{"service_id", std::nullopt}}, json{{"service_id", item}}, {}, {}});
    change["counter"] = 3;
    change["computer"] = "Church PC";
    const seventhslide::db::HeldChange good{"service_items", item, "church", 2, change};
    const auto part = [](const seventhslide::db::HeldChange& held) {
        std::pair<std::string, std::string> out;
        seventhslide::sync::PartWriter writer(
            [&](const seventhslide::sync::SnapshotPartRef& ref, std::string_view bytes) {
                out = {ref.sha256, std::string(bytes)};
            },
            seventhslide::sync::k_snapshot_part_bytes);
        writer.add(held);
        (void)writer.finish();
        return out;
    };
    const auto [sha, text] = part(good);
    CHECK_NOTHROW(Gate::snapshot_part(sha, text));

    auto bad = good;
    SECTION("a table that does not sync")
    {
        bad.table = "nope";
        bad.change["table"] = "nope";
    }
    SECTION("a key no record has")
    {
        bad.key = "../x";
        bad.change["key"] = "../x";
    }
    SECTION("held for another record than its own")
    {
        bad.change["key"] = std::string(32, 'f');
    }
    SECTION("a change that is none")
    {
        bad.change = "a change";
    }
    SECTION("a counter that is none")
    {
        bad.change["counter"] = "three";
    }
    SECTION("a computer's name that is not text")
    {
        bad.change["computer"] = 5;
    }
    SECTION("a computer's name longer than a computer may go by")
    {
        bad.change["computer"] = std::string(seventhslide::sync::k_longest_computer_name + 1, 'a');
    }
    const auto [bad_sha, bad_text] = part(bad);
    CHECK_THROWS_WITH(Gate::snapshot_part(bad_sha, bad_text), Catch::Matchers::ContainsSubstring("was refused"));
}

TEST_CASE("A file this computer cannot apply holds up only its writer's files, is said, and is applied once it can be",
          "[sync][hardening]")
{
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    s.church.db.exec("UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'");
    s.sync(s.church);
    // A snapshot of what the laptop has, and one due after three more files.
    s.sync(s.laptop);
    REQUIRE(s.snapshot(s.laptop));
    s.laptop.engine.set_snapshot_after(3);
    // The laptop's database refuses the office's first song, which its
    // second file comes after.
    s.laptop.db.exec("CREATE TRIGGER refuse_song BEFORE INSERT ON songs WHEN NEW.title = 'Refused' "
                     "BEGIN SELECT RAISE(ABORT, 'refused here'); END");
    add_song(s, office, "Refused");
    add_song(s, office, "After it");
    s.laptop.db.exec("INSERT INTO songs (title, lyrics) VALUES ('From the laptop', '[V1]\nline')");

    seventhslide::sync::SyncResult result;
    REQUIRE_NOTHROW(result = s.sync(s.laptop));
    REQUIRE(result.not_applied.size() == 1);
    CHECK(result.not_applied.front().machine == machine_of("office"));
    CHECK(result.not_applied.front().file == 1);
    CHECK_FALSE(result.not_applied.front().why.empty());
    CHECK_THAT(result.not_applied.front().detail, Catch::Matchers::ContainsSubstring("refused here"));
    CHECK(result.files_waiting == 2);
    // The files held up are none a snapshot would hold: none is due for them.
    CHECK_FALSE(result.snapshot_written);
    // The others' files are applied, and what changed here is sent.
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "B");
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title IN ('Refused', 'After it')") == 0);
    CHECK(result.changes_sent > 0);
    s.sync(s.church);
    CHECK(s.church.count("SELECT COUNT(*) FROM songs WHERE title = 'From the laptop'") == 1);

    // Tried again at each sync, and applied once it can be.
    CHECK(s.sync(s.laptop).not_applied.size() == 1);
    s.laptop.db.exec("DROP TRIGGER refuse_song");
    const auto later = s.sync(s.laptop);
    CHECK(later.not_applied.empty());
    CHECK(later.files_applied == 2);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title IN ('Refused', 'After it')") == 2);
    s.settle();
    s.sync(office);
    seventhslide::test::check_same_records(s.laptop.db, s.church.db);
    seventhslide::test::check_same_records(office.db, s.church.db);
}

TEST_CASE("A change against one made here, whose title is not text, is applied with its copy and holds up nothing",
          "[sync][hardening]")
{
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    // The church changes a song's words; the laptop changes them too before
    // it has the church's change, and the office changes something else.
    s.link.hidden = "church";
    s.church.db.exec("UPDATE songs SET lyrics = '[V1]\nchurch words' WHERE title = 'Amazing Grace'");
    REQUIRE(s.sync(s.church).changes_sent == 1);
    s.laptop.db.exec("UPDATE songs SET lyrics = '[V1]\nlaptop words' WHERE title = 'Amazing Grace'");
    office.db.exec("UPDATE services SET name = 'Vespers'");
    REQUIRE(s.sync(office).changes_sent == 1);
    // The church's file as it reaches the laptop: the song's title a number.
    const auto n = s.church.store.sequences(Numbered::Changes, "church").back();
    auto file = s.church.change_file("church", n);
    for (auto& change : file.changes) {
        if (change.table == "songs") {
            change.document["title"] = 42;
        }
    }
    s.laptop.store.write(Numbered::Changes, "church", n, written(s.church.me, file));

    seventhslide::sync::SyncResult result;
    REQUIRE_NOTHROW(result = s.laptop.engine.sync());
    CHECK(result.not_applied.empty());
    CHECK(result.files_applied == 2);
    // The laptop's words stand, to be sent; the church's are kept in a copy,
    // named as one whose song had no title.
    CHECK(s.laptop.text("SELECT lyrics FROM songs WHERE title = 'Amazing Grace'") == "[V1]\nlaptop words");
    CHECK(s.laptop.text("SELECT title || '|' || lyrics FROM songs WHERE title LIKE '%(from %'")
          == " (from Church PC)|[V1]\nchurch words");
    CHECK(s.laptop.text("SELECT name FROM services") == "Vespers");
}

TEST_CASE("A step that throws for a JSON value of the wrong kind is not applied, and is said",
          "[sync][hardening]")
{
    const auto refused = seventhslide::sync::not_applicable([] { (void)json(42).get<std::string>(); });
    REQUIRE(refused.has_value());
    CHECK_THAT(refused->why, Catch::Matchers::ContainsSubstring("could not be read"));
    CHECK_THAT(refused->detail, Catch::Matchers::ContainsSubstring("type_error"));
}

TEST_CASE("A change file of an earlier schema is applied without what this schema has not, and one of this schema "
          "with a field it has not waits",
          "[sync][hardening]")
{
    Shared s;
    seventhslide::sync::ChangeFile file;
    file.library = s.library;
    file.machine = machine_of("office");
    file.computer = "Office";
    file.sequence = 1;
    file.counter = 3;
    seventhslide::sync::Change song;
    song.table = "songs";
    song.key = std::string(32, 'a');
    song.document = {{"title", "Before a column went"}, {"lyrics", "[V1]\nline"}, {"no_such_field", 1}};
    for (const auto& [field, value] : song.document.items()) {
        song.base.emplace(field, std::nullopt);
    }
    seventhslide::sync::Change dropped{"no_such_table", "x", false, {}, json::object(), {}, {}};
    const auto offer = [&] {
        s.laptop.store.write(Numbered::Changes, machine_of("office"), 1,
                             written(identity("office"), file));
        seventhslide::sync::SyncResult result;
        REQUIRE_NOTHROW(result = s.sync(s.laptop));
        return result;
    };
    SECTION("an earlier schema")
    {
        file.schema = seventhslide::db::k_schema_version - 1;
        file.changes = {dropped, song};
        const auto result = offer();
        CHECK(result.not_applied.empty());
        CHECK(result.files_applied == 1);
        CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Before a column went'") == 1);
    }
    SECTION("this schema")
    {
        file.changes = {song};
        const auto result = offer();
        REQUIRE(result.not_applied.size() == 1);
        CHECK_THAT(result.not_applied.front().why, Catch::Matchers::ContainsSubstring("songs has no field no_such_field"));
        CHECK(result.files_applied == 0);
        CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Before a column went'") == 0);
        CHECK(s.laptop.store.sequences(Numbered::Changes, machine_of("office")) == std::vector<std::int64_t>{1});
    }
}

namespace {

/// The laptop away while the church changes a song, writes a snapshot and
/// lets go of the files it holds: back, the laptop is to catch up from it.
/// The snapshot.
SnapshotName away_past_a_snapshot(Shared& s)
{
    s.link.computers = {&s.church};
    s.church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    s.sync(s.church);
    REQUIRE(s.snapshot(s.church));
    const auto old = seventhslide::sync::old_files(
        s.church.store, s.members(), "church", seventhslide::db::SyncBookkeeping(s.church.db).applied(),
        seventhslide::db::SyncBookkeeping(s.church.db).counter(),
        {{machine_of("laptop"), {{{"church", 1}}, "2026-01-01T00:00:00Z"}}}, "2026-06-01T00:00:00Z");
    REQUIRE(old.changes_through.contains("church"));
    seventhslide::sync::let_go(s.church.store, old);
    const auto all = s.church.store.snapshots();
    return *std::ranges::max_element(all, seventhslide::sync::older);
}

}  // namespace

TEST_CASE("A snapshot that cannot be caught up from is not, is said, and is tried again at the next sync",
          "[sync][catchup][hardening]")
{
    Shared s;
    away_past_a_snapshot(s);
    // The laptop's database refuses what catching up writes.
    s.laptop.db.exec("CREATE TRIGGER refuse_song BEFORE UPDATE ON songs BEGIN SELECT RAISE(ABORT, 'refused here'); END");
    s.laptop.db.exec("INSERT INTO services (name) VALUES ('Laptop service')");
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();

    seventhslide::sync::SyncResult back;
    REQUIRE_NOTHROW(back = s.sync(s.laptop));
    CHECK_FALSE(back.caught_up);
    REQUIRE(back.not_applied.size() == 1);
    CHECK_THAT(back.not_applied.front().why, Catch::Matchers::ContainsSubstring("could not be caught up from"));
    CHECK_THAT(back.not_applied.front().detail, Catch::Matchers::ContainsSubstring("refused here"));
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") != "D");
    CHECK(back.changes_sent > 0);
    s.sync(s.church);
    CHECK(s.church.count("SELECT COUNT(*) FROM services WHERE name = 'Laptop service'") == 1);

    // What this computer's database refused may go through once it changes.
    s.laptop.db.exec("DROP TRIGGER refuse_song");
    const auto again = s.sync(s.laptop);
    CHECK(again.caught_up);
    CHECK(again.not_applied.empty());
    CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "D");
}

TEST_CASE("A snapshot holding a version later than its counter is said, and stays, neither taken nor fetched again",
          "[sync][catchup][hardening]")
{
    Shared s;
    const auto name = away_past_a_snapshot(s);
    // The one the laptop has under that name says it holds no change later
    // than its first.
    auto forged = s.church.snapshot(name);
    forged.counter = 1;
    seventhslide::test::write_snapshot(s.laptop.store, name, forged, s.church.me.key);
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();

    // Said at each sync, worked out once: as written, it would fail the same
    // way again.
    int parts_read = 0;
    const int reading = s.laptop.faults->add(
        {.ops = {StoreOp::ReadPart}, .before = [&](StoreOp, const std::string&) { ++parts_read; }});
    for (int sync = 0; sync < 2; ++sync) {
        INFO(sync);
        const auto back = s.sync(s.laptop);
        CHECK_FALSE(back.caught_up);
        REQUIRE(back.not_applied.size() == 1);
        CHECK_THAT(back.not_applied.front().why, Catch::Matchers::ContainsSubstring("later than any change file"));
        CHECK_FALSE(back.snapshot_written);
        // Whole as it was written: not set aside, so not fetched again.
        const auto here = s.laptop.store.snapshots();
        CHECK(std::ranges::find(here, name) != here.end());
        CHECK_FALSE(std::filesystem::exists(s.laptop.root.path / "sync" / "damaged"));
        if (sync == 0) {
            CHECK(parts_read > 0);
            parts_read = 0;
        } else {
            CHECK(parts_read == 0);
        }
    }
    s.laptop.faults->remove(reading);
    // The engine made anew works it out again.
    SyncEngine anew(s.laptop.db, s.laptop.store, s.laptop.media, s.laptop.me);
    CHECK(anew.sync(true, s.heard_by(s.laptop)).not_applied.size() == 1);
}

TEST_CASE("Joining passes over a snapshot no computer can take for the next-newest, which it takes",
          "[sync][hardening]")
{
    Shared s;
    REQUIRE(s.snapshot(s.church));
    const auto older_one = s.church.store.snapshots().front();
    s.church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    s.sync(s.church);
    REQUIRE(s.snapshot(s.church));
    auto all = s.church.store.snapshots();
    const auto newest = *std::ranges::max_element(all, seventhslide::sync::older);
    REQUIRE(newest != older_one);

    Computer pew{"pew"};
    seventhslide::test::write_snapshot(pew.store, older_one, s.church.snapshot(older_one), s.church.me.key);
    // The newest, as no computer can take it: counted far past any counter,
    // or holding a version later than its counter.
    auto forged = s.church.snapshot(newest);
    forged.counter = GENERATE(seventhslide::sync::k_max_counter - 1, std::int64_t{1});
    CAPTURE(forged.counter);
    seventhslide::test::write_snapshot(pew.store, newest, forged, s.church.me.key);

    REQUIRE_NOTHROW(pew.engine.join(s.library));
    CHECK(pew.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "G");
    CHECK(seventhslide::db::SyncBookkeeping(pew.db).applied().at("church") == older_one.files);
    // It stays: whole, as its writer wrote it.
    all = pew.store.snapshots();
    CHECK(std::ranges::find(all, newest) != all.end());
}

TEST_CASE("A change file or snapshot counted far past any counter here is not taken, and the rest syncs",
          "[sync][hardening]")
{
    using Catch::Matchers::ContainsSubstring;
    Shared s;
    const auto counter_here = [](Computer& c) { return seventhslide::db::SyncBookkeeping(c.db).counter(); };
    SECTION("a change file")
    {
        Computer office{"office", "Office"};
        s.add(office);
        // The office's first file, counted at the ceiling: every computer
        // taking it could write no file after it.
        seventhslide::sync::ChangeFile file;
        file.library = s.library;
        file.machine = machine_of("office");
        file.computer = "Office";
        file.sequence = 1;
        file.counter = seventhslide::sync::k_max_counter - 1;
        file.seen = {{"church", 1}};
        seventhslide::sync::Change song;
        song.table = "songs";
        song.key = std::string(32, 'c');
        song.document = {{"title", "Ceiling"}, {"lyrics", "[V1]\nline"}};
        for (const auto& [field, value] : song.document.items()) {
            song.base.emplace(field, std::nullopt);
        }
        file.changes = {song};
        office.store.write(Numbered::Changes, machine_of("office"), 1,
                           written(office.me, file));
        s.link.all();
        REQUIRE(s.laptop.store.sequences(Numbered::Changes, machine_of("office")) == std::vector<std::int64_t>{1});

        const auto at_church = s.sync(s.church);
        REQUIRE(at_church.not_applied.size() == 1);
        CHECK(at_church.not_applied.front().machine == machine_of("office"));
        CHECK_THAT(at_church.not_applied.front().why, ContainsSubstring("far past"));
        s.church.db.exec("UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'");
        s.sync(s.church);
        const auto at_laptop = s.sync(s.laptop);
        CHECK(at_laptop.not_applied.size() == 1);
        CHECK(s.laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "B");
        CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Ceiling'") == 0);
        CHECK(counter_here(s.laptop) < seventhslide::sync::k_counter_leap);
        s.laptop.db.exec("UPDATE songs SET key = 'C' WHERE title = 'It Is Well'");
        s.sync(s.laptop);
        s.sync(s.church);
        CHECK(s.church.text("SELECT key FROM songs WHERE title = 'It Is Well'") == "C");
    }
    SECTION("a snapshot to catch up from")
    {
        const auto name = away_past_a_snapshot(s);
        // The one the laptop has under that name is counted at the ceiling.
        auto forged = s.church.snapshot(name);
        forged.counter = seventhslide::sync::k_max_counter - 1;
        seventhslide::test::write_snapshot(s.laptop.store, name, forged, s.church.me.key);
        s.link.computers = {&s.church, &s.laptop};
        s.link.all();
        const auto back = s.sync(s.laptop);
        CHECK_FALSE(back.caught_up);
        REQUIRE(back.not_applied.size() == 1);
        CHECK_THAT(back.not_applied.front().why, ContainsSubstring("far past"));
        CHECK(counter_here(s.laptop) < seventhslide::sync::k_counter_leap);
        // Nor are the files it holds let go of by it.
        const auto old = seventhslide::sync::old_files(
            s.laptop.store, s.members(), machine_of("laptop"), seventhslide::db::SyncBookkeeping(s.laptop.db).applied(),
            counter_here(s.laptop), {{"church", {seventhslide::db::SyncBookkeeping(s.church.db).applied(), k_much_later}}},
            k_much_later);
        CHECK(old.changes_through.empty());
    }
    SECTION("a snapshot to join from")
    {
        REQUIRE(s.snapshot(s.church));
        const auto all = s.church.store.snapshots();
        const auto name = *std::ranges::max_element(all, seventhslide::sync::older);
        auto forged = s.church.snapshot(name);
        forged.counter = seventhslide::sync::k_max_counter - 1;
        Computer pew{"pew"};
        seventhslide::test::write_snapshot(pew.store, name, forged, s.church.me.key);
        CHECK_THROWS_WITH(pew.engine.join(s.library), ContainsSubstring("far past"));
        CHECK(counter_here(pew) == 0);
    }
}

TEST_CASE("A held change that cannot be applied stays held, is said, and gets through once it can", "[sync][hardening]")
{
    Shared s;
    send_from_office(s, 1, {new_page()});
    REQUIRE(s.sync(s.laptop).held.size() == 1);
    // The laptop's database refuses the page once its folder is here.
    s.laptop.db.exec("CREATE TRIGGER refuse_page BEFORE INSERT ON web_pages WHEN NEW.name = 'Prayer wall' "
                     "BEGIN SELECT RAISE(ABORT, 'refused here'); END");
    send_from_office(s, 2, {new_folder()});
    seventhslide::sync::SyncResult result;
    REQUIRE_NOTHROW(result = s.sync(s.laptop));
    // The file that brought the folder is applied all the same.
    CHECK(result.files_applied == 1);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM web_folders WHERE name = 'Lobby'") == 1);
    CHECK(result.held == std::vector<std::string>{"web_pages " + k_new_page});
    REQUIRE(result.not_applied.size() == 1);
    CHECK_THAT(result.not_applied.front().why, Catch::Matchers::ContainsSubstring("web_pages " + k_new_page));
    CHECK_THAT(result.not_applied.front().detail, Catch::Matchers::ContainsSubstring("refused here"));

    s.laptop.db.exec("DROP TRIGGER refuse_page");
    const auto later = s.sync(s.laptop);
    CHECK(later.held.empty());
    CHECK(later.not_applied.empty());
    CHECK(s.laptop.count("SELECT COUNT(*) FROM web_pages WHERE name = 'Prayer wall'") == 1);
}

TEST_CASE("A delete of an earlier schema goes through, though it and what it saw name a field dropped since",
          "[sync][hardening]")
{
    Shared s;
    seventhslide::db::SyncBookkeeping book(s.laptop.db);
    const auto song = s.laptop.text("SELECT uid FROM songs WHERE title = 'It Is Well'");
    const auto profile = s.laptop.text("SELECT uid FROM style_profiles");
    const auto song_copy = book.shared("songs", song);
    const auto profile_copy = book.shared("style_profiles", profile);
    REQUIRE(song_copy);
    REQUIRE(profile_copy);
    // As the deleting computer had them: every field, and one dropped since.
    const seventhslide::db::SyncVersion dropped{1, machine_of("office")};
    seventhslide::sync::Change gone;
    gone.table = "songs";
    gone.key = song;
    gone.deleted = true;
    for (const auto& [field, version] : song_copy->versions) {
        gone.base.emplace(field, version);
    }
    gone.base.emplace("no_such_field", dropped);
    auto profile_versions = profile_copy->versions;
    profile_versions.emplace("no_such_field", dropped);
    gone.referrers = {{"style_profiles", profile, profile_versions}};
    seventhslide::sync::ChangeFile file;
    file.schema = seventhslide::db::k_schema_version - 1;
    file.library = s.library;
    file.machine = machine_of("office");
    file.computer = "Office";
    file.sequence = 1;
    file.counter = book.counter() + 1;
    file.seen = book.applied();
    file.changes = {gone};
    s.laptop.store.write(Numbered::Changes, machine_of("office"), 1,
                         written(identity("office"), file));

    const auto result = s.sync(s.laptop);
    CHECK(result.not_applied.empty());
    CHECK(result.files_applied == 1);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'It Is Well'") == 0);
}

TEST_CASE("A snapshot of an earlier schema is joined from without the fields dropped since, its held changes too",
          "[sync][hardening]")
{
    Shared s;
    REQUIRE(s.snapshot(s.church));
    const auto all = s.church.store.snapshots();
    const auto name = *std::ranges::max_element(all, seventhslide::sync::older);
    auto snapshot = s.church.snapshot(name);
    snapshot.schema = seventhslide::db::k_schema_version - 1;
    const auto song = std::ranges::find_if(snapshot.records, [](const auto& r) { return r.table == "songs"; });
    REQUIRE(song != snapshot.records.end());
    REQUIRE(song->document);
    (*song->document)["no_such_field"] = 1;
    song->versions.emplace("no_such_field", seventhslide::db::SyncVersion{1, "church"});
    // A web page waiting for its folder, with a field dropped since.
    auto page = new_page();
    page.document["no_such_field"] = 1;
    page.base.emplace("no_such_field", std::nullopt);
    auto change = seventhslide::sync::change_to_json(page);
    change["counter"] = 1;
    change["computer"] = "Office";
    snapshot.held = {{"web_pages", k_new_page, machine_of("office"), 1, change}};

    Computer pew{"pew"};
    seventhslide::test::write_snapshot(pew.store, name, snapshot, s.church.me.key);
    REQUIRE_NOTHROW(pew.engine.join(s.library));
    CHECK(pew.count("SELECT COUNT(*) FROM songs WHERE uid = '" + song->key + "'") == 1);
    const auto held = seventhslide::db::SyncBookkeeping(pew.db).held();
    REQUIRE(held.size() == 1);
    CHECK_FALSE(held.front().change.at("document").contains("no_such_field"));
    CHECK_FALSE(held.front().change.at("base").contains("no_such_field"));
    CHECK(held.front().change.at("counter") == 1);
}

// Records naming one deleted since.

namespace {

/// A record deleted while others name it, which nothing marks: the entries
/// of a folder go with it, and the others name it in their JSON.
struct NamedRecord {
    std::string what;
    /// Adds it at ``c``, with what names it.
    std::function<void(Computer& c)> add;
    /// Deletes it at ``c``, as the app does.
    std::function<void(Computer& c)> remove;
    /// Changes a record that names it, or of the kind that does, otherwise.
    std::function<void(Database& db)> change_namer;
    /// Its table, and that of what names it.
    std::string table;
    std::string named_in;
};

std::int64_t id_of(Computer& c, const std::string& table, const std::string& name)
{
    return c.count("SELECT id FROM " + table + " WHERE name = '" + name + "'");
}

/// Delete ``kind``'s folder ``id`` at ``c`` with its files, as
/// ``MediaController::delete_folder`` does.
void delete_media_folder(Computer& c, seventhslide::db::MediaKind kind, std::int64_t id)
{
    seventhslide::test::delete_media_folder(c.db, c.media, kind, id);
}

void move_naming_item(Database& db)
{
    db.exec("UPDATE service_items SET order_num = 8 WHERE order_num IN (7, 8)");
}

std::vector<NamedRecord> named_records()
{
    using seventhslide::db::MediaKind;
    using seventhslide::db::MediaRepository;
    return {
        {"a media folder holding files",
         [](Computer& c) {
             MediaRepository media(c.db);
             const auto id = media.folders(MediaKind::Audio).create("Postludes");
             media.upsert_file(MediaKind::Audio, "gh78.mp3", "Postlude");
             c.put_file("audio/gh78.mp3", "postlude");
             (void)media.add_folder_item(MediaKind::Audio, id, "gh78.mp3");
             // One filed elsewhere too, whose file stays.
             (void)media.add_folder_item(MediaKind::Audio, id, "ef56.mp3");
         },
         [](Computer& c) { delete_media_folder(c, MediaKind::Audio, id_of(c, "audio_folders", "Postludes")); },
         // The entry that stays, in a folder that does.
         [](Database& db) { db.exec("UPDATE audio_folder_items SET sort_order = 9 WHERE filename = 'ef56.mp3'"); },
         "audio_folders", "audio_folder_items"},
        {"a signage program played on a machine",
         [](Computer& c) {
             seventhslide::db::SignageRepository signage(c.db);
             const auto made = signage.create_program(seventhslide::signage::new_program("Cafe", "UTC"));
             signage.set_routes(made.id, "lobby", {{"d1", made.outputs.front().id}});
             signage.set_source(made.id, "lobby", "ndi:CAM (1)", {{"kind", "device"}, {"name", "USB Camera"}});
         },
         [](Computer& c) {
             REQUIRE(seventhslide::db::SignageRepository(c.db).delete_program(id_of(c, "signage_programs", "Cafe")));
         },
         // Where another, which stays, is played.
         [](Database& db) {
             db.exec("UPDATE signage_routes SET destination = 'd9' "
                     "WHERE program_id IN (SELECT id FROM signage_programs WHERE name <> 'Cafe')");
         },
         "signage_programs", "signage_routes"},
        {"an item of another service that plays one",
         [](Computer& c) {
             c.db.exec("INSERT INTO services (name) VALUES ('Vespers')");
             c.db.exec("INSERT INTO service_items (service_id, order_num, item_type) "
                       "SELECT id, 1, 'header' FROM services WHERE name = 'Vespers'");
             const auto item = c.text("SELECT MAX(id) FROM service_items");
             c.db.exec("INSERT INTO service_items (service_id, order_num, item_type, data) SELECT id, 7, 'header', "
                       "'{\"actions\":[{\"play\":" + item + "}]}' FROM services WHERE name = 'Sabbath'");
         },
         [](Computer& c) {
             REQUIRE(seventhslide::db::ServiceRepository(c.db).delete_service(id_of(c, "services", "Vespers")));
         },
         move_naming_item, "service_items", "service_items"},
        {"a song a style profile names",
         [](Computer& c) {
             seventhslide::model::Song song;
             song.title = "Nearer My God";
             song.lyrics = "[V1]\nline";
             const auto id = std::to_string(seventhslide::db::SongRepository(c.db).insert(song));
             c.db.exec(R"(INSERT INTO style_profiles (name, data) VALUES ('Evening',
                 '{"songs":{")" + id + R"(":{"main":"t1"}},"song_verse_orders":{")" + id + R"(":"V1"}}'))");
         },
         [](Computer& c) {
             REQUIRE(seventhslide::db::SongRepository(c.db).remove(
                 c.count("SELECT id FROM songs WHERE title = 'Nearer My God'")));
         },
         [](Database& db) { db.exec("UPDATE style_profiles SET sort_order = 5 WHERE name = 'Evening'"); }, "songs",
         "style_profiles"},
    };
}

/// ``c``'s shared copies of ``named.named_in`` that name a record of
/// ``named.table`` shared as deleted.
int naming_deleted(Computer& c, const NamedRecord& named)
{
    seventhslide::db::SyncBookkeeping book(c.db);
    int out = 0;
    for (const auto& key : book.shared_keys(named.named_in)) {
        const auto shared = book.shared(named.named_in, key);
        if (!shared || !shared->document) {
            continue;
        }
        const auto names = seventhslide::db::names_in(named.named_in, key, *shared->document);
        out += std::ranges::any_of(names, [&](const std::string& name) {
            const auto target = book.shared(named.table, name);
            return target && !target->document && !target->versions.empty();
        });
    }
    return out;
}

/// ``c`` has nothing to send, holds nothing, and has ``other``'s records.
void check_took(Shared& s, Computer& c, SyncEngine& engine, Computer& other)
{
    const auto result = engine.sync(true, s.heard_by(c));
    CHECK(result.changes_sent == 0);
    CHECK(result.not_applied.empty());
    CHECK(result.held.empty());
    CHECK(seventhslide::db::marked_records(c.db).empty());
    seventhslide::test::check_same_records(other.db, c.db);
}

/// ``c``'s shared copies of the entries of ``named``, if it holds any
/// (``holders_of``), and those put back after its delete, as a SeventhSlide
/// that sends none of their deletes leaves them.
using Entries = std::map<std::string, seventhslide::db::SharedCopy>;
Entries entries_of(Computer& c, const NamedRecord& named)
{
    Entries out;
    if (seventhslide::db::is_entry(named.named_in)) {
        seventhslide::db::SyncBookkeeping book(c.db);
        for (const auto& key : book.shared_keys(named.named_in)) {
            out.emplace(key, *book.shared(named.named_in, key));
        }
    }
    return out;
}
void leave_shared(Computer& c, const NamedRecord& named, const Entries& entries)
{
    for (const auto& [key, copy] : entries) {
        seventhslide::db::SyncBookkeeping(c.db).set_shared(named.named_in, key, copy);
    }
}

/// The church deletes ``named`` once the laptop has it, and both have the
/// delete.
void delete_everywhere(Shared& s, const NamedRecord& named)
{
    named.add(s.church);
    s.settle();
    const auto entries = entries_of(s.church, named);
    named.remove(s.church);
    s.settle();
    leave_shared(s.church, named, entries);
    leave_shared(s.laptop, named, entries);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    REQUIRE(naming_deleted(s.church, named) > 0);
    REQUIRE(naming_deleted(s.laptop, named) > 0);
}

}  // namespace

TEST_CASE("A computer joins from a snapshot holding records that name one deleted, and has what the others have",
          "[sync][tombstones]")
{
    const auto named = GENERATE(from_range(named_records()));
    CAPTURE(named.what);
    Shared s;
    delete_everywhere(s, named);
    snapshot_and_let_go(s, s.church);
    REQUIRE(s.church.store.sequences(Numbered::Changes, "church").empty());

    s.link.computers = {&s.church};
    Computer office{"office", "Office"};
    s.add(office);
    REQUIRE_NOTHROW(office.engine.join(s.library));
    check_took(s, office, office.engine, s.church);
    CHECK(naming_deleted(office, named) == naming_deleted(s.church, named));

    // It changes what names it, as any computer may, and they agree.
    s.link.computers = {&s.church, &s.laptop, &office};
    s.link.all();
    named.change_namer(office.db);
    s.sync(office);
    s.settle();
    s.sync(office);
    seventhslide::test::check_same_records(s.church.db, office.db);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A computer that has a delete catches up from a snapshot holding records that name the one deleted",
          "[sync][catchup][tombstones]")
{
    const auto named = GENERATE(from_range(named_records()));
    CAPTURE(named.what);
    Shared s;
    delete_everywhere(s, named);
    away_while(s, [&] { s.church.db.exec("UPDATE services SET name = 'Evening worship'"); },
               seventhslide::sync::k_snapshot_part_bytes);
    REQUIRE(s.laptop.engine.sync(true, s.heard_by(s.laptop)).caught_up);
    check_took(s, s.laptop, s.laptop.engine, s.church);
    CHECK(s.laptop.text("SELECT name FROM services WHERE id = 1") == "Evening worship");

    // Again: what names the one deleted is as the snapshot has it, or is
    // taken without it once more.
    const auto naming = naming_deleted(s.laptop, named);
    away_while(s, [&] { s.church.db.exec("UPDATE services SET name = 'Morning worship'"); },
               seventhslide::sync::k_snapshot_part_bytes);
    REQUIRE(s.laptop.engine.sync(true, s.heard_by(s.laptop)).caught_up);
    check_took(s, s.laptop, s.laptop.engine, s.church);
    CHECK(s.laptop.text("SELECT name FROM services WHERE id = 1") == "Morning worship");
    CHECK(naming_deleted(s.laptop, named) == naming);
}

TEST_CASE("A computer away while a record was added, named and deleted catches up from the snapshot",
          "[sync][catchup][tombstones]")
{
    const auto named = GENERATE(from_range(named_records()));
    CAPTURE(named.what);
    Shared s;
    away_while(
        s,
        [&] {
            named.add(s.church);
            s.sync(s.church);
            const auto entries = entries_of(s.church, named);
            named.remove(s.church);
            s.sync(s.church);
            leave_shared(s.church, named, entries);
        },
        GENERATE(seventhslide::sync::k_snapshot_part_bytes, std::int64_t{64}));
    REQUIRE(naming_deleted(s.church, named) > 0);
    REQUIRE(s.laptop.engine.sync(true, s.heard_by(s.laptop)).caught_up);
    check_took(s, s.laptop, s.laptop.engine, s.church);
}

TEST_CASE("What names a record deleted, changed here and not sent, is kept through catching up",
          "[sync][catchup][tombstones]")
{
    const auto named = GENERATE(from_range(named_records()));
    CAPTURE(named.what);
    Shared s(true);
    delete_everywhere(s, named);
    away_while(s, [&] { s.church.db.exec("UPDATE services SET name = 'Evening worship'"); },
               seventhslide::sync::k_snapshot_part_bytes);
    // In the window, once what was unsent has gone.
    auto window = Database::open_file(s.laptop.db.path());
    bool changed = false;
    const int reading = s.laptop.faults->add({.ops = {StoreOp::ReadPart}, .before = [&](StoreOp, const std::string&) {
                                                  if (!std::exchange(changed, true)) {
                                                      named.change_namer(window);
                                                  }
                                              }});
    REQUIRE(s.laptop.engine.sync(true, s.heard_by(s.laptop)).caught_up);
    s.laptop.faults->remove(reading);
    REQUIRE(changed);
    s.link.all();
    s.settle();
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.sync(s.laptop).changes_sent == 0);
    // It is everywhere: made again, it changes nothing.
    named.change_namer(s.church.db);
    REQUIRE_FALSE(seventhslide::db::marked_records(s.church.db).empty());
    CHECK(s.sync(s.church).changes_sent == 0);
}

TEST_CASE("A computer apart takes afresh a snapshot holding records that name one deleted",
          "[sync][apart][tombstones]")
{
    const auto named = GENERATE(from_range(named_records()));
    CAPTURE(named.what);
    Shared s;
    delete_everywhere(s, named);
    s.link.computers = {&s.church};
    add_song(s, s.church, "Church 0");
    add_song(s, s.church, "Church 1");
    snapshot_and_let_go(s, s.church);
    s.link.computers = {&s.laptop};
    add_song(s, s.laptop, "Laptop 0");
    snapshot_and_let_go(s, s.laptop);
    // What names it, changed here and not sent, is taken as the others have it.
    named.change_namer(s.laptop.db);
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();
    const auto engine = refreshed(s, s.laptop, moved_machine_of("laptop"));
    check_took(s, s.laptop, *engine, s.church);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM songs WHERE title = 'Laptop 0'") == 0);
}

TEST_CASE("A snapshot holding a record that names one neither in it nor deleted is refused", "[sync][tombstones]")
{
    using seventhslide::sync::SnapshotRecord;
    const auto named = GENERATE(from_range(named_records()));
    CAPTURE(named.what);
    Shared s;
    delete_everywhere(s, named);
    REQUIRE(s.snapshot(s.church));
    const auto name = s.church.store.snapshots().back();
    auto snapshot = s.church.snapshot(name);
    const auto deleted = [](const SnapshotRecord& r) { return !r.document; };
    REQUIRE(std::ranges::count_if(snapshot.records, deleted) > 0);
    SECTION("not in it")
    {
        std::erase_if(snapshot.records, deleted);
    }
    SECTION("in it as nothing: neither a record nor who deleted it")
    {
        for (auto& r : snapshot.records) {
            if (deleted(r)) {
                r.versions.clear();
            }
        }
    }
    Computer pew{"pew"};
    seventhslide::test::write_snapshot(pew.store, name, snapshot, identity(name.machine).key);
    CHECK_THROWS_WITH(pew.engine.join(snapshot.library),
                      Catch::Matchers::ContainsSubstring("could not be applied: ")
                          && Catch::Matchers::ContainsSubstring("needs a record it does not hold"));
    CHECK(pew.count("SELECT COUNT(*) FROM songs") == 0);
}

TEST_CASE("A snapshot holding a record that names one deleted and one never deleted, or no record at all, is refused",
          "[sync][tombstones]")
{
    const auto all = named_records();
    const auto named = *std::ranges::find(all, "service_items", &NamedRecord::table);
    Shared s;
    delete_everywhere(s, named);
    REQUIRE(s.snapshot(s.church));
    const auto name = s.church.store.snapshots().back();
    auto snapshot = s.church.snapshot(name);
    const auto item = std::ranges::find_if(snapshot.records, [](const auto& r) {
        return r.table == "service_items" && r.document && r.document->at("order_num") == 7;
    });
    REQUIRE(item != snapshot.records.end());
    auto data = json::parse(item->document->at("data").get<std::string>());
    REQUIRE(data.at("actions").size() == 1);
    REQUIRE(data.at("actions").at(0).at("play").is_string());
    // First as it is: only the item it plays is gone.
    {
        Computer pew{"pew"};
        seventhslide::test::write_snapshot(pew.store, name, snapshot, identity(name.machine).key);
        REQUIRE_NOTHROW(pew.engine.join(snapshot.library));
    }
    SECTION("one never deleted")
    {
        data["actions"].push_back({{"play", std::string(32, 'a')}});
    }
    SECTION("no record at all")
    {
        data["actions"].push_back({{"play", 5}});
    }
    (*item->document)["data"] = data.dump();
    Computer pew{"pew"};
    seventhslide::test::write_snapshot(pew.store, name, snapshot, identity(name.machine).key);
    CHECK_THROWS_WITH(pew.engine.join(snapshot.library),
                      Catch::Matchers::ContainsSubstring("needs a record it does not hold"));
}

TEST_CASE("A record in a snapshot that cannot be without one deleted is not added, and is kept as shared",
          "[sync][tombstones]")
{
    Shared s;
    s.church.db.exec("INSERT INTO services (name) VALUES ('Vespers')");
    const auto gone = s.church.text("SELECT uid FROM services WHERE name = 'Vespers'");
    s.settle();
    REQUIRE(seventhslide::db::ServiceRepository(s.church.db).delete_service(id_of(s.church, "services", "Vespers")));
    s.settle();
    REQUIRE(s.snapshot(s.church));
    const auto name = s.church.store.snapshots().back();
    auto snapshot = s.church.snapshot(name);
    const auto item = std::ranges::find_if(snapshot.records, [](const auto& r) {
        return r.table == "service_items" && r.document && r.document->at("order_num") == 1;
    });
    REQUIRE(item != snapshot.records.end());
    (*item->document)["service_id"] = gone;
    Computer pew{"pew"};
    seventhslide::test::write_snapshot(pew.store, name, snapshot, identity(name.machine).key);
    pew.engine.join(snapshot.library);
    CHECK_FALSE(seventhslide::db::record_exists(pew.db, "service_items", item->key));
    const auto shared = seventhslide::db::SyncBookkeeping(pew.db).shared("service_items", item->key);
    REQUIRE(shared);
    CHECK(shared->document == item->document);
    CHECK(shared->versions == item->versions);
    CHECK(pew.count("SELECT COUNT(*) FROM service_items") == 2);

    // Nor one that names it besides: without the service neither is here.
    const auto other = std::ranges::find_if(snapshot.records, [](const auto& r) {
        return r.table == "service_items" && r.document && r.document->at("order_num") == 2;
    });
    REQUIRE(other != snapshot.records.end());
    (*other->document)["service_id"] = gone;
    auto data = json::parse(other->document->at("data").get<std::string>());
    data["actions"] = json::array({json{{"play", item->key}}});
    (*other->document)["data"] = data.dump();
    Computer tablet{"tablet"};
    seventhslide::test::write_snapshot(tablet.store, name, snapshot, identity(name.machine).key);
    REQUIRE_NOTHROW(tablet.engine.join(snapshot.library));
    CHECK(tablet.count("SELECT COUNT(*) FROM service_items") == 1);
}

TEST_CASE("A record in a snapshot that names one deleted many times costs as one that names it once",
          "[sync][tombstones]")
{
    Shared s;
    const auto item = s.church.text("SELECT uid FROM service_items WHERE order_num = 0");
    REQUIRE(seventhslide::db::ServiceRepository(s.church.db)
                .remove_item(s.church.count("SELECT id FROM service_items WHERE order_num = 0")));
    s.settle();
    REQUIRE(s.snapshot(s.church));
    const auto name = s.church.store.snapshots().back();
    const auto prepared = [&](int times) {
        auto snapshot = s.church.snapshot(name);
        const auto namer = std::ranges::find_if(snapshot.records, [](const auto& r) {
            return r.table == "service_items" && r.document && r.document->at("order_num") == 2;
        });
        REQUIRE(namer != snapshot.records.end());
        const std::vector<json> list(static_cast<std::size_t>(times), json{{"play", item}});
        (*namer->document)["data"] = json{{"actions", list}}.dump();
        Computer pew{"pew"};
        seventhslide::test::write_snapshot(pew.store, name, snapshot, identity(name.machine).key);
        const auto before = pew.db.statements_prepared();
        pew.engine.join(snapshot.library);
        CHECK(pew.text("SELECT data FROM service_items WHERE order_num = 2") == R"({"actions":[]})");
        return pew.db.statements_prepared() - before;
    };
    CHECK(prepared(2000) == prepared(1));
}

TEST_CASE("Joining from a snapshot with many entries of folders deleted costs each the same", "[sync][tombstones]")
{
    const auto named = named_records().front();
    Shared s;
    delete_everywhere(s, named);
    REQUIRE(s.snapshot(s.church));
    const auto name = s.church.store.snapshots().back();
    const auto snapshot = s.church.snapshot(name);
    const auto entry = std::ranges::find_if(snapshot.records, [&](const auto& r) {
        return r.table == named.named_in && r.key.ends_with("/gh78.mp3");
    });
    REQUIRE(entry != snapshot.records.end());
    const auto folder = entry->key.substr(0, entry->key.find('/'));
    const auto prepared = [&](int entries) {
        auto many = snapshot;
        for (int i = 0; i < entries; ++i) {
            auto extra = *entry;
            extra.key = folder + "/" + std::to_string(i) + ".mp3";
            many.records.push_back(std::move(extra));
        }
        std::ranges::stable_sort(many.records, {}, [](const auto& r) {
            static const auto order = seventhslide::db::record_tables_in_order();
            return std::pair(std::ranges::find(order, r.table) - order.begin(), r.key);
        });
        Computer pew{"pew"};
        seventhslide::test::write_snapshot(pew.store, name, many, identity(name.machine).key);
        const auto before = pew.db.statements_prepared();
        pew.engine.join(many.library);
        CHECK(pew.count("SELECT COUNT(*) FROM sync_shared WHERE record_table = 'audio_folder_items' "
                        "AND document IS NOT NULL")
              == entries + 3);
        CHECK(pew.count("SELECT COUNT(*) FROM audio_folder_items") == 1);
        return pew.db.statements_prepared() - before;
    };
    const auto none = prepared(0);
    const auto few = prepared(1000) - none;
    CAPTURE(none, few);
    CHECK(few <= 4 * 1000);
    CHECK(prepared(20000) - none <= 20 * few);
}

// Moved out of what is deleted, or pointed elsewhere, before the delete.

namespace {

const std::string k_first_uid = "00000000000000000000000000000001";
const std::string k_last_uid = "fffffffffffffffffffffffffffffff1";
const std::string k_moved_uid = "88888888888888888888888888888888";

std::int64_t id_by_uid(Computer& c, const std::string& table, const std::string& uid)
{
    return c.count("SELECT id FROM " + table + " WHERE uid = '" + uid + "'");
}

void add_image_folder(Computer& c, const std::string& uid, const std::string& parent = {})
{
    c.db.exec("INSERT INTO image_folders (name, uid, parent_id) VALUES ('" + uid.substr(0, 4) + "', '" + uid
              + "', (SELECT id FROM image_folders WHERE uid = '" + parent + "'))");
}

/// A folder in folder ``parent`` at the church, with a picture, and a folder
/// in it with one: everyone has them.
void add_nested_folders(Shared& s, const std::string& parent)
{
    add_image_folder(s.church, parent);
    add_image_folder(s.church, k_moved_uid, parent);
    add_image_folder(s.church, "77777777777777777777777777777777", k_moved_uid);
    s.church.db.exec("INSERT INTO image_folder_items (folder_id, filename) SELECT id, 'ab12.png' FROM image_folders "
                     "WHERE uid IN ('" + k_moved_uid + "', '77777777777777777777777777777777')");
    s.settle();
}

/// The moved folder is at ``c`` in folder ``in``, with what it held, and
/// folder ``gone`` is not.
void check_moved_whole(Computer& c, const std::string& in, const std::string& gone)
{
    CAPTURE(c.machine);
    CHECK(c.text("SELECT coalesce((SELECT p.uid FROM image_folders f JOIN image_folders p ON p.id = f.parent_id "
                 "WHERE f.uid = '" + k_moved_uid + "'), 'none')")
          == (in.empty() ? "none" : in));
    CHECK(c.count("SELECT COUNT(*) FROM image_folders WHERE uid = '77777777777777777777777777777777'") == 1);
    CHECK(c.count("SELECT COUNT(*) FROM image_folder_items i JOIN image_folders f ON f.id = i.folder_id "
                  "WHERE f.uid IN ('" + k_moved_uid + "', '77777777777777777777777777777777')")
          == 2);
    CHECK(c.count("SELECT COUNT(*) FROM image_folders WHERE uid = '" + gone + "'") == 0);
}

/// Move the folder at ``c`` into ``in`` (the top when empty), and delete
/// ``from``.
void move_out_and_delete(Computer& c, const std::string& from, const std::string& in)
{
    using seventhslide::db::MediaKind;
    auto tree = seventhslide::db::MediaRepository(c.db).folders(MediaKind::Image);
    REQUIRE(tree.move(id_by_uid(c, "image_folders", k_moved_uid),
                      in.empty() ? std::nullopt : std::optional(id_by_uid(c, "image_folders", in))));
    delete_media_folder(c, MediaKind::Image, id_by_uid(c, "image_folders", from));
}

/// The church sends, its file's changes by table and key, the deletes among
/// them, when ``by_key``; as it sends them otherwise.
void send(Shared& s, bool by_key)
{
    REQUIRE(s.church.engine.sync().changes_sent > 0);
    if (by_key) {
        const auto n = s.church.store.sequences(Numbered::Changes, "church").back();
        auto file = s.church.change_file("church", n);
        std::ranges::sort(file.changes, {}, [](const seventhslide::sync::Change& c) {
            static const auto order = seventhslide::db::record_tables_in_order();
            return std::pair(std::ranges::find(order, c.table) - order.begin(), c.key);
        });
        s.laptop.store.write(Numbered::Changes, "church", n, written(s.church.me, std::move(file)));
    }
    s.link.all();
}

/// Songs of about ``bytes`` bytes in all at ``c``.
void add_lyrics(Computer& c, int bytes)
{
    c.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < " + std::to_string(bytes / 2000)
              + ") INSERT INTO songs (title, lyrics) SELECT 'Hymn ' || i, printf('%.*c', 1800, 'x') FROM n");
}

}  // namespace

TEST_CASE("A folder moved out of one deleted in the same send keeps its pictures and its folders", "[sync][moves]")
{
    Shared s;
    const auto parent = GENERATE(k_first_uid, k_last_uid);
    // Into a folder here before, one added in the same send (before and after
    // the moved one by key), or the top.
    const std::string added_before = "00000000000000000000000000000002";
    const std::string added_after = "fffffffffffffffffffffffffffffff2";
    const auto in = GENERATE_COPY(values<std::string>({added_before, added_after, ""}));
    const bool by_key = GENERATE(false, true);
    CAPTURE(parent, in, by_key);
    add_nested_folders(s, parent);
    if (!in.empty()) {
        add_image_folder(s.church, in);
    }
    move_out_and_delete(s.church, parent, in);
    send(s, by_key);
    const auto result = s.sync(s.laptop);
    CHECK(result.held.empty());
    CHECK(result.changes_sent == 0);
    s.sync(s.church);
    for (auto* c : {&s.church, &s.laptop}) {
        check_moved_whole(*c, in, parent);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A web page and a Freeform document moved out of a folder deleted in the same send stay where they went",
          "[sync][moves]")
{
    Shared s;
    seventhslide::db::WebPageRepository pages(s.church.db);
    seventhslide::db::FreeformRepository freeform(s.church.db);
    const auto screens = pages.folders().create("Announcements");
    const auto talks = freeform.folders().create("Talks");
    s.settle();
    REQUIRE(pages.move_item(s.church.count("SELECT id FROM web_pages"), screens));
    REQUIRE(pages.delete_folder_tree(id_of(s.church, "web_folders", "Screens")).empty());
    REQUIRE(freeform.move_item(s.church.count("SELECT id FROM freeform_items"), talks));
    REQUIRE(freeform.delete_folder_tree(id_of(s.church, "freeform_folders", "Sermons")).empty());
    s.sync(s.church);
    CHECK(s.sync(s.laptop).changes_sent == 0);
    s.sync(s.church);
    for (auto* c : {&s.church, &s.laptop}) {
        CHECK(c->text("SELECT f.name FROM web_pages p JOIN web_folders f ON f.id = p.folder_id") == "Announcements");
        CHECK(c->text("SELECT f.name FROM freeform_items i JOIN freeform_folders f ON f.id = i.folder_id") == "Talks");
        CHECK(c->count("SELECT COUNT(*) FROM freeform_items") == 1);  // no copy: no disagreement
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A folder deleted with the documents, the pages or the folders in it goes with them", "[sync][moves]")
{
    Shared s;
    seventhslide::db::WebPageRepository pages(s.church.db);
    seventhslide::db::FreeformRepository freeform(s.church.db);
    (void)pages.folders().create("Inner", id_of(s.church, "web_folders", "Screens"));
    const auto inner = freeform.folders().create("Inner", id_of(s.church, "freeform_folders", "Sermons"));
    REQUIRE(freeform.move_item(s.church.count("SELECT id FROM freeform_items"), inner));
    s.settle();
    REQUIRE(pages.delete_folder_tree(id_of(s.church, "web_folders", "Screens")).size() == 1);
    REQUIRE(freeform.delete_folder_tree(id_of(s.church, "freeform_folders", "Sermons")).size() == 1);
    send(s, GENERATE(false, true));
    CHECK(s.sync(s.laptop).changes_sent == 0);
    s.sync(s.church);
    for (auto* c : {&s.church, &s.laptop}) {
        for (const char* table : {"web_pages", "web_folders", "freeform_items", "freeform_folders"}) {
            CAPTURE(c->machine, table);
            CHECK(c->count("SELECT COUNT(*) FROM " + std::string(table)) == 0);
        }
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("What is moved out of what is deleted goes first in a send of several files, and the deletes go together",
          "[sync][moves]")
{
    using seventhslide::sync::Change;
    Shared s;
    add_songs(s.church, 1500);
    add_nested_folders(s, k_first_uid);
    const auto files = [&] { return s.church.store.sequences(Numbered::Changes, "church"); };
    const auto sent_before = files().back();
    // Some 3.6 MB of songs, the folder's move, and more deletes than fit in
    // what is left of a file; or as many songs and few deletes.
    const bool many = GENERATE(true, false);
    CAPTURE(many);
    add_lyrics(s.church, 3'200'000);
    s.church.db.exec(R"(UPDATE style_profiles SET data = '{"songs":{"2":{"main":"t1"}}}')");
    REQUIRE(seventhslide::db::SongRepository(s.church.db).remove(1));
    if (many) {
        s.church.db.exec("DELETE FROM songs WHERE id > 1000 AND id <= 2500");
    }
    move_out_and_delete(s.church, k_first_uid, "");
    s.sync(s.church);
    const auto after = files();
    const auto last = s.church.change_file("church", after.back());
    const auto first = s.church.change_file("church", sent_before + 1);
    CHECK(after.back() == sent_before + (many ? 2 : 1));
    CHECK(std::ranges::none_of(many ? first.changes : std::vector<Change>{}, &Change::deleted));
    CHECK(std::ranges::is_partitioned(last.changes, [](const Change& c) { return !c.deleted; }));
    CHECK(std::ranges::all_of(many ? last.changes : std::vector<Change>{}, &Change::deleted));
    CHECK(std::ranges::count_if(last.changes, &Change::deleted) == (many ? 1502 : 2));

    CHECK(s.sync(s.laptop).changes_sent == 0);
    s.sync(s.church);
    check_moved_whole(s.laptop, "", k_first_uid);
    CHECK(themed_songs(s.laptop) == "It Is Well");
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("A folder deleted while a send is under way goes in the next, after what was moved out of it",
          "[sync][moves]")
{
    Shared s(true);
    // Not for this: it names a song by an id none has, which one added may take.
    s.church.db.exec("DELETE FROM style_profiles");
    add_nested_folders(s, k_first_uid);
    auto window = Database::open_file(s.laptop.db.path());
    // The folder renamed, with songs enough that it goes in the second file;
    // deleted as the first is written.
    s.laptop.db.exec("UPDATE image_folders SET name = 'Old' WHERE uid = '" + k_first_uid + "'");
    add_lyrics(s.laptop, 5'000'000);
    const int writing = s.laptop.faults->add(
        {.ops = {StoreOp::Write}, .under = "changes/", .before = [&](StoreOp, const std::string& path) {
             if (number_in(path) == 1) {
                 window.exec("UPDATE image_folders SET parent_id = NULL WHERE uid = '" + k_moved_uid + "'");
                 window.exec("DELETE FROM image_folders WHERE uid = '" + k_first_uid + "'");
             }
         }});
    s.sync(s.laptop);
    s.laptop.faults->remove(writing);
    CHECK(s.sync(s.laptop).changes_sent == 2);  // the move and the delete
    CHECK(s.sync(s.church).changes_sent == 0);
    s.sync(s.laptop);
    for (auto* c : {&s.church, &s.laptop}) {
        check_moved_whole(*c, "", k_first_uid);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("An item held for its service, coming back in a file that deletes the song it holds, keeps the song's words",
          "[sync][moves]")
{
    Shared s;
    Computer office{"office", "Office"};
    Computer annex{"annex", "Annex"};
    for (auto* c : {&office, &annex}) {
        s.add(*c);
        c->engine.join(s.library);
        s.sync(*c);
    }
    s.church.db.exec("INSERT INTO services (name) VALUES ('Vespers')");
    for (int i = 0; i < 2; ++i) {
        for (auto* c : s.link.computers) {
            s.sync(*c);
        }
    }
    // ``from``'s last change file reaches ``to``.
    const auto hand = [&](Computer& from, Computer& to) {
        const auto n = from.store.sequences(Numbered::Changes, from.machine).back();
        to.store.write(Numbered::Changes, from.machine, n, from.store.read(Numbered::Changes, from.machine, n));
    };
    // The laptop deletes the service; the church renames it, keeps it, and
    // deletes a song in the same send; the annex, hearing of neither, adds
    // that song to it.
    seventhslide::db::ServiceRepository laptop(s.laptop.db);
    REQUIRE(laptop.delete_service(id_of(s.laptop, "services", "Vespers")));
    s.laptop.engine.sync();
    seventhslide::db::ServiceRepository annexed(annex.db);
    const auto song = seventhslide::db::SongRepository(annex.db).get(
        annex.count("SELECT id FROM songs WHERE title = 'It Is Well'"));
    REQUIRE(song);
    (void)annexed.add_item(id_of(annex, "services", "Vespers"), "song", song->to_json());
    annex.engine.sync();
    seventhslide::db::ServiceRepository(s.church.db).rename_service(id_of(s.church, "services", "Vespers"), "Evening");
    REQUIRE(seventhslide::db::SongRepository(s.church.db).remove(2));
    hand(s.laptop, s.church);
    s.church.engine.sync();
    REQUIRE(s.church.count("SELECT COUNT(*) FROM services WHERE name = 'Evening'") == 1);

    // The office hears the laptop, the annex, then the church.
    hand(s.laptop, office);
    office.engine.sync();
    hand(annex, office);
    REQUIRE(office.engine.sync().held.size() == 1);
    hand(s.church, office);
    CHECK(office.engine.sync().changes_sent == 0);

    s.link.all();
    for (int i = 0; i < 3; ++i) {
        for (auto* c : s.link.computers) {
            s.sync(*c);
        }
    }
    for (auto* c : s.link.computers) {
        CAPTURE(c->machine);
        CHECK(c->text("SELECT coalesce((SELECT json_extract(i.data, '$.title') FROM service_items i "
                      "JOIN services v ON v.id = i.service_id WHERE v.name != 'Sabbath'), 'none')")
              == "It Is Well");
        CHECK(c->count("SELECT COUNT(*) FROM songs WHERE title = 'It Is Well'") == 0);
        seventhslide::test::check_same_records(s.church.db, c->db);
    }
}

TEST_CASE("A send cut short between the edits and the deletes goes on where it was", "[sync][moves]")
{
    Shared s;
    add_songs(s.church, 1500);
    add_nested_folders(s, k_first_uid);
    add_lyrics(s.church, 3'200'000);
    s.church.db.exec("DELETE FROM songs WHERE id > 1000 AND id <= 2500");
    move_out_and_delete(s.church, k_first_uid, "");
    const auto before = s.church.store.sequences(Numbered::Changes, "church").back();
    // The second of its two files, the deletes, cannot be written.
    const int full = s.church.faults->add(
        {.ops = {StoreOp::Write}, .under = "changes/church/", .skip = 1, .times = 1, .fault = Fault::WriteFails});
    CHECK_THROWS_WITH(s.church.engine.sync(), "A sync change file could not be written: "
                                                  + change_file_at(s.church.store, "church", before + 2).string());
    REQUIRE(s.church.faults->fired(full) == 1);
    s.church.faults->remove(full);
    s.link.all();
    CHECK(s.sync(s.laptop).changes_sent == 0);
    check_moved_whole(s.laptop, "", "none");
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_folders WHERE uid = '" + k_first_uid + "'") == 1);

    // Started anew, it sends the rest.
    SyncEngine engine(s.church.db, s.church.store, s.church.media, s.church.me);
    CHECK(engine.sync().changes_sent == 1501);
    s.link.all();
    CHECK(s.sync(s.laptop).changes_sent == 0);
    check_moved_whole(s.laptop, "", k_first_uid);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("Deletes too many for one change file go in several, what belongs to a folder before it", "[sync][moves]")
{
    Shared s;
    const auto screens = id_of(s.church, "web_folders", "Screens");
    s.church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 10500) "
                     "INSERT INTO web_pages (name, url, folder_id) SELECT 'Page ' || i, 'https://example.com', "
                     + std::to_string(screens) + " FROM n");
    s.settle();
    const auto before = s.church.store.sequences(Numbered::Changes, "church").back();
    REQUIRE(seventhslide::db::WebPageRepository(s.church.db).delete_folder_tree(screens).size() == 10501);
    s.sync(s.church);
    const auto files = s.church.store.sequences(Numbered::Changes, "church");
    REQUIRE(files.back() > before + 1);
    std::vector<std::string> tables;
    for (auto n = before + 1; n <= files.back(); ++n) {
        for (const auto& change : s.church.change_file("church", n).changes) {
            CHECK(change.deleted);
            tables.push_back(change.table);
        }
    }
    CHECK(tables.size() == 10502);
    CHECK(tables.back() == "web_folders");
    CHECK(std::ranges::count(tables, "web_folders") == 1);

    CHECK(s.sync(s.laptop).changes_sent == 0);
    s.sync(s.church);
    for (auto* c : {&s.church, &s.laptop}) {
        CHECK(c->count("SELECT COUNT(*) FROM web_pages") == 0);
        CHECK(c->count("SELECT COUNT(*) FROM web_folders") == 0);
    }
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
}

TEST_CASE("An output deleted while a send is under way goes in it, as the outputs go together", "[sync][moves]")
{
    Shared s(true);
    auto window = Database::open_file(s.laptop.db.path());
    seventhslide::db::ConfigRepository config(window);
    auto outputs = config.load_outputs();
    REQUIRE(outputs.size() == 2);
    outputs.front().name = "Sanctuary";
    config.save_outputs(outputs);
    add_lyrics(s.laptop, 5'000'000);
    const int writing = s.laptop.faults->add(
        {.ops = {StoreOp::Write}, .under = "changes/", .before = [&](StoreOp, const std::string& path) {
             if (number_in(path) == 1) {
                 outputs.pop_back();
                 config.save_outputs(outputs);
             }
         }});
    s.sync(s.laptop);
    s.laptop.faults->remove(writing);
    s.sync(s.laptop);
    s.sync(s.church);
    CHECK(seventhslide::db::record_keys(s.church.db, "outputs") == std::vector<std::string>{"main"});
    CHECK(seventhslide::db::record_keys(s.laptop.db, "outputs") == std::vector<std::string>{"main"});
    CHECK(seventhslide::db::marked_records(s.laptop.db).empty());
}

TEST_CASE("A folder moved out of one deleted since keeps its pictures and its folders through catching up",
          "[sync][catchup][moves]")
{
    const auto parent = GENERATE(k_first_uid, k_last_uid);
    const auto part_bytes = GENERATE(seventhslide::sync::k_snapshot_part_bytes, std::int64_t{64});
    CAPTURE(parent, part_bytes);
    Shared s;
    add_nested_folders(s, parent);
    const std::string in = "fffffffffffffffffffffffffffffff2";
    const auto moved = [&] {
        add_image_folder(s.church, in);
        move_out_and_delete(s.church, parent, in);
    };
    away_while(s, moved, part_bytes);
    const auto result = s.sync(s.laptop);
    CHECK(result.caught_up);
    CHECK(result.changes_sent == 0);
    check_moved_whole(s.laptop, in, parent);
    seventhslide::test::check_same_records(s.church.db, s.laptop.db);
    CHECK(s.laptop.has_file("images/ab12.png"));
}

TEST_CASE("A folder moved out of one deleted since keeps its pictures and its folders in a library taken afresh",
          "[sync][apart][moves]")
{
    Shared s;
    add_nested_folders(s, k_first_uid);
    s.link.computers = {&s.church};
    add_song(s, s.church, "Church 0");
    move_out_and_delete(s.church, k_first_uid, "");
    s.sync(s.church);
    snapshot_and_let_go(s, s.church);
    s.link.computers = {&s.laptop};
    add_song(s, s.laptop, "Laptop 0");
    snapshot_and_let_go(s, s.laptop);
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();
    const auto engine = refreshed(s, s.laptop, moved_machine_of("laptop"));
    check_took(s, s.laptop, *engine, s.church);
    check_moved_whole(s.laptop, "", k_first_uid);
}

// Many small edits, at random by a seed.

namespace {

using seventhslide::test::RandomEdits;

/// ``document`` without its references to records ``c`` has as deleted: as
/// it reads once they are gone.
json without_deleted(Computer& c, const std::string& table, json document)
{
    seventhslide::db::SyncBookkeeping book(c.db);
    const auto deleted = [&](const std::string& target, const json& uid) {
        const auto shared = uid.is_string() ? book.shared(target, uid.get<std::string>()) : std::nullopt;
        return shared && !shared->document && !shared->versions.empty();
    };
    for (const auto& r : seventhslide::db::k_sync_references) {
        const std::string field(r.field);
        if (r.table != table || !field.starts_with("data.") || !document.contains("data")
            || !document["data"].is_string()) {
            continue;
        }
        auto data = json::parse(document["data"].get<std::string>());
        const auto member = field.substr(5);
        if (!data.contains(member)) {
            continue;
        }
        if (r.in == seventhslide::db::RefIn::JsonKeys) {
            auto& object = data[member];
            for (auto it = object.begin(); it != object.end();) {
                it = deleted(std::string(r.target), json(it.key())) ? object.erase(it) : std::next(it);
            }
        }
        document["data"] = data.dump();
    }
    return document;
}

/// The first record at ``c`` that is not marked and not as its shared copy
/// has it, but for what that names that was deleted; empty for none.
std::string unlike_shared(Computer& c)
{
    seventhslide::db::SyncBookkeeping book(c.db);
    std::set<std::pair<std::string, std::string>> marked;
    for (const auto& m : seventhslide::db::marked_records(c.db)) {
        marked.emplace(m.table, m.key);
    }
    for (const auto table : seventhslide::db::record_tables_in_order()) {
        const std::string name(table);
        if (name == "outputs" || seventhslide::db::has_parts(table)) {
            continue;
        }
        for (const auto& key : book.shared_keys(table)) {
            const auto shared = book.shared(table, key);
            const auto here = seventhslide::db::read_record(c.db, table, key);
            if (marked.contains({name, key}) || !shared || !shared->document) {
                continue;
            }
            if (!here) {
                // An entry of a folder deleted is not here.
                const auto folder = book.shared(std::string(name.substr(0, name.find("_folder"))) + "_folders",
                                                key.substr(0, key.find('/')));
                if (!name.ends_with("_folder_items") || !folder || folder->document) {
                    return name + " " + key + " is not here";
                }
                continue;
            }
            auto reads = *here;
            auto expected = without_deleted(c, name, *shared->document);
            for (auto* document : {&reads, &expected}) {
                if (document->contains("data") && document->at("data").is_string()) {
                    (*document)["data"] = json::parse(document->at("data").get<std::string>());
                }
            }
            if (reads != expected) {
                return name + " " + key + " reads " + reads.dump() + ", shared " + expected.dump();
            }
        }
    }
    return {};
}

/// ``a`` and ``b`` hold the same records; where they first differ otherwise.
std::string differing(Computer& a, Computer& b)
{
    for (const auto table : seventhslide::db::record_tables_in_order()) {
        auto keys = seventhslide::db::record_keys(a.db, table);
        auto others = seventhslide::db::record_keys(b.db, table);
        std::ranges::sort(keys);
        std::ranges::sort(others);
        if (keys != others) {
            return std::string(table) + ": not the same records";
        }
        for (const auto& key : keys) {
            if (seventhslide::db::read_record(a.db, table, key) != seventhslide::db::read_record(b.db, table, key)) {
                return std::string(table) + " " + key;
            }
        }
    }
    return {};
}

/// The church and the office edit in turn by ``seed``, each with what the
/// other sent, several edits to a send; the laptop is away for a while and
/// catches up, and another computer joins from a snapshot. What went wrong;
/// empty when nothing did.
std::string run_in_turn(unsigned seed)
{
    RandomEdits edits(seed);
    Shared s(false, [&](Database& db) { edits.fill(db); });
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    const auto wrong = [&](Computer& c) -> std::string {
        const auto unlike = unlike_shared(c);
        return unlike.empty() ? std::string() : c.machine + ": " + unlike;
    };
    constexpr int k_turns = 12;
    for (int turn = 0; turn < k_turns; ++turn) {
        if (turn == 4) {
            s.link.computers = {&s.church, &office};
        }
        if (turn == 8) {
            // The laptop is back, and what it missed is only in the snapshot.
            s.snapshot(s.church);
            const auto applied = seventhslide::db::SyncBookkeeping(s.church.db).applied();
            for (auto* c : {&s.church, &office}) {
                for (const auto& [machine, n] : applied) {
                    c->store.drop_changes_through(machine, n);
                }
            }
            s.link.computers = {&s.church, &s.laptop, &office};
            s.link.all();
            if (!s.sync(s.laptop).caught_up) {
                return "the laptop did not catch up";
            }
            if (const auto why = wrong(s.laptop) + differing(s.church, s.laptop); !why.empty()) {
                return "caught up: " + why;
            }
        }
        auto& editor = turn % 2 == 0 ? s.church : office;
        for (int n = 1 + edits.below(8); n > 0; --n) {
            edits.edit(editor.db, editor.media);
        }
        s.sync(editor);
        for (auto* c : s.link.computers) {
            const auto result = s.sync(*c);
            if (c != &editor && result.changes_sent > 0) {
                return "turn " + std::to_string(turn) + ", " + c->machine + " sent what it was sent";
            }
            if (!result.not_applied.empty() || !result.held.empty()) {
                return c->machine + " did not apply all it was sent";
            }
            if (const auto why = wrong(*c) + differing(editor, *c); !why.empty()) {
                return "turn " + std::to_string(turn) + ", " + c->machine + ": " + why;
            }
        }
    }
    snapshot_and_let_go(s, s.church);
    s.link.computers = {&s.church};
    Computer joining{"joining", "Joining"};
    s.add(joining);
    joining.engine.join(s.library);
    if (s.sync(joining).changes_sent > 0) {
        return "the one joining sent something";
    }
    return differing(s.church, joining);
}

/// Four computers, one holding the library only, edit, sync and pass on what
/// they have by ``seed``, all at once; then everything reaches everyone.
/// What went wrong; empty when nothing did. What the one holding it only has
/// is not compared.
std::string run_at_once(unsigned seed)
{
    RandomEdits edits(seed);
    Shared s(false, [&](Database& db) { edits.fill(db); });
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    Computer server{"server", "Server"};
    server.engine.set_holds_only(true);
    s.add(server, Role::Viewer);
    server.engine.join(s.library);
    s.sync(server);
    const std::vector<Computer*> all{&s.church, &s.laptop, &office, &server};
    for (int step = 0; step < 60; ++step) {
        auto& c = *all[static_cast<std::size_t>(edits.below(4))];
        auto& other = *all[static_cast<std::size_t>(edits.below(4))];
        switch (edits.below(6)) {
        case 0:
            c.engine.sync();
            break;
        case 1:
            if (&c != &other) {
                s.link.pass(c, other);
            }
            break;
        default:
            if (&c != &server) {
                edits.edit(c.db, c.media);
            }
            break;
        }
    }
    s.link.all();
    for (int round = 0; round < 8; ++round) {
        for (auto* c : all) {
            s.sync(*c);
        }
    }
    for (auto* c : all) {
        const auto result = s.sync(*c);
        if (result.changes_sent > 0) {
            return c->machine + " still sends";
        }
        if (!result.not_applied.empty() || result.files_waiting > 0) {
            return c->machine + " did not apply all it was sent";
        }
        if (c != &server) {
            if (const auto why = unlike_shared(*c) + differing(s.church, *c); !why.empty()) {
                return c->machine + ": " + why;
            }
        }
    }
    snapshot_and_let_go(s, s.church);
    s.link.computers = {&s.church};
    Computer joining{"joining", "Joining"};
    s.add(joining);
    joining.engine.join(s.library);
    if (s.sync(joining).changes_sent > 0) {
        return "the one joining sent something";
    }
    return differing(s.church, joining);
}

}  // namespace

// What comes back after a delete comes back whole.

namespace {

/// An album at the church with pictures, a folder in it with another, and a
/// picture in both it and a folder that is not in it: everyone has them, and
/// their files.
void add_album(Shared& s)
{
    using seventhslide::db::MediaKind;
    seventhslide::db::MediaRepository media(s.church.db);
    auto tree = media.folders(MediaKind::Image);
    const auto album = tree.create("Album");
    const auto inner = tree.create("Inner", album);
    for (const std::string name : {"one", "two", "inner"}) {
        media.upsert_file(MediaKind::Image, name + ".png", name);
        s.church.put_file("images/" + name + ".png", name);
        (void)media.add_folder_item(MediaKind::Image, name == "inner" ? inner : album, name + ".png");
    }
    (void)media.add_folder_item(MediaKind::Image, album, "ab12.png");
    (void)media.add_folder_item(MediaKind::Image, tree.create("Elsewhere"), "ab12.png");
}

/// Delete the album at ``c``, its files off the disk with it, as the app does.
void delete_album(Computer& c)
{
    delete_media_folder(c, seventhslide::db::MediaKind::Image, id_of(c, "image_folders", "Album"));
    REQUIRE_FALSE(c.has_file("images/one.png"));
}

/// ``c`` has the album, whatever it is called, with all it held, and the files.
void check_album(Computer& c)
{
    CAPTURE(c.machine);
    CHECK(c.count("SELECT COUNT(*) FROM image_folders WHERE name LIKE 'Album%'") == 1);
    CHECK(c.count("SELECT COUNT(*) FROM image_folders f JOIN image_folders p ON p.id = f.parent_id "
                  "WHERE p.name LIKE 'Album%' AND f.name LIKE 'Inner%'")
          == 1);
    CHECK(c.text("SELECT group_concat(filename, ' ') FROM (SELECT i.filename FROM image_folder_items i "
                 "JOIN image_folders f ON f.id = i.folder_id WHERE f.name LIKE 'Album%' OR f.name LIKE 'Inner%' "
                 "ORDER BY i.filename)")
          .starts_with("ab12.png inner.png one.png two.png"));
    for (const std::string name : {"one", "two", "inner", "ab12"}) {
        CAPTURE(name);
        CHECK(c.count("SELECT COUNT(*) FROM image_files WHERE filename = '" + name + ".png'") == 1);
        CHECK(c.has_file("images/" + name + ".png"));
    }
}

/// Every computer linked syncs, in order, ``rounds`` times, passing on what it
/// has; then they have the same, and nothing more to send.
void sync_round(Shared& s, int rounds = 4)
{
    for (int i = 0; i < rounds; ++i) {
        for (auto* c : s.link.computers) {
            s.sync(*c);
        }
    }
    for (auto* c : s.link.computers) {
        CAPTURE(c->machine);
        const auto result = s.sync(*c);
        CHECK(result.changes_sent == 0);
        CHECK(result.held.empty());
        CHECK(result.media_missing.empty());
        seventhslide::test::check_same_records(s.church.db, c->db);
    }
}

/// ``machine`` joins, and the laptop has its first file, of ``changes``, made
/// knowing all the church sent.
void send_to_laptop(Shared& s, const std::string& machine, std::vector<seventhslide::sync::Change> changes)
{
    const auto who = identity(machine);
    s.admit(who, s.church.store);
    seventhslide::sync::ChangeFile file;
    file.library = s.library;
    file.machine = machine;
    file.sequence = 1;
    file.counter = 100;
    file.seen = {{"church", s.laptop.store.sequences(Numbered::Changes, "church").back()}};
    file.changes = std::move(changes);
    s.laptop.store.write(Numbered::Changes, machine, 1, written(who, file));
}

/// An edit that uses the album, or something in it.
struct AlbumEdit {
    std::string what;
    std::function<void(Computer& c)> make;
};
std::vector<AlbumEdit> album_edits()
{
    using seventhslide::db::MediaKind;
    using seventhslide::db::MediaRepository;
    return {
        {"the album renamed",
         [](Computer& c) {
             auto tree = MediaRepository(c.db).folders(MediaKind::Image);
             REQUIRE(tree.rename(id_of(c, "image_folders", "Album"), "Album 2"));
         }},
        {"the folder in it renamed",
         [](Computer& c) {
             auto tree = MediaRepository(c.db).folders(MediaKind::Image);
             REQUIRE(tree.rename(id_of(c, "image_folders", "Inner"), "Inner 2"));
         }},
        {"its pictures put in another order",
         [](Computer& c) {
             c.db.exec("UPDATE image_folder_items SET sort_order = 9 WHERE filename = 'one.png'");
         }},
        {"a picture added to it",
         [](Computer& c) {
             MediaRepository media(c.db);
             media.upsert_file(MediaKind::Image, "zz.png", "zz");
             c.put_file("images/zz.png", "zz");
             (void)media.add_folder_item(MediaKind::Image, id_of(c, "image_folders", "Album"), "zz.png");
         }},
        {"a folder added in it",
         [](Computer& c) {
             (void)MediaRepository(c.db).folders(MediaKind::Image).create("New", id_of(c, "image_folders", "Album"));
         }},
    };
}

}  // namespace

TEST_CASE("An album deleted on one computer and used on another comes back whole, with its files", "[sync][whole]")
{
    const auto edit = GENERATE(from_range(album_edits()));
    const bool delete_first = GENERATE(true, false);
    CAPTURE(edit.what, delete_first);
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    add_album(s);
    sync_round(s, 2);

    delete_album(s.church);
    edit.make(s.laptop);
    if (delete_first) {
        s.sync(s.church);
        s.sync(office);  // it has only the delete
        s.sync(s.laptop);
    } else {
        s.sync(s.laptop);
        // It comes back at once, and the delete is never sent.
        CHECK(s.sync(s.church).changes_sent == 0);
        s.sync(office);
    }
    sync_round(s);
    for (auto* c : s.link.computers) {
        check_album(*c);
    }
}

TEST_CASE("An album deleted on two computers and used on a third comes back whole, with its files", "[sync][whole]")
{
    const auto edit = GENERATE(from_range(album_edits()));
    // Who syncs first.
    const int first = GENERATE(0, 1, 2);
    CAPTURE(edit.what, first);
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    add_album(s);
    sync_round(s, 2);

    delete_album(s.church);
    delete_album(office);
    edit.make(s.laptop);
    const std::vector<Computer*> all{&s.church, &s.laptop, &office};
    for (int i = 0; i < 3; ++i) {
        s.sync(*all[static_cast<std::size_t>((first + i) % 3)]);
    }
    sync_round(s);
    for (auto* c : s.link.computers) {
        check_album(*c);
    }
}

TEST_CASE("An album deleted by a SeventhSlide that leaves its pictures' entries out comes back whole too",
          "[sync][whole]")
{
    const auto edit = GENERATE(from_range(album_edits()));
    CAPTURE(edit.what);
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    add_album(s);
    sync_round(s, 2);
    const NamedRecord entries{"", {}, {}, {}, "image_folders", "image_folder_items"};
    const auto had = entries_of(s.church, entries);

    // The church's file without the entries' deletes, and their shared copies
    // as they were at the church and at the office, which has the delete.
    delete_album(s.church);
    edit.make(s.laptop);
    REQUIRE(s.church.engine.sync().changes_sent > 0);
    const auto n = s.church.store.sequences(Numbered::Changes, "church").back();
    auto file = s.church.change_file("church", n);
    CHECK(std::erase_if(file.changes, [](const auto& c) { return c.table == "image_folder_items"; }) == 4);
    const auto text = written(s.church.me, std::move(file));
    for (auto* c : {&s.laptop, &office}) {
        c->store.write(Numbered::Changes, "church", n, text);
    }
    const auto gone = [&](Computer& c) {
        auto left = had;
        std::erase_if(left, [&](const auto& entry) {
            return seventhslide::db::record_exists(c.db, "image_folder_items", entry.first);
        });
        leave_shared(c, entries, left);
    };
    gone(s.church);
    office.engine.sync();
    gone(office);
    s.link.all();
    s.sync(s.laptop);
    sync_round(s);
    for (auto* c : s.link.computers) {
        check_album(*c);
    }
}

TEST_CASE("An album deleted and gone everywhere takes the pictures' entries with it, whoever left them shared",
          "[sync][whole]")
{
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    add_album(s);
    sync_round(s, 2);
    const auto folder = s.church.text("SELECT uid FROM image_folders WHERE name = 'Album'");
    delete_album(s.church);
    // The folders, their entries and the files no other folder holds.
    CHECK(s.church.engine.sync().changes_sent == 2 + 4 + 3);
    if (GENERATE(false, true)) {
        // As a SeventhSlide that leaves the entries out sends it.
        const auto n = s.church.store.sequences(Numbered::Changes, "church").back();
        auto file = s.church.change_file("church", n);
        std::erase_if(file.changes, [](const auto& c) { return c.table == "image_folder_items"; });
        const auto text = written(s.church.me, std::move(file));
        s.laptop.store.write(Numbered::Changes, "church", n, text);
        office.store.write(Numbered::Changes, "church", n, text);
    }
    s.link.all();
    sync_round(s);
    for (auto* c : s.link.computers) {
        CAPTURE(c->machine);
        CHECK(seventhslide::db::SyncBookkeeping(c->db).shared_entries("image_folders", folder).empty());
        CHECK_FALSE(c->has_file("images/one.png"));
        CHECK(c->has_file("images/ab12.png"));
        CHECK(c->count("SELECT COUNT(*) FROM image_folder_items WHERE filename = 'ab12.png'") == 2);
    }
}

TEST_CASE("A signage program deleted on one computer and changed on another comes back whole, where it plays too",
          "[sync][whole][signage]")
{
    using seventhslide::db::SignageRepository;
    struct Edit {
        std::string what;
        std::function<void(SignageRepository&, std::int64_t)> make;
    };
    const auto edit = GENERATE(
        Edit{"renamed", [](SignageRepository& r, std::int64_t id) { r.rename_program(id, "Cafe 2"); }},
        Edit{"an entry added",
             [](SignageRepository& r, std::int64_t id) {
                 seventhslide::model::SignageEntry entry;
                 entry.item_type = "image";
                 entry.data = {{"filename", "ab12.png"}};
                 (void)r.add_entry(id, entry);
             }},
        Edit{"another source on the machine",
             [](SignageRepository& r, std::int64_t id) {
                 r.set_source(id, "lobby", "ndi:CAM (1)", {{"kind", "device"}, {"name", "Capture card"}});
             }},
        Edit{"played on one more screen", [](SignageRepository& r, std::int64_t id) {
                 const auto output = r.get_program(id)->outputs.front().id;
                 r.set_routes(id, "lobby", {{"d1", output}, {"d2", output}});
             }});
    const bool delete_first = GENERATE(true, false);
    CAPTURE(edit.what, delete_first);
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    SignageRepository church(s.church.db);
    auto made = seventhslide::signage::new_program("Cafe", "UTC");
    made.entries.resize(1);
    made.entries.front().item_type = "image";
    made.entries.front().data = {{"filename", "ab12.png"}};
    made = church.create_program(made);
    church.set_routes(made.id, "lobby", {{"d1", made.outputs.front().id}});
    church.set_source(made.id, "lobby", "ndi:CAM (1)", {{"kind", "device"}, {"name", "USB Camera"}});
    sync_round(s, 2);

    REQUIRE(church.delete_program(made.id));
    SignageRepository laptop(s.laptop.db);
    edit.make(laptop, id_of(s.laptop, "signage_programs", "Cafe"));
    if (delete_first) {
        s.sync(s.church);
        s.sync(office);  // it has only the delete
        s.sync(s.laptop);
    } else {
        s.sync(s.laptop);
        // It comes back at once, and the delete is never sent.
        CHECK(s.sync(s.church).changes_sent == 0);
        s.sync(office);
    }
    sync_round(s);
    for (auto* c : s.link.computers) {
        CAPTURE(c->machine);
        const std::string of = " WHERE program_id = (SELECT id FROM signage_programs WHERE name LIKE 'Cafe%')";
        CHECK(c->count("SELECT COUNT(*) FROM signage_outputs" + of) == 1);
        CHECK(c->count("SELECT COUNT(*) FROM signage_entries" + of) >= 1);
        CHECK(c->count("SELECT COUNT(*) FROM signage_routes" + of + " AND destination = 'd1'") == 1);
        CHECK(c->count("SELECT COUNT(*) FROM signage_sources" + of) == 1);
    }
}

TEST_CASE("A folder that returns without its entries has none anywhere, whoever left them shared", "[sync][whole]")
{
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    add_album(s);
    sync_round(s, 2);
    const NamedRecord entries{"", {}, {}, {}, "image_folders", "image_folder_items"};
    auto had = entries_of(office, entries);

    // The laptop is away, renames the album, and catches up past the delete;
    // the office keeps the entries shared, as an earlier SeventhSlide did.
    s.link.computers = {&s.church, &office};
    delete_album(s.church);
    s.sync(s.church);
    s.sync(office);
    std::erase_if(had, [&](const auto& entry) {
        return seventhslide::db::record_exists(office.db, "image_folder_items", entry.first);
    });
    REQUIRE(had.size() == 4);
    leave_shared(office, entries, had);
    auto tree = seventhslide::db::MediaRepository(s.laptop.db).folders(seventhslide::db::MediaKind::Image);
    REQUIRE(tree.rename(id_of(s.laptop, "image_folders", "Album"), "Album 2"));
    snapshot_and_let_go(s, s.church);
    office.store.drop_changes_through("church", s.church.store.dropped_through("church"));
    s.link.computers = {&s.church, &s.laptop, &office};
    s.link.all();
    REQUIRE(s.sync(s.laptop).caught_up);
    sync_round(s);
    for (auto* c : s.link.computers) {
        CAPTURE(c->machine);
        CHECK(c->count("SELECT COUNT(*) FROM image_folders WHERE name = 'Album 2'") == 1);
        CHECK(c->count("SELECT COUNT(*) FROM image_folder_items i JOIN image_folders f ON f.id = i.folder_id "
                       "WHERE f.name = 'Album 2'")
              == 0);
    }
}

TEST_CASE("A folder deleted here and not sent, deleted by another that did not know all in it, comes back whole",
          "[sync][whole]")
{
    Shared s;
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    add_album(s);
    sync_round(s, 2);
    const auto hand = [&](Computer& from, Computer& to) {
        const auto n = from.store.sequences(Numbered::Changes, from.machine).back();
        to.store.write(Numbered::Changes, from.machine, n, from.store.read(Numbered::Changes, from.machine, n));
    };
    // The laptop adds a folder to the album, which the church hears of and the
    // office does not; both delete the album, and the laptop, hearing of the
    // office's delete alone, keeps it.
    (void)seventhslide::db::MediaRepository(s.laptop.db)
        .folders(seventhslide::db::MediaKind::Image)
        .create("New", id_of(s.laptop, "image_folders", "Album"));
    s.laptop.engine.sync();
    hand(s.laptop, s.church);
    s.church.engine.sync();
    delete_album(office);
    office.engine.sync();
    hand(office, s.laptop);
    s.laptop.engine.sync();
    delete_album(s.church);
    s.link.all();
    CHECK(s.sync(s.church).changes_sent == 0);
    sync_round(s);
    for (auto* c : s.link.computers) {
        check_album(*c);
        CHECK(c->count("SELECT COUNT(*) FROM image_folders f JOIN image_folders p ON p.id = f.parent_id "
                       "WHERE p.name = 'Album' AND f.name = 'New'")
              == 1);
    }
}

TEST_CASE("A service, a Freeform folder or a song deleted and not sent comes back whole when another changes it",
          "[sync][whole]")
{
    Shared s;
    seventhslide::db::ServiceRepository services(s.church.db);
    seventhslide::db::FreeformRepository freeform(s.church.db);
    (void)freeform.folders().create("Inner", id_of(s.church, "freeform_folders", "Sermons"));
    s.church.put_file("freeform_media/own/a1.png", "own");
    const auto service = id_of(s.church, "services", "Sabbath");
    (void)services.add_item(service, "freeform", {{"src", "/static/freeform_media/own/a1.png"}});
    s.settle();
    REQUIRE(s.laptop.has_file("freeform_media/own/a1.png"));
    const auto items = s.church.count("SELECT COUNT(*) FROM service_items");

    SECTION("a service")
    {
        REQUIRE(services.delete_service(service));
        std::filesystem::remove(s.church.media / "freeform_media/own/a1.png");  // as the app prunes it
        seventhslide::db::ServiceRepository(s.laptop.db).rename_service(id_of(s.laptop, "services", "Sabbath"), "Vespers");
    }
    SECTION("a Freeform folder")
    {
        REQUIRE(freeform.delete_folder_tree(id_of(s.church, "freeform_folders", "Sermons")).size() == 1);
        REQUIRE(seventhslide::db::FreeformRepository(s.laptop.db)
                    .folders()
                    .rename(id_of(s.laptop, "freeform_folders", "Sermons"), "Talks"));
    }
    SECTION("a song")
    {
        REQUIRE(seventhslide::db::SongRepository(s.church.db).remove(2));
        s.laptop.db.exec("UPDATE songs SET key = 'F' WHERE title = 'It Is Well'");
    }
    s.sync(s.laptop);
    CHECK(s.sync(s.church).changes_sent == 0);
    sync_round(s);
    for (auto* c : {&s.church, &s.laptop}) {
        CAPTURE(c->machine);
        CHECK(c->count("SELECT COUNT(*) FROM service_items") == items);
        CHECK(c->has_file("freeform_media/own/a1.png"));
        CHECK(c->count("SELECT COUNT(*) FROM freeform_folders") == 2);
        CHECK(c->count("SELECT COUNT(*) FROM freeform_items i JOIN freeform_folders f ON f.id = i.folder_id") == 1);
        CHECK(c->count("SELECT COUNT(*) FROM songs") == 2);
    }
}

TEST_CASE("A song deleted and not sent, changed elsewhere, comes back as changed, with no copy", "[sync][whole]")
{
    Shared s;
    s.link.hidden = "church";
    s.church.db.exec("UPDATE songs SET lyrics = '[V1]\nchurch words' WHERE id = 2");
    s.sync(s.church);
    REQUIRE(seventhslide::db::SongRepository(s.church.db).remove(2));
    s.laptop.db.exec("UPDATE songs SET lyrics = '[V1]\nlaptop words' WHERE title = 'It Is Well'");
    s.sync(s.laptop);
    s.sync(s.church);
    s.link.hidden.clear();
    s.link.all();
    sync_round(s);
    CHECK(s.church.count("SELECT COUNT(*) FROM songs") == 2);
}

TEST_CASE("What named a record deleted names it again once it returns, also where it joined or caught up meanwhile",
          "[sync][whole]")
{
    const auto named = GENERATE(from_range(named_records()));
    // How the office comes to the delete: it joins after, or it catches up
    // past it, what names the record as it was or written anew.
    const int how = GENERATE(0, 1, 2);
    CAPTURE(named.what, how);
    if (named.table == "service_items") {
        return;  // an item cannot return without its service
    }
    Shared s;
    named.add(s.church);
    s.settle();
    Computer office{"office", "Office"};
    if (how != 0) {
        s.add(office);
        office.engine.join(s.library);
        s.sync(office);
        s.sync(s.church);
        s.link.computers = {&s.church};
        s.church.db.exec("UPDATE services SET name = 'Morning' WHERE name = 'Sabbath'");
        s.sync(s.church);
    } else {
        s.link.computers = {&s.church};
    }
    named.remove(s.church);
    s.sync(s.church);
    if (how == 2) {
        // Its naming record changed since: caught up, it is written anew.
        named.change_namer(s.church.db);
        s.sync(s.church);
    }
    snapshot_and_let_go(s, s.church);
    s.link.computers = {&s.church, &office};
    if (how == 0) {
        s.add(office);
        s.link.computers = {&s.church, &office};
        office.engine.join(s.library);
    } else {
        s.link.all();
    }
    s.sync(office);
    seventhslide::test::check_same_records(s.church.db, office.db);

    // The laptop, which has not heard of the delete, changes it.
    const std::string table = named.table;
    const auto column = std::string(table == "songs" ? "title" : "name");
    const auto key = [&] {
        seventhslide::db::SyncBookkeeping book(office.db);
        QSqlQuery q(office.db.handle());
        REQUIRE(q.exec(QString::fromStdString("SELECT record_key FROM sync_shared WHERE record_table = '" + table
                                              + "' AND document IS NULL AND versions != '{}'")));
        REQUIRE(q.next());
        return q.value(0).toString().toStdString();
    }();
    s.laptop.db.exec("UPDATE " + table + " SET " + column + " = " + column + " || 'x' WHERE uid = '" + key + "'");
    s.link.computers = {&s.church, &s.laptop, &office};
    s.link.all();
    sync_round(s);
    for (auto* c : s.link.computers) {
        CAPTURE(c->machine);
        CHECK(c->count("SELECT COUNT(*) FROM " + table + " WHERE uid = '" + key + "'") == 1);
        CHECK(unlike_shared(*c) == "");
    }
    // A change the office makes since takes nothing from the others.
    const auto before = s.church.text("SELECT group_concat(data) FROM (SELECT data FROM service_items UNION ALL "
                                      "SELECT data FROM style_profiles)");
    named.change_namer(office.db);
    sync_round(s);
    CHECK(s.church.text("SELECT group_concat(data) FROM (SELECT data FROM service_items UNION ALL "
                        "SELECT data FROM style_profiles)")
          == before);
}

TEST_CASE("Of two records deleted that one names, the one that returns is named again, and what was changed stays",
          "[sync][whole]")
{
    Shared s;
    for (const std::string title : {"Nearer My God", "Abide With Me"}) {
        seventhslide::model::Song song;
        song.title = title;
        song.lyrics = "[V1]\nline";
        (void)seventhslide::db::SongRepository(s.church.db).insert(song);
    }
    s.church.db.exec(R"(INSERT INTO style_profiles (name, data) VALUES ('Evening', '{"songs":{}}'))");
    theme_song(s.church.db, "Evening", "Nearer My God");
    theme_song(s.church.db, "Evening", "Abide With Me");
    s.settle();
    s.link.computers = {&s.church};
    const auto nearer = s.church.text("SELECT uid FROM songs WHERE title = 'Nearer My God'");
    const auto abide = s.church.text("SELECT uid FROM songs WHERE title = 'Abide With Me'");
    for (const auto& uid : {nearer, abide}) {
        REQUIRE(seventhslide::db::SongRepository(s.church.db)
                    .remove(s.church.count("SELECT id FROM songs WHERE uid = '" + uid + "'")));
    }
    s.sync(s.church);
    snapshot_and_let_go(s, s.church);
    Computer office{"office", "Office"};
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);
    const auto data = [](Computer& c) {
        return json::parse(c.text("SELECT data FROM style_profiles WHERE name = 'Evening'"));
    };
    REQUIRE(data(office)["songs"].empty());

    s.laptop.db.exec("UPDATE songs SET key = 'D' WHERE uid = '" + nearer + "'");
    const bool changed = GENERATE(false, true);
    CAPTURE(changed);
    s.link.computers = {&s.church, &s.laptop, &office};
    if (changed) {
        // Changed at the office, and not sent: it goes as the office read it,
        // naming neither.
        s.laptop.engine.sync();
        s.link.all();
        s.church.engine.sync();
        office.db.exec(R"(UPDATE style_profiles SET data = json_set(data, '$.outputs', json('{"main":{}}'))
                          WHERE name = 'Evening')");
        s.link.all();
        s.sync(office);
        sync_round(s);
        for (auto* c : s.link.computers) {
            CAPTURE(c->machine);
            CHECK(data(*c).contains("outputs"));
            CHECK(data(*c)["songs"].empty());
        }
        return;
    }
    s.link.all();
    sync_round(s);
    for (auto* c : s.link.computers) {
        CAPTURE(c->machine);
        CHECK(themed_songs(*c, "Evening") == "Nearer My God");
        // The other is named still, as it was shared: nothing said it is not.
        seventhslide::db::SyncBookkeeping book(c->db);
        const auto uid = c->text("SELECT uid FROM style_profiles WHERE name = 'Evening'");
        CHECK(json::parse(book.shared("style_profiles", uid)->document->at("data").get<std::string>())["songs"]
                  .contains(abide));
    }
    CHECK(office.store.sequences(Numbered::Changes, machine_of("office")).empty());
}

TEST_CASE("What names a record that returned while this computer was away names it again once caught up",
          "[sync][whole]")
{
    const auto named = GENERATE(from_range(named_records()));
    CAPTURE(named.what);
    if (named.table == "service_items" || seventhslide::db::is_entry(named.named_in)) {
        return;  // an item cannot return without its service; its entries went
    }
    Shared s;
    Computer office{"office", "Office"};
    named.add(s.church);
    s.settle();
    s.link.computers = {&s.church};
    named.remove(s.church);
    s.sync(s.church);
    snapshot_and_let_go(s, s.church);
    s.add(office);
    office.engine.join(s.library);
    s.sync(office);

    // The laptop, that had not heard of the delete, changes it; the office is
    // away meanwhile, and takes it from a snapshot.
    const auto column = std::string(named.table == "songs" ? "title" : "name");
    s.laptop.db.exec("UPDATE " + named.table + " SET " + column + " = " + column + " || 'x' WHERE " + column
                     + " = 'Nearer My God'");
    s.link.computers = {&s.church, &s.laptop};
    s.link.all();
    sync_round(s);
    s.church.db.exec("UPDATE services SET name = 'Vespers' WHERE name = 'Sabbath'");
    s.sync(s.church);
    snapshot_and_let_go(s, s.church);
    s.laptop.store.drop_changes_through("church", s.church.store.dropped_through("church"));
    s.laptop.store.drop_changes_through(machine_of("laptop"), s.church.store.dropped_through(machine_of("laptop")));
    s.link.computers = {&s.church, &s.laptop, &office};
    s.link.all();
    REQUIRE(s.sync(office).caught_up);
    CHECK(unlike_shared(office) == "");
    sync_round(s);
}

TEST_CASE("What may name the records a file brings back is looked for once, however many it brings back",
          "[sync][whole]")
{
    Shared s;
    s.church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 300) "
                     "INSERT INTO web_pages (name, url) SELECT 'Page ' || i, 'https://example.com' FROM n");
    s.church.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 300) "
                     "INSERT INTO service_items (service_id, order_num, item_type, data) SELECT 1, 10 + i, 'header', "
                     "'{\"text\":\"words\"}' FROM n");
    s.settle();
    // Statements the church prepares applying ``n`` pages the office, which
    // joined before, changed or added: changed, they were deleted at the church.
    const auto prepared = [&](int n, bool returning, std::int64_t sequence) {
        std::vector<seventhslide::sync::Change> changes;
        seventhslide::db::SyncBookkeeping book(s.church.db);
        auto keys = book.shared_keys("web_pages");
        for (int i = 0; i < n; ++i) {
            const auto& key = keys.at(static_cast<std::size_t>(i));
            const auto document = *book.shared("web_pages", key)->document;
            const auto uid = returning ? key : seventhslide::crypto::sha256_hex(key + "new").substr(0, 32);
            seventhslide::sync::Change change{"web_pages", uid, false, {}, document, {}};
            for (const auto& [field, value] : document.items()) {
                change.base.emplace(field, std::nullopt);
            }
            changes.push_back(std::move(change));
        }
        if (returning) {
            for (const auto& change : changes) {
                s.church.db.exec("DELETE FROM web_pages WHERE uid = '" + change.key + "'");
            }
            s.sync(s.church);
        }
        send_from_office(s, sequence, std::move(changes));
        const auto before = s.church.db.statements_prepared();
        REQUIRE(s.church.engine.sync().files_applied == 1);
        return s.church.db.statements_prepared() - before;
    };
    const auto few = prepared(10, true, 1) - prepared(10, false, 2);
    const auto many = prepared(250, true, 3) - prepared(250, false, 4);
    CAPTURE(few, many);
    // One or two more for each, taking the id it had; none looking.
    CHECK(many - few <= 2 * 240);
}

TEST_CASE("A record deleted on two computers is not brought back by what it belongs to returning", "[sync][whole]")
{
    Shared s(true);
    const std::string target = "99999999999999999999999999999999";
    seventhslide::db::FreeformRepository freeform(s.church.db);
    const auto folder = freeform.folders().create("Talks");
    (void)freeform.folders().create("Inner", folder);
    s.settle();
    const auto uid = [&](const std::string& name) {
        return s.church.text("SELECT uid FROM freeform_folders WHERE name = '" + name + "'");
    };
    const auto talks = uid("Talks");
    const auto inner = uid("Inner");
    const auto shared = [&](const std::string& key) {
        return *seventhslide::db::SyncBookkeeping(s.laptop.db).shared("freeform_folders", key);
    };
    const auto deleted = [&](const std::string& key) {
        seventhslide::sync::Change change{"freeform_folders", key, true, {}, json(), {}};
        for (const auto& [field, version] : shared(key).versions) {
            change.base.emplace(field, version);
        }
        return change;
    };
    // The office moves the folder into one the laptop has not: held.
    auto moved = *shared(talks).document;
    moved["parent_id"] = target;
    send_to_laptop(s, machine_of("office"),
                   {{"freeform_folders", talks, false,
                     {{"parent_id", shared(talks).versions.at("parent_id")}}, moved, {}}});
    REQUIRE(s.laptop.engine.sync().held.size() == 1);
    // The annex deletes the folder with the one in it, and brings the one the
    // office moved it into; the laptop deletes both in the window as that comes.
    auto changes = std::vector{deleted(inner), deleted(talks)};
    changes.back().referrers = {{"freeform_folders", inner, shared(inner).versions}};
    auto brought = moved;
    brought["parent_id"] = nullptr;
    brought["name"] = "Brought";
    seventhslide::sync::Change added{"freeform_folders", target, false, {}, brought, {}};
    for (const auto& [field, value] : brought.items()) {
        added.base.emplace(field, std::nullopt);
    }
    changes.push_back(added);
    send_to_laptop(s, "annex", std::move(changes));
    auto window = Database::open_file(s.laptop.db.path());
    const int reading = s.laptop.faults->add(
        {.ops = {StoreOp::Read}, .under = "changes/annex/", .before = [&](StoreOp, const std::string&) {
             (void)seventhslide::db::FreeformRepository(window).delete_folder_tree(
                 window.query_int64("SELECT id FROM freeform_folders WHERE name = 'Talks'", -1));
         }});
    const auto result = s.laptop.engine.sync();
    s.laptop.faults->remove(reading);
    CHECK(result.held.empty());
    CHECK(result.changes_sent == 0);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM freeform_folders WHERE uid = '" + talks + "'") == 1);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM freeform_folders WHERE uid = '" + inner + "'") == 0);
}

TEST_CASE("A folder deleted on two computers, back alone, brings none of its entries back", "[sync][whole]")
{
    Shared s(true);
    const std::string target = "99999999999999999999999999999999";
    add_album(s);
    sync_round(s, 2);
    const auto album = s.laptop.text("SELECT uid FROM image_folders WHERE name = 'Album'");
    const auto shared = *seventhslide::db::SyncBookkeeping(s.laptop.db).shared("image_folders", album);
    // The office moves the album into a folder the laptop has not: held.
    auto moved = *shared.document;
    moved["parent_id"] = target;
    send_to_laptop(s, machine_of("office"),
                   {{"image_folders", album, false, {{"parent_id", shared.versions.at("parent_id")}}, moved, {}}});
    REQUIRE(s.laptop.engine.sync().held.size() == 1);
    // The annex deletes the album, its file leaving the entries out, and
    // brings the folder the office moved it into; the laptop deletes the album
    // in the window as that comes.
    seventhslide::sync::Change gone{"image_folders", album, true, {}, json(), {}};
    for (const auto& [field, version] : shared.versions) {
        gone.base.emplace(field, version);
    }
    auto brought = moved;
    brought["parent_id"] = nullptr;
    brought["name"] = "Brought";
    seventhslide::sync::Change added{"image_folders", target, false, {}, brought, {}};
    for (const auto& [field, value] : brought.items()) {
        added.base.emplace(field, std::nullopt);
    }
    send_to_laptop(s, "annex", {gone, added});
    auto window = Database::open_file(s.laptop.db.path());
    const int reading = s.laptop.faults->add(
        {.ops = {StoreOp::Read}, .under = "changes/annex/", .before = [&](StoreOp, const std::string&) {
             (void)seventhslide::db::MediaRepository(window).delete_folder_tree(
                 seventhslide::db::MediaKind::Image,
                 window.query_int64("SELECT id FROM image_folders WHERE name = 'Album'", -1));
         }});
    const auto result = s.laptop.engine.sync();
    s.laptop.faults->remove(reading);
    CHECK(result.held.empty());
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_folders WHERE uid = '" + album + "'") == 1);
    CHECK(s.laptop.count("SELECT COUNT(*) FROM image_folder_items i JOIN image_folders f ON f.id = i.folder_id "
                         "WHERE f.uid = '" + album + "'")
          == 0);
}

TEST_CASE("A picture deleted and used on another computer comes back where it was filed", "[sync][whole]")
{
    const bool delete_first = GENERATE(true, false);
    CAPTURE(delete_first);
    Shared s;
    add_album(s);
    s.settle();
    seventhslide::db::MediaRepository media(s.church.db);
    media.unlink_filename_from_folders(seventhslide::db::MediaKind::Image, "one.png");
    media.remove_file(seventhslide::db::MediaKind::Image, "one.png");
    std::filesystem::remove(s.church.media / "images/one.png");
    (void)seventhslide::db::ServiceRepository(s.laptop.db)
        .add_item(id_of(s.laptop, "services", "Sabbath"), "image", {{"filename", "one.png"}});
    if (delete_first) {
        s.sync(s.church);
        s.sync(s.laptop);
    } else {
        s.sync(s.laptop);
        s.sync(s.church);
    }
    sync_round(s);
    check_album(s.church);
    check_album(s.laptop);
}

TEST_CASE("A picture hidden while another computer files it is listed where it was filed", "[sync][whole]")
{
    using seventhslide::db::MediaKind;
    const bool hide_first = GENERATE(true, false);
    CAPTURE(hide_first);
    Shared s;
    add_album(s);
    s.settle();
    // Deleted from the library while something shows it: hidden.
    CHECK(seventhslide::db::MediaRepository(s.church.db)
              .unlist_files(MediaKind::Image, {"one.png"}, {"one.png"})
              .empty());
    seventhslide::db::MediaRepository laptop(s.laptop.db);
    const auto kept = laptop.folders(MediaKind::Image).create("Kept");
    laptop.move_filenames_to_folder(MediaKind::Image, {"one.png"}, kept);
    // Moving a file the library shows writes nothing to the file itself.
    for (const auto& marked : seventhslide::db::marked_records(s.laptop.db)) {
        CHECK(marked.table != "image_files");
    }
    s.sync(hide_first ? s.church : s.laptop);
    s.sync(hide_first ? s.laptop : s.church);
    sync_round(s);
    for (auto* c : {&s.church, &s.laptop}) {
        CAPTURE(c->machine);
        seventhslide::db::MediaRepository media(c->db);
        CHECK_FALSE(media.get_file(MediaKind::Image, "one.png")->library_visible);
        const auto filed = media.list_folder_files(MediaKind::Image, id_of(*c, "image_folders", "Kept"));
        REQUIRE(filed.size() == 1);
        CHECK(filed.front().file.filename == "one.png");
        CHECK(c->has_file("images/one.png"));
    }
}

TEST_CASE("A picture of an album used while another deletes the album stays, unfiled, and the album goes",
          "[sync][whole]")
{
    const bool delete_first = GENERATE(true, false);
    CAPTURE(delete_first);
    Shared s;
    add_album(s);
    s.settle();
    delete_album(s.church);
    seventhslide::db::ServiceRepository laptop(s.laptop.db);
    (void)laptop.add_item(id_of(s.laptop, "services", "Sabbath"), "image", {{"filename", "one.png"}});
    if (delete_first) {
        s.sync(s.church);
        s.sync(s.laptop);
    } else {
        s.sync(s.laptop);
        s.sync(s.church);
    }
    sync_round(s);
    for (auto* c : {&s.church, &s.laptop}) {
        CAPTURE(c->machine);
        CHECK(c->count("SELECT COUNT(*) FROM image_folders WHERE name IN ('Album', 'Inner')") == 0);
        CHECK(c->count("SELECT COUNT(*) FROM image_files WHERE filename = 'one.png'") == 1);
        CHECK(c->has_file("images/one.png"));
        CHECK(c->count("SELECT COUNT(*) FROM image_files WHERE filename = 'two.png'") == 0);
        CHECK_FALSE(c->has_file("images/two.png"));
        CHECK(c->count("SELECT COUNT(*) FROM image_folder_items WHERE filename = 'one.png'") == 0);
    }
}

TEST_CASE("An album deleted while another takes a picture out of it, unsent, stays without the picture", "[sync][whole]")
{
    Shared s;
    add_album(s);
    s.settle();
    s.church.db.exec("DELETE FROM image_folder_items WHERE filename = 'one.png'");
    delete_album(s.laptop);
    s.sync(s.laptop);
    s.sync(s.church);
    sync_round(s);
    for (auto* c : {&s.church, &s.laptop}) {
        CAPTURE(c->machine);
        CHECK(c->count("SELECT COUNT(*) FROM image_folders WHERE name = 'Album'") == 1);
        CHECK(c->text("SELECT group_concat(filename, ' ') FROM (SELECT i.filename FROM image_folder_items i "
                      "JOIN image_folders f ON f.id = i.folder_id WHERE f.name = 'Album' ORDER BY i.filename)")
              == "ab12.png two.png");
    }
}

TEST_CASE("A computer that holds the library has what the editors resend after it kept some of it", "[sync][whole]")
{
    const auto edit = GENERATE(from_range(album_edits()));
    CAPTURE(edit.what);
    Shared s;
    Computer server{"server", "Church server"};
    server.engine.set_holds_only(true);
    s.add(server, Role::Viewer);
    server.engine.join(s.library);
    s.sync(server);
    add_album(s);
    s.settle();
    s.sync(server);
    // It hears of the edit, then of the delete, which it keeps the album from;
    // then of the laptop's, which kept it too.
    edit.make(s.laptop);
    delete_album(s.church);
    s.sync(s.laptop);
    s.sync(server);
    s.link.hidden = machine_of("laptop");
    s.church.store.set_aside(Numbered::Changes, machine_of("laptop"),
                             s.laptop.store.sequences(Numbered::Changes, machine_of("laptop")).back());
    s.church.engine.sync();
    s.link.all();
    s.sync(server);
    s.link.hidden.clear();
    s.link.all();
    sync_round(s);
    check_album(server);
}

TEST_CASE("What names a record a held change brings back names it again on a computer that joined with both",
          "[sync][whole]")
{
    const auto named = named_records().back();
    REQUIRE(named.table == "songs");
    Shared s;
    named.add(s.church);
    s.settle();
    const auto song = s.church.text("SELECT uid FROM songs WHERE title = 'Nearer My God'");
    const auto document = *seventhslide::db::read_record(s.church.db, "songs", song);
    named.remove(s.church);
    s.settle();
    REQUIRE(s.snapshot(s.church));
    const auto name = s.church.store.snapshots().back();
    auto snapshot = s.church.snapshot(name);
    // Held by the snapshot's writer, and not by the one joining.
    seventhslide::sync::Change change{"songs", song, false, {}, document, {}};
    for (const auto& [field, value] : document.items()) {
        change.base.emplace(field, std::nullopt);
    }
    auto waiting = seventhslide::sync::change_to_json(change);
    waiting["counter"] = snapshot.counter;
    waiting["computer"] = "Office";
    snapshot.held.push_back({"songs", song, machine_of("office"), 1, waiting});
    Computer pew{"pew"};
    seventhslide::test::write_snapshot(pew.store, name, snapshot, identity(name.machine).key);
    pew.engine.join(snapshot.library);
    REQUIRE(themed_songs(pew, "Evening").empty());
    CHECK(pew.engine.sync().held.empty());
    CHECK(themed_songs(pew, "Evening") == "Nearer My God");
    CHECK(seventhslide::db::marked_records(pew.db).empty());
}

TEST_CASE("A record deleted here that comes back is named by what the others have naming it, and no more",
          "[sync][whole]")
{
    Shared s;
    const auto named = named_records().back();
    REQUIRE(named.table == "songs");
    named.add(s.church);
    s.settle();
    // Deleted at the church, unsent; the laptop's style profile lets go of the
    // song, and then, sent after, the song is changed.
    named.remove(s.church);
    // (As the church reads it already: its row keeps the song's id.)
    s.laptop.db.exec(R"(UPDATE style_profiles SET data = '{"song_verse_orders":{},"songs":{}}' WHERE name = 'Evening')");
    s.sync(s.laptop);
    s.laptop.db.exec("UPDATE songs SET key = 'F' WHERE title = 'Nearer My God'");
    s.sync(s.laptop);
    const auto result = s.sync(s.church);
    CHECK(result.files_applied == 2);
    CHECK(result.changes_sent == 0);
    CHECK(s.church.count("SELECT COUNT(*) FROM songs WHERE title = 'Nearer My God'") == 1);
    CHECK(json::parse(s.church.text("SELECT data FROM style_profiles WHERE name = 'Evening'"))["songs"].empty());
    CHECK(unlike_shared(s.church) == "");
    sync_round(s);
}

TEST_CASE("An album deleted in the window while catching up is worked out goes with its entries", "[sync][whole]")
{
    Shared s(true);
    add_album(s);
    s.settle();
    away_while(s, [&] { s.church.db.exec("UPDATE services SET name = 'Evening worship'"); },
               seventhslide::sync::k_snapshot_part_bytes);
    auto window = Database::open_file(s.laptop.db.path());
    bool deleted = false;
    const int reading = s.laptop.faults->add(
        {.ops = {StoreOp::ReadPart}, .before = [&](StoreOp, const std::string&) {
             if (!std::exchange(deleted, true)) {
                 REQUIRE(seventhslide::db::MediaRepository(window)
                             .delete_folder_tree(seventhslide::db::MediaKind::Image,
                                                 window.query_int64("SELECT id FROM image_folders WHERE name = 'Album'",
                                                                    -1))
                             .size()
                         == 4);
             }
         }});
    REQUIRE(s.laptop.engine.sync(true, s.heard_by(s.laptop)).caught_up);
    s.laptop.faults->remove(reading);
    REQUIRE(deleted);
    s.link.all();
    sync_round(s);
    CHECK(s.church.count("SELECT COUNT(*) FROM image_folder_items WHERE filename IN ('one.png', 'two.png', 'inner.png')")
          == 0);
    CHECK(s.church.count("SELECT COUNT(*) FROM image_folder_items WHERE filename = 'ab12.png'") == 2);
}

TEST_CASE("Two editors who take turns, one computer away meanwhile and one joining, all have the same", "[sync][moves]")
{
    const auto seed = GENERATE(range(1U, 5U));
    CAPTURE(seed);
    CHECK(run_in_turn(seed) == "");
}

TEST_CASE("Editors at once, one computer that holds the library and one joining, all the editors have the same",
          "[sync][whole]")
{
    const auto seed = GENERATE(range(1U, 3U));
    CAPTURE(seed);
    CHECK(run_at_once(seed) == "");
}

// SEVENTHSLIDE_SEEDS seeds (default 200) from SEVENTHSLIDE_SEED (default 1):
// editors in turn and at once, who all have the same in the end, as has a
// computer joining. At once, of the seeds 1000 to 1299 and 2000 to 2299 they
// do not with
//   - 1002, 1029, 1045, 1174, 2145, 2202, 2232 and 2254: a record changed and
//     sent, then deleted and not sent, by one that then takes another's delete
//     for its own;
//   - 1294, 2058, 2117 and 2170: a change naming a record gone for good, held
//     where it came after the delete and applied where it came before;
//   - 2100: a record changed and then deleted by one, whose change had taken
//     the place of another's, which brings the record back on each computer
//     where it arrives after the delete.
TEST_CASE("Many random edits", "[.fuzz]")
{
    const auto from = static_cast<unsigned>(seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1));
    const auto seeds = static_cast<unsigned>(seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 200));
    for (unsigned seed = from; seed < from + seeds; ++seed) {
        INFO("seed " << seed);
        CHECK(run_in_turn(seed) == "");
        CHECK(run_at_once(seed) == "");
    }
}

// The same change files in any order, batching or snapshot (sync_order.hpp):
// three editors and a server edit, sync, pass files on and let old ones go
// by a seed; every file and snapshot any of them had is kept; then fresh
// computers are fed those files in other orders, and every computer's
// library is compared.

namespace {

namespace order = seventhslide::test::order;

/// How a history is drawn.
struct OrderOptions {
    RandomEdits::Kinds kinds = RandomEdits::Kinds::Wider;
    bool deletes = true;
    bool word_lists = true;
    int steps = 150;
    /// Fresh computers fed the files (``order::holder_kind``), besides the
    /// one fed the server's own arrivals.
    int holders = 8;
};

/// The weights of a history's events, out of their sum: an edit, a sync, a
/// pass from one computer to another, letting old files go, nothing.
constexpr int k_edit_weight = 8;
constexpr int k_sync_weight = 4;
constexpr int k_pass_weight = 4;
constexpr int k_let_go_weight = 2;
constexpr int k_idle_weight = 2;

/// The history of ``seed`` (``order::SeedRun``): the church, the laptop and
/// the office edit, sync, pass on what they have and let old files go, by
/// ``options``; a server that holds the library joins at a step drawn; then
/// they settle, and the church writes the last snapshot. Every file and
/// snapshot a store had is kept in ``run.archive``, the editors' and the
/// server's libraries go in ``run.actors``, and what entered the server's
/// store before each of its syncs in ``server``. The library's uid.
///
/// The time every computer is heard at, and files are let go of by, is
/// ``k_now``, before the day the tests run: a computer is away when its last
/// file (made at the real time) and what was heard of it are more than 90
/// days before it, and a snapshot's parts go by their age against the real
/// clock, so neither happens.
std::string order_history(unsigned seed, const OrderOptions& options, order::SeedRun& run, order::Script& server)
{
    RandomEdits edits(seed, options.kinds);
    edits.deletes = options.deletes;
    edits.word_lists = options.word_lists;
    Shared s(false, [&](Database& db) {
        edits.fill(db);
        if (options.kinds == RandomEdits::Kinds::Wider) {
            edits.fill_more(db, s.church.media);
        }
    });
    Computer office{"office", "Office"};
    Computer holding{"server", "Server"};
    holding.engine.set_holds_only(true);
    holding.engine.set_writes_snapshots(false);
    const std::vector<Computer*> editors{&s.church, &s.laptop, &office};
    for (auto* c : editors) {
        c->engine.set_snapshot_after(3);
    }
    std::vector<Computer*> joined{&s.church, &s.laptop};
    auto& archive = run.archive;
    std::map<std::string, seventhslide::sync::SyncResult> last;

    // What the server's store holds that it was not said to hold yet.
    std::set<order::FileName> files_seen;
    std::vector<SnapshotName> snapshots_seen;
    const auto arrived = [&] {
        for (const auto& machine : holding.store.machines(Numbered::Changes)) {
            for (const auto n : holding.store.sequences(Numbered::Changes, machine)) {
                if (files_seen.insert({machine, n}).second) {
                    server.arrivals.emplace_back(order::FileName{machine, n});
                }
            }
        }
        std::vector<SnapshotName> fresh;
        for (const auto& name : holding.store.snapshots()) {
            if (std::ranges::find(snapshots_seen, name) == snapshots_seen.end()) {
                fresh.push_back(name);
                snapshots_seen.push_back(name);
            }
        }
        // Two stored by one pass: each was newer than the store's then.
        std::ranges::sort(fresh, seventhslide::sync::older);
        server.arrivals.insert(server.arrivals.end(), fresh.begin(), fresh.end());
    };
    // What each other computer joined applied, as heard over a connection.
    const auto heard_of = [&](Computer& c) {
        std::map<std::string, seventhslide::sync::Progress> heard;
        for (auto* other : joined) {
            if (other != &c) {
                heard[other->machine] = {seventhslide::db::SyncBookkeeping(other->db).applied(), k_now};
            }
        }
        return heard;
    };
    const auto sync_at = [&](Computer& c) {
        if (&c == &holding) {
            arrived();
            server.arrivals.emplace_back(order::Sync{true});
        }
        auto result = c.engine.sync(true, heard_of(c));
        if (result.apart) {
            run.findings.push_back({"harness", "-", "-", {{c.machine}}, "", {}, "a sync in the history was apart"});
        }
        run.counts.history_catch_ups += result.caught_up ? 1 : 0;
        last[c.machine] = result;
        return result;
    };
    const auto join_server = [&] {
        s.add(holding, Role::Viewer);
        holding.engine.join(s.library);
        const auto there = holding.store.snapshots();
        if (const auto newest = std::ranges::max_element(there, seventhslide::sync::older); newest != there.end()) {
            server.join = *newest;
        }
        snapshots_seen = there;
        arrived();
        joined.push_back(&holding);
    };
    // As the link lets files go (``LibrarySync::Work::prune``), each kept
    // first.
    const auto let_go = [&](Computer& c) {
        archive.harvest(c.store);
        seventhslide::db::SyncBookkeeping book(c.db);
        const auto old = seventhslide::sync::old_files(c.store, seventhslide::sync::read_members(c.store, s.library),
                                                       c.machine, book.applied(), book.counter(), heard_of(c), k_now);
        for (const auto& [machine, through] : old.changes_through) {
            for (const auto n : c.store.sequences(Numbered::Changes, machine)) {
                run.counts.let_go += n <= through ? 1 : 0;
            }
        }
        seventhslide::sync::let_go(c.store, old);
    };

    s.add(office);
    office.engine.join(s.library);
    joined.push_back(&office);
    sync_at(office);
    s.link.all();
    const auto pick = [&] { return joined[static_cast<std::size_t>(edits.below(static_cast<int>(joined.size())))]; };
    const int server_at = edits.below(30);
    for (int step = 0; step < options.steps; ++step) {
        if (step == server_at) {
            join_server();
        }
        int event = edits.below(k_edit_weight + k_sync_weight + k_pass_weight + k_let_go_weight + k_idle_weight);
        if ((event -= k_edit_weight) < 0) {
            auto& c = *editors[static_cast<std::size_t>(edits.below(static_cast<int>(editors.size())))];
            edits.edit(c.db, c.media);
        } else if ((event -= k_sync_weight) < 0) {
            sync_at(*pick());
        } else if ((event -= k_pass_weight) < 0) {
            auto* from = pick();
            auto* to = pick();
            if (from != to) {
                s.link.pass(*from, *to);
            }
        } else if ((event -= k_let_go_weight) < 0) {
            let_go(*pick());
        }
    }
    for (auto* c : joined) {
        archive.harvest(c->store);
    }
    archive.mark_mid_history();
    run.counts.mid_snapshots = static_cast<int>(archive.mid_history().size());
    if (server_at >= options.steps) {
        join_server();
    }

    // Settle: every computer syncs, and what they sent reaches the others,
    // until a whole round moves nothing.
    s.link.all();
    bool settled = false;
    for (int round = 0; round < 8 && !settled; ++round) {
        settled = true;
        for (auto* c : joined) {
            const auto result = sync_at(*c);
            run.counts.settling_files += result.changes_sent > 0 ? 1 : 0;
            settled = settled && result.changes_sent == 0 && result.files_applied == 0;
        }
        s.link.all();
    }
    if (!settled) {
        run.findings.push_back({"settle", "-", "-", {}, "", {}, "still moving after 8 rounds"});
    }
    (void)s.church.engine.snapshot();
    s.link.all();
    for (auto* c : joined) {
        archive.harvest(c->store);
    }
    run.counts.final_snapshot = archive.mark_final();
    for (auto* c : joined) {
        auto state = order::state_of(c->db);
        const bool editor = c != &holding;
        if (editor) {
            state.forget(order::Aspect::Counter);  // its own edits decide it
        }
        const auto incomplete = order::incomplete_of(state, last[c->machine], archive);
        run.actors.push_back({c->machine, editor ? order::ActorRole::Editor : order::ActorRole::Server,
                              std::move(state), incomplete, std::nullopt});
    }
    run.counts.files = static_cast<int>(archive.files.size());
    run.counts.bible_pairs = order::bible_pairs(archive);
    run.counts.split_fields = order::split_fields(archive);
    return s.library;
}

/// One seed of the arrival-order test: its history, then the holders.
order::SeedRun run_order_seed(unsigned seed, const OrderOptions& options)
{
    order::SeedRun run;
    run.seed = seed;
    QElapsedTimer timer;
    timer.start();
    try {
        order::Script server;
        const auto library = order_history(seed, options, run, server);
        order::replay(run, library, options.holders, server);
    } catch (const std::exception& ex) {
        run.findings.push_back(order::threw(ex.what()));
    } catch (...) {
        // A REQUIRE that failed, said by Catch2 already: the sweep goes on.
        run.findings.push_back(order::threw("a check failed"));
    }
    run.seconds = static_cast<double>(timer.elapsed()) / 1000;
    return run;
}

/// The change files of ``run``, by name.
std::vector<order::FileName> file_names(const order::SeedRun& run)
{
    std::vector<order::FileName> out;
    for (const auto& [name, file] : run.archive.files) {
        out.push_back(name);
    }
    return out;
}

}  // namespace

// SEVENTHSLIDE_SEEDS seeds (default 50) from SEVENTHSLIDE_SEED (default 1),
// each a history of SEVENTHSLIDE_ORDER_STEPS steps (default 150). Each red
// seed is printed, with its findings and the command that runs it again;
// SEVENTHSLIDE_ORDER_DETAIL=1 adds each finding's example, its trace and the
// scripts that disagree; SEVENTHSLIDE_ORDER_REPORT=<file> writes a JSON line
// for each red seed; SEVENTHSLIDE_ORDER_SHRINK=1 runs a red seed again on
// shorter histories and says the shortest that finds the same. Red on main:
// the engine's work is to make it green (docs/BUILDING.md).
TEST_CASE("The same change files, in any order, batching or snapshot, give every computer one library", "[.order]")
{
    using seventhslide::test::env_number;
    const auto from = static_cast<unsigned>(env_number("SEVENTHSLIDE_SEED", 1));
    const auto seeds = static_cast<unsigned>(env_number("SEVENTHSLIDE_SEEDS", 50));
    OrderOptions options;
    options.steps = env_number("SEVENTHSLIDE_ORDER_STEPS", 150);
    REQUIRE(seeds > 0);
    REQUIRE(options.steps > 0);
    const bool detail = env_number("SEVENTHSLIDE_ORDER_DETAIL", 0) != 0;
    const bool shrink = env_number("SEVENTHSLIDE_ORDER_SHRINK", 0) != 0;
    const char* report = std::getenv("SEVENTHSLIDE_ORDER_REPORT");
    std::ofstream lines;
    if (report != nullptr) {
        lines.open(report);
        REQUIRE(lines);
    }
    order::Summary summary;
    for (unsigned seed = from; seed < from + seeds; ++seed) {
        const auto run = run_order_seed(seed, options);
        summary.add(run);
        if (run.findings.empty()) {
            continue;
        }
        std::cout << order::seed_report(run, detail) << std::flush;
        if (lines.is_open()) {
            lines << order::json_line(run) << "\n";
        }
        if (shrink) {
            // A shorter history is the longer's first steps, settled.
            const auto& first = run.findings.front();
            auto shorter = options;
            bool shrunk = false;
            for (int runs = 0; runs < 15 && !shrunk && (shorter.steps = 10 * (runs + 1)) < options.steps; ++runs) {
                const auto again = run_order_seed(seed, shorter);
                shrunk = std::ranges::any_of(again.findings, [&](const order::Finding& f) {
                    return f.kind == first.kind && f.aspect == first.aspect && f.table == first.table;
                });
            }
            std::cout << "  " << first.kind << " " << first.aspect << " " << first.table
                      << (shrunk ? " is found in " + std::to_string(shorter.steps) + " steps"
                                 : " is found in no shorter history tried")
                      << "\n";
        }
    }
    std::cout << summary.text() << std::flush;
    INFO(summary.text());
    CHECK(summary.red() == 0);
}

// Of the first 20 seeds, run as here, none was red. 8 of them are red when a
// change applied lets the last value to come win (sync_engine_merge.cpp's
// "a later change to it is here already" left out): the 8 with a field last
// set on two computers at once (order::split_fields), which is what that
// guard decides. These two are of those 8, and have holders that catch up
// onto files applied already. Both are checked, so a change to the history,
// the scripts or the link that leaves a seed without one fails here; pick
// the seeds again then, by the same sweep. Nothing such a history makes is
// held, so held changes are left to [.order].
TEST_CASE("Computers that delete nothing and change no list of words agree, whatever the order, and a seed run "
          "twice gives the same",
          "[sync]")
{
    OrderOptions options;
    options.deletes = false;
    options.word_lists = false;
    options.steps = 60;
    options.holders = 6;
    for (const unsigned seed : {1U, 9U}) {
        CAPTURE(seed);
        const auto run = run_order_seed(seed, options);
        CHECK(run.counts.split_fields > 0);
        CHECK(run.counts.holder_catch_ups > 0);
        std::string found;
        for (const auto& f : run.findings) {
            found += order::finding_text(f) + "\n";
        }
        CHECK(found == "");
    }

    // A seed of the whole test, shorter, run twice in this process: the same
    // files, libraries and findings. It is red today (rows of services and
    // their items), so the findings compared are some. The library's own
    // uid is drawn anew for each library made (schema.cpp), the same on
    // every computer of a run: it is the one difference there may be.
    constexpr unsigned k_twice_seed = 7;
    OrderOptions whole;
    whole.steps = 30;
    whole.holders = 6;
    const auto run = run_order_seed(k_twice_seed, whole);
    const auto again = run_order_seed(k_twice_seed, whole);
    CHECK(file_names(again) == file_names(run));
    REQUIRE(again.actors.size() == run.actors.size());
    for (std::size_t i = 0; i < run.actors.size(); ++i) {
        CAPTURE(run.actors[i].label);
        CHECK(again.actors[i].label == run.actors[i].label);
        std::string differs;
        for (const auto& d : order::compare(run.actors[i].state, again.actors[i].state)) {
            if (d.table != "library_meta" || d.key != seventhslide::db::k_library_uid_key) {
                differs += std::string(order::aspect_name(d.aspect)) + " " + d.table + " " + d.key + "\n";
            }
        }
        CHECK(differs == "");
    }
    CHECK(again.findings == run.findings);
}
