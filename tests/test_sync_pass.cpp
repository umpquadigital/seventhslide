// One sync of a library, whole (sync/sync_pass.hpp): what it says it came to, what
// it does with files it cannot take, a store that fails and a library put back,
// when it writes a snapshot, and which media files it takes off the disk.

#include "fault_store.hpp"
#include "member_library.hpp"
#include "member_test_helpers.hpp"
#include "parish.hpp"
#include "random_edits.hpp"
#include "record_writes.hpp"
#include "sync_history_helpers.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/db/song_repository.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/signage/program.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/library_media.hpp>
#include <seventhslide/sync/media_pieces.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/signed_file.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/sync_pass.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <nlohmann/json.hpp>

#include <QSqlQuery>
#include <QSqlRecord>
#include <QString>
#include <QVariant>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide;
using sync::FileCounts;
using sync::FileId;
using sync::Numbered;
using sync::Role;
using test::check_same;
using test::Fault;
using test::FaultPlan;
using test::k_grace;
using test::k_hope;
using test::k_joy;
using test::k_peace;
using test::MemberLibrary;
using test::Parish;
using test::StoreOp;
using test::title;
using test::write;
using Did = MemberLibrary::Did;
using End = sync::Outcome::End;

namespace {

/// Every row of the tables that sync, as it is.
std::map<std::string, std::vector<std::string>> every_row(db::Database& db)
{
    std::map<std::string, std::vector<std::string>> out;
    for (const auto table : db::record_tables_in_order()) {
        QSqlQuery q(db.handle());
        REQUIRE(q.exec(QString::fromStdString("SELECT * FROM " + std::string(table) + " ORDER BY rowid")));
        auto& rows = out[std::string(table)];
        while (q.next()) {
            std::string row;
            for (int i = 0; i < q.record().count(); ++i) {
                row += q.value(i).toString().toStdString() + "|";
            }
            rows.push_back(std::move(row));
        }
    }
    return out;
}

/// The change file ``file`` in ``computer``'s store.
std::filesystem::path path_of(MemberLibrary& computer, const FileId& file)
{
    return computer.store().root() / "changes" / file.machine / test::numbered_file_name(file.sequence);
}

/// Writes ``computer``'s change file ``file`` again, its body changed, signed as it
/// was: as a SeventhSlide other than this one would.
void write_anew(MemberLibrary& computer, const std::string& name, const FileId& file,
                const std::function<void(nlohmann::json&)>& change)
{
    const auto text = computer.store().read(Numbered::Changes, file.machine, file.sequence);
    auto body = nlohmann::json::parse(text.substr(text.find('\n') + 1));
    change(body);
    std::ofstream(path_of(computer, file), std::ios::binary | std::ios::trunc)
        << sync::sign_file(sync::change_file_name(std::string(32, 'e'), file), body.dump(), test::named(name).key);
}

/// A file ``computer`` cannot read: some of it is lost.
void damage(const std::filesystem::path& file)
{
    REQUIRE(std::filesystem::exists(file));
    std::filesystem::resize_file(file, std::filesystem::file_size(file) / 2);
}

/// Adds the image ``name`` to ``computer``'s library, and its file to its folder
/// unless that is ``lost``.
void add_image(MemberLibrary& computer, const std::string& name, bool lost = false)
{
    if (!lost) {
        std::filesystem::create_directories(computer.media() / "images");
        std::ofstream(computer.media() / "images" / name) << name;
    }
    db::MediaRepository(computer.db).upsert_file(db::MediaKind::Image, name, "A picture");
}
void delete_image(MemberLibrary& computer, const std::string& name)
{
    REQUIRE(test::delete_record(computer.db, "image_files", name));
}
bool has_file(MemberLibrary& computer, const std::string& name)
{
    return std::filesystem::exists(computer.media() / "images" / name);
}
bool declared(MemberLibrary& computer, const std::string& name)
{
    return db::SyncBookkeeping(computer.db).media_digest("images/" + name).has_value();
}

}  // namespace

TEST_CASE("Putting a library online changes none of its rows, and it arrives whole", "[sync][pass]")
{
    const auto seed = GENERATE(range(0U, 6U));
    CAPTURE(seed);
    test::RandomEdits work(seed, test::RandomEdits::Kinds::Wider);
    MemberLibrary church("church", std::string(32, 'e'));
    const auto admin = church.found();
    work.fill(church.db);
    work.fill_more(church.db, church.media());
    for (int i = 0; i < 40; ++i) {
        work.edit(church.db, church.media());
    }
    church.with.file_bytes = seed % 2 == 0 ? 1 : 1U << 20U;
    church.start();
    const auto before = every_row(church.db);
    REQUIRE(church.sync() == Did::Synced);
    CHECK(every_row(church.db) == before);

    MemberLibrary ada("ada", std::string(32, 'e'));
    ada.join(church, admin);
    REQUIRE(ada.sync() == Did::Synced);
    check_same(ada, church);
    const auto changes = church.changes_made();
    const auto stored = church.stored();
    CHECK(church.sync() == Did::Synced);
    CHECK(church.changes_made() == changes);
    CHECK(church.stored() == stored);
}

TEST_CASE("A large library is held from its first share's first file on, with its media files read", "[sync][pass]")
{
    MemberLibrary church("church", std::string(32, 'e'));
    (void)church.found();
    add_image(church, "a.png");
    const test::TempDir disk;
    church.with.pieces = sync::PieceHashes(disk.path);
    church.with.long_go_bytes = 40000;  // the database is larger than twice that, and what goes smaller
    std::vector<bool> told;
    bool read = false;
    church.with.holds_long = [&](bool begins) {
        told.push_back(begins);
        read = begins ? church.with.pieces.load("images/a.png", 5).has_value() : read;
    };
    church.start();
    REQUIRE(church.sync() == Did::Synced);
    CHECK(told == std::vector{true, false});
    CHECK(read);

    write(church, k_joy, "Joy");
    REQUIRE(church.sync() == Did::Synced);
    CHECK(told.size() == 2);
}

TEST_CASE("Whoever saves is told once that had what is sent read twice in vain, where it takes long", "[sync][pass]")
{
    MemberLibrary church("church", std::string(32, 'e'));
    (void)church.found();
    add_image(church, "0.png");
    const test::TempDir disk;
    church.back_up(disk.path);
    auto app = db::Database::open_file(disk.path / "library.db");
    std::vector<bool> told;
    church.with.holds_long = [&](bool begins) { told.push_back(begins); };
    // The app adds pictures as each is read, which it can: nobody is kept waiting then.
    int added = 0;
    const auto add = [&](int pictures) {
        for (int i = 0; i < pictures; ++i) {
            const auto name = std::to_string(++added) + ".png";
            std::ofstream(church.media() / "images" / name) << name;
            db::MediaRepository(app).upsert_file(db::MediaKind::Image, name, "A picture");
        }
    };
    church.with.stop = [&] {
        CHECK((told.empty() || !told.back()));
        add(added < 6 ? 1 : 0);
        return false;
    };
    SECTION("long")
    {
        church.with.long_read = std::chrono::milliseconds(0);
        church.put_back(disk.path, true);
        REQUIRE(church.sync() == Did::Synced);
        CHECK(std::ranges::count(told, true) > 1);
        CHECK(std::ranges::count(told, true) == std::ranges::count(told, false));
        CHECK_FALSE(told.back());
        CHECK(added == 6);
    }
    SECTION("long, once for all the pictures of a try, and as it was told when it is stopped in them")
    {
        const bool stops = GENERATE(false, true);
        int read_meanwhile = 0;
        church.with.stop = [&] {
            CHECK((told.empty() || !told.back()));
            if (told.empty()) {
                add(added < 99 ? 3 : 0);
                return false;
            }
            return ++read_meanwhile == 2 && stops;
        };
        church.with.long_read = std::chrono::milliseconds(0);
        church.put_back(disk.path, true);
        CHECK(church.sync() == (stops ? Did::Failed : Did::Synced));
        CHECK(told == (stops ? std::vector{true, false} : std::vector{true, false, true, false}));
        CHECK(read_meanwhile >= 2);
    }
    SECTION("not long")
    {
        church.put_back(disk.path, true);
        REQUIRE(church.sync() == Did::Synced);
        CHECK(told.empty());
        CHECK(added == 6);
    }
}

TEST_CASE("A sync says what it sent, and which records came", "[sync][pass]")
{
    Parish p;
    write(p.ada, k_joy, "Joy");
    write(p.ada, k_hope, "Hope springs");
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.outcome.machine == p.ada.id());
    CHECK(p.ada.outcome.files_sent == 1);
    CHECK(p.ada.outcome.files_applied == 0);
    CHECK(p.ada.told.empty());
    REQUIRE(p.ada.outcome.sent.size() == 2);
    CHECK(p.ada.outcome.sent[0].title == "Hope springs");
    CHECK(p.ada.outcome.sent[0].fields == std::vector<std::string>{"title"});
    CHECK(p.ada.outcome.sent[1].title == "Joy");
    CHECK(p.ada.outcome.sent[1].added);

    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(p.church.outcome.files_sent == 0);
    CHECK(p.church.outcome.files_applied == 1);
    CHECK(p.church.outcome.sent.empty());
    REQUIRE(p.church.told.size() == 1);
    CHECK(p.church.told[0].keys("songs") == std::set<std::string>{k_hope.key, k_joy.key});
    CHECK(p.church.outcome.held == p.ada.outcome.held);
}

TEST_CASE("A library that is joined has nothing until its first files come, and is not opened before", "[sync][pass]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join_list(p.church, p.admin, Role::Editor);
    const auto changes = ben.changes_made();
    CHECK(ben.sync() == Did::Arriving);
    CHECK_FALSE(ben.outcome.arrived);
    CHECK(ben.outcome.waits.empty());
    CHECK(ben.changes_made() == changes);
    SECTION("then it has them")
    {
        write(p.church, k_joy, "Joy");
        REQUIRE(p.church.sync() == Did::Synced);
        ben.with.batch_bytes = 1;
        ben.start();
        ben.meet(p.church);
        CHECK(ben.sync() == Did::Synced);
        CHECK(ben.outcome.arrived);
        CHECK(ben.outcome.files_applied == 2);
        check_same(ben, p.church);
    }
    SECTION("one that holds anything by then is left as it is")
    {
        write(ben, k_joy, "Joy");
        ben.meet(p.church);
        const auto rows = every_row(ben.db);
        CHECK(ben.sync() == Did::Failed);
        CHECK(ben.outcome.end == End::NotEmpty);
        CHECK_FALSE(ben.outcome.problem.empty());
        CHECK_FALSE(ben.outcome.arrived);
        CHECK(every_row(ben.db) == rows);
    }
    SECTION("removed before any came, it is off the list")
    {
        p.remove(ben);
        ben.meet(p.church);
        CHECK(ben.sync() == Did::Stopped);
        CHECK_FALSE(ben.outcome.arrived);
    }
}

TEST_CASE("One that lacks files no connected computer can give says which, and an editor that holds them answers once",
          "[sync][pass]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    write(p.ada, k_joy, "Joy");
    write(p.ada, k_grace, "Grace");
    REQUIRE(p.ada.sync() == Did::Synced);
    ben.meet(p.ada);
    REQUIRE(ben.sync() == Did::Synced);
    p.church.meet(p.ada);
    p.church.with.now_and_then = std::chrono::hours(1);
    p.church.start();
    REQUIRE(p.church.sync() == Did::Synced);
    // Ada let its file go by a snapshot of Ben's, whom the church makes a viewer.
    p.ada.take_snapshot(ben, ben.write_snapshot());
    p.ada.let_files_go({&p.church, &ben});
    REQUIRE_FALSE(p.ada.stored().contains("file " + p.ada.id() + " 1"));
    p.make(ben, Role::Viewer);
    p.ada.take_entries(p.church);

    // Eve meets only Ada, who says that it let the files go.
    MemberLibrary eve("eve", std::string(32, 'e'));
    eve.join_list(p.church, p.admin, Role::Viewer);
    p.ada.take_entries(eve);
    p.ada.with.snapshot_after = 1000;
    p.ada.start();
    eve.meet(p.ada);
    REQUIRE(eve.sync() == Did::Arriving);
    CHECK(eve.outcome.waits == FileCounts{{p.ada.id(), 1}, {p.church.id(), 1}});

    SECTION("an editor that has them as files sees nothing else that calls for one")
    {
        REQUIRE(p.church.sync() == Did::Synced);
        REQUIRE_FALSE(p.church.outcome.snapshot);
        p.church.sync({.settled = true, .waits = eve.outcome.waits});
        CHECK(p.church.outcome.snapshot);
        p.church.sync({.settled = true, .waits = eve.outcome.waits});
        CHECK_FALSE(p.church.outcome.snapshot);
        eve.meet(p.church);
        CHECK(eve.sync() == Did::Synced);
        CHECK(eve.outcome.waits.empty());
        check_same(eve, p.church);

        // For one that names ever higher numbers, one is written in an hour.
        write(p.church, k_peace, "Peace");
        const sync::Heard high{.settled = true, .waits = {{p.church.id(), 100}}};
        p.church.sync(high);
        CHECK(p.church.outcome.files_sent == 1);
        CHECK_FALSE(p.church.outcome.snapshot);
        p.church.start();
        p.church.sync(high);
        CHECK(p.church.outcome.snapshot);
        // Nor any while it has none of that computer's that the last lacks.
        p.church.start();
        p.church.sync(high);
        CHECK_FALSE(p.church.outcome.snapshot);
    }
    SECTION("one whose own files are nowhere else writes one at its next sync")
    {
        REQUIRE(p.ada.sync() == Did::Synced);
        CHECK(p.ada.outcome.snapshot);
        eve.meet(p.ada);
        CHECK(eve.sync() == Did::Synced);
        CHECK(title(eve, k_grace) == "Grace");
    }
    SECTION("while there may be more to come, none is said to be missing")
    {
        eve.sync({.settled = false, .let_go = eve.heard().let_go});
        CHECK(eve.outcome.waits.empty());
    }
}

TEST_CASE("A snapshot is written once so many files are in none, and holds what was shared", "[sync][pass]")
{
    Parish p;
    p.ada.with.snapshot_after = 3;
    p.ada.start();
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK_FALSE(p.ada.outcome.snapshot);
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK_FALSE(p.ada.outcome.snapshot);
    write(p.ada, k_grace, "Grace");
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.outcome.snapshot);
    CHECK(p.ada.outcome.in_snapshots == p.ada.held());
    CHECK(p.ada.outcome.snapshot_bytes > 0);

    // A viewer writes none.
    MemberLibrary vi("vi", std::string(32, 'e'));
    vi.with.snapshot_after = 1;
    vi.start();
    vi.join(p.church, p.admin, Role::Viewer);
    REQUIRE(vi.sync() == Did::Synced);
    CHECK_FALSE(vi.outcome.snapshot);
}

TEST_CASE("A snapshot that cannot be written is said, is tried again after a while, and the sync stands",
          "[sync][pass]")
{
    Parish p;
    p.ada.with.snapshot_after = 1;
    p.ada.with.now_and_then = std::chrono::hours(1);
    auto faults = std::make_shared<FaultPlan>();
    faults->add({.ops = {StoreOp::WritePart}, .times = 1, .fault = Fault::WriteFails});
    p.ada.start_with(faults);
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.outcome.files_sent == 1);
    CHECK_FALSE(p.ada.outcome.snapshot);
    const auto why = p.ada.outcome.snapshot_problem;
    CHECK_FALSE(why.empty());
    const auto tried = faults->calls(StoreOp::WritePart);
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.outcome.snapshot_problem == why);
    CHECK(faults->calls(StoreOp::WritePart) == tried);

    p.ada.start();
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.outcome.snapshot);
    CHECK(p.ada.outcome.snapshot_problem.empty());
}

TEST_CASE("A file that cannot be taken holds up only its writer, and is said", "[sync][pass]")
{
    Parish p;
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    write(p.ada, k_grace, "Grace");
    REQUIRE(p.ada.sync() == Did::Synced);
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    write(ben, k_peace, "Peace");
    REQUIRE(ben.sync() == Did::Synced);
    const FileId bad{p.ada.id(), 1};

    SECTION("of a newer SeventhSlide")
    {
        p.church.meet(p.ada);
        write_anew(p.church, "ada", bad, [](nlohmann::json& body) { body["format"] = 1000; });
        p.church.start();
        p.church.meet(ben);
        REQUIRE(p.church.sync() == Did::Synced);
        REQUIRE(p.church.outcome.refused.size() == 1);
        CHECK(p.church.outcome.refused[0].file == bad);
        CHECK(p.church.outcome.refused[0].newer);
        // No snapshot is waited for: the file is here.
        CHECK(p.church.outcome.waits.empty());
    }
    SECTION("that says what no computer takes")
    {
        p.church.meet(p.ada);
        write_anew(p.church, "ada", bad, [](nlohmann::json& body) { body["records"] = 3; });
        p.church.start();
        p.church.meet(ben);
        for (int i = 0; i < 2; ++i) {
            REQUIRE(p.church.sync() == Did::Synced);
            REQUIRE(p.church.outcome.refused.size() == 1);
            CHECK(p.church.outcome.refused[0].file == bad);
            CHECK_FALSE(p.church.outcome.refused[0].why.empty());
            CHECK_FALSE(p.church.outcome.refused[0].newer);
        }
        CHECK(p.church.stored().contains("file " + p.ada.id() + " 1"));
    }
    SECTION("damaged: it is set aside, and comes again")
    {
        p.church.meet(p.ada);
        damage(path_of(p.church, bad));
        // Known already by whoever took it, or not.
        if (GENERATE(false, true)) {
            p.church.start();
        }
        REQUIRE(p.church.sync() == Did::Synced);
        p.church.meet(ben);
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(p.church.outcome.refused.empty());
        CHECK_FALSE(p.church.stored().contains("file " + p.ada.id() + " 1"));
        CHECK(title(p.church, k_grace).empty());
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(title(p.church, k_grace) == "Grace");
    }
    CHECK(title(p.church, k_peace) == "Peace");
}

TEST_CASE("A snapshot that cannot be read is passed over, and a damaged one comes again", "[sync][pass]")
{
    Parish p;
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    const auto name = p.ada.write_snapshot();
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join_list(p.church, p.admin, Role::Editor);
    ben.take_entries(p.ada);
    p.ada.take_entries(ben);
    ben.take_snapshot(p.ada, name);
    REQUIRE_FALSE(ben.store().parts().empty());
    damage(ben.store().root() / "snapshot_parts" / (ben.store().parts().front().sha256 + ".json"));
    CHECK(ben.sync() == Did::Arriving);
    CHECK(ben.store().snapshots().empty());

    if (GENERATE(false, true)) {
        // By the files, without it.
        ben.take_file(p.church, {p.church.id(), 1});
        CHECK(ben.sync() == Did::Synced);
        CHECK(title(ben, k_hope) == "Hope");
    }
    ben.meet(p.ada);
    CHECK(ben.sync() == Did::Synced);
    check_same(ben, p.ada);
}

TEST_CASE("A snapshot no computer can take is passed over for an older one", "[sync][pass]")
{
    Parish p;
    const auto older = p.church.write_snapshot();
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    const auto newest = p.ada.write_snapshot();
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join_list(p.church, p.admin, Role::Viewer);
    ben.take_snapshot(p.church, older);
    // Its index is sound, and names a part that holds something else.
    const std::string part = "{\"nothing\":\"any computer knows\"}\n";
    const auto index = p.ada.store().read_snapshot(newest);
    auto body = nlohmann::json::parse(index.substr(index.find('\n') + 1));
    body["parts"] = {{{"sha256", crypto::sha256_hex(part)}, {"size", part.size()}}};
    ben.store().write_part(crypto::sha256_hex(part), part);
    ben.store().write_snapshot(
        newest, sync::sign_file(sync::snapshot_file_name(std::string(32, 'e'), newest), body.dump(),
                                test::named("ada").key));
    for (int i = 0; i < 2; ++i) {
        REQUIRE(ben.sync() == Did::Synced);
        CHECK(ben.held() == p.church.held());
        CHECK(ben.outcome.in_snapshots == p.church.held());
        // It stays, and is not fetched again.
        CHECK(ben.store().snapshots().size() == 2);
    }
}

TEST_CASE("A snapshot whose index says what no computer takes is set aside", "[sync][pass]")
{
    Parish p;
    const auto name = p.church.write_snapshot();
    const auto text = p.church.store().read_snapshot(name);
    auto body = nlohmann::json::parse(text.substr(text.find('\n') + 1));
    body["parts"] = 3;
    p.church.store().remove_snapshot(name);
    p.church.store().write_snapshot(
        name, sync::sign_file(sync::snapshot_file_name(std::string(32, 'e'), name), body.dump(),
                              test::named("church").key));
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(p.church.store().snapshots().empty());
    CHECK(p.church.write_snapshot() == name);
}

TEST_CASE("A snapshot of a newer SeventhSlide is passed over, and stays", "[sync][pass]")
{
    Parish p;
    const auto name = p.church.write_snapshot();
    const auto text = p.church.store().read_snapshot(name);
    auto body = nlohmann::json::parse(text.substr(text.find('\n') + 1));
    SECTION("of a newer format") { body["format"] = 1000; }
    SECTION("of a newer schema") { body["schema"] = 1000; }
    p.church.store().remove_snapshot(name);
    p.church.store().write_snapshot(
        name, sync::sign_file(sync::snapshot_file_name(std::string(32, 'e'), name), body.dump(),
                              test::named("church").key));
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join_list(p.church, p.admin, Role::Editor);
    ben.take_snapshot(p.church, name);
    CHECK(ben.sync() == Did::Arriving);
    CHECK_FALSE(db::has_records(ben.db));
    ben.take_file(p.church, {p.church.id(), 1});
    REQUIRE(ben.sync() == Did::Synced);
    CHECK(title(ben, k_hope) == "Hope");
    CHECK(ben.store().snapshots() == std::vector{name});
}

TEST_CASE("An editor whose snapshot counts files it never wrote holds up no one else", "[sync][pass]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    const auto name = p.ada.write_snapshot();
    // Its count of its own files is its word: it stamps them.
    const auto key = test::named("ada").key;
    const std::string library(32, 'e');
    auto label = sync::read_snapshot_index(library, name, key.public_key(), p.ada.store().read_snapshot(name));
    const FileId last{p.ada.id(), 1'000'000};
    const auto file_name = sync::change_file_name(library, last);
    auto& adas = label.files.at(p.ada.id());
    adas.count = last.sequence;
    adas.stamp = sync::read_signed(file_name, sync::sign_file(file_name, "{}", key)).stamp;
    p.ada.store().remove_snapshot(name);
    p.ada.store().write_snapshot(label.name(), sync::write_snapshot_index(label, key));

    write(p.church, k_peace, "Peace");
    p.church.take_entries(p.ada);
    p.church.take_snapshot(p.ada, label.name());
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(p.church.held().at(p.ada.id()) == last.sequence);
    CHECK(title(p.church, k_joy) == "Joy");
    CHECK(title(p.church, k_peace) == "Peace");
    CHECK(p.church.outcome.files_sent == 1);

    write(ben, k_grace, "Grace");
    for (int i = 0; i < 2; ++i) {
        ben.meet(p.church);
        REQUIRE(ben.sync() == Did::Synced);
        REQUIRE(p.church.sync() == Did::Synced);
    }
    CHECK(title(ben, k_peace) == "Peace");
    CHECK(title(p.church, k_grace) == "Grace");
    check_same(ben, p.church);
}

TEST_CASE("A snapshot of this computer's own that cannot be read is written again", "[sync][pass]")
{
    Parish p;
    p.church.write_snapshot();
    auto faults = std::make_shared<FaultPlan>();
    faults->add({.ops = {StoreOp::ReadSnapshot}, .fault = Fault::Unreadable});
    p.church.with.snapshot_after = 1;
    p.church.start_with(faults);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(p.church.outcome.snapshot);
    CHECK(p.church.outcome.snapshot_problem.empty());
    CHECK(p.church.store().snapshots().size() == 1);
}

TEST_CASE("A file that cannot be read just now holds up only its writer, until the next sync", "[sync][pass]")
{
    Parish p;
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    auto faults = std::make_shared<FaultPlan>();
    p.church.start_with(faults);
    SECTION("what a change file says of itself")
    {
        faults->add({.ops = {StoreOp::Read},
                     .under = "changes/" + p.ada.id() + "/1",
                     .times = 1,
                     .fault = Fault::Unreadable});
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(title(p.church, k_joy).empty());
    }
    SECTION("a snapshot")
    {
        faults->add({.ops = {StoreOp::ReadSnapshot}, .times = 1, .fault = Fault::Unreadable});
        p.church.take_entries(p.ada);
        p.church.take_snapshot(p.ada, p.ada.write_snapshot());
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(title(p.church, k_joy).empty());
    }
    SECTION("a change file")
    {
        write(ben, k_peace, "Peace");
        REQUIRE(ben.sync() == Did::Synced);
        const FileId file{p.ada.id(), 1};
        // What it says of itself is read first, then what it holds.
        const int read_before = GENERATE(0, 1);
        CAPTURE(read_before);
        faults->add({.ops = {StoreOp::Read},
                     .under = "changes/" + file.machine + "/1",
                     .skip = read_before,
                     .times = 1,
                     .fault = Fault::Unreadable});
        p.church.meet(p.ada);
        p.church.meet(ben);
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(title(p.church, k_joy).empty());
        CHECK(title(p.church, k_peace) == "Peace");
    }
    SECTION("a part of a snapshot")
    {
        write(p.church, k_peace, "Peace");
        faults->add({.ops = {StoreOp::ReadPart}, .times = 1, .fault = Fault::Unreadable});
        p.church.take_entries(p.ada);
        p.church.take_snapshot(p.ada, p.ada.write_snapshot());
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(p.church.outcome.files_sent == 1);
        CHECK(title(p.church, k_joy).empty());
        CHECK(p.church.store().snapshots().size() == 1);
    }
    REQUIRE(faults->fired() == 1);
    // Nobody is to do anything about it.
    CHECK(p.church.outcome.refused.empty());
    CHECK(p.church.outcome.unread);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK_FALSE(p.church.outcome.unread);
    CHECK(title(p.church, k_joy) == "Joy");
}

TEST_CASE("A file whose counter is far ahead waits, and no snapshot is waited for", "[sync][pass]")
{
    Parish p;
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    write_anew(p.church, "ada", {p.ada.id(), 1}, [](nlohmann::json& body) { body["counter"] = 1000000; });
    p.church.start();
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(title(p.church, k_joy).empty());
    CHECK(p.church.outcome.waits.empty());
    CHECK(p.church.outcome.refused.empty());
}

TEST_CASE("A sync that is asked to stop ends between two batches, or parts of a snapshot, and the next goes on",
          "[sync][pass]")
{
    Parish p;
    for (const auto& song : {k_joy, k_grace}) {
        write(p.ada, song, "A song");
        REQUIRE(p.ada.sync() == Did::Synced);
    }
    p.church.meet(p.ada);
    bool stops = false;
    p.church.with.stop = [&] { return stops; };
    p.church.with.batch_bytes = 1;
    SECTION("before it does anything")
    {
        stops = true;
        p.church.start();
        const auto changes = p.church.changes_made();
        static_cast<void>(p.church.sync());
        CHECK(p.church.changes_made() == changes);
    }
    SECTION("between two batches")
    {
        p.church.with.long_go_bytes = 1;
        p.church.with.holds_long = [&](bool begins) { stops = !begins; };
        p.church.start();
        static_cast<void>(p.church.sync());
        CHECK(p.church.outcome.files_applied == 1);
        CHECK(sync::count_of(p.church.held(), p.ada.id()) == 1);
    }
    SECTION("in a snapshot")
    {
        p.church.start();
        REQUIRE(p.church.sync() == Did::Synced);
        p.church.with.snapshot_after = 1;
        // Asked as it begins, and then before the first part.
        p.church.with.stop = [&, asked = 0]() mutable { return ++asked == 2; };
        p.church.start();
        static_cast<void>(p.church.sync());
        CHECK_FALSE(p.church.outcome.snapshot);
        CHECK(p.church.outcome.snapshot_problem.empty());
        CHECK(p.church.store().snapshots().empty());
    }
    CHECK(p.church.outcome.end == End::Interrupted);
    CHECK(p.church.outcome.problem.empty());
    p.church.with.stop = [] { return false; };
    p.church.with.holds_long = [](bool) {};
    p.church.start();
    REQUIRE(p.church.sync() == Did::Synced);
    check_same(p.church, p.ada);
}

TEST_CASE("A library built anew counts only the files it did not hold before", "[sync][pass]")
{
    Parish p;
    p.ada_is_made_a_viewer();
    write(p.church, k_peace, "Peace");
    REQUIRE(p.church.sync() == Did::Synced);
    p.ada.meet(p.church);
    REQUIRE(p.ada.sync() == Did::Rebuilt);
    CHECK(p.ada.outcome.files_applied == 1);
}

TEST_CASE("A record too large for any file is said, and nothing is sent until it is smaller", "[sync][pass]")
{
    Parish p;
    write(p.ada, k_joy, "Joy");
    REQUIRE(test::write_record(p.ada.db, "songs", k_grace.key,
                             {{"title", "Grace"}, {"lyrics", std::string(db::k_largest_record + 1, 'x')}})
                .written);
    const auto stored = p.ada.stored();
    for (int i = 0; i < 2; ++i) {
        CHECK(p.ada.sync() == Did::Failed);
        CHECK(p.ada.outcome.end == End::TooLarge);
        REQUIRE(p.ada.outcome.too_large);
        CHECK(p.ada.outcome.too_large->key == k_grace.key);
        CHECK(p.ada.outcome.too_large->title == "Grace");
        CHECK(p.ada.outcome.files_sent == 0);
        CHECK(p.ada.stored() == stored);
        CHECK(title(p.ada, k_grace) == "Grace");
    }
    // Or gone.
    if (GENERATE(false, true)) {
        test::delete_record(p.ada.db, "songs", k_grace.key);
    } else {
        write(p.ada, k_grace, "Grace");
    }
    CHECK(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    CHECK(p.church.sync() == Did::Synced);
    CHECK(title(p.church, k_joy) == "Joy");
    check_same(p.church, p.ada);
}

TEST_CASE("A computer that gave a number twice syncs no more under that id, whatever comes back", "[sync][pass]")
{
    const test::TempDir copy;
    Parish p;
    p.ada.back_up(copy.path / "old");
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    // Another under the same number, before it hears of the first.
    p.ada.put_back(copy.path / "old", true);
    write(p.ada, k_peace, "Peace");
    REQUIRE(p.ada.sync(sync::Heard()) == Did::Synced);
    const auto sent = p.ada.store().sequences(sync::Numbered::Changes, p.ada.id());

    write(p.ada, k_grace, "Grace");
    CHECK(p.ada.sync({.given_twice = {p.ada.id()}}) == Did::Failed);
    CHECK(p.ada.outcome.end == End::PutBack);
    SECTION("nor once the app starts again, with nobody there to say it") {}
    SECTION("nor as a viewer, nor as an editor again")
    {
        p.make(p.ada, Role::Viewer);
        p.ada.take_entries(p.church);
        CHECK(p.ada.sync() == Did::Failed);
        p.make(p.ada, Role::Editor);
        p.ada.take_entries(p.church);
    }
    p.ada.start();
    CHECK(p.ada.sync() == Did::Failed);
    CHECK(p.ada.outcome.end == End::PutBack);
    CHECK(p.ada.store().sequences(sync::Numbered::Changes, p.ada.id()) == sent);
    CHECK(title(p.ada, k_peace) == "Peace");
    CHECK(title(p.ada, k_grace) == "Grace");
}

TEST_CASE("A library put back from an older copy sends nothing under a number it gave, and goes on by what comes back",
          "[sync][pass]")
{
    const test::TempDir copy;
    Parish p;
    p.ada.with.file_bytes = 1;
    p.ada.start();
    // It took in another's file before.
    write(p.church, k_hope, "Hope springs");
    REQUIRE(p.church.sync() == Did::Synced);
    p.ada.meet(p.church);
    REQUIRE(p.ada.sync() == Did::Synced);
    p.ada.back_up(copy.path / "old");
    // In one go, of two files.
    write(p.ada, k_joy, "Joy");
    write(p.ada, k_grace, "Grace");
    REQUIRE(p.ada.sync() == Did::Synced);
    const auto sent = sync::count_of(p.ada.held(), p.ada.id());
    REQUIRE(sent == 2);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);

    SECTION("the store is as it was: all of it is there")
    {
        p.ada.put_back(copy.path / "old", false);
        write(p.ada, k_peace, "Peace");
        REQUIRE(p.ada.sync() == Did::Synced);
    }
    SECTION("the store was put back too: another says how many it sent")
    {
        p.ada.put_back(copy.path / "old", true);
        write(p.ada, k_peace, "Peace");
        p.ada.take_entries(p.church);
        const auto stored = p.ada.stored();
        CHECK(p.ada.sync({.has = {{p.church.id(), p.church.held()}}}) == Did::Failed);
        CHECK(p.ada.outcome.end == End::PutBack);
        // Nor once the app starts again, with nobody there to say it.
        p.ada.start();
        CHECK(p.ada.sync(sync::Heard()) == Did::Failed);
        CHECK(p.ada.outcome.end == End::PutBack);
        CHECK(p.ada.stored() == stored);
        CHECK(title(p.ada, k_peace) == "Peace");
        p.ada.meet(p.church);
        REQUIRE(p.ada.sync() == Did::Synced);
    }
    SECTION("only the first of them has come back so far: what was sent in one go is not ended")
    {
        p.ada.put_back(copy.path / "old", true);
        write(p.ada, k_peace, "Peace");
        p.ada.take_file(p.church, {p.ada.id(), 1});
        // Whoever has the rest may not be connected.
        CHECK(p.ada.sync(sync::Heard{.settled = true}) == Did::Failed);
        CHECK(p.ada.outcome.end == End::PutBack);
        p.ada.meet(p.church);
        REQUIRE(p.ada.sync() == Did::Synced);
    }
    CHECK(title(p.ada, k_joy) == "Joy");
    CHECK(title(p.ada, k_peace) == "Peace");
    CHECK(sync::count_of(p.ada.held(), p.ada.id()) == sent + 1);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(title(p.church, k_peace) == "Peace");
    check_same(p.church, p.ada);
}

TEST_CASE("What a computer said it has of this one's files counts until it is off the list", "[sync][pass]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    p.ada.take_entries(ben);
    write(p.ada, k_joy, "Joy");
    const auto put_back = [&] { return p.ada.sync(sync::Heard()) == Did::Failed && p.ada.outcome.end == End::PutBack; };
    CHECK(p.ada.sync({.has = {{ben.id(), {{p.ada.id(), 1000000}}}}}) == Did::Failed);
    CHECK(put_back());

    // It goes on under another machine id.
    const auto was = ben.id();
    p.make(ben, Role::Viewer);
    p.make(ben, Role::Editor);
    ben.take_entries(p.church);
    REQUIRE(ben.sync() == Did::Synced);
    REQUIRE(ben.id() != was);
    p.church.take_entries(ben);
    p.ada.take_entries(ben);
    CHECK(put_back());

    p.remove(ben);
    p.ada.take_entries(p.church);
    SECTION("off the list") {}
    SECTION("and joined again, with none of them")
    {
        MemberLibrary again("ben-again", std::string(32, 'e'));
        again.join(p.church, p.admin);
        p.ada.take_entries(p.church);
        REQUIRE(p.ada.list().on_list(p.ada.list().find(was)->key).size() == 1);
    }
    CHECK(p.ada.sync(sync::Heard()) == Did::Synced);
    CHECK(p.ada.outcome.files_sent == 1);
}

TEST_CASE("A library put back alone gives no number again that its store let go of", "[sync][pass]")
{
    const test::TempDir copy;
    Parish p;
    p.ada.back_up(copy.path / "old");
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    const auto name = p.ada.write_snapshot();
    p.ada.let_files_go({&p.church});
    REQUIRE_FALSE(p.ada.stored().contains("file " + p.ada.id() + " 1"));
    REQUIRE(p.ada.store().remove_snapshot(name));
    p.ada.put_back(copy.path / "old", false);
    write(p.ada, k_peace, "Peace");
    CHECK(p.ada.sync(sync::Heard()) == Did::Failed);
    CHECK(p.ada.outcome.end == End::PutBack);
}

TEST_CASE("The number of a file that was damaged here before it was folded in is not given again", "[sync][pass]")
{
    Parish p;
    write(p.ada, k_joy, "Joy");
    p.ada.start_and_stop(1, true, "changes/");
    CHECK_THROWS_AS(p.ada.sync(), test::AppStops);
    p.ada.start();
    const FileId first{p.ada.id(), 1};
    p.church.take_file(p.ada, first);
    damage(path_of(p.ada, first));
    for (int i = 0; i < 2; ++i) {
        CHECK(p.ada.sync(sync::Heard()) == Did::Failed);
        CHECK(p.ada.outcome.end == End::PutBack);
        p.ada.start();
    }
    CHECK(title(p.ada, k_joy) == "Joy");
    p.ada.meet(p.church);
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(sync::count_of(p.ada.held(), p.ada.id()) == 1);
    REQUIRE(p.church.sync() == Did::Synced);
    check_same(p.church, p.ada);
}

TEST_CASE("What an editor did not send goes once it only views, and is said", "[sync][pass]")
{
    Parish p;
    p.make(p.ada, Role::Viewer);
    write(p.ada, k_joy, "Joy");
    p.ada.meet(p.church);
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.outcome.discarded);
    CHECK(title(p.ada, k_joy).empty());
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK_FALSE(p.ada.outcome.discarded);
    check_same(p.ada, p.church);
}

TEST_CASE("What an editor did not send goes too when it edits again before its library could be built anew",
          "[sync][pass]")
{
    Parish p;
    p.ada_is_made_a_viewer();
    write(p.ada, k_peace, "Peace");
    p.ada.take_entries(p.church);
    std::filesystem::remove(path_of(p.ada, {p.church.id(), 1}));
    REQUIRE(p.ada.sync(sync::Heard()) == Did::Waits);
    CHECK(p.ada.outcome.discarded);
    p.make(p.ada, Role::Editor);
    p.ada.meet(p.church);
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(title(p.ada, k_peace).empty());
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(title(p.church, k_peace).empty());
    check_same(p.church, p.ada);
}

TEST_CASE("Whoever shows the library is told before it is held for long, and once that is over", "[sync][pass]")
{
    Parish p;
    std::vector<bool> told;
    p.church.with.holds_long = [&](bool begins) { told.push_back(begins); };
    p.church.start();
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(told.empty());

    write(p.ada, k_grace, "Grace");
    REQUIRE(p.ada.sync() == Did::Synced);
    SECTION("a snapshot that is joined")
    {
        p.church.take_snapshot(p.ada, p.ada.write_snapshot());
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(told == std::vector{true, false});
    }
    SECTION("one that fails")
    {
        p.church.take_snapshot(p.ada, p.ada.write_snapshot());
        p.church.db.exec("CREATE TEMP TRIGGER stop BEFORE INSERT ON songs BEGIN SELECT RAISE(ABORT, 'stopped'); END");
        CHECK(p.church.sync() == Did::Failed);
        CHECK(told == std::vector{true, false});
        p.church.db.exec("DROP TRIGGER stop");
        REQUIRE(p.church.sync() == Did::Synced);
    }
    SECTION("very much sent in one go, there and where it comes")
    {
        p.church.with.long_go_bytes = 100;
        p.church.start();
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(told == std::vector{true, false});
        write(p.church, k_peace, "Peace");
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(told == std::vector{true, false, true, false});
    }
    SECTION("many small records written or deleted, there and where they come, but not a few")
    {
        std::vector<bool> told_ada;
        for (auto* computer : {&p.church, &p.ada}) {
            computer->with.long_go_bytes = 15000;
            computer->with.holds_long = [&told, &told_ada, ada = computer == &p.ada](bool begins) {
                (ada ? told_ada : told).push_back(begins);
            };
            computer->start();
        }
        const auto song = [](int n) { return sync::RecordId{"songs", std::string(30, 'e') + std::to_string(10 + n)}; };
        const auto goes = [&](bool long_one) {
            told.clear();
            told_ada.clear();
            REQUIRE(p.ada.sync() == Did::Synced);
            CHECK(p.ada.outcome.files_sent == 1);
            p.church.meet(p.ada);
            REQUIRE(p.church.sync() == Did::Synced);
            CHECK(p.church.outcome.files_applied == 1);
            const auto expected = long_one ? std::vector{true, false} : std::vector<bool>{};
            CHECK(told_ada == expected);
            CHECK(told == expected);
        };
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        write(p.ada, song(0), "Few");
        goes(false);
        for (int n = 1; n < 13; ++n) {
            write(p.ada, song(n), "Many");
        }
        goes(true);
        for (int n = 1; n < 13; ++n) {
            REQUIRE(test::delete_record(p.ada.db, "songs", song(n).key));
        }
        goes(true);
    }
    SECTION("what it stored itself, and was stopped before it folded that in")
    {
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        write(p.church, k_peace, "Peace");
        p.church.start_and_stop(1, true, "changes/");
        CHECK_THROWS_AS(p.church.sync(), test::AppStops);
        p.church.with.long_go_bytes = 100;
        p.church.start();
        told.clear();
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(p.church.outcome.files_sent == 0);
        CHECK(told == std::vector{true, false});
    }
    SECTION("what comes, and the copy that is sent of what it beat")
    {
        const auto write_lyrics = [](MemberLibrary& computer, const sync::RecordId& song, char letter) {
            REQUIRE(test::write_record(computer.db, song.table, song.key, {{"lyrics", std::string(10000, letter)}})
                        .written);
        };
        p.church.with.long_go_bytes = 15000;
        p.church.with.batch_bytes = 1;
        p.church.start();
        write_lyrics(p.church, k_hope, 'c');
        REQUIRE(p.church.sync() == Did::Synced);
        // Two batches, neither of them large.
        for (const auto& song : {k_joy, k_grace}) {
            write_lyrics(p.ada, song, 'a');
            REQUIRE(p.ada.sync() == Did::Synced);
        }
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(p.church.outcome.files_applied == 3);
        CHECK(told.empty());
        write_lyrics(p.ada, k_hope, 'a');
        REQUIRE(p.ada.sync() == Did::Synced);
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK(p.church.outcome.files_applied == 1);
        CHECK(p.church.outcome.files_sent == 1);
        CHECK(told == std::vector{true, false});
    }
    CHECK(title(p.church, k_grace) == "Grace");
}

TEST_CASE("Whoever shows the library is told what each transaction wrote as soon as it is there", "[sync][pass]")
{
    Parish p;
    p.church.with.batch_bytes = 1;
    p.church.with.long_go_bytes = 1;
    // How many it was told of when each long hold began and when it was over.
    std::vector<std::size_t> told;
    p.church.with.holds_long = [&](bool) { told.push_back(p.church.told.size()); };
    p.church.start();
    const auto wrote = [&](std::size_t nth) { return p.church.told.at(nth).keys("songs"); };
    using Songs = std::set<std::string>;
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);

    SECTION("a snapshot that is joined, and the batches after it")
    {
        p.church.take_snapshot(p.ada, p.ada.write_snapshot());
        for (const auto& song : {k_grace, k_peace}) {
            write(p.ada, song, "A song");
            REQUIRE(p.ada.sync() == Did::Synced);
        }
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        REQUIRE(p.church.told.size() == 3);
        CHECK(wrote(0) == Songs{k_joy.key});
        CHECK(wrote(1) == Songs{k_grace.key});
        CHECK(wrote(2) == Songs{k_peace.key});
        CHECK(told == std::vector<std::size_t>{0, 1, 1, 2, 2, 3});
    }
    SECTION("a batch that fails is not told, and the one before it is")
    {
        write(p.ada, k_grace, "Grace");
        REQUIRE(p.ada.sync() == Did::Synced);
        p.church.meet(p.ada);
        p.church.db.exec("CREATE TEMP TRIGGER stop BEFORE INSERT ON songs WHEN NEW.uid = '" + k_grace.key
                         + "' BEGIN SELECT RAISE(ABORT, 'stopped'); END");
        CHECK(p.church.sync() == Did::Failed);
        REQUIRE(p.church.told.size() == 1);
        CHECK(wrote(0) == Songs{k_joy.key});
        CHECK(told == std::vector<std::size_t>{0, 1, 1, 1});
        p.church.db.exec("DROP TRIGGER stop");
        REQUIRE(p.church.sync() == Did::Synced);
        REQUIRE(p.church.told.size() == 1);
        CHECK(wrote(0) == Songs{k_grace.key});
    }
}

TEST_CASE("Work here is sent though the library takes nothing of another's", "[sync][pass]")
{
    Parish p;
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    if (GENERATE(false, true)) {
        p.church.take_entries(p.ada);
        p.church.take_snapshot(p.ada, p.ada.write_snapshot());
    } else {
        p.church.meet(p.ada);
    }
    write(p.church, k_peace, "Peace");
    p.church.db.exec("CREATE TEMP TRIGGER stop BEFORE INSERT ON songs WHEN NEW.uid = '" + k_joy.key
                     + "' BEGIN SELECT RAISE(ABORT, 'stopped'); END");
    CHECK(p.church.sync() == Did::Failed);
    CHECK(title(p.church, k_joy).empty());
    p.ada.meet(p.church);
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(title(p.ada, k_peace) == "Peace");
    p.church.db.exec("DROP TRIGGER stop");
    REQUIRE(p.church.sync() == Did::Synced);
    check_same(p.church, p.ada);
}

TEST_CASE("A library whose member list cannot be read stays as it is", "[sync][pass]")
{
    Parish p;
    write(p.ada, k_joy, "Joy");
    for (const auto& file : std::filesystem::recursive_directory_iterator(p.ada.store().root() / "members")) {
        if (file.is_regular_file()) {
            std::ofstream(file.path(), std::ios::trunc) << "{}";
        }
    }
    p.ada.start();
    const auto changes = p.ada.changes_made();
    const auto out = p.ada.sync_unmet();
    CHECK(out.end == End::ListUnreadable);
    CHECK_FALSE(out.problem.empty());
    CHECK(out.machine == p.ada.outcome.machine);
    CHECK(p.ada.changes_made() == changes);
}

TEST_CASE("A media file goes with the last record that names it, and no other", "[sync][pass]")
{
    const test::TempDir disk;
    Parish p;
    add_image(p.ada, "a.png");
    add_image(p.ada, "b.png");
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(declared(p.ada, "a.png"));
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    for (auto* other : {&p.church, &ben}) {
        other->meet(p.ada);
        REQUIRE(other->sync() == Did::Synced);
        CHECK(declared(*other, "a.png"));
        std::filesystem::copy(p.ada.media(), other->media(), std::filesystem::copy_options::recursive);
    }

    SECTION("deleted elsewhere")
    {
        delete_image(p.ada, "a.png");
        REQUIRE(p.ada.sync() == Did::Synced);
        // One copied in, whose row the app has yet to write.
        std::ofstream(p.church.media() / "images" / "new.png") << "new";
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK_FALSE(has_file(p.church, "a.png"));
        CHECK(has_file(p.church, "b.png"));
        CHECK(has_file(p.church, "new.png"));
    }
    SECTION("brought by work that does not count, once the library is built anew without it")
    {
        add_image(p.ada, "c.png");
        REQUIRE(p.ada.sync() == Did::Synced);
        p.make(p.ada, Role::Viewer);
        p.ada.meet(p.church);
        REQUIRE(p.ada.sync() == Did::Rebuilt);
        CHECK_FALSE(has_file(p.ada, "c.png"));
        CHECK(has_file(p.ada, "a.png"));
    }
    SECTION("deleted in one batch, and there again in the next")
    {
        p.church.with.batch_bytes = 1;
        p.church.start();
        delete_image(p.ada, "a.png");
        REQUIRE(p.ada.sync() == Did::Synced);
        // Made without having heard of it.
        REQUIRE(test::write_record(ben.db, "image_files", "a.png", {{"display_name", "Another name"}}).written);
        REQUIRE(ben.sync() == Did::Synced);
        p.church.meet(p.ada);
        p.church.meet(ben);
        REQUIRE(p.church.sync() == Did::Synced);
        REQUIRE(db::read_record(p.church.db, "image_files", "a.png"));
        CHECK(has_file(p.church, "a.png"));
    }
    SECTION("in a sync that was stopped before the file went, and the computer has another name since")
    {
        delete_image(p.ada, "a.png");
        REQUIRE(p.ada.sync() == Did::Synced);
        write(p.ada, k_joy, "Joy");
        REQUIRE(p.ada.sync() == Did::Synced);
        int steps = 0;
        p.church.with.batch_bytes = 1;
        p.church.with.stop = [&steps] { return steps-- <= 0; };
        p.church.start();
        p.church.meet(p.ada);
        // Stopped a step later each time, until the first of the two is folded in.
        for (int n = 0; db::read_record(p.church.db, "image_files", "a.png"); ++n) {
            REQUIRE(n < 100);
            steps = n;
            static_cast<void>(p.church.sync());
        }
        REQUIRE(p.church.outcome.end == End::Interrupted);
        REQUIRE(has_file(p.church, "a.png"));
        p.church.rename("Parish office");
        steps = 1000;
        write(p.church, k_peace, "Peace");
        REQUIRE(p.church.sync() == Did::Synced);
        CHECK_FALSE(has_file(p.church, "a.png"));
        const auto last = p.church.held().at(p.church.id());
        CHECK(p.church.read({p.church.id(), last}).label.origin.computer == "Parish office");
    }
    SECTION("named again by the app before the file goes")
    {
        delete_image(p.ada, "a.png");
        REQUIRE(p.ada.sync() == Did::Synced);
        // By the app, as soon as the library is free again.
        p.church.back_up(disk.path);
        p.church.with.long_go_bytes = 1;
        p.church.with.holds_long = [&](bool begins) {
            if (!begins) {
                auto app = db::Database::open_file(disk.path / "library.db");
                db::MediaRepository(app).upsert_file(db::MediaKind::Image, "a.png", "A picture");
            }
        };
        p.church.put_back(disk.path, false);
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
        REQUIRE(db::read_record(p.church.db, "image_files", "a.png"));
        CHECK(has_file(p.church, "a.png"));
    }
}

TEST_CASE("A media file named in a record's JSON goes once no record names it", "[sync][pass]")
{
    Parish p;
    const auto put = [&](const std::string& path) {
        std::filesystem::create_directories((p.ada.media() / path).parent_path());
        std::ofstream(p.ada.media() / path) << path;
    };
    const auto there = [&](const std::string& path) { return std::filesystem::exists(p.church.media() / path); };
    // Ada syncs, and the church has her files and what she did.
    const auto to_church = [&] {
        REQUIRE(p.ada.sync() == Did::Synced);
        std::filesystem::copy(p.ada.media(), p.church.media(),
                              std::filesystem::copy_options::recursive
                                  | std::filesystem::copy_options::skip_existing);
        p.church.meet(p.ada);
        REQUIRE(p.church.sync() == Did::Synced);
    };

    SECTION("a theme's background, replaced on one output and then on the other")
    {
        const std::string dawn = "theme_backgrounds/main.bg.11111111.png";
        const std::string dusk = "theme_backgrounds/main.bg.22222222.png";
        const auto set_background = [&](const std::string& output, const std::string& path) {
            put(path);
            p.ada.db.exec("UPDATE outputs SET data = json_set(data, '$.bg', '/static/" + path
                          + "') WHERE json_extract(data, '$.id') = '" + output + "'");
        };
        db::ConfigRepository(p.ada.db)
            .save_outputs({{.id = "main", .name = "Main"}, {.id = "foldback", .name = "Foldback"}});
        set_background("main", dawn);
        set_background("foldback", dawn);
        to_church();
        REQUIRE(there(dawn));
        set_background("main", dusk);
        to_church();
        CHECK(there(dawn));
        CHECK(there(dusk));
        set_background("foldback", dusk);
        std::filesystem::remove(p.ada.media() / dawn);
        to_church();
        CHECK_FALSE(there(dawn));
        CHECK(there(dusk));
    }
    SECTION("a Freeform document's own picture, which a service's copy of it names too")
    {
        const auto owner = test::uid('5');
        const auto picture = "freeform_media/" + owner + "/0a1b2c3d-cross.png";
        const nlohmann::json document{
            {"schema_version", 4},
            {"objects", nlohmann::json::array({{{"type", "image"}, {"src", "/static/" + picture}}})}};
        put(picture);
        REQUIRE(test::write_record(p.ada.db, "freeform_items", owner,
                                 {{"name", "Welcome"}, {"document", document.dump()}})
                    .written);
        db::ServiceRepository services(p.ada.db);
        const auto item =
            services.add_item(services.create_service("Sabbath"), "freeform",
                              {{"name", "Welcome"}, {"document", document}});
        to_church();
        REQUIRE(there(picture));
        REQUIRE(test::delete_record(p.ada.db, "freeform_items", owner));
        to_church();
        CHECK(db::record_keys(p.church.db, "freeform_items").empty());
        CHECK(there(picture));
        services.remove_item(item);
        std::filesystem::remove(p.ada.media() / picture);
        to_church();
        CHECK_FALSE(there(picture));
    }
}

TEST_CASE("JSON held as text, nested deeper than any file, arrives as text and is read as none", "[sync][pass]")
{
    Parish p;
    // In a column the song's looks are read from: four hundred kilobytes of
    // brackets, as a computer bent on mischief could write it.
    const auto deep = R"({"main":)" + std::string(200000, '[') + std::string(200000, ']') + "}";
    p.ada.db.exec("UPDATE songs SET theme_map = '" + deep + "' WHERE uid = '" + k_hope.key + "'");
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    REQUIRE(db::read_record(p.church.db, "songs", k_hope.key)->at("theme_map") == deep);
    const auto song = db::SongRepository(p.church.db).get(db::record_id(p.church.db, "songs", k_hope.key).value());
    REQUIRE(song);
    CHECK(song->theme_map == nlohmann::json::object());
}

TEST_CASE("A sync asked to stop as it reads media files, and within one, has stored nothing; the next sends all",
          "[sync][pass]")
{
    Parish p;
    add_image(p.ada, "a.png");
    add_image(p.ada, "b.png");
    // Of three pieces.
    std::filesystem::resize_file(p.ada.media() / "images" / "b.png", 2 * sync::k_media_piece_bytes + 1);
    const auto held = p.ada.held();
    const auto files = p.ada.store().sequences(Numbered::Changes, p.ada.id());
    // Stopped a step later each time.
    int stopped = 0;
    for (bool ended = false; !ended; ++stopped) {
        REQUIRE(stopped < 100);
        int asked = 0;
        p.ada.with.stop = [&] { return asked++ >= stopped; };
        p.ada.start();
        static_cast<void>(p.ada.sync());
        ended = p.ada.outcome.files_sent > 0;
        if (!ended) {
            CHECK(p.ada.outcome.end == End::Interrupted);
            CHECK(p.ada.held() == held);
            CHECK(p.ada.store().sequences(Numbered::Changes, p.ada.id()) == files);
        }
    }
    // Before anything, and before each of the four pieces.
    CHECK(stopped > 5);
    p.ada.with.stop = [] { return false; };
    p.ada.start();
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(declared(p.church, "a.png"));
    CHECK(declared(p.church, "b.png"));
    CHECK(p.church.held() == p.ada.held());
}

TEST_CASE("A media file that could not be read when its record was sent is declared once it can be", "[sync][pass]")
{
    Parish p;
    add_image(p.ada, "a.png", true);
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.outcome.files_sent == 1);
    CHECK_FALSE(declared(p.ada, "a.png"));
    // Not there yet: no sync is to come back for it.
    write(p.ada, k_joy, "Joy");
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK_FALSE(declared(p.ada, "a.png"));
    CHECK_FALSE(p.ada.outcome.unread);

    // There, and no file that can be read.
    const auto file = p.ada.media() / "images" / "a.png";
    std::filesystem::create_directories(file);
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.outcome.unread);
    CHECK(p.ada.outcome.files_sent == 0);
    std::filesystem::remove(file);
    std::ofstream(file) << "a";
    const bool with_work = GENERATE(false, true);
    if (with_work) {
        write(p.ada, k_grace, "Grace");
    }
    p.ada.start();
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.outcome.files_sent == 1);
    CHECK_FALSE(p.ada.outcome.unread);
    CHECK(declared(p.ada, "a.png"));
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(p.ada.outcome.files_sent == 0);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    CHECK(declared(p.church, "a.png"));
}

TEST_CASE("One that joined by a snapshot gives the next both that and the files after it", "[sync][pass]")
{
    Parish p;
    p.church.write_snapshot();
    p.church.let_files_go({&p.ada});
    REQUIRE_FALSE(p.church.stored().contains("file " + p.church.id() + " 1"));
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    for (const auto& song : {k_joy, k_grace}) {
        write(p.church, song, "A song");
        REQUIRE(p.church.sync() == Did::Synced);
    }
    ben.meet(p.church);
    REQUIRE(ben.sync() == Did::Synced);
    MemberLibrary eve("eve", std::string(32, 'e'));
    eve.join_list(p.church, p.admin, Role::Viewer);
    eve.meet(ben);
    REQUIRE(eve.sync() == Did::Synced);
    CHECK(eve.outcome.waits.empty());
    check_same(eve, p.church);
}

TEST_CASE("A Bible that is here comes by a snapshot and is not parsed, and is renamed after", "[sync][pass]")
{
    Parish p;
    const std::string kjv(32, 'b');
    const nlohmann::json verses{
        {"columns", {"book", "chapter", "verse_num", "text"}},
        {"rows", nlohmann::json::array({nlohmann::json::array({"John", 11, 35, "Jesus wept."})})}};
    REQUIRE(test::write_record(p.church.db, "bibles", kjv, {{"name", "KJV"}, {"verses", verses}}).written);
    REQUIRE(p.church.sync() == Did::Synced);
    p.ada.meet(p.church);
    REQUIRE(p.ada.sync() == Did::Synced);
    // What both have kept is no JSON, and would be refused.
    const std::string text = "no JSON";
    for (auto* computer : {&p.church, &p.ada}) {
        REQUIRE(computer->db.query_int("SELECT COUNT(*) FROM state_contents") == 1);
        const auto name = "'" + seventhslide::crypto::sha256_hex(text) + "'";
        computer->db.exec("UPDATE state_values SET held = replace(held, (SELECT fingerprint FROM state_contents), "
                          + name + ")");
        computer->db.exec("UPDATE state_contents SET content = '" + text + "', fingerprint = " + name);
        computer->start();
    }
    write(p.church, k_joy, "Joy");
    REQUIRE(p.church.sync() == Did::Synced);
    p.ada.take_snapshot(p.church, p.church.write_snapshot());
    REQUIRE(p.ada.sync() == Did::Synced);
    CHECK(title(p.ada, k_joy) == "Joy");
    CHECK(p.ada.held() == p.church.held());
    check_same(p.ada, p.church);

    REQUIRE(test::write_record(p.ada.db, "bibles", kjv, {{"name", "King James"}}).written);
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    REQUIRE(p.church.sync() == Did::Synced);
    for (auto* computer : {&p.church, &p.ada}) {
        const auto bible = db::read_record(computer->db, "bibles", kjv).value();
        CHECK(bible.at("name") == "King James");
        CHECK(bible.at("verses") == verses);
    }
    check_same(p.ada, p.church);
}

TEST_CASE("Items added and moved in one service on two computers are all there, in one order", "[sync][pass]")
{
    Parish p;
    const auto service_in = [](MemberLibrary& computer) {
        return db::record_id(computer.db, "services", db::record_keys(computer.db, "services").at(0)).value();
    };
    const auto order_in = [&](MemberLibrary& computer) {
        std::vector<int> out;
        for (const auto& item : db::ServiceRepository(computer.db).list_items(service_in(computer))) {
            out.push_back(item.data.at("n").get<int>());
        }
        return out;
    };
    const auto add = [&](MemberLibrary& computer, int n, std::optional<int> at = std::nullopt) {
        static_cast<void>(
            db::ServiceRepository(computer.db).add_item(service_in(computer), "divider", {{"n", n}}, at));
    };
    // Lists what ``computer``'s items are now by ``places`` in that list.
    const auto reorder = [&](MemberLibrary& computer, const std::vector<std::size_t>& places) {
        db::ServiceRepository services(computer.db);
        const auto items = services.list_items(service_in(computer));
        std::vector<std::int64_t> ids;
        for (const auto place : places) {
            ids.push_back(items.at(place).item_id.value());
        }
        services.reorder_items(service_in(computer), ids);
    };
    static_cast<void>(db::ServiceRepository(p.church.db).create_service("Vespers"));
    for (int n = 0; n < 4; ++n) {
        add(p.church, n);
    }
    REQUIRE(p.church.sync() == Did::Synced);
    p.ada.meet(p.church);
    REQUIRE(p.ada.sync() == Did::Synced);
    REQUIRE(order_in(p.ada) == std::vector{0, 1, 2, 3});

    // Whose counts for more.
    const bool ada_first = GENERATE(false, true);
    std::vector<int> expected;
    SECTION("each adds one")
    {
        add(p.church, 10);
        add(p.ada, 20, 2);
        expected = {0, 1, 20, 2, 3, 10};
    }
    SECTION("one moves an item and the other adds one")
    {
        reorder(p.church, {3, 0, 1, 2});
        add(p.ada, 20, 2);
        expected = {3, 0, 1, 20, 2};
    }
    SECTION("each moves another")
    {
        reorder(p.church, {3, 0, 1, 2});
        reorder(p.ada, {1, 2, 0, 3});
        expected = {3, 1, 2, 0};
    }
    auto& first = ada_first ? p.ada : p.church;
    auto& second = ada_first ? p.church : p.ada;
    REQUIRE(first.sync() == Did::Synced);
    second.meet(first);
    REQUIRE(second.sync() == Did::Synced);
    first.meet(second);
    REQUIRE(first.sync() == Did::Synced);
    check_same(p.church, p.ada);
    CHECK(order_in(p.church) == expected);
    CHECK(order_in(p.ada) == expected);
}

TEST_CASE("A signage program deleted while another computer works on it is back whole, where it plays too",
          "[sync][pass][signage]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    model::SignageEntry picture;
    picture.item_type = "image";
    picture.data = {{"filename", "ab12.png"}};
    db::SignageRepository church(p.church.db);
    auto made = signage::new_program("Cafe", "UTC");
    made.entries = {picture};
    made = church.create_program(made);
    const auto output = made.outputs.at(0).id;
    church.set_routes(made.id, "lobby", {{"left", output}});
    church.set_source(made.id, "lobby", "camera", {{"kind", "device"}, {"name", "USB camera"}});
    REQUIRE(p.church.sync() == Did::Synced);
    for (auto* other : {&p.ada, &ben}) {
        other->meet(p.church);
        REQUIRE(other->sync() == Did::Synced);
    }

    REQUIRE(church.delete_program(made.id));
    db::SignageRepository ada(p.ada.db);
    const auto there = db::record_id(p.ada.db, "signage_programs", made.uid).value();
    std::size_t entries = 1;
    std::size_t screens = 1;
    SECTION("it is renamed") { ada.rename_program(there, "Cafe 2"); }
    SECTION("an entry is added")
    {
        static_cast<void>(ada.add_entry(there, picture));
        entries = 2;
    }
    SECTION("a machine's camera is another")
    {
        ada.set_source(there, "lobby", "camera", {{"kind", "device"}, {"name", "Capture card"}});
    }
    SECTION("it plays on one more screen")
    {
        ada.set_routes(there, "lobby", {{"left", output}, {"right", output}});
        screens = 2;
    }
    REQUIRE(p.church.sync() == Did::Synced);
    ben.meet(p.church);
    REQUIRE(ben.sync() == Did::Synced);
    REQUIRE(db::record_keys(ben.db, "signage_programs").empty());
    REQUIRE(p.ada.sync() == Did::Synced);
    ben.meet(p.ada);
    p.church.meet(ben);
    p.ada.meet(ben);
    for (auto* computer : {&p.church, &p.ada, &ben}) {
        CAPTURE(computer->id());
        REQUIRE(computer->sync() == Did::Synced);
        check_same(*computer, p.church);
        CHECK(db::record_keys(computer->db, "signage_programs") == std::vector{made.uid});
        CHECK(db::record_keys(computer->db, "signage_outputs") == std::vector{output});
        CHECK(db::record_keys(computer->db, "signage_entries").size() == entries);
        CHECK(db::record_keys(computer->db, "signage_routes").size() == screens);
        CHECK(db::record_keys(computer->db, "signage_sources").size() == 1);
    }
}

TEST_CASE("Which file a deleted picture had stays known, also to one that joins, and it comes again with the picture",
          "[sync][pass]")
{
    Parish p;
    add_image(p.ada, "a.png");
    REQUIRE(p.ada.sync() == Did::Synced);
    p.church.meet(p.ada);
    std::filesystem::copy(p.ada.media(), p.church.media(), std::filesystem::copy_options::recursive);
    REQUIRE(p.church.sync() == Did::Synced);
    // As the app does, with the file.
    delete_image(p.church, "a.png");
    std::filesystem::remove(p.church.media() / "images" / "a.png");

    SECTION("while another puts it in a service")
    {
        db::ServiceRepository services(p.ada.db);
        const auto vespers = services.create_service("Vespers");
        (void)services.add_item(vespers, "image", {{"filename", "a.png"}, {"title", "Lilies"}});
        const bool delete_first = GENERATE(true, false);
        auto& first = delete_first ? p.church : p.ada;
        auto& second = delete_first ? p.ada : p.church;
        REQUIRE(first.sync() == Did::Synced);
        second.meet(first);
        REQUIRE(second.sync() == Did::Synced);
        first.meet(second);
        REQUIRE(first.sync() == Did::Synced);
        check_same(p.church, p.ada);
        CHECK(db::record_keys(p.church.db, "image_files") == std::vector<std::string>{"a.png"});
        CHECK(has_file(p.ada, "a.png"));
        const auto missing = sync::missing_media(p.church.media(), sync::media_here(p.church.db), {});
        REQUIRE(missing.size() == 1);
        CHECK(missing[0].path == "images/a.png");
        CHECK(missing[0].root == db::SyncBookkeeping(p.ada.db).media_digest("images/a.png")->root);
    }
    SECTION("for good")
    {
        REQUIRE(p.church.sync() == Did::Synced);
        MemberLibrary ben("ben", std::string(32, 'e'));
        ben.join_list(p.church, p.admin, Role::Editor);
        ben.take_entries(p.ada);
        ben.take_snapshot(p.church, p.church.write_snapshot());
        REQUIRE(ben.sync() == Did::Synced);
        CHECK(db::record_keys(ben.db, "image_files").empty());
        CHECK(declared(ben, "a.png"));
    }
}
