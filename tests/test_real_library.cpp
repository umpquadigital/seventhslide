// A library as a tester has it, put online and joined from a second folder, and
// compared record by record, on a copy: the folder given is only read. By hand, with
// SeventhSlide closed:
//   SEVENTHSLIDE_LIBRARY=<library folder> seventhslide_tests_sync "[.real_library]"
// It says what differs by table and uid, never a record's text or a file's name, so
// its result (the standard output) can be sent. The log beside it (the standard error)
// can name both. The same is run on a library made here, so it keeps working.
#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/library/library.hpp>

#include "node_test_helpers.hpp"
#include "random_edits.hpp"
#include "store_file_helpers.hpp"
#include "sync_test_helpers.hpp"
#include "test_temp_dir.hpp"

#include <QElapsedTimer>
#include <QSqlQuery>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using seventhslide::db::Database;
using seventhslide::test::node_fixture::NodeHost;
using seventhslide::test::node_fixture::NodeTimes;

/// Every file in ``folder``, by its path there: its size and when it was written.
std::map<std::string, std::pair<std::uintmax_t, fs::file_time_type>> listed(const fs::path& folder)
{
    std::map<std::string, std::pair<std::uintmax_t, fs::file_time_type>> out;
    for (const auto& file : fs::recursive_directory_iterator(folder)) {
        if (file.is_regular_file()) {
            out[file.path().lexically_relative(folder).generic_string()] = {file.file_size(), file.last_write_time()};
        }
    }
    return out;
}

/// ``key``, unless it could say something: a uid as it is, else its hash's start.
std::string named(const std::string& key)
{
    const bool uid = key.size() == 32 && key.find_first_not_of("0123456789abcdef") == std::string::npos;
    return uid ? key : "#" + seventhslide::crypto::sha256_hex(key).substr(0, 12);
}

/// Every record, by its table and what names it: its document's hash, field by field.
using Records = std::map<std::pair<std::string, std::string>, std::map<std::string, std::string>>;

Records records(Database& db)
{
    Records out;
    for (const auto table : seventhslide::db::record_tables_in_order()) {
        for (const auto& key : seventhslide::db::record_keys(db, table)) {
            auto& fields = out[{std::string(table), named(key)}];
            const auto record = seventhslide::db::read_record(db, table, key);
            for (const auto& [field, value] : record.value().items()) {
                fields[field] = seventhslide::crypto::sha256_hex(value.dump());
            }
        }
    }
    return out;
}

/// Where ``now`` is not as ``before``, a line each.
std::vector<std::string> differences(const Records& before, const Records& now)
{
    std::vector<std::string> out;
    for (const auto& [name, fields] : before) {
        const auto it = now.find(name);
        if (it == now.end()) {
            out.push_back(name.first + " " + name.second + " is gone");
        } else if (it->second != fields) {
            std::string which;
            for (const auto& [field, hash] : fields) {
                const auto there = it->second.find(field);
                which += there == it->second.end() || there->second != hash ? " " + field : "";
            }
            out.push_back(name.first + " " + name.second + " differs:" + (which.empty() ? " a field came" : which));
        }
    }
    for (const auto& [name, fields] : now) {
        if (!before.contains(name)) {
            out.push_back(name.first + " " + name.second + " came");
        }
    }
    return out;
}

/// What came of putting a copy of a library online and joining it.
struct Trial {
    std::vector<std::string> problems;
    std::size_t records = 0;
    std::size_t media = 0;
    std::int64_t media_bytes = 0;
    qint64 online_ms = 0;
    qint64 joined_ms = 0;
};

/// Puts a copy of the library in ``original`` online and joins it from a second folder,
/// both in ``work``, each step within ``ms``.
Trial try_library(const fs::path& original, const fs::path& work, int ms)
{
    Trial out;
    const auto problem = [&out](const std::string& what) { out.problems.push_back(what); };
    const auto before = listed(original);
    const auto root = work / "church" / "library";
    fs::create_directories(root);
    // As files, the database's own log beside it: only the copy is ever opened. What an
    // earlier version synced it with stays behind, as when it is put online anew.
    for (const auto& entry : fs::directory_iterator(original)) {
        if (entry.path().filename() != seventhslide::library::sync_root(original).filename()) {
            fs::copy(entry.path(), root / entry.path().filename(), fs::copy_options::recursive);
        }
    }
    const auto database = seventhslide::library::database_file(root);
    Records was;
    std::string uid;
    {
        auto db = Database::open_file(database);
        seventhslide::db::ensure_schema(db);
        // As the app does before (``SyncController::putOnline``).
        seventhslide::db::SignageRepository machines(db);
        for (const auto& machine : machines.machines_with_rows()) {
            machines.forget_machine(machine);
        }
        if (seventhslide::db::SyncBookkeeping book(db);
            fs::exists(seventhslide::library::sync_root(original)) || book.synced_before()) {
            book.start_afresh();
        }
        uid = seventhslide::db::library_uid(db);
        was = records(db);
        out.records = was.size();
    }

    NodeHost church("church", work / "church", NodeTimes{});
    NodeHost joiner("joiner", work / "joiner", NodeTimes{});
    church.start(ms);
    joiner.start(ms);
    const auto at_rest = [&](NodeHost& host) {
        const auto* lib = host.library(uid);
        const auto report = lib->report();
        if (!report.problem.empty()) {
            return true;
        }
        return report.arrived && report.end == seventhslide::sync::Outcome::End::Synced && !report.unsent
               && !lib->busy() && !host.node().link().busy();
    };
    const auto look = [&](NodeHost& host, const std::string& at) {
        const auto report = host.library(uid)->report();
        if (!report.problem.empty()) {
            problem(at + ": the sync did not end well; the log says why");
        }
        if (report.too_large) {
            problem(at + ": " + report.too_large->table + " " + named(report.too_large->key) + " is too large to sync");
        }
        if (!report.snapshot_problem.empty()) {
            problem(at + ": no snapshot could be written; the log says why");
        }
        for (const auto& refused : report.refused) {
            problem(at + ": a file of " + refused.machine + " is refused");
        }
    };

    QElapsedTimer timer;
    timer.start();
    const auto founded = seventhslide::test::node_fixture::put_online(church, uid, root, ms);
    REQUIRE(founded.has_value());
    if (!seventhslide::test::wait_until([&] { return at_rest(church) && church.library(uid)->report().shared; }, ms)) {
        problem("putting it online did not end");
    }
    out.online_ms = timer.restart();
    look(church, "put online");
    if (!out.problems.empty()) {
        return out;
    }

    const auto second = work / "joiner" / "library";
    const auto joined = seventhslide::test::node_fixture::join_by_invite(church, uid, founded->admin, joiner, second, ms);
    REQUIRE(joined.problem.empty());
    if (!seventhslide::test::wait_until(
            [&] { return at_rest(joiner) && at_rest(church) && joiner.node().link().has_all_of(uid); }, ms)) {
        problem("joining did not end");
    }
    out.joined_ms = timer.elapsed();
    look(joiner, "joined");
    church.stop();
    joiner.stop();

    auto first_db = Database::open_file(database);
    auto second_db = Database::open_file(seventhslide::library::database_file(second));
    const auto kept = records(first_db);
    for (const auto& what : differences(was, kept)) {
        problem("once online: " + what);
    }
    for (const auto& what : differences(kept, records(second_db))) {
        problem("at the joiner: " + what);
    }
    QSqlQuery q(first_db.handle());
    REQUIRE(q.exec(QStringLiteral("SELECT path, size FROM sync_media ORDER BY path")));
    while (q.next()) {
        const auto path = q.value(0).toString().toStdString();
        const auto here = seventhslide::crypto::sha256_hex_of_file(seventhslide::library::media_root(root) / path);
        ++out.media;
        out.media_bytes += q.value(1).toLongLong();
        if (here != seventhslide::crypto::sha256_hex_of_file(seventhslide::library::media_root(second) / path)) {
            problem("at the joiner: media file " + named(path) + " is not the same");
        }
        if (here != seventhslide::crypto::sha256_hex_of_file(seventhslide::library::media_root(original) / path)) {
            problem("once online: media file " + named(path) + " is not the same");
        }
    }
    if (listed(original) != before) {
        problem("the folder given is not as it was: is SeventhSlide running?");
    }
    return out;
}

std::string lines(const std::vector<std::string>& of)
{
    std::string out;
    for (const auto& line : of) {
        out += line + "\n";
    }
    return out;
}

}  // namespace

TEST_CASE("A library as a tester has it goes online, and is the same where it is joined", "[real_library]")
{
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    const auto original = dir.path / "original";
    const auto media = seventhslide::library::media_root(original);
    fs::create_directories(media / "images");
    std::size_t made = 0;
    {
        auto db = Database::open_file(seventhslide::library::database_file(original));
        seventhslide::db::ensure_schema(db);
        seventhslide::test::RandomEdits edits(7, seventhslide::test::RandomEdits::Kinds::Wider);
        edits.fill(db);
        edits.fill_more(db, media);
        for (int i = 0; i < 4; ++i) {
            seventhslide::test::write_file_bytes(media / "images" / ("p" + std::to_string(i) + ".png"),
                                                 std::string(1000, static_cast<char>('a' + i)));
        }
        for (int i = 0; i < 150; ++i) {
            edits.edit(db, media);
        }
        made = records(db).size();
    }
    // What an earlier version kept of its syncing is not carried along.
    fs::create_directories(seventhslide::library::sync_root(original) / "members" / "old");
    seventhslide::test::write_file_bytes(seventhslide::library::sync_root(original) / "members" / "old" / "1.json", "old");

    const auto trial = try_library(original, dir.path / "work", seventhslide::test::scaled(30000));
    INFO(lines(trial.problems));
    CHECK(trial.problems.empty());
    CHECK(trial.records == made);
    CHECK(trial.media > 0);

    // What differs is said, and nothing of what it is.
    auto db = Database::open_file(seventhslide::library::database_file(dir.path / "work" / "joiner" / "library"));
    const auto was = records(db);
    const auto uid = seventhslide::db::record_keys(db, "songs").front();
    db.exec("UPDATE songs SET lyrics = 'Changed words' WHERE uid = '" + uid + "'");
    CHECK(differences(was, records(db)) == std::vector<std::string>{"songs " + uid + " differs: lyrics"});
}

TEST_CASE("A copy of the library in SEVENTHSLIDE_LIBRARY goes online, and is the same where it is joined",
          "[.real_library]")
{
    const auto given = qEnvironmentVariable("SEVENTHSLIDE_LIBRARY").toStdString();
    INFO("Set SEVENTHSLIDE_LIBRARY to a library's folder, the one with " << seventhslide::library::k_database_filename
         << " in it. It is only read; the two copies made of it need as much room each.");
    REQUIRE(fs::exists(seventhslide::library::database_file(given)));
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    Trial trial;
    try {
        trial = try_library(given, dir.path, 60 * 60 * 1000);
    } catch (const fs::filesystem_error& ex) {
        trial.problems.push_back("a file could not be read or written: " + ex.code().message());
        std::cerr << ex.what() << "\n";
    }
    std::cout << trial.records << " records, " << trial.media << " media files of " << trial.media_bytes / 1'000'000
              << " MB. Online in " << trial.online_ms / 1000.0 << " s, joined in " << trial.joined_ms / 1000.0
              << " s. " << trial.problems.size() << " differences or problems.\n"
              << lines(trial.problems);
    CHECK(trial.problems.empty());
}
