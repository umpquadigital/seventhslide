// Weeks of a library on several computers over real connections, one of them on day and
// night, at a quick clock: what each keeps stays bounded, a computer a year away comes
// back, and one removed while away stops. A program of its own, for its clock: the 90 days
// and 7 days old files are kept go by the system's, which it moves on for itself.
#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/schema.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/sync/housekeeping.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/snapshot_file.hpp>

#include "node_test_helpers.hpp"
#include "random_edits.hpp"
#include "sync_test_helpers.hpp"
#include "test_temp_dir.hpp"

#include <QDateTime>
#include <QSqlQuery>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <malloc.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {

/// How far the date is moved on, in seconds.
std::atomic<long> moved_on{0};

}  // namespace

/// The system's own, but the date moved on: Qt and the standard library go by it. What
/// counts how long something takes does not move.
extern "C" int clock_gettime(clockid_t id, timespec* now) noexcept
{
    const auto result = static_cast<int>(syscall(SYS_clock_gettime, id, now));
    if (result == 0 && (id == CLOCK_REALTIME || id == CLOCK_REALTIME_COARSE)) {
        now->tv_sec += moved_on.load();
    }
    return result;
}

/// As ``clock_gettime``: what checks a certificate goes by it.
extern "C" time_t time(time_t* out) noexcept
{
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    if (out != nullptr) {
        *out = now.tv_sec;
    }
    return now.tv_sec;
}

namespace {

namespace fs = std::filesystem;
namespace sync = seventhslide::sync;
using seventhslide::db::Database;
using seventhslide::test::node_fixture::NodeHost;
using seventhslide::test::node_fixture::NodeTimes;
using sync::EntryName;
using sync::Numbered;
using sync::SnapshotName;
using seventhslide::test::env_number;
using seventhslide::test::scaled;

/// A library's folder, a part just written given the moved date: the system gives it the
/// real one, which is long ago here, and it could go before anything names it.
class DatedStore final : public sync::SyncStore {
public:
    explicit DatedStore(std::shared_ptr<sync::FolderStore> folder) : in_(std::move(folder)) {}

    std::vector<std::string> machines(Numbered kind) override { return in_->machines(kind); }
    std::vector<std::int64_t> sequences(Numbered kind, std::string_view m) override { return in_->sequences(kind, m); }
    std::string read(Numbered kind, std::string_view m, std::int64_t n) override { return in_->read(kind, m, n); }
    void write(Numbered kind, std::string_view m, std::int64_t n, std::string_view text) override
    {
        in_->write(kind, m, n, text);
    }
    void set_aside(Numbered kind, std::string_view m, std::int64_t n) override { in_->set_aside(kind, m, n); }
    void set_aside_snapshot(const SnapshotName& name) override { in_->set_aside_snapshot(name); }
    std::vector<EntryName> entries() override { return in_->entries(); }
    std::string read_entry(const EntryName& name) override { return in_->read_entry(name); }
    void write_entry(const EntryName& name, std::string_view text) override { in_->write_entry(name, text); }
    void replace_entry(const EntryName& name, std::string_view text) override { in_->replace_entry(name, text); }
    void set_aside_entry(const EntryName& name) override { in_->set_aside_entry(name); }
    void drop_changes_through(std::string_view m, std::int64_t n) override { in_->drop_changes_through(m, n); }
    std::int64_t dropped_through(std::string_view m) override { return in_->dropped_through(m); }
    std::vector<SnapshotName> snapshots() override { return in_->snapshots(); }
    std::string read_snapshot(const SnapshotName& name) override { return in_->read_snapshot(name); }
    void write_snapshot(const SnapshotName& name, std::string_view text) override { in_->write_snapshot(name, text); }
    bool remove_snapshot(const SnapshotName& name) override { return in_->remove_snapshot(name); }
    std::vector<sync::PartFile> parts() override { return in_->parts(); }
    bool keep_part(std::string_view sha256) override { return in_->keep_part(sha256); }
    std::string read_part(std::string_view sha256) override { return in_->read_part(sha256); }
    void write_part(std::string_view sha256, std::string_view text) override
    {
        in_->write_part(sha256, text);
        (void)in_->keep_part(sha256);
    }
    void write_checked_part(std::string_view sha256, std::string_view text) override
    {
        in_->write_checked_part(sha256, text);
        (void)in_->keep_part(sha256);
    }
    bool remove_part(std::string_view sha256, fs::file_time_type before) override { return in_->remove_part(sha256, before); }
    void set_aside_part(std::string_view sha256) override { in_->set_aside_part(sha256); }
    std::vector<std::string> admin_keys() override { return in_->admin_keys(); }
    std::string read_admin_key(std::string_view key) override { return in_->read_admin_key(key); }
    void write_admin_key(std::string_view key, std::string_view text) override { in_->write_admin_key(key, text); }

private:
    std::shared_ptr<sync::FolderStore> in_;
};

/// The folders of a library's sync folder that are looked at, as ``Day::most`` has them.
constexpr std::array k_folders{"changes", "members", "log", "snapshot_index", "snapshot_parts"};

/// What there is at the end of a day.
struct Day {
    std::int64_t heap = 0;
    std::int64_t open = 0;
    std::int64_t threads = 0;
    /// The most any one computer keeps in each of ``k_folders``: files and bytes.
    std::array<std::pair<std::int64_t, std::int64_t>, k_folders.size()> most{};
};

std::int64_t files_in(const char* folder)
{
    return std::distance(fs::directory_iterator(folder), fs::directory_iterator());
}

/// What this program has allocated and not freed.
std::int64_t heap_now()
{
    malloc_trim(0);
    return static_cast<std::int64_t>(mallinfo2().uordblks);
}

/// A church's computers, one of them always on, over real connections.
class Church {
    seventhslide::test::TempDir dir_;  // outlives what is in it

public:
    Church()
    {
        // Every date from here on is far from the real one, so a file the system dated is
        // told from one dated here.
        moved_on = std::chrono::seconds(std::chrono::days(30)).count();
        NodeTimes times;
        times.now_and_then_ms = k_step_ms;
        times.snapshot_after = 15;
        times.left_out_ms = 1000;
        times.store = [](std::shared_ptr<sync::FolderStore> folder, seventhslide::link::StoreRole) {
            return std::make_shared<DatedStore>(std::move(folder));
        };
        for (const auto* name : {"church", "server", "second", "third", "fourth", "laptop"}) {
            hosts.push_back(std::make_unique<NodeHost>(name, dir_.path / name, times));
            REQUIRE(hosts.back()->start(k_wait));
        }
        const auto root = dir_.path / "church" / "library";
        fs::create_directories(root);
        {
            auto db = Database::open_file(seventhslide::library::database_file(root));
            seventhslide::db::ensure_schema(db);
            edits_.fill(db);
            uid = seventhslide::db::library_uid(db);
        }
        const auto founded = seventhslide::test::node_fixture::put_online(*hosts[0], uid, root, k_wait);
        REQUIRE(founded.has_value());
        REQUIRE(hosts[0]->says_address(k_wait));  // it is what the invites name
        admin = founded->admin;
        for (std::size_t i = 1; i < hosts.size(); ++i) {
            const auto joined = seventhslide::test::node_fixture::join_by_invite(
                *hosts[0], uid, *admin, *hosts[i], dir_.path / hosts[i]->name() / "library", k_wait,
                i == 1 ? sync::Role::Viewer : sync::Role::Editor,
                QDateTime::currentDateTimeUtc().addDays(7).toString(Qt::ISODate).toStdString());
            INFO(joined.problem);
            REQUIRE(joined.library != nullptr);
        }
        const bool all_there = in_step();
        INFO(said());
        REQUIRE(all_there);
    }

    /// Time goes on by ``step``, with ``edits`` made in it at computers that are on.
    void turn(std::chrono::hours step, int edits)
    {
        moved_on += std::chrono::seconds(step).count();
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(k_step_ms);
        for (int i = 0; i < edits; ++i) {
            const auto at = static_cast<std::size_t>(edits_.below(static_cast<int>(hosts.size())));
            if (at != 1 && hosts[at]->running() && hosts[at]->library(uid) != nullptr) {
                edit(at);
            }
            seventhslide::test::run_events_for(k_step_ms / (edits + 1));
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
        seventhslide::test::run_events_for(std::max(1, static_cast<int>(left.count())));
        date_files();
    }

    /// On the library's thread, between its syncs: what is edited is there until then.
    void edit(std::size_t at)
    {
        const auto done = seventhslide::test::node_fixture::run_on(
            *hosts[at]->library(uid),
            [this, at, root = root(at)](sync::SyncStore&, const sync::Identity&) {
                auto db = Database::open_file(seventhslide::library::database_file(root));
                // Its own only, so that no two edits meet and leave a copy, and the library
                // stays the size it was.
                db.exec("UPDATE image_folders SET name = '" + edits_.uid() + "' WHERE id = "
                        + std::to_string(at == 0 ? 1 : at - 1));
                // None is deleted: a deleted one is remembered, and what is sent and held
                // in memory would grow with that.
                auto& songs = songs_[at];
                if (songs.size() < 4) {
                    songs.push_back(edits_.uid());
                    db.exec("INSERT INTO songs (title, lyrics, uid) VALUES ('Song', '[V1]\nline', '" + songs.back() + "')");
                } else {
                    std::ranges::rotate(songs, songs.begin() + 1);
                    db.exec("UPDATE songs SET title = '" + edits_.uid() + "' WHERE uid = '" + songs.back() + "'");
                }
                return nlohmann::json{{"ok", true}};
            },
            k_wait);
        INFO((done ? done->dump() : "no answer"));
        REQUIRE((done && done->value("ok", false)));
    }
    /// A song called ``title`` is written at one that is off: it is not sent yet.
    void write_song(std::size_t at, const std::string& title)
    {
        REQUIRE_FALSE(hosts[at]->running());
        Database::open_file(seventhslide::library::database_file(root(at)))
            .exec("INSERT INTO songs (title, lyrics) VALUES ('" + title + "', '[V1]\nline')");
    }
    [[nodiscard]] bool has_song(std::size_t at, const std::string& title) const
    {
        auto db = Database::open_file(seventhslide::library::database_file(root(at)));
        return db.query_int64("SELECT COUNT(*) FROM songs WHERE title = '" + title + "'", 0) == 1;
    }
    /// The one that founded the library takes ``machine`` off its list.
    void remove(const std::string& machine)
    {
        const auto done = seventhslide::test::node_fixture::run_on(
            *hosts[0]->library(uid),
            [this, machine](sync::SyncStore& store, const sync::Identity& me) {
                seventhslide::test::MemberLog(store, me, uid).remove(machine, *admin);
                return nlohmann::json{{"ok", true}, {"wrote", true}};
            },
            k_wait);
        REQUIRE(done.has_value());
        removed_ = machine;
    }
    /// Every computer has the same records, and every song that was written at any.
    void check_all_the_same()
    {
        auto first = Database::open_file(seventhslide::library::database_file(root(0)));
        std::size_t written = 0;
        for (const auto& [at, songs] : songs_) {
            written += songs.size();
            for (const auto& song : songs) {
                CHECK(first.query_int64("SELECT COUNT(*) FROM songs WHERE uid = '" + song + "'", 0) == 1);
            }
        }
        CHECK(written >= 4 * (hosts.size() - 2));  // one only views, and one is mostly off
        for (std::size_t at = 1; at < hosts.size(); ++at) {
            CAPTURE(at);
            auto other = Database::open_file(seventhslide::library::database_file(root(at)));
            seventhslide::test::check_same_records(first, other);
        }
    }
    /// Whether the one removed says so. It hears of that from one that shares with it
    /// still, and is left out by all that know.
    [[nodiscard]] bool stopped(std::size_t at) const
    {
        return hosts[at]->library(uid)->report().end == sync::Outcome::End::Removed
               || hosts[at]->node().shut_out(uid) == seventhslide::link::SyncNode::ShutOut::LeftOut;
    }

    [[nodiscard]] fs::path root(std::size_t at) const { return dir_.path / hosts[at]->name() / "library"; }
    /// What there is now, but on the last of them, which is mostly off.
    [[nodiscard]] Day kept() const
    {
        Day out{heap_now(), files_in("/proc/self/fd"), files_in("/proc/self/task"), {}};
        for (std::size_t at = 0; at + 1 < hosts.size(); ++at) {
            for (std::size_t i = 0; i < k_folders.size(); ++i) {
                std::int64_t files = 0;
                std::int64_t bytes = 0;
                const auto folder = seventhslide::library::sync_root(root(at)) / k_folders[i];
                // Some are not there yet, and files go while it is looked.
                std::error_code gone;
                for (auto it = fs::recursive_directory_iterator(folder, gone); !gone && it != fs::end(it);
                     it.increment(gone)) {
                    std::error_code no_file;
                    if (const auto size = it->file_size(no_file); !no_file) {
                        ++files;
                        bytes += static_cast<std::int64_t>(size);
                    }
                }
                auto& [most_files, most_bytes] = out.most[i];
                most_files = std::max(most_files, files);
                most_bytes = std::max(most_bytes, bytes);
            }
        }
        return out;
    }
    /// What each computer holds and is at, for a failure.
    [[nodiscard]] std::string said() const
    {
        std::ostringstream out;
        for (const auto& host : hosts) {
            out << host->name() << ": ";
            const auto* lib = host->running() ? host->library(uid) : nullptr;
            if (lib == nullptr) {
                out << (host->running() ? "holds nothing\n" : "off\n");
                continue;
            }
            const auto r = lib->report();
            out << (r.arrived ? "" : "not arrived, ") << (r.unsent ? "unsent, " : "")
                << (host->node().link().busy() ? "link busy, " : "") << r.problem << " {";
            for (const auto& [machine, count] : r.held) {
                out << " " << machine.substr(0, 4) << ":" << count;
            }
            out << " }\n";
        }
        return out.str();
    }

    /// Whether every one that is on holds the same, with nothing on its way, within a while.
    bool in_step()
    {
        return seventhslide::test::wait_until(
            [&] {
                std::optional<sync::FileCounts> held;
                for (auto& host : hosts) {
                    if (!host->running() || host->library(uid) == nullptr) {
                        continue;
                    }
                    if (host->library(uid)->machine() == removed_) {
                        continue;
                    }
                    const auto report = host->library(uid)->report();
                    // Not by ``busy``: it looks after its files all the while here.
                    if (!report.arrived || report.unsent || host->node().link().busy()
                        || (held && *held != report.held)) {
                        return false;
                    }
                    held = report.held;
                }
                return true;
            },
            k_wait);
    }

    std::vector<std::unique_ptr<NodeHost>> hosts;
    std::string uid;
    std::optional<seventhslide::crypto::SigningKey> admin;

private:
    static inline const int k_wait = scaled(30000);
    /// How long a turn of the clock takes. Not longer under the sanitizers: what is not
    /// done in one goes on in the next, and ``in_step`` waits for all of it.
    static constexpr int k_step_ms = 250;

    /// Every file the system dated gets the date as it is here.
    void date_files() const
    {
        const auto now = fs::file_time_type::clock::now();
        const auto real = now - std::chrono::seconds(moved_on.load() - std::chrono::seconds(std::chrono::days(1)).count());
        for (const auto& host : hosts) {
            std::error_code ec;
            for (auto it = fs::recursive_directory_iterator(host->dir(), ec); !ec && it != fs::recursive_directory_iterator();
                 it.increment(ec)) {
                std::error_code gone;
                if (it->is_regular_file(gone) && it->last_write_time(gone) < real && !gone) {
                    fs::last_write_time(it->path(), now, gone);
                }
            }
        }
    }

    std::string removed_;
    seventhslide::test::RandomEdits edits_{3};
    std::map<std::size_t, std::vector<std::string>> songs_;  // each one's own, the last changed last
};

}  // namespace

TEST_CASE("Weeks of a library leave nothing growing on any computer", "[days]")
{
    const auto real = QDateTime::currentDateTimeUtc();
    // By hand: SEVENTHSLIDE_DAYS=60 SEVENTHSLIDE_HOURS=1 SEVENTHSLIDE_EDITS=200.
#ifdef __SANITIZE_ADDRESS__
    constexpr bool k_sanitized = true;  // it keeps what is freed for a while
#else
    constexpr bool k_sanitized = false;
#endif
    const int days = env_number("SEVENTHSLIDE_DAYS", k_sanitized ? 9 : 16);
    const int hours = env_number("SEVENTHSLIDE_HOURS", 4);
    const int a_day = env_number("SEVENTHSLIDE_EDITS", 40);
    REQUIRE(days > 8);  // the last is compared with one well before it
    Church church;
    CHECK(real.daysTo(QDateTime::currentDateTimeUtc()) >= 29);  // the date does move

    const int turns = 24 / hours;
    std::vector<Day> all;
    for (int day = 0; day < days; ++day) {
        // One laptop is there on Sundays.
        auto& laptop = *church.hosts.back();
        if (day % 7 == 0 && !laptop.running()) {
            REQUIRE(laptop.start(scaled(30000)));
        } else if (day % 7 == 1) {
            laptop.stop();
        }
        for (int i = 0; i < turns; ++i) {
            church.turn(std::chrono::hours(hours), a_day / turns);
        }
        all.push_back(church.kept());
    }
    if (!church.hosts.back()->running()) {
        REQUIRE(church.hosts.back()->start(scaled(30000)));
    }
    bool all_there = church.in_step();
    INFO(church.said());
    CHECK(all_there);
    const auto heap = heap_now();
    for (auto& host : church.hosts) {
        host->stop();
    }
    for (auto& host : church.hosts) {
        REQUIRE(host->start(scaled(30000)));
    }
    all_there = church.in_step();
    CHECK(all_there);
    const auto anew = heap_now();
    // Not by what each says it holds alone.
    church.check_all_the_same();

    std::ostringstream table;
    table << "day  heap KB  files open  threads  the most one computer keeps, files and KB: changes, members, log, "
             "snapshots, parts\n";
    for (std::size_t day = 0; day < all.size(); ++day) {
        table << day << "  " << all[day].heap / 1000 << "  " << all[day].open << "  " << all[day].threads;
        for (const auto& [files, bytes] : all[day].most) {
            table << "  " << files << " " << bytes / 1000;
        }
        table << "\n";
    }
    table << "heap at the end " << heap / 1000 << " KB, started again " << anew / 1000 << " KB";
    INFO(table.str());
    if (qEnvironmentVariableIsSet("SEVENTHSLIDE_DAYS")) {
        std::cout << table.str() << "\n";
    }
    // The laptop is off on both days. The log is not looked at: it keeps an entry for each
    // file sent.
    const auto& before = all[std::min<std::size_t>(8, all.size() - 4)];
    const auto& last = all[days % 7 == 1 ? all.size() - 2 : all.size() - 1];
    CHECK((k_sanitized || last.heap < before.heap + 5'000'000));
    CHECK(last.open <= before.open + 10);
    CHECK(last.threads <= before.threads + 5);
    CHECK(last.most[1].first == before.most[1].first);  // nobody came, went or moved
    for (std::size_t day = 0; day < all.size(); ++day) {
        CAPTURE(day);
        CHECK(all[day].most[0].first <= 150);  // change files: kept for the laptop, which has them on Sundays
        CHECK(all[day].most[3].first <= 15);
        CHECK(all[day].most[4].first <= (k_sanitized ? 60 : 30));  // slower, it syncs more often in a day
    }
}

TEST_CASE("One a year away comes back with what it wrote, and one removed meanwhile stops", "[days]")
{
    Church church;
    constexpr std::size_t k_fourth = 4;
    constexpr std::size_t k_laptop = 5;
    church.turn(std::chrono::hours(24), 5);
    REQUIRE(church.in_step());
    const auto fourth = church.hosts[k_fourth]->library(church.uid)->machine();
    for (const auto at : {k_fourth, k_laptop}) {
        church.hosts[at]->stop();
    }
    church.write_song(k_laptop, "Written before a year away");
    church.write_song(k_fourth, "Never sent");
    church.remove(fourth);

    for (int i = 0; i < 37; ++i) {
        church.turn(std::chrono::days(10), 12);
    }
    REQUIRE(church.in_step());
    // It is not to catch up by the files it has not: they are gone.
    sync::FolderStore store(seventhslide::library::sync_root(church.root(0)));
    std::int64_t gone = 0;
    for (const auto& machine : store.machines(Numbered::Changes)) {
        gone += store.dropped_through(machine);
    }
    INFO(church.said());
    CHECK(gone > 0);

    REQUIRE(church.hosts[k_laptop]->start(scaled(30000)));
    REQUIRE(church.hosts[k_fourth]->start(scaled(30000)));
    const bool sent = seventhslide::test::wait_until(
        [&] { return church.has_song(0, "Written before a year away"); }, scaled(30000));
    const bool stopped = seventhslide::test::wait_until(
        [&] { return church.stopped(k_fourth); }, scaled(30000));
    const bool all_there = church.in_step();
    INFO(church.said());
    CHECK(sent);
    CHECK(stopped);
    CHECK(all_there);
    for (std::size_t at = 0; at < church.hosts.size(); ++at) {
        CAPTURE(at);
        CHECK(church.has_song(at, "Never sent") == (at == k_fourth));
        CHECK(church.has_song(at, "Written before a year away") == (at != k_fourth));
    }
}
