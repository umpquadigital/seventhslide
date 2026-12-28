// Which files a library's store lets go of (sync/letting_go.hpp), by what its
// files say of themselves (sync/store_labels.hpp).

#include "fault_store.hpp"
#include "member_library.hpp"
#include "member_test_helpers.hpp"
#include "parish.hpp"
#include "record_writes.hpp"

#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/letting_go.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/now_utc.hpp>
#include <seventhslide/sync/signed_file.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/store_labels.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>

using namespace seventhslide;
using sync::FileCounts;
using sync::Progress;
using sync::Role;
using test::k_grace;
using test::k_joy;
using test::MemberLibrary;
using test::Parish;
using test::write;
using Did = MemberLibrary::Did;

namespace {

/// The church's store, which lets go of what it can by what its library holds.
struct Church : Parish {
    /// Ada's file, and what she says she holds.
    Church()
    {
        write(ada, k_joy, "Joy");
        REQUIRE(ada.sync() == Did::Synced);
        church.meet(ada);
        REQUIRE(church.sync() == Did::Synced);
        heard[ada.id()] = {ada.held(), "2026-06-01T00:00:00Z"};
    }

    void let_go(const std::string& now = "2026-06-02T00:00:00Z")
    {
        const auto list = church.list();
        labels.look(list);
        const sync::Gate gate(list, &labels.vouches());
        let_files_go(church.store(), labels, gate, church.id(), church.held(), heard, now);
        labels.look(list);
    }
    [[nodiscard]] bool has_file(const std::string& machine, std::int64_t sequence)
    {
        return church.stored().contains("file " + machine + " " + std::to_string(sequence));
    }
    [[nodiscard]] std::size_t parts() { return church.store().parts().size(); }

    std::map<std::string, Progress> heard;
    sync::StoreLabels labels{church.store(), [](const sync::FileId&) {}};
};

/// The parts in ``computer``'s store were wanted last long ago.
void age_parts(MemberLibrary& computer)
{
    for (const auto& part : computer.store().parts()) {
        std::filesystem::last_write_time(computer.store().root() / "snapshot_parts" / (part.sha256 + ".json"),
                                         std::filesystem::file_time_type::clock::now() - std::chrono::days(30));
    }
}

}  // namespace

TEST_CASE("Change files go once a snapshot holds them and every member has them", "[sync][letting-go]")
{
    Church c;
    c.let_go();
    CHECK(c.has_file(c.church.id(), 1));

    c.church.write_snapshot();
    SECTION("a member that said nothing yet, or has not all of them, keeps them here")
    {
        c.heard[c.ada.id()].applied = {{c.church.id(), 1}};
        MemberLibrary ben("ben", std::string(32, 'e'));
        ben.join_list(c.church, c.admin, Role::Viewer);
        c.let_go();
        CHECK(c.has_file(c.church.id(), 1));
        c.heard[ben.id()] = {{{c.church.id(), 1}}, "2026-06-01T00:00:00Z"};
        c.let_go();
        CHECK_FALSE(c.has_file(c.church.id(), 1));
        // Ada wrote hers; Ben has not said that he has it.
        CHECK(c.has_file(c.ada.id(), 1));
    }
    SECTION("but not one that was not heard from for long")
    {
        c.heard[c.ada.id()] = {{}, "2026-01-01T00:00:00Z"};
        const auto written = c.ada.read({c.ada.id(), 1}).label.origin.time;
        REQUIRE(written > "2026-06-02");
        c.let_go("2100-01-01T00:00:00Z");
        CHECK_FALSE(c.has_file(c.church.id(), 1));
        CHECK_FALSE(c.has_file(c.ada.id(), 1));
    }
    SECTION("nor one that joined long ago and was never heard from")
    {
        MemberLibrary ben("ben", std::string(32, 'e'));
        ben.join_list(c.church, c.admin, Role::Viewer);
        c.let_go(sync::now_utc());
        CHECK(c.has_file(c.church.id(), 1));
        c.let_go("2100-01-01T00:00:00Z");
        CHECK_FALSE(c.has_file(c.church.id(), 1));
    }
    SECTION("nor a signage machine, which holds nothing of the library")
    {
        MemberLibrary sign("sign", std::string(32, 'e'));
        sign.join_list(c.church, c.admin, Role::Signage);
        REQUIRE(c.church.list().find(sign.id()) != nullptr);
        c.let_go(sync::now_utc());
        CHECK_FALSE(c.has_file(c.church.id(), 1));
        CHECK_FALSE(c.has_file(c.ada.id(), 1));
    }
    SECTION("once they went they are taken no more")
    {
        c.let_go();
        CHECK_FALSE(c.has_file(c.church.id(), 1));
        CHECK_FALSE(c.has_file(c.ada.id(), 1));
        c.church.meet(c.ada);
        CHECK_FALSE(c.has_file(c.ada.id(), 1));
        CHECK(c.church.sync() == Did::Synced);
        CHECK(c.church.store().dropped_through(c.ada.id()) == 1);
    }
}

TEST_CASE("A snapshot serves once all of it is here and sound", "[sync][letting-go]")
{
    Church c;
    c.church.take_snapshot(c.ada, c.ada.write_snapshot());
    const auto name = c.church.store().snapshots().front();
    const auto part = c.church.store().parts().front().sha256;
    const auto file = c.church.store().root() / "snapshot_parts" / (part + ".json");
    REQUIRE(std::filesystem::exists(file));
    if (GENERATE(false, true)) {
        std::filesystem::remove(file);
    } else {
        std::ofstream(file, std::ios::trunc) << "{}";
    }
    c.let_go();
    CHECK(c.has_file(c.church.id(), 1));
    // It comes again, whole.
    CHECK(c.church.store().snapshots().empty());
    c.church.take_snapshot(c.ada, name);
    c.let_go();
    CHECK_FALSE(c.has_file(c.church.id(), 1));
}

TEST_CASE("A snapshot written here that lost a part since is written again, and its other parts stay",
          "[sync][letting-go]")
{
    Church c;
    for (const auto& song : {test::k_hope, k_grace, test::k_peace}) {
        REQUIRE(test::write_record(c.church.db, song.table, song.key,
                                 {{"title", "A song"}, {"lyrics", std::string(std::size_t{3} << 20U, 'x')}})
                    .written);
    }
    REQUIRE(c.church.sync() == Did::Synced);
    const auto name = c.church.write_snapshot();
    const auto list = c.church.list();
    c.labels.look(list);
    REQUIRE(c.labels.read_state(name));
    // As whoever gives it to another computer does with a damaged one.
    c.church.store().set_aside_part(c.church.store().parts().front().sha256);
    const auto others = c.parts();
    REQUIRE(others > 0);
    age_parts(c.church);
    c.let_go(sync::now_utc());
    CHECK(c.parts() == others);
    CHECK(c.has_file(c.church.id(), 1));
    CHECK(c.church.store().snapshots().empty());
    CHECK(c.church.write_snapshot() == name);
    c.let_go();
    CHECK_FALSE(c.has_file(c.church.id(), 1));
}

TEST_CASE("A snapshot by one who may write none any more goes once each of its files that counts is in another",
          "[sync][letting-go]")
{
    Parish p;
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join(p.church, p.admin);
    REQUIRE(ben.sync() == Did::Synced);
    p.ada_is_made_a_viewer();
    // Grace is in it, which counts nowhere; Ben had it before he heard.
    ben.take_entries(p.ada);
    ben.take_snapshot(p.ada, p.ada.write_snapshot());
    ben.meet(p.church);
    REQUIRE(ben.sync() == Did::Synced);
    REQUIRE(ben.store().snapshots().size() == 1);
    p.church.write_snapshot();
    ben.meet(p.church);
    REQUIRE(ben.sync() == Did::Synced);
    REQUIRE(ben.store().snapshots().size() == 1);
    CHECK(ben.store().snapshots().front().machine == p.church.id());
}

TEST_CASE("A snapshot goes once newer ones hold all it does, and its parts after a while", "[sync][letting-go]")
{
    Church c;
    c.church.write_snapshot();
    const auto older = c.parts();
    write(c.church, k_grace, "Grace");
    REQUIRE(c.church.sync() == Did::Synced);
    c.church.write_snapshot();
    REQUIRE(c.parts() > older);
    REQUIRE(c.church.store().snapshots().size() == 2);
    c.let_go(sync::now_utc());
    CHECK(c.church.store().snapshots().size() == 1);
    CHECK(c.church.store().snapshots().front().files == sync::files_counted(c.church.held()));
    // Touched just now.
    CHECK(c.parts() > older);

    age_parts(c.church);
    SECTION("those that no snapshot names")
    {
        const auto before = c.parts();
        c.let_go(sync::now_utc());
        CHECK(c.parts() < before);
        MemberLibrary ben("ben", std::string(32, 'e'));
        ben.join(c.church, c.admin);
        CHECK(ben.sync() == Did::Synced);
        test::check_same(ben, c.church);
    }
    SECTION("not those of a snapshot that will not go")
    {
        auto faults = std::make_shared<test::FaultPlan>();
        faults->add({.ops = {test::StoreOp::RemoveSnapshot}, .fault = test::Fault::WriteFails});
        test::FaultStore held(c.church.store().root(), faults);
        write(c.church, k_joy, "Joy to the world");
        REQUIRE(c.church.sync() == Did::Synced);
        const auto name = c.church.write_snapshot();
        c.labels.look(c.church.list());
        const auto before = c.parts();
        const sync::Gate gate(c.church.list(), &c.labels.vouches());
        let_files_go(held, c.labels, gate, c.church.id(), c.church.held(), c.heard, sync::now_utc());
        CHECK(c.church.store().snapshots().size() == 2);
        CHECK(c.church.store().snapshots().back() == name);
        std::set<std::string> there;
        for (const auto& part : c.church.store().parts()) {
            there.insert(part.sha256);
        }
        CHECK(there.size() <= before);
        for (const auto& [snapshot, kept] : c.labels.snapshots()) {
            for (const auto& part : kept.label.parts) {
                CHECK(there.contains(part.sha256));
            }
        }
    }
    SECTION("none while a snapshot here cannot be read")
    {
        const auto before = c.parts();
        const auto folder = c.church.store().root() / "snapshot_index" / std::string(32, '9');
        std::filesystem::create_directories(folder);
        std::ofstream(folder / test::numbered_file_name(7)) << "{}";
        c.let_go(sync::now_utc());
        CHECK(c.parts() == before);
    }
    SECTION("not those of a newer SeventhSlide's snapshot")
    {
        c.ada.meet(c.church);
        REQUIRE(c.ada.sync() == Did::Synced);
        write(c.ada, test::k_peace, "Peace");
        REQUIRE(c.ada.sync() == Did::Synced);
        const auto name = c.ada.write_snapshot();
        const auto text = c.ada.store().read_snapshot(name);
        auto body = nlohmann::json::parse(text.substr(text.find('\n') + 1));
        body["format"] = 1000;
        c.ada.store().remove_snapshot(name);
        c.ada.store().write_snapshot(name, sync::sign_file(sync::snapshot_file_name(std::string(32, 'e'), name),
                                                           body.dump(), test::named("ada").key));
        c.church.take_snapshot(c.ada, name);
        age_parts(c.church);
        c.let_go(sync::now_utc());
        std::set<std::string> there;
        for (const auto& part : c.church.store().parts()) {
            there.insert(part.sha256);
        }
        for (const auto& part : body["parts"]) {
            CHECK(there.contains(part["sha256"].get<std::string>()));
        }
    }
}

TEST_CASE("A snapshot by one who may write none is not let go of and fetched again", "[sync][letting-go]")
{
    Parish p;
    p.ada_is_made_a_viewer();
    // It holds a file that counts nowhere.
    p.ada.write_snapshot();
    MemberLibrary ben("ben", std::string(32, 'e'));
    ben.join_list(p.ada, p.admin, Role::Editor);
    ben.meet(p.ada);
    REQUIRE(ben.store().snapshots().size() == 1);
    for (int i = 0; i < 3; ++i) {
        ben.meet(p.church);
        REQUIRE(ben.sync() == Did::Synced);
    }
    const auto stored = ben.stored();
    ben.meet(p.ada);
    REQUIRE(ben.sync() == Did::Synced);
    CHECK(ben.stored() == stored);
    test::check_same(ben, p.church);
}
