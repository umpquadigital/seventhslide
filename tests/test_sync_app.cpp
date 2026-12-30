// Sync in the app (sync_controller.hpp): two computers, each a session with
// its own data folder and its controller, on this computer (127.0.0.1).
// Putting a library online, joining it by an invite (through a restart, with
// the inviting computer off at first), an edit reaching the other window, the
// pause while something is live, a viewer's read-only library, stopping, and
// the Sync page's password cards.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "already_running.hpp"
#include "facade_all.hpp"
#include "fixture_files.hpp"
#include "font_controller.hpp"
#include "font_fixtures.hpp"
#include "held_thread_helpers.hpp"
#include "join_progress.hpp"
#include "member_test_helpers.hpp"
#include "operator_ui.hpp"
#include "shipped_fonts.hpp"
#include "song_list_model.hpp"
#include "store_file_helpers.hpp"
#include "sync_controller.hpp"
#include "sync_off.hpp"
#include "other_write.hpp"
#include "sync_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "ui_test_helpers.hpp"
#include "test_wait.hpp"
#include "timers_controller.hpp"

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/font_repository.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/db/sync_outbox.hpp>
#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/library/computer_key.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/sync/member_list.hpp>

#include <QDateTime>
#include <QElapsedTimer>
#include <QLocale>
#include <QImage>
#include <QQuickItem>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QQuickWindow>
#include <QSGRendererInterface>

#include <functional>
#include <iterator>
#include <iostream>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QTcpServer>
#include <QTest>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using seventhslide::app::SessionFacade;
using seventhslide::app::SyncController;
using seventhslide::test::entries_of;
using seventhslide::test::entry_machines;
using seventhslide::test::entry_numbers;
using seventhslide::test::entry_text;
using seventhslide::test::file_bytes;
using seventhslide::test::HeldThread;
using seventhslide::test::keep_entry;
using seventhslide::test::OtherWrite;
using seventhslide::test::run_events_for;
using seventhslide::test::wait_until;
using seventhslide::test::write_file_bytes;

namespace {

constexpr const char* k_password = "lilies of the field";

/// A computer: its data folder, its window's session, its sync.
struct AppComputer {
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    SessionFacade facade;
    std::unique_ptr<SyncController> sync;
    std::vector<std::pair<QString, QVariantMap>> results;
    /// The moment syncing waits after the last live item (none, unless a test
    /// is about it).
    int live_grace_ms = 0;
    /// How long Sync Now looks for computers not connected.
    int sync_now_reach_ms = 300;
    /// How long Sync Now waits, at most, for the others to fetch what this
    /// computer made: longer than any test holds one back, unless it is about
    /// that.
    int sync_now_answer_ms = 20000;
    /// How long a computer leaves its library out before that is said.
    int left_out_ms = 1000;

    /// Started as SeventhSlide starts (main.cpp): the libraries listed, then
    /// sync, then the active library opened.
    explicit AppComputer(const QString& name)
    {
        facade.load_libraries(dir.path);
        start();
        REQUIRE(facade.open_active_library());
        // These count what goes between computers: the shipped fonts' files
        // would be most of it.
        seventhslide::db::FontRepository(*facade.open_library().database()).note_bundled_taken();
        REQUIRE(sync->setComputerName(name).isEmpty());
    }

    /// How SeventhSlide's sync is started here: taking connections at
    /// ``port`` (any free one when 0).
    [[nodiscard]] SyncController::Options options(quint16 port = 0) const
    {
        SyncController::Options o;
        o.data_dir = dir.path;
        o.announce = false;  // this computer's network hears nothing of the tests
        o.listen = QHostAddress::LocalHost;  // and needs none: an invite names this address
        o.port = port;
        o.box_params = seventhslide::crypto::k_box_params_quick;
        o.leave_wait_ms = 3000;
        o.live_grace_ms = live_grace_ms;
        o.sync_now_quiet_ms = 300;
        o.sync_now_reach_ms = sync_now_reach_ms;
        o.sync_now_answer_ms = sync_now_answer_ms;
        o.edit_settle_ms = 200;
        o.edit_check_ms = 100;
        o.left_out_ms = left_out_ms;
        return o;
    }

    /// Its sync started, or started again as SeventhSlide would be
    /// (``options``).
    void start(quint16 port = 0)
    {
        sync.reset();
        sync = std::make_unique<SyncController>(facade, options(port));
        QObject::connect(sync.get(), &SyncController::finished,
                         [this](const QString& action, const QVariantMap& result) {
                             results.emplace_back(action, result);
                         });
    }

    seventhslide::db::Database& db() { return *facade.open_library().database(); }
    std::string text(const std::string& sql)
    {
        QSqlQuery q(db().handle());
        REQUIRE(q.exec(QString::fromStdString(sql)));
        REQUIRE(q.next());
        return q.value(0).toString().toStdString();
    }
    /// The result of the next ``action`` to finish.
    QVariantMap await(const QString& action)
    {
        const auto first = results.size();
        std::optional<QVariantMap> got;
        wait_until([&] {
            for (auto i = first; i < results.size(); ++i) {
                if (results[i].first == action) {
                    got = results[i].second;
                    return true;
                }
            }
            return false;
        });
        REQUIRE(got.has_value());
        return *got;
    }
    /// The request just made was taken (``refused`` says why not), and its
    /// ``action`` finishes well.
    void done(const QString& refused, const QString& action)
    {
        INFO(action.toStdString() << ": " << refused.toStdString());
        REQUIRE(refused.isEmpty());
        const auto result = await(action);
        INFO(result.value(QStringLiteral("error")).toString().toStdString());
        REQUIRE(result.value(QStringLiteral("ok")).toBool());
    }
    /// The code of a new invite to its open library, for ``role``.
    QString invite_code(const QString& role)
    {
        REQUIRE(sync->admin()->invite(role, 7, k_password).isEmpty());
        const auto invite = await(QStringLiteral("invite"));
        REQUIRE(invite.value(QStringLiteral("ok")).toBool());
        return invite.value(QStringLiteral("code")).toString();
    }
    /// It joins on ``code``: the library's id here. It may still be arriving.
    QString begin_join(const QString& code)
    {
        REQUIRE(sync->joinLibrary(code).isEmpty());
        const auto joined = await(QStringLiteral("join"));
        INFO("join: " << joined.value(QStringLiteral("error")).toString().toStdString());
        REQUIRE(joined.value(QStringLiteral("ok")).toBool());
        return joined.value(QStringLiteral("id")).toString();
    }
    QVariantMap state() { return sync->libraryStates().value(facade.libraries()->activeLibraryId()).toMap(); }
    QString state_of(const QString& id) const
    {
        return sync->libraryStates().value(id).toMap().value(QStringLiteral("state")).toString();
    }
    std::string library_uid() { return text("SELECT value FROM library_meta WHERE key = 'library_uid'"); }
};

/// The sound ``name``, of ``bytes``, imported on ``c``.
void import_audio(AppComputer& c, const std::string& name, const std::string& bytes)
{
    const auto source = c.dir.path / name;
    write_file_bytes(source, bytes);
    QSignalSpy imported(c.facade.media(), &seventhslide::app::MediaController::importFinished);
    c.facade.media()->import_files(seventhslide::db::MediaKind::Audio, {QString::fromStdString(source.string())}, -1);
    REQUIRE(wait_until([&] { return imported.size() == 1; }));
}

/// Whether anything of ``c``'s is on its way, or a sync of its open
/// library due or running.
bool busy(AppComputer& c)
{
    const auto* open = c.sync->open_sync();
    return c.sync->link().busy() || (open != nullptr && open->busy());
}

/// Settle both: nothing on its way, no sync due, for a moment.
void settle(AppComputer& a, AppComputer& b)
{
    REQUIRE(seventhslide::test::settle_while([&] { return busy(a) || busy(b); }));
}

/// How many changes ``c``'s open library has put in change files to send.
std::int64_t changes_sent(AppComputer& c)
{
    return c.sync->open_sync()->report().changes_sent;
}

/// Songs and a service, as an operator would have made them.
void fill(seventhslide::db::Database& db)
{
    db.exec("INSERT INTO songs (title, lyrics, key) VALUES ('Amazing Grace', '[V1]\nline', 'G')");
    db.exec("INSERT INTO songs (title, lyrics) VALUES ('It Is Well', '[V1]\nline')");
    db.exec("INSERT INTO services (name) VALUES ('Sabbath')");
    db.exec("INSERT INTO service_items (service_id, order_num, item_type, data) "
            "SELECT s.id, 0, 'song', json_object('title', g.title, 'lyrics', g.lyrics, 'key', g.key) "
            "FROM services s, songs g WHERE g.title = 'Amazing Grace'");
}

/// The church's library online, with something in it.
void put_online(AppComputer& church)
{
    fill(church.db());
    church.facade.refresh_library();
    REQUIRE(church.sync->putOnline(k_password).isEmpty());
    const auto online = church.await(QStringLiteral("putOnline"));
    REQUIRE(online.value(QStringLiteral("ok")).toBool());
    CHECK(online.value(QStringLiteral("recoveryCode")).toString().size() > 40);
}

/// ``computer``'s machine id in its open library.
QString q_machine(AppComputer& computer)
{
    return QString::fromStdString(computer.sync->open_sync()->machine());
}

/// Move folder ``from`` to ``to``, once nothing has a file in it open: on
/// Windows a scanner, or a thread just ending, holds it a moment.
void move_folder(const std::filesystem::path& from, const std::filesystem::path& to)
{
    REQUIRE(wait_until([&] {
        std::error_code ec;
        std::filesystem::rename(from, to, ec);
        return !ec;
    }));
}

/// ``joiner`` joins the church's open library as ``role``, and opens it.
void join(AppComputer& church, AppComputer& joiner, const QString& role)
{
    const auto code = church.invite_code(role);
    CHECK_THAT(joiner.sync->readInvite(code).value(QStringLiteral("text")).toString().toStdString(),
               ContainsSubstring(role == QStringLiteral("viewer") ? "as a viewer" : "as an editor"));
    const auto id = joiner.begin_join(code);
    // Opened as soon as it may be: once it is all here.
    REQUIRE(wait_until([&] { return joiner.facade.libraries()->switchLibrary(id).isEmpty(); }, 30000));
}

/// A church computer with its library online, and a laptop that joined it as
/// ``role`` and has it open.
struct Joined {
    AppComputer church{QStringLiteral("Church PC")};
    AppComputer laptop{QStringLiteral("Laptop")};
    explicit Joined(const QString& role = QStringLiteral("editor"))
    {
        put_online(church);
        join(church, laptop, role);
    }
};

/// The look a controller takes each second at what is moving (its timer
/// "activity"), counted, and, while ``held``, kept from happening: as when
/// something starts and stops between two looks.
class ActivityLooks final : public QObject {
public:
    ActivityLooks(const QTimer& look, std::function<bool()> active)
        : look_(&look), active_(std::move(active))
    {
        QCoreApplication::instance()->installEventFilter(this);
    }
    ~ActivityLooks() override { QCoreApplication::instance()->removeEventFilter(this); }
    ActivityLooks(const ActivityLooks&) = delete;
    ActivityLooks& operator=(const ActivityLooks&) = delete;

    /// Looks taken while ``active`` said no.
    int idle = 0;
    bool held = false;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Timer && watched == look_) {
            if (held) {
                return true;
            }
            if (!active_()) {
                ++idle;
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    const QObject* look_;
    std::function<bool()> active_;
};

/// For what comes only once a computer is tried again.
int long_wait() { return seventhslide::test::scaled(60000); }

/// Whether library ``id`` is joined on ``c`` and not all here yet.
bool arriving(const AppComputer& c, const QString& id)
{
    return c.sync->libraryStates().value(id).toMap().value(QStringLiteral("arriving")).toBool();
}

}  // namespace

TEST_CASE("A library put online here is joined on another computer, and edits reach its window",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    CHECK_FALSE(church.sync->openLibrary().value(QStringLiteral("synced")).toBool());
    put_online(church);
    const auto open = church.sync->openLibrary();
    CHECK(open.value(QStringLiteral("synced")).toBool());
    CHECK(open.value(QStringLiteral("role")).toString() == QStringLiteral("editor"));

    join(church, laptop, QStringLiteral("editor"));
    seventhslide::test::check_same_records(laptop.db(), church.db());
    CHECK(laptop.facade.library()->songs()->rowCount() == church.facade.library()->songs()->rowCount());
    CHECK_FALSE(laptop.facade.readOnly());
    CHECK(laptop.facade.libraries()->activeLibraryName() == church.facade.libraries()->activeLibraryName());

    // A song added in the church's window shows in the laptop's list.
    const auto songs = laptop.facade.library()->songs()->rowCount();
    church.db().exec("INSERT INTO songs (title, lyrics) VALUES ('How Great Thou Art', '[V1]\nline')");
    REQUIRE(wait_until([&] { return laptop.facade.library()->songs()->rowCount() == songs + 1; }));
    CHECK(laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("uptodate"));

    // Both see each other on the list.
    const auto computers = church.sync->openLibrary().value(QStringLiteral("computers")).toList();
    REQUIRE(computers.size() == 2);
    bool laptop_connected = false;
    for (const auto& c : computers) {
        const auto m = c.toMap();
        if (m.value(QStringLiteral("name")).toString() == QStringLiteral("Laptop")) {
            laptop_connected = m.value(QStringLiteral("connected")).toBool();
        }
    }
    CHECK(laptop_connected);
}

TEST_CASE("A library joined here can be opened only once all of it is here, and adds nothing of its own",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    fill(church.db());
    church.facade.refresh_library();
    // A large file: the change file it goes in (with the library's outputs
    // and settings) waits on the laptop until the file itself has come.
    import_audio(church, "Prelude in G.mp3", std::string(24 * 1000 * 1000, 'x'));
    church.done(church.sync->putOnline(k_password), QStringLiteral("putOnline"));
    REQUIRE(church.facade.library_show().session().outputs().size() == 1);
    const auto main_id = church.facade.library_show().session().outputs().front().id;

    const auto code = church.invite_code(QStringLiteral("editor"));
    // The change file is not held for the file for long; joining waits all
    // the same. The file comes no further for now (the church's thread for
    // reading files through, held).
    laptop.sync->link().set_hold_for_media(200);
    HeldThread checks(church.sync->link().shared().checks);
    seventhslide::test::OperatorUi ui(laptop.facade, QStringLiteral("songs"), laptop.sync.get());
    QObject* bar = ui.find_component("AppBar");
    REQUIRE(bar != nullptr);
    const auto own = laptop.facade.libraries()->activeLibraryId();
    const auto id = laptop.begin_join(code);
    const auto* entry = laptop.facade.open_library().registry()->find(id.toStdString());
    REQUIRE(entry != nullptr);
    const auto mark = seventhslide::library::sync_root(entry->root) / "arriving";
    CHECK(std::filesystem::exists(mark));
    // How far it has come, by the size the church says it is: known, and
    // short of all of it while its file is held. The bar's row for it shows
    // it.
    const auto progress = [&] {
        return laptop.sync->libraryStates().value(id).toMap().value(QStringLiteral("progress"));
    };
    REQUIRE(wait_until([&] { return progress().isValid(); }));
    CHECK(progress().toDouble() >= 0.0);
    CHECK(progress().toDouble() < 1.0);
    // Half the file's bytes here, under another name: measured as they come
    // (the file still on its way keeps it moving), and still short of all.
    std::filesystem::create_directories(seventhslide::library::media_root(entry->root));
    write_file_bytes(seventhslide::library::media_root(entry->root) / "half.bin",
                     std::string(12 * 1000 * 1000, 'h'));
    REQUIRE(wait_until([&] { return progress().toDouble() >= 0.4; }));
    CHECK(progress().toDouble() < 1.0);
    REQUIRE(wait_until([&] {
        const auto joins = bar->property("joins").toList();
        return joins.size() == 1 && joins.front().toMap().value(QStringLiteral("measured")).toBool();
    }));
    // Well past the hold: still not opened, with its file still to come.
    run_events_for(1500);
    CHECK_FALSE(laptop.facade.libraries()->switchLibrary(id).isEmpty());
    CHECK(arriving(laptop, id));
    checks.release();

    // All of it here, it is not opened by itself: the laptop's own library
    // stays open.
    REQUIRE(wait_until([&] { return !arriving(laptop, id); }, 60000));
    CHECK(laptop.facade.libraries()->activeLibraryId() == own);
    // The operator opens it: the church's output is among what came.
    REQUIRE(laptop.facade.libraries()->switchLibrary(id).isEmpty());
    REQUIRE(laptop.facade.library_show().session().outputs().size() == 1);
    CHECK(laptop.facade.library_show().session().outputs().front().id == main_id);
    const auto media_path = church.text("SELECT path FROM sync_media");
    CHECK(std::filesystem::file_size(seventhslide::library::media_root(entry->root) / media_path)
          == 24 * 1000 * 1000);
    CHECK_FALSE(std::filesystem::exists(mark));

    // Nothing of the laptop's own went to the church.
    laptop.sync->syncNow();
    church.sync->syncNow();
    run_events_for(2000);
    CHECK(church.text("SELECT COUNT(*) FROM outputs") == "1");
    CHECK(laptop.text("SELECT COUNT(*) FROM outputs") == "1");
}

TEST_CASE("A library joined through whatever comes and goes opens only with all that those connected had",
          "[syncapp]")
{
    // More by hand: SEVENTHSLIDE_SEEDS=300, from SEVENTHSLIDE_SEED on.
    bool given = false;
    const int seeds = qEnvironmentVariableIntValue("SEVENTHSLIDE_SEEDS", &given);
    const int first = std::max(1, qEnvironmentVariableIntValue("SEVENTHSLIDE_SEED"));
    const int seed = GENERATE_COPY(range(first, first + (given ? seeds : 6)));
    CAPTURE(seed);
    std::mt19937 rng(static_cast<unsigned>(seed));
    const auto below = [&rng](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };

    Joined pair;
    AppComputer joiner(QStringLiteral("Booth PC"));
    std::map<AppComputer*, quint16> ports;
    for (auto* c : {&pair.church, &pair.laptop}) {
        ports[c] = c->sync->link().port();
    }
    const auto uid = pair.church.library_uid();
    int made = 0;
    const auto edit = [&](AppComputer& c) {
        ++made;
        if (below(3) == 0) {
            import_audio(c, "Sound " + std::to_string(made) + ".mp3",
                         std::string(static_cast<std::size_t>(50'000 + below(2'000'000)), static_cast<char>('a' + made % 26)));
        } else {
            c.db().exec("INSERT INTO songs (title, lyrics) VALUES ('Song " + std::to_string(made) + "', 'x')");
        }
    };
    // What a library holds, by song and by file.
    const auto all_of = [](seventhslide::db::Database& db) {
        std::set<std::string> out;
        QSqlQuery q(db.handle());
        REQUIRE(q.exec(QStringLiteral("SELECT title FROM songs UNION ALL SELECT path FROM sync_media")));
        while (q.next()) {
            out.insert(q.value(0).toString().toStdString());
        }
        return out;
    };
    const auto at_first = all_of(pair.church.db()).size();
    for (int i = below(4); i >= 0; --i) {
        edit(pair.church);
    }
    settle(pair.church, pair.laptop);
    // Both have it all before there is an invite: not by what either says it has.
    std::set<std::string> before;
    REQUIRE(wait_until([&] {
        before = all_of(pair.church.db());
        return before.size() == at_first + static_cast<std::size_t>(made) && all_of(pair.laptop.db()) == before;
    }, long_wait()));
    const auto code = pair.church.invite_code(QStringLiteral("editor"));
    // Slow enough for things to happen on the way.
    for (auto* c : {&pair.church, &pair.laptop}) {
        REQUIRE(c->sync->setUploadCap(QString::number(1 + below(20))).isEmpty());
    }

    // Looked at once, as it says that it is all here: what those connected had said by
    // then is in the library, and the files that go with it are on the disk.
    QString id;
    std::filesystem::path root;
    bool judged = false;
    std::vector<std::string> short_of;
    const auto judge = [&] {
        if (judged || id.isEmpty() || !joiner.sync || arriving(joiner, id)
            || joiner.sync->libraryStates().value(id).toMap().isEmpty()) {
            return;
        }
        judged = true;
        const auto held = joiner.sync->node().library(uid)->report().held;
        for (const auto& [machine, has] : joiner.sync->link().heard(uid).heard.has) {
            for (const auto& [of, files] : has) {
                if (const auto it = held.find(of); files > (it == held.end() ? 0 : it->second)) {
                    short_of.push_back("change file " + std::to_string(files) + " of " + of + ", which " + machine + " has");
                }
            }
        }
        auto db = seventhslide::db::Database::open_file(seventhslide::library::database_file(root));
        std::ranges::set_difference(before, all_of(db), std::back_inserter(short_of));
        QSqlQuery q(db.handle());
        REQUIRE(q.exec(QStringLiteral("SELECT path FROM sync_media")));
        while (q.next()) {
            const auto path = q.value(0).toString().toStdString();
            if (std::filesystem::exists(seventhslide::library::media_root(root) / path)) {
                continue;
            }
            for (auto* c : {&pair.church, &pair.laptop}) {
                const auto connected = [&] {
                    return c->sync && std::ranges::any_of(joiner.sync->link().peers(), [&](const auto* p) {
                               return p->ready() && !p->is_closed() && p->key() == c->sync->link().identity().key.public_key();
                           });
                };
                if (connected()
                    && std::filesystem::exists(c->facade.open_library().registry()->active()->media_root() / path)) {
                    short_of.push_back(path);
                }
            }
        }
    };
    const auto follow = [&] { QObject::connect(joiner.sync.get(), &SyncController::stateChanged, judge); };
    follow();
    id = joiner.begin_join(code);
    root = joiner.facade.open_library().registry()->find(id.toStdString())->root;

    std::string story;
    for (int i = 3 + below(9); i > 0 && !judged; --i) {
        auto& other = below(2) == 0 ? pair.church : pair.laptop;
        const std::string who = &other == &pair.church ? "church" : "laptop";
        switch (below(6)) {
        case 0:
        case 1:
            if (other.sync) {
                edit(other);
                story += who + " edits; ";
            }
            break;
        case 2:
            for (auto* p : std::vector(joiner.sync->link().peers())) {  // closed, it is off that list
                if (p->ready() && below(2) == 0) {
                    p->close(QStringLiteral("dropped"));
                    story += "dropped; ";
                }
            }
            break;
        case 3:
            if (other.sync) {
                other.sync.reset();
                story += who + " off; ";
            }
            break;
        case 4:
            if (!other.sync) {
                other.start(ports[&other]);
                story += who + " on; ";
            }
            break;
        default:
            joiner.start();
            follow();
            story += "joiner again; ";
            break;
        }
        run_events_for(below(400));
    }
    for (auto* c : {&pair.church, &pair.laptop}) {
        if (!c->sync) {
            c->start(ports[c]);
        }
        REQUIRE(c->sync->setUploadCap(QString()).isEmpty());
    }
    INFO(story);
    REQUIRE(wait_until([&] { return judged; }, long_wait()));
    CHECK(short_of == std::vector<std::string>{});
    REQUIRE(joiner.facade.libraries()->switchLibrary(id).isEmpty());
    // And it ends as the others are.
    REQUIRE(wait_until([&] {
        return joiner.state_of(id) == QStringLiteral("uptodate")
               && joiner.text("SELECT COUNT(*) FROM songs") == pair.church.text("SELECT COUNT(*) FROM songs")
               && joiner.text("SELECT COUNT(*) FROM sync_media") == pair.church.text("SELECT COUNT(*) FROM sync_media");
    }, long_wait()));
}

TEST_CASE("A join goes on though it was cut off before any computer had its join entry", "[syncapp]")
{
    // The connection alone, or the program started again too.
    const bool again = GENERATE(false, true);
    CAPTURE(again);
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto uid = church.library_uid();
    const auto code = church.invite_code(QStringLiteral("editor"));
    const auto on_list = [&] {
        const auto list = church.sync->open_sync()->members();
        return list && list->find(laptop.sync->node().library(uid)->machine()) != nullptr;
    };
    // Cut as soon as the list is on the laptop, and the laptop on no list but its own.
    bool cut = false;
    bool too_late = false;
    QTimer look;
    QObject::connect(&look, &QTimer::timeout, [&] {
        const auto* files = laptop.sync->link().files(uid);
        const auto view = files != nullptr ? files->view() : nullptr;
        if (cut || view == nullptr || view->members.now() == nullptr || !view->members.now()->founded()) {
            return;
        }
        cut = true;
        too_late = on_list();
        for (auto* p : std::vector(laptop.sync->link().peers())) {
            p->close(QStringLiteral("cut off"));
        }
    });
    look.start(0);
    const auto id = laptop.begin_join(code);
    REQUIRE(wait_until([&] { return cut; }));
    look.stop();
    CHECK_FALSE(too_late);
    if (again) {
        laptop.start();
    }
    REQUIRE(wait_until([&] { return !arriving(laptop, id); }, long_wait()));
    // The library may be here before the church has kept the entry.
    CHECK(wait_until(on_list, long_wait()));
}

TEST_CASE("How far a join has come is the bytes here of the size said, less the files no computer has",
          "[syncapp]")
{
    using seventhslide::app::join_progress;
    CHECK_FALSE(join_progress(0, 0, 0));
    CHECK(join_progress(0, 100, 0) == 0.0);
    CHECK(join_progress(50, 100, 0) == 0.5);
    // The two ends do not measure to the byte: never past all of it.
    CHECK(join_progress(150, 100, 0) == 1.0);
    // A file no computer has will not come: off the size.
    CHECK(join_progress(40, 100, 20) == 0.5);
    CHECK_FALSE(join_progress(0, 100, 100));
}

TEST_CASE("What is here of a library being joined is its snapshot parts and media files, each coming as far "
          "as it has come",
          "[syncapp]")
{
    seventhslide::test::TempDir dir;
    seventhslide::sync::FolderStore store(dir.path / "sync");
    const auto media = dir.path / "media";
    // Nothing yet, not even the folders.
    CHECK(seventhslide::app::joining_bytes_here(store, media) == 0);

    std::filesystem::create_directories(dir.path / "sync" / "snapshot_parts");
    write_file_bytes(dir.path / "sync" / "snapshot_parts" / (std::string(64, 'a') + ".json"), std::string(10, 'p'));
    std::filesystem::create_directories(media / "images");
    std::filesystem::create_directories(media / "videos");
    std::filesystem::create_directories(media / "thumbs");
    write_file_bytes(media / "images" / "a.png", std::string(7, 'i'));
    write_file_bytes(media / "videos" / "b.mp4.part", std::string(5, 'v'));
    // Made here, not fetched.
    write_file_bytes(media / "thumbs" / "a.png", std::string(3, 't'));
    CHECK(seventhslide::app::joining_bytes_here(store, media) == 10 + 7 + 5);
}

TEST_CASE("The bar shows how the open library syncs, and opens the Sync page", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
    REQUIRE(ui.window() != nullptr);
    QObject* bar = ui.find_component("AppBar");
    REQUIRE(bar != nullptr);
    auto* button = ui.window()->findChild<QQuickItem*>(QStringLiteral("syncButton"));
    REQUIRE(button != nullptr);
    const auto label = [&] { return bar->property("syncLabel").toString(); };

    // A library of this computer's own: no sync to show.
    CHECK_FALSE(button->isVisible());

    // Online, with no other computer yet.
    put_online(church);
    REQUIRE(wait_until([&] { return button->isVisible(); }));
    REQUIRE(wait_until([&] { return label() == QStringLiteral("Not connected"); }));

    // Live sits to its right.
    auto* live = ui.window()->findChild<QQuickItem*>(QStringLiteral("liveButton"));
    REQUIRE(live != nullptr);
    REQUIRE(wait_until([&] { return live->x() >= button->x() + button->width(); }));

    // Joined, and all through.
    join(church, laptop, QStringLiteral("editor"));
    REQUIRE(wait_until([&] { return label() == QStringLiteral("Up to date"); }, 30000));
    CHECK_FALSE(bar->property("syncing").toBool());

    // A click opens Settings on its Sync page.
    REQUIRE(QMetaObject::invokeMethod(button, "clicked"));
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    CHECK(dialog->property("open").toBool());
    CHECK(dialog->property("tab").toString() == QStringLiteral("sync"));
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

// This computer's picture is read as the library's pictures are, so its
// chooser offers the files the library takes, and an SVG is one.
TEST_CASE("This computer's picture can be any picture the library takes", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    QObject* chooser = dialog->findChild<QObject*>(QStringLiteral("syncPictureDialog"));
    REQUIRE(chooser != nullptr);
    const QString images = church.facade.media()->mediaFilePatterns(seventhslide::app::MediaKindQml::Image);
    CHECK(chooser->property("nameFilters").toStringList()
          == QStringList{QStringLiteral("Images (%1)").arg(images), QStringLiteral("All files (*)")});
    CHECK(images.contains(QStringLiteral("*.svg")));

    const auto svg = church.dir.path / "face.svg";
    std::ofstream(svg) << "<svg xmlns='http://www.w3.org/2000/svg' width='64' height='64'>"
                          "<circle cx='32' cy='32' r='30' fill='#2fb3a0'/></svg>";
    REQUIRE(church.sync->setComputerPictureFile(QUrl::fromLocalFile(QString::fromStdString(svg.string())).toString())
                .isEmpty());
    CHECK_FALSE(church.sync->computerPicture().value(QStringLiteral("image")).toString().isEmpty());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("The bar opens the Collaboration window while the open library syncs", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
    REQUIRE(ui.window() != nullptr);
    auto* button = ui.window()->findChild<QQuickItem*>(QStringLiteral("collaborationButton"));
    REQUIRE(button != nullptr);
    QObject* window = ui.find_component("CollaborationWindow");
    REQUIRE(window != nullptr);

    // A library of this computer's own: no one to collaborate with.
    CHECK_FALSE(button->isVisible());

    put_online(church);
    join(church, laptop, QStringLiteral("editor"));
    REQUIRE(wait_until([&] { return button->isVisible(); }));
    CHECK_FALSE(window->property("open").toBool());
    REQUIRE(QMetaObject::invokeMethod(button, "clicked"));
    CHECK(window->property("open").toBool());

    // It goes when the library stops syncing, and so does the window.
    church.done(church.sync->stopSyncing(church.facade.libraries()->activeLibraryId()), QStringLiteral("stopSyncing"));
    REQUIRE(wait_until([&] { return !button->isVisible(); }));
    CHECK_FALSE(window->property("open").toBool());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("A library's fonts reach a computer joining it, and one removed stays removed", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    using seventhslide::db::FontRepository;
    // Taken as a new library takes them, which AppComputer leaves out.
    const seventhslide::test::TakingShippedFonts taking;
    seventhslide::test::forget_bundled_taken(church.db());
    church.facade.fonts()->library_opened();
    REQUIRE(wait_until([&] { return FontRepository(church.db()).bundled_taken(); }));
    REQUIRE(church.facade.fonts()->removeFamily(QStringLiteral("Bitter")).isEmpty());

    put_online(church);
    join(church, laptop, QStringLiteral("editor"));
    REQUIRE(wait_until([&] { return FontRepository(laptop.db()).list_family("Carlito").size() == 4; },
                       30000));

    // Opened there, it does not take them again.
    laptop.facade.fonts()->library_opened();
    QTest::qWait(100);
    CHECK(FontRepository(laptop.db()).list_family("Bitter").empty());
    CHECK(FontRepository(laptop.db()).bundled_taken());
}

TEST_CASE("A computer joining a library has the fonts the others have: it copies in none of the "
          "shipped ones",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    using seventhslide::db::FontRepository;
    // Taking what is shipped where it may.
    const seventhslide::test::TakingShippedFonts taking;
    // Made where a SeventhSlide that shipped no fonts runs: no shipped fonts,
    // and not even the note that they were taken.
    church.facade.fonts()->set_may_take_shipped([] { return false; });
    seventhslide::test::forget_bundled_taken(church.db());
    put_online(church);
    join(church, laptop, QStringLiteral("editor"));
    settle(church, laptop);
    REQUIRE(FontRepository(church.db()).list_all().empty());

    // Opened there, as on every start, it takes none.
    laptop.facade.fonts()->library_opened();
    QTest::qWait(300);
    settle(church, laptop);
    CHECK(FontRepository(laptop.db()).list_all().empty());
    CHECK_FALSE(FontRepository(laptop.db()).bundled_taken());
    CHECK(FontRepository(church.db()).list_all().empty());
}

TEST_CASE("A file on its way says so at both ends: nothing is up to date yet", "[syncapp]")
{
    Joined pair(QStringLiteral("viewer"));
    auto& [church, laptop] = pair;
    settle(church, laptop);
    REQUIRE(wait_until([&] { return laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("uptodate"); }));

    // The church's thread for reading files through, held: the file stays on its way.
    HeldThread checks(church.sync->link().shared().checks);

    import_audio(church, "Prelude in G.mp3", std::string(1000 * 1000, 'x'));

    // Named by a change file that waits here for it: on no list of what is missing.
    REQUIRE(wait_until([&] { return laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("downloading"); }));
    // Its rows say it is on its way: begun on, none of it here yet.
    REQUIRE(wait_until([&] { return !church.text("SELECT path FROM sync_media").empty(); }));
    const auto name = QString::fromStdString(church.text("SELECT path FROM sync_media").substr(6));
    const auto arrival = [&] {
        return laptop.facade.media()->arrival(seventhslide::app::MediaKindQml::Audio, name)
            .value(QStringLiteral("state")).toString();
    };
    REQUIRE(wait_until([&] { return arrival() == QStringLiteral("downloading"); }));
    CHECK(laptop.facade.media()->arrival(seventhslide::app::MediaKindQml::Audio, name)
              .value(QStringLiteral("text")).toString()
          == QStringLiteral("Downloading 0%"));
    CHECK(laptop.state().value(QStringLiteral("text")).toString() == QStringLiteral("Downloading 1 file(s)"));
    CHECK(laptop.state().value(QStringLiteral("active")).toBool());
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() == QStringLiteral("sending"); }));
    CHECK(church.state().value(QStringLiteral("text")).toString() == QStringLiteral("Sending 1 file(s)"));

    // The words follow by themselves, once it has come.
    checks.release();
    const bool followed = wait_until([&] {
        return laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("uptodate")
               && church.state().value(QStringLiteral("state")).toString() == QStringLiteral("uptodate");
    }, 30000);
    INFO("laptop: " << laptop.state().value(QStringLiteral("text")).toString().toStdString()
                    << ", " << laptop.text("SELECT COUNT(*) FROM sync_media") << " sync_media row(s)");
    INFO("church: " << church.state().value(QStringLiteral("text")).toString().toStdString()
                    << ", " << church.text("SELECT COUNT(*) FROM sync_media") << " sync_media row(s)");
    REQUIRE(followed);
    settle(church, laptop);
    CHECK(laptop.text("SELECT COUNT(*) FROM sync_media") == "1");
    CHECK(church.text("SELECT COUNT(*) FROM sync_media") == "1");
    CHECK(arrival().isEmpty());
}

TEST_CASE("An edit made after a big file is taken in before the file has come", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    // A minute in the app; a moment here.
    laptop.sync->link().set_hold_for_media(300);

    // The church's thread for reading files through, held: the file stays on its way.
    HeldThread checks(church.sync->link().shared().checks);

    import_audio(church, "Prelude in G.mp3", std::string(1000 * 1000, 'x'));
    church.db().exec("UPDATE services SET name = 'Evensong'");

    // The edit reaches the laptop's window though the file has not come, and
    // the file says it is on its way.
    REQUIRE(wait_until([&] { return laptop.text("SELECT name FROM services") == "Evensong"; }, 15000));
    const auto path = church.text("SELECT path FROM sync_media");
    const auto name = QString::fromStdString(path.substr(6));
    const auto arrival = [&] {
        return laptop.facade.media()->arrival(seventhslide::app::MediaKindQml::Audio, name)
            .value(QStringLiteral("state")).toString();
    };
    // As the window is told, once a second.
    REQUIRE(wait_until([&] { return !arrival().isEmpty(); }));
    CHECK(arrival() != QStringLiteral("missing"));
    const auto* entry = laptop.facade.open_library().registry()->active();
    REQUIRE(entry != nullptr);
    CHECK_FALSE(std::filesystem::exists(entry->media_root() / path));
    CHECK(laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("downloading"));
    // Both ends say so.
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() == QStringLiteral("sending"); }));

    // Once it comes it is here, said of nowhere as coming, without reopening.
    const auto files = laptop.facade.media()->filesRevision();
    checks.release();
    REQUIRE(wait_until([&] { return std::filesystem::exists(entry->media_root() / path); }, 30000));
    REQUIRE(wait_until([&] { return arrival().isEmpty(); }));
    REQUIRE(wait_until([&] { return laptop.facade.media()->filesRevision() != files; }));
    REQUIRE(wait_until([&] { return laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("uptodate"); }, 30000));
}

TEST_CASE("A computer that cannot save what came says so, and takes it once it can", "[syncapp]")
{
    namespace fs = std::filesystem;
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto changes = seventhslide::library::sync_root(laptop.sync->open_sync()->root()) / "changes";
    std::vector<fs::path> folders{changes};
    for (const auto& entry : fs::directory_iterator(changes)) {
        if (entry.is_directory()) {
            folders.push_back(entry.path());
        }
    }
    const auto may_write = [&](bool may) {
        for (const auto& folder : folders) {
            fs::permissions(folder, fs::perms::owner_write, may ? fs::perm_options::add : fs::perm_options::remove);
        }
    };
    const auto restore = qScopeGuard([&] { may_write(true); });
    may_write(false);
    if (std::ofstream(changes / "probe").is_open()) {
        SKIP("Permissions do not stop this user from writing in a folder");
    }
    laptop.sync->link().shared().unanswered_ms = seventhslide::test::scaled(5000);  // tried again after it

    const auto says = [&](const QString& state) {
        return wait_until([&] { return laptop.state().value(QStringLiteral("state")).toString() == state; },
                          long_wait());
    };
    church.db().exec("UPDATE services SET name = 'Evensong'");
    church.facade.refresh_library();
    REQUIRE(says(QStringLiteral("problem")));
    CHECK(laptop.state().value(QStringLiteral("text")).toString()
          == QStringLiteral("This computer couldn’t save what the other computers sent. Make sure its disk isn’t full. "
                            "SeventhSlide keeps trying."));
    CHECK(laptop.text("SELECT name FROM services") != "Evensong");

    may_write(true);
    CHECK(wait_until([&] { return laptop.text("SELECT name FROM services") == "Evensong"; }, long_wait()));
    CHECK(says(QStringLiteral("uptodate")));
}

TEST_CASE("A file lost on every computer is missing, not downloading for ever", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    fill(church.db());
    church.facade.refresh_library();
    import_audio(church, "Prelude in G.mp3", std::string(5000, 'x'));
    church.done(church.sync->putOnline(k_password), QStringLiteral("putOnline"));
    join(church, laptop, QStringLiteral("editor"));
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() == QStringLiteral("uptodate"); }));

    // The file goes from both computers, outside SeventhSlide.
    const auto path = church.text("SELECT path FROM sync_media");
    for (auto* c : {&church, &laptop}) {
        const auto* entry = c->facade.open_library().registry()->active();
        REQUIRE(entry != nullptr);
        REQUIRE(std::filesystem::remove(entry->media_root() / path));
    }
    church.sync->syncNow();
    laptop.sync->syncNow();

    // Each asks the other, hears it has not got it either, and says so, and
    // is then busy no more: the question and its answer may still be going
    // when the words first change.
    for (auto* c : {&church, &laptop}) {
        REQUIRE(wait_until([&] {
            const auto state = c->state();
            return state.value(QStringLiteral("state")).toString() == QStringLiteral("missing")
                   && !state.value(QStringLiteral("active")).toBool();
        }));
        const auto state = c->state();
        CHECK(state.value(QStringLiteral("missing")).toInt() == 1);
        CHECK(state.value(QStringLiteral("trouble")).toBool());
        CHECK_FALSE(state.value(QStringLiteral("active")).toBool());
        CHECK_THAT(state.value(QStringLiteral("text")).toString().toStdString(), ContainsSubstring("missing"));
        // And so do its rows.
        REQUIRE(wait_until([&] {
            return c->facade.media()
                       ->arrival(seventhslide::app::MediaKindQml::Audio, QString::fromStdString(path.substr(6)))
                       .value(QStringLiteral("state"))
                       .toString()
                   == QStringLiteral("missing");
        }));
    }
}

TEST_CASE("A library that stops sending says it is busy no more, though nothing else changes", "[syncapp]")
{
    Joined pair(QStringLiteral("viewer"));
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto uid = church.sync->open_sync()->uid();
    const auto active = [&] { return church.sync->open_sync()->busy() || church.sync->link().moving(uid); };
    const auto shown_active = [&] { return church.state().value(QStringLiteral("active")).toBool(); };

    // The church's look each second at what is moving, seen once with
    // nothing moving, then held back while the change file below is sent.
    const auto* look = church.sync->findChild<QTimer*>(QStringLiteral("activity"));
    REQUIRE(look != nullptr);
    ActivityLooks looks(*look, active);
    const auto idle = looks.idle;
    REQUIRE(wait_until([&] { return looks.idle > idle; }));
    looks.held = true;

    // The church's thread for reading store files through, held: the change
    // file the laptop asks for waits to go.
    HeldThread files(church.sync->link().shared().files);
    church.db().exec("UPDATE services SET name = 'Evensong'");
    REQUIRE(wait_until([&] { return church.sync->link().moving(uid) && !church.sync->open_sync()->busy(); }));
    // Something else changes meanwhile, and the church is shown busy.
    emit church.sync->node().changed();
    REQUIRE(shown_active());

    // Sent, it says so by itself, though nothing else changes.
    files.release();
    REQUIRE(wait_until([&] { return !active(); }));
    REQUIRE(wait_until([&] { return laptop.text("SELECT name FROM services") == "Evensong"; }));
    looks.held = false;
    CHECK(wait_until([&] { return !shown_active(); }, seventhslide::test::scaled(2500)));
}

TEST_CASE("A file the other computer is itself getting is not called missing", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    fill(church.db());
    church.facade.refresh_library();
    import_audio(church, "Prelude in G.mp3", std::string(5000, 'x'));
    church.done(church.sync->putOnline(k_password), QStringLiteral("putOnline"));
    join(church, laptop, QStringLiteral("editor"));
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() == QStringLiteral("uptodate"); }));

    // Told by hand here, not from what is really on its way.
    church.sync->link().set_tell_coming_every(3600 * 1000);
    const auto path = church.text("SELECT path FROM sync_media");
    for (auto* c : {&church, &laptop}) {
        const auto* entry = c->facade.open_library().registry()->active();
        REQUIRE(entry != nullptr);
        REQUIRE(std::filesystem::remove(entry->media_root() / path));
    }
    church.sync->syncNow();
    laptop.sync->syncNow();
    const auto name = QString::fromStdString(path.substr(6));
    const auto arrival = [&] {
        return laptop.facade.media()->arrival(seventhslide::app::MediaKindQml::Audio, name);
    };
    REQUIRE(wait_until([&] { return arrival().value(QStringLiteral("state")).toString() == QStringLiteral("missing"); }));

    // The window open throughout: what it shows follows by itself.
    seventhslide::test::OperatorUi ui(laptop.facade, QStringLiteral("songs"), laptop.sync.get());
    QObject* bar = ui.find_component("AppBar");
    REQUIRE(bar != nullptr);
    const auto label = [&] { return bar->property("syncLabel").toString(); };
    REQUIRE(wait_until([&] { return label() == QStringLiteral("1 file missing"); }));

    const auto* peer_list = &church.sync->link().peers();
    REQUIRE(peer_list->size() == 1);
    const auto library = *peer_list->front()->libraries().begin();
    peer_list->front()->tell_coming(library, {path});
    REQUIRE(wait_until([&] { return arrival().value(QStringLiteral("state")).toString() == QStringLiteral("elsewhere"); }));
    CHECK(arrival().value(QStringLiteral("text")).toString() == QStringLiteral("On its way to Church PC"));
    // The bar does not call that downloading, nor missing, nor trouble.
    REQUIRE(wait_until([&] { return laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("elsewhere"); }));
    CHECK(laptop.state().value(QStringLiteral("text")).toString()
          == QStringLiteral("Waiting for 1 file(s) still on the way to another computer"));
    CHECK(laptop.state().value(QStringLiteral("elsewhere")).toInt() == 1);
    CHECK_FALSE(laptop.state().value(QStringLiteral("trouble")).toBool());

    REQUIRE(wait_until([&] { return label() == QStringLiteral("Waiting for 1 file"); }));
    CHECK_FALSE(bar->property("syncUnderWay").toBool());

    // No longer on its way to it: the bar says so again by itself.
    peer_list->front()->tell_coming(library, {});
    REQUIRE(wait_until([&] { return arrival().value(QStringLiteral("state")).toString() == QStringLiteral("missing"); }));
    REQUIRE(wait_until([&] { return label() == QStringLiteral("1 file missing"); }));
    CHECK(laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("missing"));
}

TEST_CASE("A file that comes after what names it shows in the window without reopening", "[syncapp]")
{
    Joined pair(QStringLiteral("viewer"));
    auto& [church, laptop] = pair;
    settle(church, laptop);

    const auto source = church.dir.path / "Sunrise.png";
    QImage picture(64, 36, QImage::Format_RGB32);
    picture.fill(Qt::red);
    REQUIRE(picture.save(QString::fromStdString(source.string())));
    QSignalSpy imported(church.facade.media(), &seventhslide::app::MediaController::importFinished);
    church.facade.media()->import_files(seventhslide::db::MediaKind::Image,
                                       {QString::fromStdString(source.string())}, -1);
    REQUIRE(wait_until([&] { return imported.size() == 1; }));
    REQUIRE(wait_until([&] { return laptop.text("SELECT COUNT(*) FROM image_files") == "1"; }));
    settle(church, laptop);

    auto* browser = laptop.facade.media()->browser(seventhslide::db::MediaKind::Image);
    const auto thumb = [&] {
        for (int row = 0; row < browser->rowCount(); ++row) {
            const auto idx = browser->index(row);
            if (!browser->data(idx, seventhslide::app::MediaBrowserModel::FilenameRole).toString().isEmpty()) {
                return browser->data(idx, seventhslide::app::MediaBrowserModel::ThumbUrlRole).toString();
            }
        }
        return QString();
    };
    REQUIRE(wait_until([&] { return !thumb().isEmpty(); }));

    // The file goes from the laptop, outside SeventhSlide: its row and its
    // previews show it missing.
    const auto path = laptop.text("SELECT path FROM sync_media");
    const auto* entry = laptop.facade.open_library().registry()->active();
    REQUIRE(entry != nullptr);
    REQUIRE(std::filesystem::remove(entry->media_root() / path));
    laptop.facade.media()->refresh(seventhslide::db::MediaKind::Image);
    REQUIRE(wait_until([&] { return thumb().isEmpty(); }));
    auto* pictures = laptop.facade.previews().image_cache();
    REQUIRE(pictures != nullptr);
    REQUIRE(pictures->get("/static/" + path).isNull());

    // Fetched again from the church, it shows, with nothing else done.
    const auto revision = laptop.facade.media()->filesRevision();
    laptop.sync->syncNow();
    REQUIRE(wait_until([&] { return !thumb().isEmpty(); }, 30000));
    CHECK(laptop.facade.media()->filesRevision() != revision);
    CHECK_FALSE(pictures->get("/static/" + path).isNull());
}

TEST_CASE("A computer renamed goes by its new name on every computer's list", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("fedora"));
    put_online(church);
    join(church, laptop, QStringLiteral("editor"));
    const auto named = [](AppComputer& on, const QString& name) {
        for (const auto& c : on.sync->openLibrary().value(QStringLiteral("computers")).toList()) {
            if (c.toMap().value(QStringLiteral("name")).toString() == name) {
                return true;
            }
        }
        return false;
    };
    REQUIRE(wait_until([&] { return named(church, QStringLiteral("fedora")); }));

    // Renamed on the Sync page: here, and on the church's list.
    REQUIRE(laptop.sync->setComputerName(QStringLiteral("Fedora")).isEmpty());
    REQUIRE(wait_until([&] { return named(laptop, QStringLiteral("Fedora")); }));
    REQUIRE(wait_until([&] { return named(church, QStringLiteral("Fedora")); }));
    CHECK_FALSE(named(church, QStringLiteral("fedora")));

    // Renamed in its settings file while its sync was not running, so no new
    // name went on the list: the list follows once it is.
    auto settings = seventhslide::link::SyncSettings::load(laptop.dir.path);
    CHECK(settings.computer_name == "Fedora");
    settings.computer_name = "Pastor's Laptop";
    REQUIRE(settings.save(laptop.dir.path));
    laptop.start();
    REQUIRE(wait_until([&] { return named(church, QStringLiteral("Pastor's Laptop")); }, 30000));
    CHECK(named(laptop, QStringLiteral("Pastor's Laptop")));
}

TEST_CASE("Not syncing automatically, a computer syncs at Sync Now, then waits again", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    REQUIRE(laptop.sync->syncAutomatically());
    REQUIRE(laptop.sync->setSyncAutomatically(false).isEmpty());
    CHECK_FALSE(laptop.sync->syncAutomatically());
    CHECK(seventhslide::link::SyncSettings::load(laptop.dir.path).sync_automatically == false);

    // Paused as it is during a service: the church hears, nothing comes.
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 3000));
    CHECK(laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("paused"));
    CHECK(laptop.state().value(QStringLiteral("text")).toString() == QStringLiteral("Waiting for Sync Now"));
    REQUIRE(wait_until([&] {
        const auto& peers = church.sync->link().peers();
        return !peers.empty() && peers.front()->paused_there();
    }));
    const auto sent = changes_sent(church);
    church.db().exec("UPDATE services SET name = 'Divine Service'");
    // Sent at the church, and not come here.
    REQUIRE(wait_until([&] { return changes_sent(church) > sent; }));
    settle(church, laptop);
    CHECK(laptop.text("SELECT name FROM services") != "Divine Service");

    // Sync Now: it comes, and then the computer waits again.
    laptop.sync->syncNow();
    REQUIRE(wait_until([&] { return laptop.text("SELECT name FROM services") == "Divine Service"; }));
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }));
    CHECK(laptop.sync->node().waiting_for_sync_now());

    // Its own edit waits there too, and goes at the next Sync Now.
    laptop.db().exec("UPDATE services SET name = 'Evensong'");
    // Nothing says an edit was seen while paused: past the look for edits and
    // the moment one settles.
    run_events_for(seventhslide::test::scaled(800));
    settle(church, laptop);
    CHECK(church.text("SELECT name FROM services") == "Divine Service");
    laptop.sync->syncNow();
    REQUIRE(wait_until([&] { return church.text("SELECT name FROM services") == "Evensong"; }));

    // Kept across a restart, and on again at once when turned on.
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }));
    laptop.start();
    CHECK_FALSE(laptop.sync->syncAutomatically());
    CHECK(laptop.sync->paused_now());
    REQUIRE(laptop.sync->setSyncAutomatically(true).isEmpty());
    CHECK_FALSE(laptop.sync->paused_now());
}

namespace {

/// ``laptop`` waits for Sync Now with an edit of its own in its open library
/// that ``church`` has not got.
void edit_waiting_for_sync_now(AppComputer& church, AppComputer& laptop)
{
    REQUIRE(laptop.sync->setSyncAutomatically(false).isEmpty());
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 3000));
    laptop.db().exec("UPDATE services SET name = 'Evensong'");
    // Past the look for edits and the moment one settles.
    run_events_for(seventhslide::test::scaled(800));
    settle(church, laptop);
    REQUIRE(church.text("SELECT name FROM services") == "Sabbath");
    // Connected, and told what the church has: one not heard from yet is not
    // waited for.
    const auto uid = laptop.library_uid();
    REQUIRE(wait_until([&] {
        return std::ranges::any_of(laptop.sync->link().peers(), [&](const seventhslide::link::Peer* peer) {
            return peer->ready() && peer->told(uid);
        });
    }));
}

/// While it lives, ``computer`` reads nothing that comes over its
/// connections while ``held`` says so.
auto hold_reading(AppComputer& computer, bool& held)
{
    computer.sync->link().shared().hold_reading = [&held] { return held; };
    return qScopeGuard([&computer, &held] {
        held = false;
        if (computer.sync) {
            computer.sync->link().shared().hold_reading = nullptr;
        }
    });
}

}  // namespace

TEST_CASE("Sync Now waits for the other computer to fetch the edit, though it is slow to ask", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    edit_waiting_for_sync_now(church, laptop);

    // The church reads nothing for a while: it hears what the laptop has, and
    // asks for it, only well past the laptop's quiet time.
    bool held = true;
    const auto release = hold_reading(church, held);
    laptop.sync->syncNow();
    REQUIRE(wait_until([&] { return laptop.sync->link().others_lack_own(); }));
    run_events_for(1500);
    CHECK_FALSE(laptop.sync->paused_now());
    CHECK(laptop.sync->link().others_lack_own());
    held = false;
    REQUIRE(wait_until([&] { return church.text("SELECT name FROM services") == "Evensong"; }, 10000));
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }));
    CHECK_FALSE(laptop.sync->link().others_lack_own());
}

TEST_CASE("Sync Now waits to hear what is new at the other computer, though it comes late", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    REQUIRE(laptop.sync->setSyncAutomatically(false).isEmpty());
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 3000));

    // Nothing the church says reaches the laptop until well past its quiet time.
    bool held = true;
    const auto release = hold_reading(laptop, held);
    church.done(church.sync->admin()->setRole(q_machine(laptop), QStringLiteral("viewer"), false, k_password),
                QStringLiteral("role"));
    laptop.sync->syncNow();
    run_events_for(1500);
    CHECK_FALSE(laptop.sync->paused_now());
    CHECK_FALSE(laptop.facade.readOnly());
    held = false;
    REQUIRE(wait_until([&] { return laptop.facade.readOnly(); }));
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }));
}

TEST_CASE("Sync Now waits only so long for a computer that never fetches the edit", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    laptop.sync_now_answer_ms = 1500;
    laptop.start();
    edit_waiting_for_sync_now(church, laptop);

    bool held = true;
    const auto release = hold_reading(church, held);
    QElapsedTimer since;
    since.start();
    laptop.sync->syncNow();
    run_events_for(1000);
    CHECK_FALSE(laptop.sync->paused_now());
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 10000));
    CHECK(since.elapsed() >= 1500);
    CHECK(laptop.sync->link().others_lack_own());

    // What the church asks for once it reads again, the laptop paused, comes
    // at the next Sync Now.
    const auto uid = laptop.library_uid();
    const auto machine = q_machine(laptop).toStdString();
    const auto edit = laptop.sync->open_sync()->store().sequences(seventhslide::sync::Numbered::Changes, machine);
    REQUIRE_FALSE(edit.empty());
    held = false;
    REQUIRE(wait_until([&] {
        const auto& peers = church.sync->link().peers();
        return !peers.empty() && peers.front()->their_last(uid, seventhslide::sync::Numbered::Changes, machine) >= edit.back();
    }));
    settle(church, laptop);
    CHECK(church.text("SELECT name FROM services") == "Sabbath");
    laptop.sync->syncNow();
    REQUIRE(wait_until([&] { return church.text("SELECT name FROM services") == "Evensong"; }));
}

TEST_CASE("Sync Now waits no more for a computer that goes meanwhile", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    edit_waiting_for_sync_now(church, laptop);

    bool held = true;
    const auto release = hold_reading(church, held);
    laptop.sync->syncNow();
    run_events_for(1000);
    CHECK_FALSE(laptop.sync->paused_now());
    church.sync.reset();
    // Well before the twenty seconds it would wait for the church.
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 5000));
}

TEST_CASE("Sync Now waits no more for a computer that is itself waiting for Sync Now", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    REQUIRE(church.sync->setSyncAutomatically(false).isEmpty());
    REQUIRE(wait_until([&] { return church.sync->paused_now(); }, 3000));
    edit_waiting_for_sync_now(church, laptop);

    // The church fetches nothing while it waits: the laptop is done once
    // quiet, not at the end of the twenty seconds it would wait for it.
    laptop.sync->syncNow();
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 5000));
    CHECK_FALSE(laptop.sync->link().others_lack_own());
    CHECK(church.text("SELECT name FROM services") == "Sabbath");
}

TEST_CASE("Sync Now waits no more for an edit the others do not count", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    REQUIRE(laptop.sync->setSyncAutomatically(false).isEmpty());
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 3000));
    const auto machine = q_machine(laptop);
    church.done(church.sync->admin()->setRole(machine, QStringLiteral("viewer"), false, k_password),
                QStringLiteral("role"));
    laptop.sync->syncNow();
    const bool read_only = wait_until([&] { return laptop.facade.readOnly(); });
    {
        // How far the church's entry came, if it did not come through.
        const auto uid = laptop.library_uid();
        const auto by = q_machine(church).toStdString();
        const auto last = [&](AppComputer& computer) {
            const auto entries = entry_numbers(computer.sync->open_sync()->store(), by);
            return entries.empty() ? std::int64_t{0} : entries.back();
        };
        const auto& peers = laptop.sync->link().peers();
        INFO("waiting again: " << laptop.sync->paused_now() << ", entries of the church: made " << last(church)
                               << ", told of "
                               << (peers.empty()
                                       ? -1
                                       : static_cast<int>(peers.front()->has_all(
                                             uid, {entries_of(church.sync->open_sync()->store(), by).back().digest})))
                               << ", here " << last(laptop));
        REQUIRE(read_only);
    }
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 5000));

    // An edit it had not sent, made a viewer: on a connection of its own, as
    // the window's is read-only now. It goes nowhere.
    auto* open = laptop.sync->open_sync();
    {
        auto db = seventhslide::db::Database::open_file(seventhslide::library::database_file(open->root()));
        db.exec("UPDATE services SET name = 'Made while away'");
    }
    laptop.sync->syncNow();
    // Done once quiet, not at the end of the twenty seconds it would wait.
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 5000));
    CHECK_FALSE(laptop.sync->link().others_lack_own());
    CHECK(church.text("SELECT name FROM services") != "Made while away");
}

TEST_CASE("Sync Now looks for a while for a computer not connected, then waits again", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    laptop.sync_now_reach_ms = 1500;
    laptop.start();
    REQUIRE(laptop.sync->setSyncAutomatically(false).isEmpty());
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 3000));
    church.sync.reset();

    laptop.sync->syncNow();
    run_events_for(800);  // past when nothing moving would have ended it
    CHECK_FALSE(laptop.sync->paused_now());
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 5000));
}

TEST_CASE("Not syncing automatically, stopping still tells the others", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer stage(QStringLiteral("Stage display"));
    put_online(church);
    join(church, stage, QStringLiteral("viewer"));
    REQUIRE(stage.sync->setSyncAutomatically(false).isEmpty());
    REQUIRE(wait_until([&] { return stage.sync->paused_now(); }, 3000));

    REQUIRE(stage.sync->stopSyncing(stage.facade.libraries()->activeLibraryId()).isEmpty());
    const auto stopped = stage.await(QStringLiteral("stopSyncing"));
    REQUIRE(stopped.value(QStringLiteral("ok")).toBool());
    CHECK(stopped.value(QStringLiteral("heard")).toBool());
}

TEST_CASE("Addresses typed go on the list, and clearing them takes them off", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    const auto machine = laptop.sync->open_sync()->machine();
    const auto on_the_list = [&] {
        auto* open = church.sync->open_sync();
        return seventhslide::sync::read_members(open->store(), open->uid()).find(machine)->addresses;
    };
    // None typed: none said, not even those on its networks.
    CHECK(on_the_list().empty());
    laptop.sync->node().set_addresses({"slides.example.org:9001"});
    REQUIRE(wait_until([&] { return on_the_list() == std::vector<std::string>{"slides.example.org:9001"}; }));
    // The same ones in another order say nothing new.
    laptop.sync->node().set_addresses({"slides.example.org:9001", "192.0.2.7:9001"});
    const std::vector<std::string> both{"slides.example.org:9001", "192.0.2.7:9001"};
    REQUIRE(wait_until([&] { return on_the_list() == both; }));
    settle(church, laptop);
    const auto entries = [&] {
        auto* open = laptop.sync->open_sync();
        return entry_numbers(open->store(), machine).size();
    };
    const auto written = entries();
    laptop.sync->node().set_addresses({"192.0.2.7:9001", "slides.example.org:9001"});
    settle(church, laptop);
    CHECK(entries() == written);
    CHECK(on_the_list() == both);
    laptop.sync->node().set_addresses({});
    REQUIRE(wait_until([&] { return on_the_list().empty(); }));
}

TEST_CASE("Where this computer is reached is set on the Sync page, and kept", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    const auto machine = laptop.sync->open_sync()->machine();
    const auto on_the_list = [&] {
        auto* open = church.sync->open_sync();
        return seventhslide::sync::read_members(open->store(), open->uid()).find(machine)->addresses;
    };

    // Not an address: said, and nothing changes.
    CHECK_FALSE(laptop.sync->setReachAddresses(QStringLiteral("home.example.org, not:an:address")).isEmpty());
    CHECK(laptop.sync->reachAddresses().isEmpty());

    REQUIRE(laptop.sync->setReachAddresses(QStringLiteral("home.example.org:9001, [2001:db8::1]:9001")).isEmpty());
    CHECK(laptop.sync->reachAddresses()
          == QStringList{QStringLiteral("home.example.org:9001"), QStringLiteral("[2001:db8::1]:9001")});
    REQUIRE(wait_until([&] { return on_the_list().size() == 2; }));

    // Kept, and cleared with an empty field.
    laptop.start();
    CHECK(laptop.sync->reachAddresses().size() == 2);
    REQUIRE(laptop.sync->setReachAddresses(QStringLiteral("  ")).isEmpty());
    REQUIRE(wait_until([&] { return on_the_list().empty(); }));
}

TEST_CASE("A port chosen takes effect at the next start, and one taken is said", "[syncapp]")
{
    AppComputer computer(QStringLiteral("Booth PC"));
    CHECK(computer.sync->chosenPort() == 0);
    CHECK_FALSE(computer.sync->setChosenPort(QStringLiteral("not a port")).isEmpty());
    CHECK_FALSE(computer.sync->setChosenPort(QStringLiteral("70000")).isEmpty());
    CHECK(computer.sync->portProblem().isEmpty());

    // A port free now, and one being used.
    quint16 free_port = 0;
    {
        QTcpServer probe;
        REQUIRE(probe.listen(QHostAddress::LocalHost));
        free_port = probe.serverPort();
    }
    REQUIRE(computer.sync->setChosenPort(QString::number(free_port)).isEmpty());
    CHECK(computer.sync->chosenPort() == free_port);
    CHECK(computer.sync->portPending());
    computer.start();
    CHECK_FALSE(computer.sync->portPending());
    CHECK(computer.sync->node().port() == free_port);
    CHECK(computer.sync->portProblem().isEmpty());

    QTcpServer taken;
    REQUIRE(taken.listen(QHostAddress::LocalHost));
    REQUIRE(computer.sync->setChosenPort(QString::number(taken.serverPort())).isEmpty());
    computer.start();
    // It takes another, so the church network still finds it, and says so.
    CHECK(computer.sync->node().listening());
    CHECK(computer.sync->node().port() != taken.serverPort());
    CHECK_THAT(computer.sync->portProblem().toStdString(), ContainsSubstring("is taken"));
    // An address with no port means the port chosen, where the router forwards.
    REQUIRE(computer.sync->setReachAddresses(QStringLiteral("home.example.org")).isEmpty());
    CHECK(computer.sync->node().addresses()
          == std::vector<std::string>{"home.example.org:" + std::to_string(taken.serverPort())});

    // Unset: the usual way again.
    REQUIRE(computer.sync->setChosenPort(QString()).isEmpty());
    CHECK(computer.sync->chosenPort() == 0);
}

TEST_CASE("An upload speed cap holds at once, and is kept", "[syncapp]")
{
    AppComputer computer(QStringLiteral("Booth PC"));
    CHECK(computer.sync->uploadCap().isEmpty());
    CHECK(computer.sync->link().upload_cap() == 0);
    CHECK_FALSE(computer.sync->setUploadCap(QStringLiteral("fast")).isEmpty());
    CHECK_FALSE(computer.sync->setUploadCap(QStringLiteral("0.01")).isEmpty());
    REQUIRE(computer.sync->setUploadCap(QStringLiteral("2.5")).isEmpty());
    CHECK(computer.sync->uploadCap() == QStringLiteral("2.5"));
    CHECK(computer.sync->link().upload_cap() == 312'500);
    computer.start();
    CHECK(computer.sync->uploadCap() == QStringLiteral("2.5"));
    CHECK(computer.sync->link().upload_cap() == 312'500);
    REQUIRE(computer.sync->setUploadCap(QString()).isEmpty());
    CHECK(computer.sync->link().upload_cap() == 0);
}

TEST_CASE("Sharing this computer's address is on until turned off, and kept", "[syncapp]")
{
    AppComputer computer(QStringLiteral("Booth PC"));
    CHECK(computer.sync->shareAddress());
    CHECK(computer.sync->link().share_address());
    REQUIRE(computer.sync->setShareAddress(false).isEmpty());
    CHECK_FALSE(computer.sync->shareAddress());
    CHECK_FALSE(computer.sync->link().share_address());
    computer.start();
    CHECK_FALSE(computer.sync->link().share_address());
    REQUIRE(computer.sync->setShareAddress(true).isEmpty());
    CHECK(computer.sync->link().share_address());
}

TEST_CASE("Where to reach another computer can be typed here, needing no password", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    // Said once the laptop is in: an invite names only the addresses typed.
    REQUIRE(church.sync->setReachAddresses(QStringLiteral("church.example.org")).isEmpty());
    const auto machine = QString::fromStdString(church.sync->open_sync()->machine());
    const auto row = [&] {
        for (const auto& c : laptop.sync->openLibrary().value(QStringLiteral("computers")).toList()) {
            if (c.toMap().value(QStringLiteral("machine")).toString() == machine) {
                return c.toMap();
            }
        }
        return QVariantMap{};
    };
    const auto typed = [&] { return row().value(QStringLiteral("typedAddresses")).toStringList(); };
    // With the port it is set to, as no port was typed.
    REQUIRE(wait_until([&] {
        const auto own = row().value(QStringLiteral("addresses")).toStringList();
        return own.size() == 1 && own.front().startsWith(QStringLiteral("church.example.org:"));
    }));
    const auto own = row().value(QStringLiteral("addresses")).toStringList().front();
    REQUIRE(laptop.sync->setComputerAddresses(machine, {QStringLiteral("church.lan"), QStringLiteral("203.0.113.9:9000"),
                                                        QStringLiteral("church.lan:8766")})
                .isEmpty());
    REQUIRE(wait_until([&] {
        return typed() == QStringList{QStringLiteral("church.lan:8766"), QStringLiteral("203.0.113.9:9000")};
    }));
    // One it gave itself is reached anyway; what is no address, or no other computer, will not do.
    CHECK_THAT(laptop.sync->setComputerAddresses(machine, {own}).toStdString(), ContainsSubstring("gave itself"));
    CHECK_FALSE(laptop.sync->setComputerAddresses(machine, {QStringLiteral("not:an:address")}).isEmpty());
    CHECK_FALSE(laptop.sync->setComputerAddresses(QStringLiteral("nobody"), {QStringLiteral("x.example.org")}).isEmpty());
    CHECK_FALSE(laptop.sync->setComputerAddresses(q_machine(laptop), {QStringLiteral("x.example.org")}).isEmpty());
    CHECK(typed().size() == 2);
    // As the Edit card reads one typed.
    CHECK(laptop.sync->readAddress(QStringLiteral(" stage.lan "), {}, {}).value(QStringLiteral("address")).toString()
          == QStringLiteral("stage.lan:8766"));
    CHECK(laptop.sync->readAddress(QStringLiteral("church.example.org"), {QStringLiteral("church.example.org:8766")}, {})
              .contains(QStringLiteral("error")));
    CHECK(laptop.sync->readAddress(own, {own}, {}).contains(QStringLiteral("error")));
    // One added already, or one more than a computer is given.
    CHECK_THAT(laptop.sync->readAddress(QStringLiteral("stage.lan"), {}, {QStringLiteral("stage.lan:8766")})
                   .value(QStringLiteral("error"))
                   .toString()
                   .toStdString(),
               ContainsSubstring("added already"));
    QStringList full;
    for (std::size_t i = 0; i < seventhslide::sync::k_most_addresses; ++i) {
        full.push_back(QStringLiteral("host%1.lan:8766").arg(i));
    }
    CHECK_THAT(laptop.sync->readAddress(QStringLiteral("one.more.lan"), {}, full)
                   .value(QStringLiteral("error"))
                   .toString()
                   .toStdString(),
               ContainsSubstring("at most"));
    REQUIRE(laptop.sync->setComputerAddresses(machine, {}).isEmpty());
    REQUIRE(wait_until([&] { return typed().isEmpty(); }));
}

TEST_CASE("What an editor had not sent as it was made a viewer is gone, which it is told, and counts nowhere", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto machine = q_machine(laptop);
    const auto root = laptop.sync->open_sync()->root();
    const auto edit = [&] {
        auto db = seventhslide::db::Database::open_file(seventhslide::library::database_file(root));
        db.exec("UPDATE services SET name = 'Made while away'");
    };
    const auto demote = [&] {
        church.done(church.sync->admin()->setRole(machine, QStringLiteral("viewer"), false, k_password),
                    QStringLiteral("role"));
    };
    std::unique_ptr<QSignalSpy> told;
    SECTION("an edit made as something was live")
    {
        laptop.sync->open_sync()->set_paused(true);
        edit();
        demote();
        // The list comes all the same.
        REQUIRE(wait_until([&] {
            const auto list = laptop.sync->open_sync()->members();
            return list && list->find(machine.toStdString())->role == seventhslide::sync::Role::Viewer;
        }));
        told = std::make_unique<QSignalSpy>(laptop.sync.get(), &SyncController::noticed);
        laptop.sync->open_sync()->set_paused(false);
    }
    SECTION("in a change file of its own, made while no computer was reached")
    {
        const auto port = church.sync->node().port();
        church.sync.reset();
        edit();
        auto& store = laptop.sync->open_sync()->store();
        REQUIRE(wait_until([&] {
            return !store.sequences(seventhslide::sync::Numbered::Changes, machine.toStdString()).empty() && !busy(laptop);
        }));
        const auto id = laptop.facade.libraries()->activeLibraryId();
        laptop.sync.reset();
        church.start(port);
        demote();
        laptop.start();
        told = std::make_unique<QSignalSpy>(laptop.sync.get(), &SyncController::noticed);
        REQUIRE(laptop.facade.libraries()->activeLibraryId() == id);
    }
    REQUIRE(wait_until([&] { return told->count() == 1; }));
    CHECK_THAT(told->front().front().toString().toStdString(),
               ContainsSubstring("Changes made here that had not reached the other computers yet are gone."));
    auto* open = laptop.sync->open_sync();
    CHECK(laptop.text("SELECT name FROM services") != "Made while away");
    CHECK(laptop.state().value(QStringLiteral("state")).toString() != QStringLiteral("sending"));
    // The church has synced since, once the laptop has a change of its own.
    const auto church_syncs = [&](const std::string& key) {
        church.db().exec("UPDATE songs SET key = '" + key + "' WHERE title = 'Amazing Grace'");
        REQUIRE(wait_until([&] { return laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == key; }));
        settle(church, laptop);
    };
    church_syncs("A");
    CHECK(church.text("SELECT name FROM services") != "Made while away");
    CHECK(laptop.state().value(QStringLiteral("state")).toString() != QStringLiteral("sending"));
    CHECK(std::ranges::none_of(open->store().snapshots(), [&](const seventhslide::sync::SnapshotName& name) {
        return name.machine == q_machine(laptop).toStdString();
    }));

    // Nor once it is an editor again.
    church.done(church.sync->admin()->setRole(machine, QStringLiteral("editor"), false, k_password),
                QStringLiteral("role"));
    REQUIRE(wait_until([&] { return !laptop.facade.readOnly(); }));
    church_syncs("B");
    CHECK(church.text("SELECT name FROM services") != "Made while away");
    CHECK(told->count() == 1);
}

TEST_CASE("An invite waits among the computers until it is used or withdrawn", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto invites = [&] {
        QVariantList out;
        for (const auto& c : church.sync->openLibrary().value(QStringLiteral("computers")).toList()) {
            if (c.toMap().contains(QStringLiteral("invite"))) {
                out.push_back(c);
            }
        }
        return out;
    };
    REQUIRE(church.sync->admin()->invite(QStringLiteral("viewer"), 7, k_password).isEmpty());
    const auto made = church.await(QStringLiteral("invite"));
    REQUIRE(made.value(QStringLiteral("ok")).toBool());
    const auto id = QString::fromStdString(
        seventhslide::sync::read_invite(made.value(QStringLiteral("code")).toString().toStdString()).invite.id);
    REQUIRE(invites().size() == 1);
    const auto row = invites().front().toMap();
    CHECK(row.value(QStringLiteral("invite")).toString() == id);
    CHECK(row.value(QStringLiteral("key")).toString() == QStringLiteral("invite:") + id);
    CHECK(row.value(QStringLiteral("role")).toString() == QStringLiteral("viewer"));
    CHECK(row.value(QStringLiteral("name")).toString() == QStringLiteral("Unclaimed Invite"));

    // Where its computer is, the usual port unless told; here alone.
    const auto uid = church.sync->open_sync()->uid();
    REQUIRE(church.sync->setInviteAddresses(id, {QStringLiteral("far.example.org"), QStringLiteral("far.example.org:9000")})
                .isEmpty());
    CHECK(church.sync->node().reach().invite_addresses(uid, id.toStdString())
          == std::vector<std::string>{"far.example.org:8766", "far.example.org:9000"});
    CHECK(invites().front().toMap().value(QStringLiteral("typedAddresses")).toStringList()
          == QStringList{QStringLiteral("far.example.org:8766"), QStringLiteral("far.example.org:9000")});
    CHECK_FALSE(church.sync->setInviteAddresses(QStringLiteral("feedfacefeedface"), {QStringLiteral("x.example.org")}).isEmpty());

    // Withdrawn: gone, and nobody joins by it.
    church.done(church.sync->admin()->withdrawInvite(id, k_password), QStringLiteral("withdraw"));
    CHECK(invites().isEmpty());
    CHECK_FALSE(church.sync->setInviteAddresses(id, {QStringLiteral("far.example.org")}).isEmpty());

    // Used: gone too.
    join(church, laptop, QStringLiteral("editor"));
    REQUIRE(wait_until([&] { return invites().isEmpty(); }));
}

TEST_CASE("Syncing waits a moment after the last live item closes", "[syncapp]")
{
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(laptop);
    laptop.live_grace_ms = 600;
    laptop.start();
    // Opened first: the library opens off the window's thread, and until it
    // has, the state says "Starting…" whatever is live. The grace is timed
    // from here.
    REQUIRE(wait_until([&] { return laptop.state().value(QStringLiteral("state")).toString()
                                    != QStringLiteral("starting"); },
                       20000));
    REQUIRE(laptop.sync->pauseDuringServices());
    const auto song = std::stoll(laptop.text("SELECT id FROM songs WHERE title = 'Amazing Grace'"));
    const auto go_live = [&] {
        REQUIRE(laptop.facade.library_show().live()->playSong(song));
        REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 3000));
    };
    const auto clear_live = [&] { laptop.facade.library_show().stacks()->clearAllStacks(); };
    CHECK_FALSE(laptop.facade.media()->syncPaused());
    go_live();
    // What is on its way says it is paused too.
    CHECK(laptop.facade.media()->syncPaused());

    SECTION("not at once, and not if the next item comes first")
    {
        const auto says = [&] { return laptop.state().value(QStringLiteral("text")).toString(); };
        CHECK(says() == QStringLiteral("Syncing waits until nothing is live"));
        clear_live();
        run_events_for(200);
        CHECK(laptop.sync->paused_now());
        CHECK(says() == QStringLiteral("Syncing goes on in a moment"));
        go_live();
        CHECK(says() == QStringLiteral("Syncing waits until nothing is live"));
        run_events_for(800);  // past when the first would have ended
        CHECK(laptop.sync->paused_now());
        clear_live();
        REQUIRE(wait_until([&] { return !laptop.sync->paused_now(); }, 3000));
        CHECK_FALSE(laptop.facade.media()->syncPaused());
    }
    SECTION("Sync Now need not wait it out, though it waits for what is live")
    {
        laptop.sync->syncNow();
        CHECK(laptop.sync->paused_now());
        clear_live();
        run_events_for(100);
        CHECK(laptop.sync->paused_now());
        laptop.sync->syncNow();
        CHECK_FALSE(laptop.sync->paused_now());
    }
    SECTION("turning the pause off needs no wait")
    {
        clear_live();
        REQUIRE(laptop.sync->setPauseDuringServices(false).isEmpty());
        CHECK_FALSE(laptop.sync->paused_now());
    }
}

TEST_CASE("Syncing waits while something is live, when the operator wants that", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    REQUIRE(laptop.sync->pauseDuringServices());

    // Something live on the laptop: the church's change waits.
    const auto song = std::stoll(laptop.text("SELECT id FROM songs WHERE title = 'Amazing Grace'"));
    REQUIRE(laptop.facade.library_show().live()->playSong(song));
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 3000));
    // Nothing goes over the network either: the church hears the laptop paused.
    CHECK(laptop.sync->link().paused());
    REQUIRE(wait_until([&] {
        const auto& peers = church.sync->link().peers();
        return !peers.empty() && peers.front()->paused_there();
    }, 3000));
    const auto sent = changes_sent(church);
    church.db().exec("UPDATE songs SET key = 'Bb' WHERE title = 'Amazing Grace'");
    REQUIRE(wait_until([&] { return changes_sent(church) > sent; }));
    settle(church, laptop);
    CHECK(laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "G");
    CHECK(laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("paused"));

    // Cleared: it comes in.
    laptop.facade.library_show().stacks()->clearAllStacks();
    REQUIRE(wait_until([&] { return laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "Bb"; }));
    CHECK_FALSE(laptop.sync->paused_now());
    CHECK_FALSE(laptop.sync->link().paused());
}

TEST_CASE("A service changed elsewhere leaves what is live here, with no pause during services", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    REQUIRE(laptop.sync->setPauseDuringServices(false).isEmpty());
    auto& show = laptop.facade.library_show();
    REQUIRE(show.rundown()->openService(std::stoll(laptop.text("SELECT id FROM services"))));
    REQUIRE(show.live()->selectServiceItem(0, true));

    church.db().exec("INSERT INTO service_items (service_id, order_num, item_type) "
                     "SELECT id, 5, 'divider' FROM services");
    REQUIRE(wait_until([&] { return show.rundown()->items()->rowCount() == 2; }));
    CHECK(show.live()->current_title() == QStringLiteral("Amazing Grace"));
    CHECK(show.live()->service_item_index() == 0);
}

TEST_CASE("A row that starts a timer and plays another row names the same two on the other computer", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    // The rows added get other ids on the laptop.
    laptop.db().exec("UPDATE sqlite_sequence SET seq = seq + 10 WHERE name = 'service_items'");

    const auto service = std::stoll(church.text("SELECT id FROM services"));
    seventhslide::db::ServiceRepository services(church.db());
    const auto song = services.add_item(service, "song", {{"title", "It Is Well"}, {"lyrics", "[V1]\nline"}});
    const auto divider = services.add_item(service, "divider", {{"title", "Sermon"}});
    seventhslide::model::Timer timer{.service_id = service, .name = "Sermon"};
    (void)seventhslide::db::TimerRepository(church.db()).create(timer);
    church.facade.timers()->refresh();
    auto& here = *church.facade.library_show().rundown();
    REQUIRE(here.openService(service));
    REQUIRE(here.set_item_actions(divider,
                                  {seventhslide::model::TimerAction{.timer_uid = timer.uid},
                                   seventhslide::model::PlayAction{song}})
                .isEmpty());

    auto& there = *laptop.facade.library_show().rundown();
    REQUIRE(there.openService(std::stoll(laptop.text("SELECT id FROM services"))));
    REQUIRE(wait_until([&] { return there.items()->rowCount() == 3; }));
    const auto divider_there = std::stoll(laptop.text("SELECT id FROM service_items WHERE item_type = 'divider'"));
    QVariantMap shown;
    REQUIRE(wait_until([&] {
        shown = there.itemActions(divider_there);
        return shown.value(QStringLiteral("actions")).toList().size() == 2;
    }));
    const auto song_there = laptop.text("SELECT id FROM service_items WHERE json_extract(data, '$.title') = 'It Is Well'");
    CHECK(song_there != std::to_string(song));
    const auto actions = shown.value(QStringLiteral("actions")).toList();
    CHECK(actions[0].toMap().value(QStringLiteral("kind")).toString() == QStringLiteral("start_timer"));
    CHECK(actions[0].toMap().value(QStringLiteral("target")).toString().toStdString()
          == laptop.text("SELECT uid FROM timers WHERE name = 'Sermon'"));
    CHECK(actions[1].toMap().value(QStringLiteral("kind")).toString() == QStringLiteral("play"));
    CHECK(actions[1].toMap().value(QStringLiteral("target")).toString().toStdString() == song_there);
}

TEST_CASE("The bar's Collaboration button has a dot for a message not read, even after a restart", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    REQUIRE(wait_until([&] { return church.sync->log()->canPost() && laptop.sync->log()->canPost(); }));
    REQUIRE(wait_until([&] {
        return church.sync->log()->rowCount() > 0
               && laptop.sync->log()->rowCount() == church.sync->log()->rowCount();
    }));
    const auto say = [&](const QString& text) {
        REQUIRE(laptop.sync->log()->send(text).isEmpty());
    };
    const auto rows = [&](int n) { REQUIRE(wait_until([&] { return church.sync->log()->rowCount() == n; })); };
    int had = church.sync->log()->rowCount();
    {
        seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
        REQUIRE(ui.window() != nullptr);
        auto* button = ui.window()->findChild<QQuickItem*>(QStringLiteral("collaborationButton"));
        REQUIRE(button != nullptr);
        QObject* window = ui.find_component("CollaborationWindow");
        REQUIRE(window != nullptr);
        const auto dot = [&] { return button->property("dot").toBool(); };

        // Notes of changes are not messages.
        CHECK_FALSE(dot());

        say(QStringLiteral("Could you check the second verse?"));
        rows(++had);
        REQUIRE(wait_until(dot));

        // Writing back is not reading it.
        REQUIRE(church.sync->log()->send(QStringLiteral("One moment")).isEmpty());
        rows(++had);
        CHECK(dot());

        // Opened, it is read; and what comes while it is open.
        REQUIRE(QMetaObject::invokeMethod(button, "clicked"));
        CHECK_FALSE(dot());
        say(QStringLiteral("Thanks"));
        rows(++had);
        CHECK_FALSE(dot());

        // Closed, the next is not read.
        REQUIRE(QMetaObject::invokeMethod(window, "close"));
        say(QStringLiteral("One more thing"));
        rows(++had);
        REQUIRE(wait_until(dot));
        INFO(ui.warnings());
        CHECK(ui.warnings().empty());
    }

    // Not read yet: it still is not after a restart.
    const auto port = church.sync->node().port();
    church.start(port);
    REQUIRE(wait_until([&] { return church.sync->log()->rowCount() == had; }));
    REQUIRE(wait_until([&] { return church.sync->log()->unread(); }));
    church.sync->log()->setShowing(true);
    CHECK_FALSE(church.sync->log()->unread());
    church.sync->log()->setShowing(false);

    // Read: it stays read after one. The file is written off the window's
    // thread; the log's going waits for that.
    church.start(port);
    REQUIRE(wait_until([&] { return church.sync->log()->rowCount() == had; }));
    CHECK_FALSE(church.sync->log()->unread());
}

TEST_CASE("A message that comes late is unread, though a later one was read", "[syncapp]")
{
    using seventhslide::app::CollaborationLog;
    using seventhslide::sync::FolderStore;
    using seventhslide::sync::Numbered;
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    const std::string uid = "0123456789abcdef0123456789abcdef";

    // What the laptop wrote, and what of it has reached this computer.
    FolderStore written{dir.path / "written"};
    const seventhslide::sync::Identity laptop{"laptop", "laptop", seventhslide::crypto::SigningKey::generate()};
    seventhslide::sync::LogBook book(written, laptop, uid);
    book.post_message("The first");
    book.post_message("The second");
    auto here = std::make_shared<FolderStore>(dir.path / "here");
    const auto arrive = [&](std::int64_t n) {
        here->write(Numbered::Log, "laptop", n, written.read(Numbered::Log, "laptop", n));
    };
    const auto opened = [&](int rows) {
        auto log = std::make_unique<CollaborationLog>(
            [](std::string, std::string, std::function<void(std::string)>) {}, dir.path);
        log->follow(uid, here, "church");
        REQUIRE(wait_until([&] { return log->rowCount() == rows; }));
        return log;
    };

    // The second came first, and was read.
    arrive(2);
    auto log = opened(1);
    CHECK(log->unread());
    log->setShowing(true);
    CHECK_FALSE(log->unread());
    log->setShowing(false);

    arrive(1);
    log->refresh();
    REQUIRE(wait_until([&] { return log->rowCount() == 2; }));
    CHECK(log->unread());

    // And so after a restart; read, it stays read after the next.
    log.reset();
    log = opened(2);
    CHECK(log->unread());
    log->setShowing(true);
    log->setShowing(false);
    log.reset();
    log = opened(2);
    CHECK_FALSE(log->unread());
}

TEST_CASE("One computer's notes with nothing between them on a day are one row", "[syncapp]")
{
    using seventhslide::app::CollaborationLog;
    using seventhslide::sync::FolderStore;
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    const std::string uid = "0123456789abcdef0123456789abcdef";

    auto here = std::make_shared<FolderStore>(dir.path / "here");
    const auto book_of = [&](const std::string& machine) {
        return seventhslide::sync::LogBook(
            *here, {machine, machine, seventhslide::crypto::SigningKey::generate()}, uid);
    };
    auto laptop = book_of("laptop");
    auto church = book_of("church");
    // The first names one of the three songs it changed.
    laptop.post_changes({{"song", "a", "Amazing Grace", "changed", {"lyrics"}}}, {{"song", {{"changed", 3}}}});
    laptop.post_changes({{"song", "a", "Amazing Grace", "changed", {"verse_order"}},
                         {"song", "b", "It Is Well", "added", {}}},
                        {{"song", {{"changed", 1}, {"added", 1}}}});
    laptop.post_message("Done");
    laptop.post_changes({{"song", "b", "It Is Well", "changed", {"key"}}}, {{"song", {{"changed", 1}}}});

    CollaborationLog log([](std::string, std::string, std::function<void(std::string)>) {}, dir.path);
    log.follow(uid, here, "church");
    REQUIRE(wait_until([&] { return log.rowCount() == 3; }));
    const auto role = [&](int row, CollaborationLog::Roles r) { return log.data(log.index(row), r); };
    const auto details = [&](int row) {
        QStringList out;
        for (const auto& item : role(row, CollaborationLog::ItemsRole).toList()) {
            const auto map = item.toMap();
            out << map.value(QStringLiteral("title")).toString() + ": " + map.value(QStringLiteral("detail")).toString();
        }
        return out;
    };

    // The two before the message, as one: each song once, as it ended up.
    CHECK(role(0, CollaborationLog::SummaryRole).toString() == QStringLiteral("Another computer changed 4 songs"));
    CHECK(details(0) == QStringList{QStringLiteral("Amazing Grace: Lyrics, verse order"),
                                    QStringLiteral("It Is Well: Added")});
    CHECK(role(1, CollaborationLog::KindRole).toString() == QStringLiteral("message"));
    CHECK(details(2) == QStringList{QStringLiteral("It Is Well: Key")});

    // Opened, it stays open as more of its notes come; another computer's
    // is a row of its own.
    log.setExpanded(role(2, CollaborationLog::EntryIdRole).toString(), true);
    laptop.post_changes({{"song", "b", "It Is Well", "removed", {}}}, {{"song", {{"removed", 1}}}});
    log.refresh();
    REQUIRE(wait_until([&] { return details(2).size() == 1 && details(2).front().endsWith(QStringLiteral("Removed")); }));
    CHECK(log.rowCount() == 3);
    CHECK(role(2, CollaborationLog::ExpandedRole).toBool());
    CHECK(role(2, CollaborationLog::SummaryRole).toString() == QStringLiteral("Another computer removed 1 song"));
    church.post_changes({{"song", "a", "Amazing Grace", "changed", {"key"}}}, {{"song", {{"changed", 1}}}});
    log.refresh();
    REQUIRE(wait_until([&] { return log.rowCount() == 4; }));

    // Closed by its first note's id, all of it closes.
    log.setExpanded(role(2, CollaborationLog::EntryIdRole).toString(), false);
    CHECK_FALSE(role(2, CollaborationLog::ExpandedRole).toBool());
}

TEST_CASE("A signage program's changes read in the operator's words", "[syncapp][signage]")
{
    using seventhslide::app::CollaborationLog;
    using seventhslide::sync::FolderStore;
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    const std::string uid = "0123456789abcdef0123456789abcdef";
    auto here = std::make_shared<FolderStore>(dir.path / "here");
    seventhslide::sync::LogBook laptop(
        *here, {"laptop", "laptop", seventhslide::crypto::SigningKey::generate()}, uid);
    laptop.post_changes({{"program", "p", "Lobby", "changed", {"schedule", "time_zone", "mix"}}},
                        {{"program", {{"changed", 1}}}});

    CollaborationLog log([](std::string, std::string, std::function<void(std::string)>) {}, dir.path);
    log.follow(uid, here, "church");
    REQUIRE(wait_until([&] { return log.rowCount() == 1; }));
    const auto role = [&](CollaborationLog::Roles r) { return log.data(log.index(0), r); };
    CHECK(role(CollaborationLog::SummaryRole).toString()
          == QStringLiteral("Another computer updated 1 signage program"));
    const auto items = role(CollaborationLog::ItemsRole).toList();
    REQUIRE(items.size() == 1);
    CHECK(items.front().toMap().value(QStringLiteral("detail")).toString()
          == QStringLiteral("Schedule, time zone, mixer"));
}

TEST_CASE("The Collaboration window keeps to the newest until the operator scrolls back", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    put_online(church);
    auto* log = church.sync->log();
    REQUIRE(wait_until([&] { return log->canPost() && log->rowCount() > 0; }));
    seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
    REQUIRE(ui.window() != nullptr);
    auto* button = ui.window()->findChild<QQuickItem*>(QStringLiteral("collaborationButton"));
    REQUIRE(button != nullptr);
    QObject* window = ui.find_component("CollaborationWindow");
    REQUIRE(window != nullptr);
    auto* list = ui.window()->findChild<QQuickItem*>(QStringLiteral("collaborationEntries"));
    REQUIRE(list != nullptr);

    const auto say = [&] {
        const int had = log->rowCount();
        REQUIRE(log->send(QStringLiteral("Could you check the second verse?")).isEmpty());
        REQUIRE(wait_until([&] { return log->rowCount() == had + 1; }));
    };
    for (int i = 0; i < 60; ++i) {
        say();
    }
    const auto at_end = [&] { return list->property("atNewest").toBool(); };
    const auto following = [&] { return list->property("stickToEnd").toBool(); };
    const auto reopen = [&] {
        REQUIRE(QMetaObject::invokeMethod(button, "clicked"));
        REQUIRE(wait_until([&] { return list->property("count").toInt() == log->rowCount() && list->height() > 0; }));
    };
    const auto bar = [&](qreal y) { return list->mapToScene(QPointF(list->width() - 5, y)).toPoint(); };
    const auto scroll_up = [&] {
        seventhslide::test::drag(ui.window(), bar(list->height() - 8), bar(8));
    };

    reopen();
    REQUIRE(list->property("contentHeight").toReal() > list->height());
    REQUIRE(wait_until(at_end));
    CHECK(following());

    // Dragged back by its bar, it stays there as more comes.
    scroll_up();
    CHECK_FALSE(at_end());
    CHECK_FALSE(following());
    say();
    QTest::qWait(50);
    CHECK_FALSE(at_end());

    // Dragged to the foot, it follows again.
    seventhslide::test::drag(ui.window(), bar(8), bar(list->height() - 1));
    CHECK(following());
    say();
    CHECK(wait_until(at_end));

    // Opened again, it is at the newest, wherever it was left.
    scroll_up();
    REQUIRE_FALSE(following());
    REQUIRE(QMetaObject::invokeMethod(window, "close"));
    say();
    reopen();
    CHECK(wait_until(at_end));
    CHECK(following());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("What is written in the Collaboration window is not lost, or sent to the wrong library", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    put_online(church);
    auto* log = church.sync->log();
    REQUIRE(wait_until([&] { return log->canPost(); }));
    seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
    REQUIRE(ui.window() != nullptr);
    QObject* window = ui.find_component("CollaborationWindow");
    REQUIRE(window != nullptr);
    REQUIRE(QMetaObject::invokeMethod(window, "show"));
    QObject* panel = ui.find_component("CollaborationPanel");
    REQUIRE(panel != nullptr);
    QSignalSpy failed(panel, SIGNAL(failed(QString)));
    const auto draft = [&] { return panel->property("draft").toString(); };

    // Enter with nothing written does nothing, as the button would.
    panel->setProperty("draft", QStringLiteral("   "));
    REQUIRE(QMetaObject::invokeMethod(panel, "send"));
    CHECK(failed.isEmpty());

    // One that turns out not to have gone comes back to try again.
    const auto text = QStringLiteral("Could you check the key?");
    panel->setProperty("draft", text);
    REQUIRE(QMetaObject::invokeMethod(panel, "send"));
    CHECK(draft().isEmpty());
    emit log->failed(QStringLiteral("The message could not be saved on this computer."));
    CHECK(failed.size() == 1);
    CHECK(draft() == text);

    // Another library opens: it was for this one's computers.
    log->follow("another", std::make_shared<seventhslide::sync::FolderStore>(church.dir.path / "another"), "me");
    CHECK(draft().isEmpty());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("The Collaboration window's log: messages both ways, notes of edits, while live too",
          "[syncapp]")
{
    using seventhslide::app::CollaborationLog;
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    CHECK_FALSE(church.sync->log()->available());
    put_online(church);
    join(church, laptop, QStringLiteral("editor"));
    auto* at_church = church.sync->log();
    auto* at_laptop = laptop.sync->log();
    REQUIRE(wait_until([&] { return at_church->canPost() && at_laptop->canPost(); }));
    const auto role = [](CollaborationLog* log, int row, CollaborationLog::Roles r) {
        return log->data(log->index(row), r);
    };
    // Putting the library online was noted ("Church PC added 5 items"): once
    // both have that, count from there.
    REQUIRE(wait_until([&] { return at_church->rowCount() > 0 && at_laptop->rowCount() == at_church->rowCount(); }));
    CHECK(role(at_church, 0, CollaborationLog::KindRole).toString() == QStringLiteral("changes"));
    const int church_had = at_church->rowCount();
    const int laptop_had = at_laptop->rowCount();

    // Something live on the laptop: syncing waits there, the log does not.
    const auto song = std::stoll(laptop.text("SELECT id FROM songs WHERE title = 'Amazing Grace'"));
    REQUIRE(laptop.facade.library_show().live()->playSong(song));
    REQUIRE(wait_until([&] { return laptop.sync->paused_now(); }, 3000));

    CHECK_FALSE(church.sync->log()->send(QStringLiteral("   ")).isEmpty());
    REQUIRE(at_church->send(QStringLiteral("Could you fix the typos in Amazing Grace?")).isEmpty());
    REQUIRE(wait_until([&] { return at_laptop->rowCount() == laptop_had + 1; }));
    CHECK(role(at_laptop, laptop_had, CollaborationLog::TextRole).toString()
          == QStringLiteral("Could you fix the typos in Amazing Grace?"));
    CHECK(role(at_laptop, laptop_had, CollaborationLog::NameRole).toString() == QStringLiteral("Church PC"));
    CHECK_FALSE(role(at_laptop, laptop_had, CollaborationLog::MineRole).toBool());

    REQUIRE(at_laptop->send(QStringLiteral("Sure, I'll go do that!")).isEmpty());
    REQUIRE(wait_until([&] { return at_church->rowCount() == church_had + 2; }));
    CHECK(role(at_church, church_had + 1, CollaborationLog::NameRole).toString() == QStringLiteral("Laptop"));
    CHECK(role(at_church, church_had + 1, CollaborationLog::KindRole).toString() == QStringLiteral("message"));
    CHECK(role(at_church, church_had, CollaborationLog::MineRole).toBool());

    // An edit at the church is noted, and the note reaches the laptop while
    // the edit itself waits there.
    church.db().exec("UPDATE songs SET lyrics = '[V1]\nfixed line' WHERE title = 'Amazing Grace'");
    REQUIRE(wait_until([&] { return at_laptop->rowCount() == laptop_had + 3; }));
    CHECK(role(at_laptop, laptop_had + 2, CollaborationLog::KindRole).toString() == QStringLiteral("changes"));
    CHECK(role(at_laptop, laptop_had + 2, CollaborationLog::SummaryRole).toString()
          == QStringLiteral("Church PC updated 1 song"));
    const auto items = role(at_laptop, laptop_had + 2, CollaborationLog::ItemsRole).toList();
    REQUIRE(items.size() == 1);
    CHECK(items.front().toMap().value(QStringLiteral("title")).toString() == QStringLiteral("Amazing Grace"));
    CHECK(items.front().toMap().value(QStringLiteral("detail")).toString() == QStringLiteral("Lyrics"));
    CHECK(laptop.text("SELECT lyrics FROM songs WHERE title = 'Amazing Grace'") == "[V1]\nline");
    CHECK(laptop.sync->paused_now());

    // A note opens, by the operator.
    const auto id = role(at_laptop, laptop_had + 2, CollaborationLog::EntryIdRole).toString();
    at_laptop->setExpanded(id, true);
    CHECK(role(at_laptop, laptop_had + 2, CollaborationLog::ExpandedRole).toBool());

    // A picture chosen on the laptop's Sync page shows at the church, once
    // nothing is live there: it goes on the member list, which waits.
    laptop.facade.library_show().stacks()->clearAllStacks();
    REQUIRE(laptop.sync->setComputerPicture(QStringLiteral("headphones"), QStringLiteral("#e0a43a")).isEmpty());
    CHECK_FALSE(laptop.sync->setComputerPicture(QStringLiteral("headphones"), QStringLiteral("orange")).isEmpty());
    CHECK(laptop.sync->computerPicture().value(QStringLiteral("glyph")).toString() == QStringLiteral("headphones"));
    REQUIRE(wait_until([&] {
        return role(at_church, church_had + 1, CollaborationLog::PictureRole).toMap().value(QStringLiteral("glyph"))
               == QStringLiteral("headphones");
    }, 30000));
    CHECK(role(at_church, church_had + 1, CollaborationLog::PictureRole).toMap().value(QStringLiteral("colour"))
          == QStringLiteral("#e0a43a"));
}

TEST_CASE("A viewer's library opens read-only, and a computer that stops syncing leaves the list",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer stage(QStringLiteral("Stage display"));
    put_online(church);
    join(church, stage, QStringLiteral("viewer"));
    CHECK(stage.facade.readOnly());
    CHECK(stage.state().value(QStringLiteral("viewOnly")).toBool());
    CHECK_THROWS(stage.db().exec("UPDATE songs SET key = 'C'"));
    // It writes nothing of its own, whatever the merge rules would have it do.
    CHECK(stage.state().value(QStringLiteral("viewOnly")).toBool());
    // An edit made in the window says why it went nowhere.
    QSignalSpy refused(stage.facade.library(), &seventhslide::app::LibraryController::errorOccurred);
    CHECK(stage.facade.library()->createService(QStringLiteral("Vespers")) < 0);
    REQUIRE(refused.size() == 1);
    CHECK_THAT(refused.front().front().toString().toStdString(), ContainsSubstring("view only"));
    // The church's changes still arrive.
    church.db().exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(wait_until([&] { return stage.text("SELECT name FROM services") == "Divine Service"; }));
    seventhslide::sync::FolderStore stage_store(seventhslide::library::sync_root(
        stage.facade.open_library().registry()->active()->root));
    const auto stage_machine = stage.sync->open_sync()->machine();
    CHECK(stage_store.sequences(seventhslide::sync::Numbered::Changes, stage_machine).empty());
    CHECK(std::ranges::none_of(stage_store.snapshots(), [&](const seventhslide::sync::SnapshotName& name) {
        return name.machine == stage_machine;
    }));

    // The stage stops syncing: a plain library again, off the church's list.
    const auto id = stage.facade.libraries()->activeLibraryId();
    REQUIRE(stage.sync->stopSyncing(id).isEmpty());
    const auto stopped = stage.await(QStringLiteral("stopSyncing"));
    REQUIRE(stopped.value(QStringLiteral("ok")).toBool());
    CHECK(stopped.value(QStringLiteral("heard")).toBool());  // the church took the leave
    CHECK_FALSE(stage.facade.readOnly());
    CHECK_FALSE(stage.sync->openLibrary().value(QStringLiteral("synced")).toBool());
    // A library of its own now, under a uid of its own.
    CHECK(stage.library_uid() != church.library_uid());
    stage.db().exec("UPDATE songs SET key = 'C' WHERE title = 'Amazing Grace'");  // its own now
    // Kept on the church's list for what it sent, and shown no more: neither
    // among the computers nor in the status.
    REQUIRE(wait_until([&] {
        auto* open = church.sync->open_sync();
        const auto list = seventhslide::sync::read_members(open->store(), open->uid());
        const auto* left = list.find(stage_machine);
        return left != nullptr && left->removed;
    }));
    REQUIRE(wait_until([&] {
        const auto computers = church.sync->openLibrary().value(QStringLiteral("computers")).toList();
        return computers.size() == 1 && computers.front().toMap().value(QStringLiteral("thisComputer")).toBool();
    }));
    const auto status = church.sync->node().status();
    for (const auto& lib : status["libraries"]) {
        for (const auto& c : lib["computers"]) {
            CHECK(c["machine"] != stage_machine);
        }
    }

    // Put online again, it is a new synced library, not a second founding
    // of the church's.
    stage.done(stage.sync->putOnline(k_password), QStringLiteral("putOnline"));
    CHECK(stage.sync->openLibrary().value(QStringLiteral("synced")).toBool());
    CHECK(stage.library_uid() != church.library_uid());
}

TEST_CASE("A viewer's library opens with nothing written to it, though its outputs want putting right",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer stage(QStringLiteral("Stage display"));
    // The church's output named ``name``, with no song themes: what opening a
    // library puts right.
    const auto without_themes = [&](const std::string& name) {
        seventhslide::db::ConfigRepository config(church.db());
        auto outputs = config.load_outputs();
        REQUIRE(outputs.size() == 1);
        outputs.front().name = name;
        outputs.front().song_themes.clear();
        config.save_outputs(outputs);
    };
    const auto stored = [&] { return seventhslide::db::ConfigRepository(stage.db()).load_outputs(); };
    put_online(church);
    without_themes("Main");
    REQUIRE(wait_until([&] { return seventhslide::db::marked_records(church.db()).empty(); }));
    join(church, stage, QStringLiteral("viewer"));
    CHECK(stage.facade.readOnly());
    CHECK(stage.facade.open_library().last_error().isEmpty());
    // Put right for the window, and kept as the church wrote it.
    REQUIRE(stage.facade.library_show().session().outputs().size() == 1);
    CHECK_FALSE(stage.facade.library_show().session().outputs().front().song_themes.empty());
    REQUIRE(stored().size() == 1);
    CHECK(stored().front().song_themes.empty());

    // The outputs changed by the church are read again, and put right again
    // without a write.
    without_themes("Main screen");
    REQUIRE(wait_until([&] { return stage.facade.library_show().session().outputs().front().name == "Main screen"; }));
    CHECK_FALSE(stage.facade.library_show().session().outputs().front().song_themes.empty());
    CHECK(stored().front().song_themes.empty());
    CHECK(stage.facade.open_library().last_error().isEmpty());
}

TEST_CASE("A viewer started again with the library it views open writes nothing to it", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer stage(QStringLiteral("Stage display"));
    // The church's output with no song themes: what opening a library puts
    // right.
    {
        seventhslide::db::ConfigRepository config(church.db());
        auto outputs = config.load_outputs();
        REQUIRE(outputs.size() == 1);
        outputs.front().song_themes.clear();
        config.save_outputs(outputs);
    }
    put_online(church);
    join(church, stage, QStringLiteral("viewer"));
    REQUIRE(stage.facade.readOnly());
    settle(church, stage);
    const auto file =
        seventhslide::library::database_file(stage.facade.libraries()->active_library_path().toStdString());
    const auto stored = [&] {
        auto db = seventhslide::db::Database::open_file(file);
        return seventhslide::db::ConfigRepository(db).load_outputs();
    };
    const auto unsent = [&] {
        auto db = seventhslide::db::Database::open_file(file);
        return seventhslide::db::marked_records(db).size();
    };
    REQUIRE(stored().front().song_themes.empty());
    REQUIRE(unsent() == 0);

    // The stage display quits as SeventhSlide does, and starts again.
    stage.sync.reset();
    stage.facade.close_library();
    SessionFacade again;
    QSignalSpy errors(&again, &SessionFacade::errorOccurred);
    again.load_libraries(stage.dir.path);
    SyncController sync(again, stage.options());
    REQUIRE(again.open_active_library());
    CHECK(again.readOnly());
    CHECK(again.open_library().last_error().isEmpty());
    CHECK_FALSE(again.library_show().session().outputs().front().song_themes.empty());
    run_events_for(1500);
    CHECK(stored().front().song_themes.empty());
    CHECK(unsent() == 0);
    CHECK(errors.isEmpty());
    CHECK(again.open_library().last_error().isEmpty());
}

TEST_CASE("A synced library deleted here does not come back, and can be joined again", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto first = laptop.facade.libraries()->activeLibraryId();
    join(church, laptop, QStringLiteral("editor"));
    settle(church, laptop);
    // An edit, so the church holds a change file of the laptop's and a note
    // of it, besides its entries on the list.
    laptop.db().exec("UPDATE songs SET key = 'D' WHERE title = 'It Is Well'");
    REQUIRE(wait_until([&] { return church.text("SELECT key FROM songs WHERE title = 'It Is Well'") == "D"; }));
    settle(church, laptop);
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const auto name = laptop.facade.libraries()->activeLibraryName();
    const auto root = laptop.dir.path / "libraries" / id.toStdString();
    REQUIRE(std::filesystem::exists(root / "seventhslide.db"));
    const auto left = laptop.sync->open_sync()->machine();

    // The computer keeps writing what it had begun, and the folder waits for it.
    REQUIRE(laptop.facade.libraries()->switchLibrary(first).isEmpty());
    REQUIRE(laptop.sync->libraryStates().contains(id));
    std::atomic<bool> writing = false;
    laptop.sync->link().shared().pieces.start([&, media = seventhslide::library::media_root(root)] {
        writing = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        std::filesystem::create_directories(media / "late");
    });
    REQUIRE(wait_until([&] { return writing.load(); }));
    REQUIRE(laptop.facade.libraries()->deleteLibrary(id, name).isEmpty());
    CHECK_FALSE(laptop.sync->libraryStates().contains(id));
    CHECK_FALSE(std::filesystem::exists(root));
    // Its id there is forgotten: a copy of the folder found later is not
    // synced under it.
    CHECK_FALSE(
        laptop.facade.open_library().machine_store()->machine_id_in(church.sync->open_sync()->uid()).has_value());

    // The church goes on syncing, and nothing brings it back.
    const auto sent = changes_sent(church);
    church.db().exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(wait_until([&] { return changes_sent(church) > sent; }));
    settle(church, laptop);
    CHECK_FALSE(std::filesystem::exists(root));
    CHECK(church.text("SELECT name FROM services") == "Divine Service");

    // Invited again, it comes whole, under a machine id new to the library.
    join(church, laptop, QStringLiteral("editor"));
    settle(church, laptop);
    seventhslide::test::check_same_records(laptop.db(), church.db());
    CHECK(laptop.text("SELECT name FROM services") == "Divine Service");
    const auto machine = laptop.sync->open_sync()->machine();
    CHECK(machine != left);
    CHECK(machine != laptop.sync->node().identity().machine);
    const auto uid = church.sync->open_sync()->uid();
    CHECK(laptop.facade.open_library().machine_store()->machine_id_in(uid) == machine);

    // At the church the id it left is off the list, kept for what it sent and
    // shown no more, and the invite is used.
    auto& at_church = church.sync->open_sync()->store();
    const auto& key = laptop.sync->node().identity().key.public_key();
    REQUIRE(wait_until([&] {
        const auto list = seventhslide::sync::read_members(at_church, uid);
        return list.on_list(key) == std::vector{list.find(machine)};
    }));
    auto list = seventhslide::sync::read_members(at_church, uid);
    CHECK(list.find(left)->removed);
    CHECK(list.waiting.empty());
    CHECK(seventhslide::sync::waiting_invites(list).empty());
    CHECK(wait_until([&] {
        const auto computers = church.sync->openLibrary().value(QStringLiteral("computers")).toList();
        return computers.size() == 2 && std::ranges::none_of(computers, [&](const QVariant& c) {
                   return c.toMap().value(QStringLiteral("machine")).toString().toStdString() == left;
               });
    }));

    // What it writes now reaches the church: a change file, its note, an entry.
    laptop.db().exec("UPDATE songs SET key = 'E' WHERE title = 'It Is Well'");
    REQUIRE(wait_until([&] { return church.text("SELECT key FROM songs WHERE title = 'It Is Well'") == "E"; }));
    REQUIRE(laptop.sync->setComputerName(QStringLiteral("Laptop again")).isEmpty());
    // The list is kept while its entry is read: find points into it.
    REQUIRE(wait_until([&] {
        const auto there = seventhslide::sync::read_members(at_church, uid);
        const auto* m = there.find(machine);
        return m != nullptr && m->name == "Laptop again";
    }));
    settle(church, laptop);
    auto& here = laptop.sync->open_sync()->store();
    using seventhslide::sync::Numbered;
    const auto entries = entries_of(here, machine);
    CHECK_FALSE(entries.empty());
    CHECK(entries_of(at_church, machine) == entries);
    for (const auto kind : {Numbered::Log, Numbered::Changes}) {
        INFO("kind " << static_cast<int>(kind));
        const auto mine = here.sequences(kind, machine);
        CHECK_FALSE(mine.empty());
        const auto there = at_church.sequences(kind, machine);
        if (kind != Numbered::Changes) {  // old change files may be let go of
            CHECK(there == mine);
        }
        for (const auto n : mine) {
            if (std::ranges::find(there, n) != there.end()) {
                CHECK(at_church.read(kind, machine, n) == here.read(kind, machine, n));
            }
        }
    }
    list = seventhslide::sync::read_members(at_church, uid);
    CHECK(list.refused.empty());
    CHECK(list.waiting.empty());
    // The notes it wrote under the id it left are kept, and come back to it.
    const auto notes = at_church.sequences(Numbered::Log, left);
    CHECK_FALSE(notes.empty());
    CHECK(here.sequences(Numbered::Log, left) == notes);
}

TEST_CASE("A computer that stopped syncing a library joins it again under a new machine id", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto left = laptop.sync->open_sync()->machine();
    REQUIRE(laptop.sync->stopSyncing(laptop.facade.libraries()->activeLibraryId()).isEmpty());
    REQUIRE(laptop.await(QStringLiteral("stopSyncing")).value(QStringLiteral("heard")).toBool());
    CHECK_FALSE(
        laptop.facade.open_library().machine_store()->machine_id_in(church.sync->open_sync()->uid()).has_value());

    join(church, laptop, QStringLiteral("viewer"));
    settle(church, laptop);
    const auto machine = laptop.sync->open_sync()->machine();
    CHECK(machine != left);
    CHECK(laptop.facade.readOnly());
    auto* at_church = church.sync->open_sync();
    REQUIRE(wait_until([&] {
        const auto list = seventhslide::sync::read_members(at_church->store(), at_church->uid());
        return list.find(machine) != nullptr && list.find(machine)->role == seventhslide::sync::Role::Viewer;
    }));
    const auto list = seventhslide::sync::read_members(at_church->store(), at_church->uid());
    CHECK(list.find(left)->removed);
    CHECK(list.refused.empty());
    // The church's edits reach it.
    church.db().exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(wait_until([&] { return laptop.text("SELECT name FROM services") == "Divine Service"; }));
}

TEST_CASE("A computer an admin removed comes back: it stops syncing the library, then joins by a new invite",
          "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const auto removed = laptop.sync->open_sync()->machine();
    church.done(church.sync->admin()->removeComputer(q_machine(laptop), k_password), QStringLiteral("remove"));
    REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("removed"); }, 30000));
    CHECK_THAT(laptop.state().value(QStringLiteral("text")).toString().toStdString(),
               ContainsSubstring("stop syncing it here, then join with a new invite"));

    laptop.done(laptop.sync->stopSyncing(id), QStringLiteral("stopSyncing"));
    join(church, laptop, QStringLiteral("editor"));
    settle(church, laptop);
    const auto machine = laptop.sync->open_sync()->machine();
    CHECK(machine != removed);
    auto* at_church = church.sync->open_sync();
    REQUIRE(wait_until([&] {
        const auto list = seventhslide::sync::read_members(at_church->store(), at_church->uid());
        return list.on_list(laptop.sync->node().identity().key.public_key()) == std::vector{list.find(machine)};
    }));
    church.db().exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(wait_until([&] { return laptop.text("SELECT name FROM services") == "Divine Service"; }));
    laptop.db().exec("UPDATE songs SET key = 'E' WHERE title = 'It Is Well'");
    REQUIRE(wait_until([&] { return church.text("SELECT key FROM songs WHERE title = 'It Is Well'") == "E"; }));
}

TEST_CASE("A synced library this computer has no place in here says so, stops, and is joined again", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto id = laptop.facade.libraries()->activeLibraryId();
    // Its machine.json lost, all but the computer's own id.
    laptop.sync.reset();
    auto* machines = laptop.facade.open_library().machine_store();
    std::ofstream(machines->file()) << nlohmann::json{{"version", 1}, {"machine_id", machines->machine_id()}}.dump();
    machines->load();
    laptop.start();
    CHECK(laptop.sync->open_sync() == nullptr);
    CHECK(laptop.state_of(id) == QStringLiteral("problem"));
    // The Sync page has it synced, with its problem: its switch stops it.
    const auto open = laptop.sync->openLibrary();
    CHECK(open.value(QStringLiteral("synced")).toBool());
    CHECK(open.value(QStringLiteral("trouble")).toBool());
    CHECK_THAT(open.value(QStringLiteral("text")).toString().toStdString(),
               ContainsSubstring("stop syncing it, then join it again by a new invite"));

    SECTION("stopped, then joined again by a new invite")
    {
        laptop.done(laptop.sync->stopSyncing(id), QStringLiteral("stopSyncing"));
        CHECK_FALSE(laptop.sync->libraryStates().contains(id));
        CHECK_FALSE(laptop.sync->openLibrary().value(QStringLiteral("synced")).toBool());

        join(church, laptop, QStringLiteral("editor"));
        settle(church, laptop);
        church.db().exec("UPDATE services SET name = 'Divine Service'");
        REQUIRE(wait_until([&] { return laptop.text("SELECT name FROM services") == "Divine Service"; }));
    }
    SECTION("put online afresh, as a library of its own")
    {
        const auto was = laptop.library_uid();
        const auto& machines_now = *laptop.facade.open_library().machine_store();
        REQUIRE(laptop.facade.open_library().machine_store()->set_machine_id_in(
            was, seventhslide::library::new_machine_id()));
        laptop.done(laptop.sync->putOnline(k_password), QStringLiteral("putOnline"));
        REQUIRE(laptop.sync->open_sync() != nullptr);
        CHECK(laptop.state_of(id) != QStringLiteral("problem"));
        CHECK(laptop.library_uid() != church.library_uid());
        // Its place in the one it was is let go of.
        CHECK_FALSE(machines_now.machine_id_in(was).has_value());
    }
}

namespace {

/// ``id`` first on ``computer``'s list of libraries, read again.
void list_first(AppComputer& computer, const QString& id)
{
    const auto file = computer.dir.path / std::string(seventhslide::library::k_registry_filename);
    auto doc = nlohmann::json::parse(file_bytes(file));
    auto& entries = doc["libraries"];
    std::stable_partition(entries.begin(), entries.end(), [&](const auto& e) { return e["id"] == id.toStdString(); });
    write_file_bytes(file, doc.dump());
    computer.facade.open_library().registry()->load();
}

/// A copy of ``computer``'s open library, attached as "Copy"; its id. The
/// copy lacks the member entries of ``without``, when given: it is from
/// before that computer joined.
QString attach_copy(AppComputer& computer, const std::string& without = {})
{
    const std::filesystem::path root = computer.facade.libraries()->active_library_path().toStdString();
    const auto at = computer.dir.path / "copy";
    std::filesystem::copy(root, at, std::filesystem::copy_options::recursive);
    if (!without.empty()) {
        std::filesystem::remove_all(seventhslide::library::sync_root(at) / "members" / without);
    }
    REQUIRE(computer.facade.libraries()
                ->attachLibrary(QString::fromStdString(at.string()), QStringLiteral("Copy"))
                .isEmpty());
    const auto& entries = computer.facade.open_library().registry()->entries();
    const auto copy = std::ranges::find(entries, "Copy", &seventhslide::library::LibraryEntry::name);
    REQUIRE(copy != entries.end());
    return QString::fromStdString(copy->id);
}

}  // namespace

TEST_CASE("An older copy of a synced library attached here is not synced, and taking it off leaves the library",
          "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const auto uid = laptop.sync->open_sync()->uid();
    const auto machine = laptop.sync->open_sync()->machine();
    // A copy from before this computer joined: without its join entry.
    const auto copy = attach_copy(laptop, machine);

    // Started again with the copy first on the list of libraries.
    laptop.sync.reset();
    list_first(laptop, copy);
    laptop.start();
    REQUIRE(laptop.sync->open_sync() != nullptr);
    CHECK(laptop.sync->open_sync()->machine() == machine);
    CHECK(laptop.state_of(copy) == QStringLiteral("problem"));

    REQUIRE(laptop.facade.libraries()->removeLibrary(copy).isEmpty());
    REQUIRE(laptop.sync->open_sync() != nullptr);
    CHECK(laptop.facade.open_library().machine_store()->machine_id_in(uid) == machine);
    CHECK(laptop.sync->libraryStates().contains(id));
    church.db().exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(wait_until([&] { return laptop.text("SELECT name FROM services") == "Divine Service"; }));
}

TEST_CASE("Sync off, a synced library opens as it may without it: view only for a viewer, and nothing shipped copied in",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const bool viewer = GENERATE(true, false);
    join(church, laptop, viewer ? QStringLiteral("viewer") : QStringLiteral("editor"));
    settle(church, laptop);
    const auto data = laptop.dir.path;
    const std::filesystem::path root = laptop.facade.libraries()->active_library_path().toStdString();
    // The laptop quits.
    laptop.sync.reset();
    laptop.facade.close_library();

    struct Case {
        std::vector<std::string> damaged;
        /// An entry of its member list that no read gets.
        bool unreadable_list = false;
    };
    const std::vector<Case> cases{{{"machine.json"}},
                                  {{"computer_key.pem"}},
                                  {{"sync_settings.json"}},
                                  {{"machine.json", "computer_key.pem"}},
                                  {{"sync_settings.json"}, true}};
    const auto list_entry =
        seventhslide::test::unread_entry(seventhslide::library::sync_root(root) / "members");
    for (const auto& c : cases) {
        const auto file = data / c.damaged.front();
        CAPTURE(c.damaged, c.unreadable_list, viewer);
        std::map<std::string, std::string> before;
        std::map<std::string, std::string> damaged;
        for (const auto& name : c.damaged) {
            before[name] = file_bytes(data / name);
            // An id gone wrong, the rest as it was; a key or settings that are not.
            damaged[name] = "{";
            if (name == "machine.json") {
                auto doc = nlohmann::json::parse(before[name]);
                doc["libraries"]["not a library"] = "x";
                damaged[name] = doc.dump();
            }
            write_file_bytes(data / name, damaged[name]);
        }
        if (c.unreadable_list) {
            std::filesystem::create_directories(list_entry);
        }
        {
            // Started again as main() starts it, taking what is shipped where
            // it may.
            const seventhslide::test::TakingShippedFonts taking;
            SessionFacade again;
            QSignalSpy errors(&again, &SessionFacade::errorOccurred);
            again.load_libraries(data);
            std::string why;
            try {
                SyncController sync(again, laptop.options());
            } catch (const std::exception& ex) {
                why = ex.what();
                CHECK(seventhslide::app::sync_is_off(again, ex).toStdString() == why);
            }
            CHECK_THAT(why, ContainsSubstring(file.string() + ", is damaged"));
            REQUIRE(again.open_active_library());
            CHECK(again.readOnly() == viewer);
            // Its fonts looked at, as at every start: none copied in (the copies
            // wait for the window to take them in, so it is closed first).
            if (!viewer) {
                seventhslide::test::forget_bundled_taken(*again.open_library().database());
            }
            again.fonts()->library_opened();
            QCoreApplication::sendPostedEvents();
            // Said once, and on the Sync page.
            REQUIRE(errors.size() == 1);
            CHECK_THAT(errors.front().front().toString().toStdString(),
                       ContainsSubstring(file.string() + ", is damaged") && ContainsSubstring("ync is off"));
            seventhslide::test::OperatorUi ui(again);
            REQUIRE(ui.window() != nullptr);
            QObject* dialog = ui.find_component("AppSettingsDialog");
            REQUIRE(dialog != nullptr);
            REQUIRE(QMetaObject::invokeMethod(dialog, "openPage", Q_ARG(QVariant, QStringLiteral("sync"))));
            REQUIRE(wait_until([&] {
                return seventhslide::test::visible_text_under(
                           ui.window()->contentItem(),
                           QStringLiteral("Sync is off. ") + QString::fromStdString(why))
                       != nullptr;
            }));
            INFO(ui.warnings());
            CHECK(ui.warnings().empty());
        }
        const auto fonts = root / "media" / "fonts";
        CHECK((!std::filesystem::exists(fonts) || std::filesystem::is_empty(fonts)));
        for (const auto& name : c.damaged) {
            CHECK(file_bytes(data / name) == damaged[name]);
            write_file_bytes(data / name, before[name]);
        }
        std::filesystem::remove_all(list_entry.parent_path());

        // Put right, it syncs as it did.
        SessionFacade again;
        again.load_libraries(data);
        SyncController sync(again, laptop.options());
        REQUIRE(again.open_active_library());
        CHECK(sync.open_sync() != nullptr);
        CHECK(again.readOnly() == viewer);
        CHECK(again.syncOff().isEmpty());
    }
}

TEST_CASE("A copy opened beside another does not sync, and what is edited in it goes out at the next start",
          "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto data = laptop.dir.path;
    // The copy on the laptop stops responding: it has its library open, and
    // syncs nothing.
    laptop.sync.reset();
    std::map<std::string, std::string> before;
    for (const auto* name : {"machine.json", "libraries.json", "computer_key.pem", "sync_settings.json"}) {
        before[name] = file_bytes(data / name);
    }
    {
        // Another is opened anyway, as main() does.
        SessionFacade beside;
        QSignalSpy errors(&beside, &SessionFacade::errorOccurred);
        const auto why = seventhslide::app::opened_beside_another();
        beside.load_libraries(data, why);
        QString off;
        try {
            SyncController sync(beside, laptop.options());
        } catch (const std::exception& ex) {
            off = seventhslide::app::sync_is_off(beside, ex);
        }
        CHECK(off == why);
        REQUIRE(beside.open_active_library());
        CHECK_FALSE(beside.readOnly());
        QCoreApplication::sendPostedEvents();
        REQUIRE(errors.size() == 1);
        CHECK(errors.front().front().toString() == QStringLiteral("Sync is off. ") + why);
        {
            seventhslide::test::OperatorUi ui(beside);
            REQUIRE(ui.window() != nullptr);
            QObject* dialog = ui.find_component("AppSettingsDialog");
            REQUIRE(dialog != nullptr);
            REQUIRE(QMetaObject::invokeMethod(dialog, "openPage", Q_ARG(QVariant, QStringLiteral("sync"))));
            REQUIRE(wait_until([&] {
                return seventhslide::test::visible_text_under(ui.window()->contentItem(),
                                                              QStringLiteral("Sync is off. ") + why)
                       != nullptr;
            }));
            INFO(ui.warnings());
            CHECK(ui.warnings().empty());
        }
        auto& db = *beside.open_library().database();
        REQUIRE(db.query_int("SELECT count(*) FROM sync_outbox") == 0);
        db.exec("UPDATE services SET name = 'Divine Service'");
        CHECK(db.query_int("SELECT count(*) FROM sync_outbox") == 1);
    }
    for (const auto& [name, bytes] : before) {
        CAPTURE(name);
        CHECK(file_bytes(data / name) == bytes);
    }
    CHECK(church.text("SELECT name FROM services") == "Sabbath");

    // Started again as always, it sends the edit.
    laptop.facade.close_library();
    SessionFacade again;
    again.load_libraries(data);
    SyncController sync(again, laptop.options());
    REQUIRE(again.open_active_library());
    CHECK(again.syncOff().isEmpty());
    REQUIRE(wait_until([&] { return church.text("SELECT name FROM services") == "Divine Service"; }));
}

TEST_CASE("A library this computer joined with another key says so, and syncs again with the key or by a new invite",
          "[syncapp]")
{
    Joined pair(QStringLiteral("viewer"));
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const auto uid = laptop.sync->open_sync()->uid();
    const auto machine = laptop.sync->open_sync()->machine();
    // Its key lost, and a new one made.
    const auto key_file = seventhslide::library::computer_key_file(laptop.dir.path);
    const auto key = file_bytes(key_file);
    const auto machines = [&]() -> auto& { return *laptop.facade.open_library().machine_store(); };
    laptop.sync.reset();
    std::filesystem::remove(key_file);
    laptop.start();
    CHECK(laptop.sync->open_sync() == nullptr);
    CHECK(laptop.state_of(id) == QStringLiteral("problem"));
    CHECK_THAT(laptop.sync->openLibrary().value(QStringLiteral("text")).toString().toStdString(),
               ContainsSubstring("sync key is not the one it joined this library with"));
    CHECK(laptop.facade.readOnly());
    CHECK(machines().machine_id_in(uid) == machine);
    CHECK_THAT(laptop.sync->putOnline(k_password).toStdString(), ContainsSubstring("view only"));

    SECTION("the key put back")
    {
        laptop.sync.reset();
        write_file_bytes(key_file, key);
        laptop.start();
        REQUIRE(laptop.sync->open_sync() != nullptr);
        CHECK(laptop.sync->open_sync()->machine() == machine);
        CHECK(laptop.facade.readOnly());
    }
    SECTION("stopped")
    {
        laptop.done(laptop.sync->stopSyncing(id), QStringLiteral("stopSyncing"));
        CHECK_FALSE(laptop.sync->libraryStates().contains(id));
        CHECK_FALSE(laptop.facade.readOnly());
        CHECK_FALSE(machines().machine_id_in(uid).has_value());

        // Joined again, under the key it has now.
        join(church, laptop, QStringLiteral("viewer"));
        settle(church, laptop);
        CHECK(laptop.sync->open_sync()->machine() != machine);
        CHECK(laptop.facade.readOnly());
        church.db().exec("UPDATE services SET name = 'Divine Service'");
        REQUIRE(wait_until([&] { return laptop.text("SELECT name FROM services") == "Divine Service"; }));
    }
    SECTION("taken off the list of libraries")
    {
        REQUIRE(laptop.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
        REQUIRE(laptop.facade.libraries()->removeLibrary(id).isEmpty());
        CHECK_FALSE(laptop.sync->libraryStates().contains(id));
        CHECK_FALSE(machines().machine_id_in(uid).has_value());
    }
}

TEST_CASE("A synced library whose list cannot be read leaves the others syncing and the window working", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer school(QStringLiteral("School PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    put_online(school);
    const auto libraries = [&] { return laptop.facade.libraries(); };
    join(church, laptop, QStringLiteral("editor"));
    const auto churchs = libraries()->activeLibraryId();
    join(school, laptop, QStringLiteral("viewer"));
    const auto schools = libraries()->activeLibraryId();
    const auto name = QString::fromStdString(laptop.facade.open_library().registry()->active()->name);
    settle(church, laptop);
    settle(school, laptop);
    const std::filesystem::path root = libraries()->active_library_path().toStdString();
    laptop.sync.reset();
    std::filesystem::create_directories(
        seventhslide::test::unread_entry(seventhslide::library::sync_root(root) / "members"));
    laptop.start();
    // The school's: said, and view only all the same.
    CHECK(laptop.sync->open_sync() == nullptr);
    CHECK_THAT(laptop.sync->openLibrary().value(QStringLiteral("text")).toString().toStdString(),
               ContainsSubstring("cannot all be read"));
    CHECK(laptop.facade.readOnly());
    // The church's: opened, once sync has, in step, and imported into.
    REQUIRE(wait_until([&] { return laptop.state_of(churchs) != QStringLiteral("starting"); }));
    REQUIRE(libraries()->switchLibrary(churchs).isEmpty());
    REQUIRE(laptop.sync->open_sync() != nullptr);
    CHECK_FALSE(laptop.facade.readOnly());
    church.db().exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(wait_until([&] { return laptop.text("SELECT name FROM services") == "Divine Service"; }));
    import_audio(laptop, "Prelude.mp3", "sound");
    // The school's again, and deleted.
    REQUIRE(libraries()->switchLibrary(schools).isEmpty());
    CHECK(laptop.facade.readOnly());
    REQUIRE(libraries()->switchLibrary(churchs).isEmpty());
    REQUIRE(libraries()->deleteLibrary(schools, name).isEmpty());
    CHECK_FALSE(laptop.sync->libraryStates().contains(schools));
}

TEST_CASE("Sync that could not finish starting leaves nothing of itself with the window", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer stage(QStringLiteral("Stage display"));
    put_online(church);
    const auto plain = stage.facade.libraries()->activeLibraryId();
    join(church, stage, QStringLiteral("viewer"));
    settle(church, stage);
    const auto joined = stage.facade.libraries()->activeLibraryId();
    const auto name = QString::fromStdString(stage.facade.open_library().registry()->active()->name);
    stage.sync.reset();
    stage.facade.set_read_only(false);
    // The open library's connection lost: it cannot be made read-only, which
    // is the last of sync's start.
    auto handle = stage.db().handle();
    handle.close();
    REQUIRE_THROWS(stage.start());
    REQUIRE(stage.sync == nullptr);
    REQUIRE(handle.open());

    REQUIRE(stage.facade.libraries()->switchLibrary(plain).isEmpty());
    import_audio(stage, "Prelude.mp3", "sound");
    stage.facade.fonts()->library_opened();
    QCoreApplication::sendPostedEvents();
    CHECK(stage.facade.libraries()->deleteLibrary(joined, name).isEmpty());
}

TEST_CASE("Sync off, a library still arriving does not open", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto code = church.invite_code(QStringLiteral("editor"));
    church.sync.reset();  // the church PC is switched off
    const auto id = laptop.begin_join(code);
    const auto plain = laptop.facade.libraries()->activeLibraryId();

    laptop.sync.reset();
    laptop.facade.close_library();
    write_file_bytes(laptop.dir.path / "sync_settings.json", "{");
    SessionFacade again;
    again.load_libraries(laptop.dir.path);
    try {
        SyncController sync(again, laptop.options());
        FAIL("sync started");
    } catch (const std::runtime_error& ex) {
        (void)seventhslide::app::sync_is_off(again, ex);
    }
    REQUIRE(again.open_active_library());
    CHECK_THAT(again.libraries()->switchLibrary(id).toStdString(), ContainsSubstring("still on its way"));
    CHECK(again.libraries()->activeLibraryId() == plain);
    CHECK(again.ready());
}

TEST_CASE("A library still arriving that could not be read goes on arriving once it can", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto code = church.invite_code(QStringLiteral("editor"));
    church.sync.reset();  // the church PC is switched off
    const auto id = laptop.begin_join(code);
    const auto root = laptop.facade.open_library().registry()->find(id.toStdString())->root;
    const auto uid = laptop.sync->node().library_uids().front();
    // Its database, made already, is not the library yet.
    REQUIRE(wait_until([&] { return laptop.sync->node().library(uid)->report().opened; }));
    laptop.sync.reset();
    const auto members = seventhslide::library::sync_root(root) / "members";
    move_folder(members, laptop.dir.path / "members");
    write_file_bytes(members, "");
    laptop.start();
    CHECK(laptop.state_of(id) == QStringLiteral("problem"));
    CHECK_THAT(laptop.facade.libraries()->switchLibrary(id).toStdString(), ContainsSubstring("had not all arrived"));
    std::filesystem::remove(members);
    move_folder(laptop.dir.path / "members", members);
    laptop.sync->syncNow();
    CHECK(laptop.sync->node().library_uids() == std::vector<std::string>{uid});
    CHECK(laptop.state_of(id) != QStringLiteral("problem"));
}

TEST_CASE("A library is marked as one this computer only views while its list says so", "[syncapp]")
{
    Joined pair(QStringLiteral("viewer"));
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const std::filesystem::path root = laptop.facade.libraries()->active_library_path().toStdString();
    const auto marked = [&] {
        return seventhslide::app::has_mark(seventhslide::app::viewing_mark(root));
    };
    CHECK(marked());
    church.done(church.sync->admin()->setRole(q_machine(laptop), QStringLiteral("editor"), false, k_password),
                QStringLiteral("role"));
    REQUIRE(wait_until([&] { return !marked(); }));
    church.done(church.sync->admin()->setRole(q_machine(laptop), QStringLiteral("viewer"), false, k_password),
                QStringLiteral("role"));
    REQUIRE(wait_until(marked));
    SECTION("stopped")
    {
        laptop.done(laptop.sync->stopSyncing(laptop.facade.libraries()->activeLibraryId()),
                    QStringLiteral("stopSyncing"));
        CHECK_FALSE(marked());
        CHECK_FALSE(laptop.facade.readOnly());
    }
    SECTION("removed")
    {
        church.done(church.sync->admin()->removeComputer(q_machine(laptop), k_password), QStringLiteral("remove"));
        REQUIRE(wait_until([&] { return !marked(); }));
        CHECK_FALSE(laptop.facade.readOnly());
    }
    SECTION("a mark that will not go is still there")
    {
        const auto stuck = seventhslide::app::arriving_mark(root);
        std::filesystem::create_directories(stuck / "held");
        CHECK_FALSE(seventhslide::app::set_mark(stuck, ""));
        CHECK(seventhslide::app::has_mark(stuck));
    }
}

namespace {

/// What library ``id``'s line says on ``computer``.
std::string text_of(const AppComputer& computer, const QString& id)
{
    return computer.sync->libraryStates().value(id).toMap().value(QStringLiteral("text")).toString().toStdString();
}

}  // namespace

TEST_CASE("A library that could not be read is synced again once it can, and no copy of it meanwhile", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const auto uid = laptop.sync->open_sync()->uid();
    const auto machine = laptop.sync->open_sync()->machine();
    const std::filesystem::path root = laptop.facade.libraries()->active_library_path().toStdString();
    const auto copy = attach_copy(laptop);
    laptop.sync.reset();
    const auto members = seventhslide::library::sync_root(root) / "members";
    const bool wholly = GENERATE(false, true);
    CAPTURE(wholly);
    const auto entry = seventhslide::test::unread_entry(members);
    if (wholly) {
        move_folder(members, laptop.dir.path / "members");
        write_file_bytes(members, "");
    } else {
        std::filesystem::create_directories(entry);
    }
    laptop.start();
    // The copy has this computer's place in it too, and is not held for it.
    const auto node = [&]() -> auto& { return laptop.sync->node(); };
    const auto& machines = *laptop.facade.open_library().machine_store();
    CHECK(node().library_uids().empty());
    CHECK(laptop.state_of(id) == QStringLiteral("problem"));
    CHECK_THAT(text_of(laptop, copy), ContainsSubstring("this copy of it is not synced"));
    laptop.sync->syncNow();
    CHECK(node().library_uids().empty());
    const auto repair = [&] {
        if (wholly) {
            std::filesystem::remove(members);
            move_folder(laptop.dir.path / "members", members);
        } else {
            std::filesystem::remove_all(entry.parent_path());
        }
    };
    const auto check_held = [&] {
        REQUIRE(laptop.sync->open_sync() != nullptr);
        CHECK(laptop.sync->open_sync()->machine() == machine);
        CHECK_THAT(text_of(laptop, copy), ContainsSubstring("this copy of it is not synced"));
    };

    SECTION("readable again, at Sync Now")
    {
        repair();
        laptop.sync->syncNow();
        check_held();
        church.db().exec("UPDATE services SET name = 'Divine Service'");
        REQUIRE(wait_until([&] { return laptop.text("SELECT name FROM services") == "Divine Service"; }));
        REQUIRE(laptop.facade.libraries()->removeLibrary(copy).isEmpty());
        CHECK(machines.machine_id_in(uid) == machine);
    }
    SECTION("nothing is tried while something is live")
    {
        REQUIRE(laptop.facade.library_show().live()->playSong(
            std::stoll(laptop.text("SELECT id FROM songs WHERE title = 'Amazing Grace'"))));
        REQUIRE(laptop.facade.anything_live());
        repair();
        laptop.sync->syncNow();
        CHECK(laptop.sync->open_sync() == nullptr);
        REQUIRE(laptop.facade.libraries()->renameLibrary(copy, QStringLiteral("Old copy")).isEmpty());
        CHECK(laptop.sync->open_sync() == nullptr);
        laptop.facade.library_show().stacks()->clearAllStacks();
        laptop.sync->syncNow();
        check_held();
    }
    SECTION("its folder away: its copy is not held in its place")
    {
        REQUIRE(laptop.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
        move_folder(root, laptop.dir.path / "away");
        REQUIRE(laptop.facade.libraries()->renameLibrary(copy, QStringLiteral("Old copy")).isEmpty());
        laptop.sync->syncNow();
        CHECK(node().library_uids().empty());
        CHECK(laptop.state_of(id) == QStringLiteral("problem"));
        move_folder(laptop.dir.path / "away", root);
        repair();
        laptop.sync->syncNow();
        CHECK(node().library_uids() == std::vector<std::string>{uid});
        CHECK(node().library(uid)->root() == root);
    }
    SECTION("taken off the list, or stopped: its copy is not held in its place")
    {
        const bool stop = GENERATE(false, true);
        CAPTURE(stop);
        if (stop) {
            laptop.done(laptop.sync->stopSyncing(id), QStringLiteral("stopSyncing"));
        } else {
            REQUIRE(laptop.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
            REQUIRE(laptop.facade.libraries()->removeLibrary(id).isEmpty());
        }
        CHECK_FALSE(machines.machine_id_in(uid).has_value());
        CHECK(node().library_uids().empty());
        CHECK_THAT(text_of(laptop, copy), ContainsSubstring("no place of its own"));
    }
    SECTION("its sync folder moved away by hand: a plain library")
    {
        move_folder(seventhslide::library::sync_root(root), laptop.dir.path / "sync");
        laptop.sync->syncNow();
        CHECK_FALSE(laptop.sync->libraryStates().contains(id));
    }
}

TEST_CASE("A library held whose folder is away for a while is not given up to a copy of it", "[syncapp]")
{
#if defined(_WIN32)
    SKIP("Windows moves no folder a library is open in");
#else
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto uid = laptop.sync->open_sync()->uid();
    const std::filesystem::path root = laptop.facade.libraries()->active_library_path().toStdString();
    const auto copy = attach_copy(laptop);
    REQUIRE(laptop.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    laptop.sync.reset();
    laptop.start();
    REQUIRE(laptop.sync->node().library(uid) != nullptr);
    std::filesystem::rename(root, laptop.dir.path / "away");
    // Twice: let go of, then looked for again.
    REQUIRE(laptop.facade.libraries()->renameLibrary(copy, QStringLiteral("Old")).isEmpty());
    REQUIRE(laptop.facade.libraries()->renameLibrary(copy, QStringLiteral("Older")).isEmpty());
    CHECK(laptop.sync->node().library_uids().empty());
    std::filesystem::remove_all(root);
    std::filesystem::rename(laptop.dir.path / "away", root);
    laptop.sync->syncNow();
    REQUIRE(laptop.sync->node().library(uid) != nullptr);
    CHECK(laptop.sync->node().library(uid)->root() == root);
#endif
}

TEST_CASE("Of a library and copies of it one is synced, whatever the order, and a copy taken off leaves its place",
          "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const auto uid = laptop.sync->open_sync()->uid();
    const auto machine = laptop.sync->open_sync()->machine();
    const auto& machines = *laptop.facade.open_library().machine_store();
    const std::filesystem::path root = laptop.facade.libraries()->active_library_path().toStdString();
    const auto copy = attach_copy(laptop);
    const auto members = [](const std::filesystem::path& library) {
        return seventhslide::library::sync_root(library) / "members";
    };
    const auto unread = [&](const std::filesystem::path& library) {
        std::filesystem::create_directories(seventhslide::test::unread_entry(members(library)));
    };
    const auto is_copy = ContainsSubstring("this copy of it is not synced");

    SECTION("the one held, first")
    {
        // The copy goes on as a library of its own.
        CHECK_THAT(text_of(laptop, copy), is_copy);
        REQUIRE(laptop.facade.libraries()->switchLibrary(copy).isEmpty());
        CHECK(laptop.sync->openLibrary().value(QStringLiteral("synced")).toBool());
        CHECK_THAT(laptop.sync->putOnline(k_password).toStdString(), ContainsSubstring("stop syncing it here first"));
        laptop.done(laptop.sync->stopSyncing(copy), QStringLiteral("stopSyncing"));
        CHECK_FALSE(laptop.sync->libraryStates().contains(copy));
        CHECK(laptop.library_uid() != uid);
        CHECK(machines.machine_id_in(uid) == machine);
        REQUIRE(laptop.sync->node().library(uid) != nullptr);
        CHECK(laptop.sync->node().library(uid)->root() == root);
    }
    SECTION("one that cannot be read, first")
    {
        laptop.sync.reset();
        unread(laptop.dir.path / "copy");
        list_first(laptop, copy);
        laptop.start();
        CHECK_THAT(text_of(laptop, copy), ContainsSubstring("cannot all be read"));
        CHECK_THAT(text_of(laptop, id), is_copy);
        CHECK(laptop.sync->openLibrary().value(QStringLiteral("trouble")).toBool());
        CHECK_THAT(laptop.sync->putOnline(k_password).toStdString(), ContainsSubstring("stop syncing it here first"));
        CHECK(machines.machine_id_in(uid) == machine);
        // Stopped, the copy has no place to forget.
        laptop.done(laptop.sync->stopSyncing(id), QStringLiteral("stopSyncing"));
        CHECK(machines.machine_id_in(uid) == machine);
    }
    SECTION("one with no place here, first")
    {
        laptop.sync.reset();
        // From before this computer joined.
        std::filesystem::remove_all(members(laptop.dir.path / "copy") / machine);
        const bool readable = GENERATE(true, false);
        CAPTURE(readable);
        if (!readable) {
            unread(root);
        }
        list_first(laptop, copy);
        laptop.start();
        CHECK((laptop.sync->open_sync() != nullptr) == readable);
        CHECK_THAT(text_of(laptop, copy), is_copy);
        REQUIRE(laptop.facade.libraries()->removeLibrary(copy).isEmpty());
        CHECK(machines.machine_id_in(uid) == machine);
        CHECK((laptop.sync->open_sync() != nullptr) == readable);
    }
}

TEST_CASE("A synced library none of which can be read is not put online, nor joined twice; stopped, its place goes",
          "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const auto uid = laptop.sync->open_sync()->uid();
    const auto machine = laptop.sync->open_sync()->machine();
    const std::filesystem::path root = laptop.facade.libraries()->active_library_path().toStdString();
    const auto& machines = *laptop.facade.open_library().machine_store();
    const auto code = church.invite_code(QStringLiteral("editor"));
    laptop.sync.reset();
    const auto members = seventhslide::library::sync_root(root) / "members";
    enum class Lost { Folder, Reads, Contents };
    const auto lost = GENERATE(Lost::Folder, Lost::Reads, Lost::Contents);
    CAPTURE(static_cast<int>(lost));
    if (lost != Lost::Folder) {
        // Each entry there, and none a read gets, or none that says anything.
        std::vector<std::filesystem::path> files;
        for (const auto& item : std::filesystem::recursive_directory_iterator(members)) {
            if (item.is_regular_file()) {
                files.push_back(item.path());
            }
        }
        for (const auto& file : files) {
            std::filesystem::remove(file);
            if (lost == Lost::Contents) {
                write_file_bytes(file, "damaged");
            } else {
                std::filesystem::create_directories(file);
            }
        }
    } else {
        // Nothing that can be looked into.
        std::filesystem::remove_all(members);
        write_file_bytes(members, "");
    }
    laptop.start();
    CHECK(laptop.sync->open_sync() == nullptr);
    const auto open = laptop.sync->openLibrary();
    CHECK(open.value(QStringLiteral("synced")).toBool());
    CHECK_THAT(open.value(QStringLiteral("text")).toString().toStdString(), ContainsSubstring("cannot all be read"));
    CHECK_FALSE(laptop.facade.readOnly());
    CHECK_THAT(laptop.sync->putOnline(k_password).toStdString(), ContainsSubstring("stop syncing it here first"));
    CHECK(std::filesystem::exists(members));
    CHECK_THAT(laptop.sync->joinLibrary(code).toStdString(), ContainsSubstring("has that library already"));
    CHECK(machines.machine_id_in(uid) == machine);

    laptop.done(laptop.sync->stopSyncing(id), QStringLiteral("stopSyncing"));
    CHECK_FALSE(machines.machine_id_in(uid).has_value());
    CHECK_FALSE(laptop.sync->openLibrary().value(QStringLiteral("synced")).toBool());
    REQUIRE(laptop.sync->joinLibrary(code).isEmpty());
    CHECK(laptop.await(QStringLiteral("join")).value(QStringLiteral("ok")).toBool());
}

TEST_CASE("A computer joins by an invite once, and is told to ask for a new one", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto code = church.invite_code(QStringLiteral("editor"));
    auto* libraries = laptop.facade.libraries();
    const auto before = libraries->libraries();
    const std::string gone = GENERATE("stopped", "removed here", "deleted by hand");
    CAPTURE(gone);
    const auto id = laptop.begin_join(code);
    settle(church, laptop);
    REQUIRE(wait_until([&] { return laptop.state_of(id) != QStringLiteral("joining"); }));
    const std::filesystem::path root =
        laptop.facade.open_library().registry()->find(id.toStdString())->root;
    if (gone == "stopped") {
        laptop.done(laptop.sync->stopSyncing(id), QStringLiteral("stopSyncing"));
        CHECK(libraries->removeLibrary(id).isEmpty());
    } else if (gone == "removed here") {
        CHECK(libraries->removeLibrary(id).isEmpty());
    } else {
        laptop.sync.reset();
        std::filesystem::remove_all(root);
        laptop.start();
        CHECK(libraries->removeLibrary(id).isEmpty());
    }
    REQUIRE(wait_until([&] { return libraries->libraries() == before; }));
    CHECK(laptop.sync->joinLibrary(code) == QStringLiteral("This computer joined by this invite before. Ask for a new one."));
    // Nothing was made for it.
    CHECK(libraries->libraries() == before);

    CHECK_FALSE(laptop.begin_join(church.invite_code(QStringLiteral("editor"))).isEmpty());
}

TEST_CASE("A library being joined is marked as arriving before its join is begun", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto code = church.invite_code(QStringLiteral("editor"));
    REQUIRE(laptop.sync->joinLibrary(code).isEmpty());
    // Its thread has been told to join, and has not been heard from: a crash now
    // leaves a library that does not open.
    const auto& made = laptop.facade.open_library().registry()->entries().back();
    REQUIRE(laptop.sync->node().library(church.library_uid()) != nullptr);
    CHECK(std::filesystem::exists(seventhslide::library::sync_root(made.root) / "arriving"));
}

TEST_CASE("A computer that reached nobody may use its invite again", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto code = church.invite_code(QStringLiteral("editor"));
    church.sync.reset();
    const auto id = laptop.begin_join(code);
    CHECK(laptop.facade.libraries()->removeLibrary(id).isEmpty());
    CHECK_FALSE(laptop.begin_join(code).isEmpty());
}

TEST_CASE("A synced library with no place here takes nothing shipped, and is view only for a viewer", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer stage(QStringLiteral("Stage display"));
    put_online(church);
    const bool viewer = GENERATE(true, false);
    join(church, stage, viewer ? QStringLiteral("viewer") : QStringLiteral("editor"));
    settle(church, stage);
    const std::filesystem::path root = stage.facade.libraries()->active_library_path().toStdString();
    stage.sync.reset();
    stage.facade.close_library();
    const auto file = stage.dir.path / "machine.json";
    auto doc = nlohmann::json::parse(file_bytes(file));
    doc.erase("libraries");
    write_file_bytes(file, doc.dump());
    {
        // Taking what is shipped where it may.
        const seventhslide::test::TakingShippedFonts taking;
        SessionFacade again;
        again.load_libraries(stage.dir.path);
        SyncController sync(again, stage.options());
        REQUIRE(again.open_active_library());
        CHECK(sync.open_sync() == nullptr);
        CHECK(sync.openLibrary().value(QStringLiteral("trouble")).toBool());
        CHECK(again.readOnly() == viewer);
        if (!viewer) {
            seventhslide::test::forget_bundled_taken(*again.open_library().database());
        }
        again.fonts()->library_opened();
        QCoreApplication::sendPostedEvents();
    }
    const auto fonts = root / "media" / "fonts";
    CHECK((!std::filesystem::exists(fonts) || std::filesystem::is_empty(fonts)));
}

TEST_CASE("An addresses file that cannot be read is said, and sync goes on", "[syncapp]")
{
    AppComputer computer(QStringLiteral("Booth PC"));
    const auto file = computer.dir.path / "sync_addresses.json";
    computer.sync.reset();
    std::filesystem::remove(file);
    std::filesystem::create_directories(file);
    QSignalSpy errors(&computer.facade, &SessionFacade::errorOccurred);
    computer.start();
    REQUIRE(wait_until([&] { return !errors.isEmpty(); }));
    REQUIRE(errors.size() == 1);
    CHECK_THAT(errors.front().front().toString().toStdString(),
               ContainsSubstring("sync_addresses.json, cannot be read"));
    put_online(computer);
    CHECK(std::filesystem::is_directory(file));
}

TEST_CASE("The Sync page hears of a setting changed once sync goes by it", "[syncapp]")
{
    AppComputer computer(QStringLiteral("Booth PC"));
    auto& sync = *computer.sync;
    std::function<bool()> followed;
    int heard = 0;
    QObject::connect(&sync, &SyncController::settingsChanged, [&] { heard += followed() ? 1 : 0; });
    followed = [&] { return !sync.syncAutomatically(); };
    REQUIRE(sync.setSyncAutomatically(false).isEmpty());
    followed = [&] { return !sync.link().share_address(); };
    REQUIRE(sync.setShareAddress(false).isEmpty());
    followed = [&] { return sync.link().upload_cap() == 312'500; };
    REQUIRE(sync.setUploadCap(QStringLiteral("2.5")).isEmpty());
    followed = [&] { return sync.node().addresses() == std::vector<std::string>{"slides.example.org:9000"}; };
    REQUIRE(sync.setReachAddresses(QStringLiteral("slides.example.org:9000")).isEmpty());
    followed = [&] { return sync.chosenPort() == 9000; };
    REQUIRE(sync.setChosenPort(QStringLiteral("9000")).isEmpty());
    followed = [&] { return sync.node().identity().computer == "Sound desk"; };
    REQUIRE(sync.setComputerName(QStringLiteral("Sound desk")).isEmpty());
    CHECK(heard == 6);

    // Not saved, nothing follows it.
    const auto file = computer.dir.path / "sync_settings.json";
    write_file_bytes(file, "{");
    CHECK_FALSE(sync.setShareAddress(true).isEmpty());
    CHECK_FALSE(sync.setSyncAutomatically(true).isEmpty());
    CHECK_FALSE(sync.shareAddress());
    CHECK_FALSE(sync.link().share_address());
    CHECK_FALSE(sync.syncAutomatically());
    CHECK(heard == 6);
    CHECK(file_bytes(file) == "{");
}

TEST_CASE("A sync leaves the lists where they are scrolled", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    for (int i = 0; i < 200; ++i) {
        church.db().exec(("INSERT INTO songs (title, lyrics) VALUES ('Song " + std::to_string(1000 + i)
                          + "', '[V1]\nline')"));
    }
    put_online(church);
    join(church, laptop, QStringLiteral("editor"));
    settle(church, laptop);

    seventhslide::test::OperatorUi ui(laptop.facade, QStringLiteral("songs"), laptop.sync.get());
    REQUIRE(ui.window() != nullptr);
    ui.window()->resize(1400, 900);
    ui.window()->show();
    run_events_for(500);

    auto* songs = laptop.facade.library()->songs();
    QQuickItem* view = nullptr;
    for (auto* item : ui.window()->findChildren<QQuickItem*>()) {
        if (item->inherits("QQuickListView") && item->property("model").value<QObject*>() == songs) {
            view = item;
        }
    }
    REQUIRE(view != nullptr);
    const qreal scrolled = view->property("contentHeight").toReal() / 2;
    REQUIRE(scrolled > 1000);
    REQUIRE(view->setProperty("contentY", scrolled));
    run_events_for(200);

    /// The title of the song at the top of the list as it shows now.
    const auto top_song = [&] {
        int row = -1;
        REQUIRE(QMetaObject::invokeMethod(view, "indexAt", Q_RETURN_ARG(int, row), Q_ARG(qreal, 20.0),
                                          Q_ARG(qreal, view->property("contentY").toReal() + 4)));
        REQUIRE(row >= 0);
        return songs->data(songs->index(row), seventhslide::app::SongListModel::TitleRole).toString();
    };
    const auto top = top_song();
    QSignalSpy resets(songs, &QAbstractItemModel::modelReset);

    // Songs added above and below it, one gone above, one edited.
    const auto rows = songs->rowCount();
    church.db().exec("INSERT INTO songs (title, lyrics) VALUES ('A Mighty Fortress', '[V1]\nline')");
    church.db().exec("INSERT INTO songs (title, lyrics) VALUES ('Zion', '[V1]\nline')");
    church.db().exec("DELETE FROM songs WHERE title = 'Amazing Grace'");
    church.db().exec("UPDATE songs SET key = 'D' WHERE title = 'It Is Well'");
    REQUIRE(wait_until([&] { return songs->rowCount() == rows + 1; }));
    run_events_for(300);
    CHECK(resets.isEmpty());
    CHECK(top_song() == top);
    CHECK(view->property("contentY").toReal() > 1000);

    // The same for the rundown open.
    const auto service = std::stoll(laptop.text("SELECT id FROM services"));
    REQUIRE(laptop.facade.library_show().rundown()->openService(service));
    auto* items = laptop.facade.library_show().rundown()->items();
    const auto item_rows = items->rowCount();
    QSignalSpy item_resets(items, &QAbstractItemModel::modelReset);
    church.db().exec("INSERT INTO service_items (service_id, order_num, item_type) "
                     "SELECT id, 5, 'divider' FROM services");
    REQUIRE(wait_until([&] { return items->rowCount() == item_rows + 1; }));
    CHECK(item_resets.isEmpty());
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

namespace {

/// Every row of every table of library ``root``, off the app.
std::string rows_of(const std::filesystem::path& root)
{
    auto db = seventhslide::db::Database::open_file(seventhslide::library::database_file(root));
    std::string out;
    QSqlQuery tables(db.handle());
    REQUIRE(tables.exec(QStringLiteral("SELECT name FROM sqlite_master WHERE type = 'table' AND sql NOT LIKE "
                                       "'CREATE VIRTUAL%' ORDER BY name")));
    while (tables.next()) {
        const auto table = tables.value(0).toString();
        out += table.toStdString() + "\n";
        QSqlQuery rows(db.handle());
        REQUIRE(rows.exec(QStringLiteral("SELECT * FROM \"%1\"").arg(table)));
        while (rows.next()) {
            for (int i = 0; i < rows.record().count(); ++i) {
                out += rows.value(i).toString().toStdString() + "|";
            }
            out += "\n";
        }
    }
    return out;
}

/// A computer with ``part`` of the fixture as its library "Sunday Library", as
/// one that was updated has it: opened, when it may be.
struct Updated : AppComputer {
    std::filesystem::path root;
    QString id;
    /// Its files but the database's, and the database's rows, before the app
    /// looked at it (``as_it_is``).
    std::pair<std::map<std::string, std::string>, std::string> before;

    Updated(const QString& name, const std::string& part) : AppComputer(name), root(dir.path / "sunday")
    {
        sync.reset();
        seventhslide::test::unpack_beta4(part, root);
        before = as_it_is();
        start();
        REQUIRE(facade.libraries()->attachLibrary(QString::fromStdString(root.string()), QStringLiteral("Sunday Library"))
                    .isEmpty());
        for (const auto& entry : facade.open_library().registry()->entries()) {
            if (entry.name == "Sunday Library") {
                id = QString::fromStdString(entry.id);
            }
        }
        REQUIRE_FALSE(id.isEmpty());
    }
    std::pair<std::map<std::string, std::string>, std::string> as_it_is() const
    {
        auto files = seventhslide::test::files_under(root);
        std::erase_if(files, [](const auto& f) {
            return f.first.starts_with(seventhslide::library::k_database_filename);
        });
        return {std::move(files), rows_of(root)};
    }
    QVariantMap line() const { return sync->libraryStates().value(id).toMap(); }
    std::string words() const { return line().value(QStringLiteral("text")).toString().toStdString(); }
};

}  // namespace

TEST_CASE("A library an earlier version shared opens as it was, nothing of it changed, and says it no longer syncs",
          "[syncapp]")
{
    const std::string part = GENERATE("editor", "viewer");
    CAPTURE(part);
    Updated laptop(QStringLiteral("Laptop"), part);
    REQUIRE(laptop.facade.libraries()->switchLibrary(laptop.id).isEmpty());

    CHECK(laptop.sync->open_sync() == nullptr);
    CHECK(laptop.text("SELECT COUNT(*) FROM songs WHERE title = 'Amazing Grace'") == "1");
    const auto open = laptop.sync->openLibrary();
    CHECK(open.value(QStringLiteral("synced")).toBool());
    CHECK(open.value(QStringLiteral("state")).toString() == QStringLiteral("earlier"));
    CHECK(open.value(QStringLiteral("trouble")).toBool());
    CHECK(laptop.facade.readOnly() == (part == "viewer"));
    CHECK(open.value(QStringLiteral("viewOnly")).toBool() == (part == "viewer"));
    if (part == "editor") {
        CHECK(laptop.words()
              == "Not synced since the update. Put it online again on one computer, then invite the others. Changes "
                 "made on this computer that never synced: 3. They are only in this copy.");
    } else {
        CHECK_THAT(laptop.words(), ContainsSubstring("Ask for a new invite, or stop syncing it"));
        CHECK_THAT(laptop.sync->putOnline(k_password).toStdString(), ContainsSubstring("view only"));
    }

    // Looked at, by Sync Now too, and closed: as it was.
    laptop.sync->syncNow();
    QCoreApplication::processEvents();
    laptop.sync.reset();
    laptop.facade.close_library();
    CHECK(laptop.as_it_is() == laptop.before);
}

TEST_CASE("A library an earlier version was still getting is not opened, and says to join again", "[syncapp]")
{
    Updated hall(QStringLiteral("Hall PC"), "arriving");
    CHECK_FALSE(hall.facade.libraries()->switchLibrary(hall.id).isEmpty());
    CHECK(hall.words() == "This copy can’t sync with this version. Remove it and join again by a new invite.");
    CHECK(hall.sync->notTold().isEmpty());  // it says that all of it is still here
    // An invite an earlier version made is no way in.
    for (const auto& [name, bytes] : seventhslide::test::files_under(hall.root / "sync/members")) {
        const auto body = seventhslide::sync::unseal(bytes, "entry").body;
        if (body.contains("invite")) {
            const auto code = QString::fromStdString(body.at("invite").get<std::string>());
            CHECK(hall.sync->joinLibrary(code)
                  == QStringLiteral("This invite was made by an earlier SeventhSlide. Update SeventhSlide on the "
                                    "computer that made it, then ask for a new one."));
        }
    }
    CHECK(hall.facade.libraries()->removeLibrary(hall.id).isEmpty());
}

TEST_CASE("The window says once, at its start, that a library an earlier version shared has to be shared again",
          "[syncapp]")
{
    Updated laptop(QStringLiteral("Laptop"), "editor");
    REQUIRE(laptop.facade.libraries()->switchLibrary(laptop.id).isEmpty());
    {
        seventhslide::test::OperatorUi ui(laptop.facade, QStringLiteral("songs"), laptop.sync.get());
        QObject* told = ui.window()->findChild<QObject*>(QStringLiteral("shareAgainDialog"));
        REQUIRE(told != nullptr);
        REQUIRE(told->property("open").toBool());
        CHECK_THAT(told->property("blurb").toString().toStdString(), ContainsSubstring("“Sunday Library”"));
        REQUIRE(QMetaObject::invokeMethod(told, "close"));
        CHECK(laptop.sync->notTold().isEmpty());

        // Settings › Sync offers to put it online, and asks first whether another has.
        auto* settings = ui.open_settings("sync");
        QObject* state = ui.find_component("SettingsSyncState");
        CHECK(state->property("earlier").toBool());
        REQUIRE(QMetaObject::invokeMethod(state, "putOnline"));
        bool asked = false;
        for (const auto* dialog : settings->findChildren<QObject*>()) {
            asked = asked
                    || (dialog->property("open").toBool()
                        && dialog->property("blurb").toString().contains(
                            QStringLiteral("Has another computer already put this library online?")));
        }
        CHECK(asked);
        INFO(ui.warnings());
        CHECK(ui.warnings().empty());
    }
    laptop.start();
    CHECK(laptop.line().value(QStringLiteral("state")).toString() == QStringLiteral("earlier"));
    CHECK(laptop.sync->notTold().isEmpty());
}

TEST_CASE("A library an earlier version shared is put online anew by one computer, and joined by the others",
          "[syncapp]")
{
    using seventhslide::db::SignageRepository;
    Updated church(QStringLiteral("Church PC"), "editor");
    Updated laptop(QStringLiteral("Laptop"), "editor");
    REQUIRE(church.facade.libraries()->switchLibrary(church.id).isEmpty());
    const auto old_uid = church.library_uid();
    // A picture declared by what it was, and a signage machine linked to the
    // library it was.
    church.db().exec("UPDATE sync_media SET sha256 = '" + std::string(64, 'a') + "' WHERE path = 'images/ab12.png'");
    church.db().exec("INSERT INTO signage_destinations (machine_id, destination) VALUES ('m1', 'lobby')");
    REQUIRE(SignageRepository(church.db()).machines_with_rows().size() == 1);

    church.done(church.sync->putOnline(k_password), QStringLiteral("putOnline"));
    CHECK(church.library_uid() != old_uid);
    CHECK(SignageRepository(church.db()).machines_with_rows().empty());
    CHECK(church.text("SELECT COUNT(*) FROM songs WHERE title = 'Never Synced'") == "1");
    // What it synced with is kept beside it, and not used.
    const auto files = seventhslide::test::files_under(church.root);
    CHECK(std::ranges::any_of(files, [](const auto& f) {
        return f.first.starts_with("sync-left-") && f.first.ends_with("/0000000001.json");
    }));

    // Joined, it is a library of its own beside the earlier copy, all of it
    // sent again.
    QStringList refused;
    QObject::connect(&laptop.sync->link(), &seventhslide::link::Link::refused,
                     [&](const QString& why) { refused.push_back(why); });
    join(church, laptop, QStringLiteral("editor"));
    settle(church, laptop);
    CHECK(laptop.library_uid() == church.library_uid());
    CHECK(laptop.text("SELECT COUNT(*) FROM songs WHERE title = 'Never Synced'") == "1");
    const auto media = laptop.facade.open_library().registry()->active()->media_root();
    REQUIRE(wait_until([&] { return std::filesystem::exists(media / "images/ab12.png"); }));
    CHECK(refused.isEmpty());
    CHECK_THAT(laptop.words(), ContainsSubstring("The earlier copy of “Sunday Library” is still here."));
    CHECK(laptop.line().value(QStringLiteral("joinedAgain")).toBool());
    CHECK(std::filesystem::exists(laptop.root / "sync/members"));
    // Called something else, and after a restart, it says the same.
    REQUIRE(laptop.facade.libraries()->renameLibrary(laptop.id, QStringLiteral("Old one")).isEmpty());
    laptop.start();
    CHECK_THAT(laptop.words(), ContainsSubstring("The earlier copy of “Old one” is still here."));

    // It can be kept as a library of its own; no computer is to hear of it.
    REQUIRE(laptop.facade.libraries()->switchLibrary(laptop.id).isEmpty());
    REQUIRE(laptop.sync->stopSyncing(laptop.id).isEmpty());
    const auto stopped = laptop.await(QStringLiteral("stopSyncing"));
    CHECK(stopped.value(QStringLiteral("ok")).toBool());
    CHECK(stopped.value(QStringLiteral("heard")).toBool());
    CHECK_FALSE(laptop.sync->openLibrary().value(QStringLiteral("synced")).toBool());
    CHECK(laptop.library_uid() != old_uid);
}

namespace {

/// Make ``copy``, of a library an earlier version shared, one that never
/// synced, with that library's id. The id.
std::string never_synced(const std::filesystem::path& copy)
{
    std::filesystem::remove_all(seventhslide::library::sync_root(copy));
    auto db = seventhslide::db::Database::open_file(seventhslide::library::database_file(copy));
    const auto uid = seventhslide::db::library_uid(db);
    seventhslide::db::SyncBookkeeping book(db);
    book.start_afresh();
    REQUIRE_FALSE(book.synced_before());
    db.exec("UPDATE library_meta SET value = '" + uid + "' WHERE key = '"
            + std::string(seventhslide::db::k_library_uid_key) + "'");
    REQUIRE(seventhslide::db::library_uid(db) == uid);
    return uid;
}

}  // namespace

TEST_CASE("Two copies of a library an earlier version shared are each put online or not by themselves", "[syncapp]")
{
    Updated laptop(QStringLiteral("Laptop"), "editor");
    const auto copy = laptop.dir.path / "copy";
    seventhslide::test::unpack_beta4("editor", copy);
    // One of the two, never synced itself, has the other's id all the same.
    const bool plain = GENERATE(false, true);
    CAPTURE(plain);
    if (plain) {
        never_synced(copy);
    }
    REQUIRE(laptop.facade.libraries()->attachLibrary(QString::fromStdString(copy.string()), QStringLiteral("Copy"))
                .isEmpty());
    REQUIRE(laptop.sync->libraryStates().size() == (plain ? 1 : 2));
    CHECK(laptop.line().value(QStringLiteral("state")).toString() == QStringLiteral("earlier"));
    QString other;
    for (const auto& entry : laptop.facade.open_library().registry()->entries()) {
        if (entry.name == "Copy") {
            other = QString::fromStdString(entry.id);
        }
    }

    REQUIRE(laptop.facade.libraries()->switchLibrary(other).isEmpty());
    laptop.done(laptop.sync->putOnline(k_password), QStringLiteral("putOnline"));
    CHECK(laptop.line().value(QStringLiteral("state")).toString() == QStringLiteral("earlier"));
    CHECK(laptop.as_it_is() == laptop.before);
    // Started again too, with a library id of its own.
    laptop.start();
    REQUIRE(laptop.sync->open_sync() != nullptr);
    auto db = seventhslide::db::Database::open_file(seventhslide::library::database_file(laptop.root));
    CHECK(laptop.library_uid() != seventhslide::db::library_uid(db));
}

TEST_CASE("A copy an earlier version shared, listed beside the synced library with its id, leaves that one syncing",
          "[syncapp]")
{
    AppComputer laptop(QStringLiteral("Laptop"));
    const auto attach = [&](const std::filesystem::path& root, const QString& name) {
        REQUIRE(laptop.facade.libraries()->attachLibrary(QString::fromStdString(root.string()), name).isEmpty());
        for (const auto& entry : laptop.facade.open_library().registry()->entries()) {
            if (entry.name == name.toStdString()) {
                return QString::fromStdString(entry.id);
            }
        }
        return QString();
    };
    seventhslide::test::unpack_beta4("editor", laptop.dir.path / "plain");
    const auto uid = never_synced(laptop.dir.path / "plain");
    const auto plain = attach(laptop.dir.path / "plain", QStringLiteral("Plain"));
    REQUIRE(laptop.facade.libraries()->switchLibrary(plain).isEmpty());
    laptop.done(laptop.sync->putOnline(k_password), QStringLiteral("putOnline"));
    REQUIRE(laptop.sync->open_sync()->uid() == uid);

    seventhslide::test::unpack_beta4("editor", laptop.dir.path / "earlier");
    const auto earlier = attach(laptop.dir.path / "earlier", QStringLiteral("Earlier"));
    CHECK(laptop.state_of(earlier) == QStringLiteral("earlier"));
    CHECK(laptop.sync->node().library(uid) == laptop.sync->open_sync());
    laptop.done(laptop.sync->stopSyncing(earlier), QStringLiteral("stopSyncing"));
    CHECK(laptop.state_of(earlier).isEmpty());
    CHECK(laptop.sync->node().library(uid) != nullptr);
    laptop.start();
    REQUIRE(laptop.sync->open_sync() != nullptr);
    CHECK(laptop.sync->open_sync()->uid() == uid);
}

TEST_CASE("A viewer's copy an earlier version shared can be changed once it stops syncing", "[syncapp]")
{
    Updated stage(QStringLiteral("Stage display"), "viewer");
    REQUIRE(stage.facade.libraries()->switchLibrary(stage.id).isEmpty());
    REQUIRE(stage.facade.readOnly());
    stage.done(stage.sync->stopSyncing(stage.id), QStringLiteral("stopSyncing"));
    CHECK_FALSE(stage.facade.readOnly());
    CHECK(stage.text("SELECT COUNT(*) FROM songs WHERE title = 'Amazing Grace'") == "1");
}

TEST_CASE("A join that fails leaves no library behind, nor its folder", "[syncapp]")
{
    AppComputer laptop(QStringLiteral("Laptop"));
    const auto libraries = laptop.dir.path / std::string(seventhslide::library::k_libraries_dirname);
    const auto folders = [&] {
        std::set<std::string> out;
        for (const auto& entry : std::filesystem::directory_iterator(libraries)) {
            out.insert(entry.path().filename().string());
        }
        return out;
    };
    const auto before = folders();
    const auto listed = laptop.facade.libraries()->libraries();
    seventhslide::sync::Invite invite;
    invite.library = "0123456789abcdef0123456789abcdef";
    invite.expires = "2999-01-01T00:00:00Z";
    invite.id = "0000000000000000";
    invite.founding = std::string(64, '0');
    invite.name = "Kids";
    const auto admin = seventhslide::crypto::SigningKey::generate();

    SECTION("this computer's id in it could not be kept")
    {
        // Nothing can be written in place of a folder that holds something.
        const auto file = laptop.facade.open_library().machine_store()->file();
        std::filesystem::remove(file);
        std::filesystem::create_directories(file / "kept");
        const auto why = laptop.sync->joinLibrary(QString::fromStdString(seventhslide::sync::invite_code(invite, admin)));
        CHECK_THAT(why.toStdString(), ContainsSubstring("could not be saved"));
    }
    SECTION("its join entry could not be written")
    {
        // One that names this many entries is larger than any entry may be.
        for (int n = 0; n < 8000; ++n) {
            invite.seen.push_back(QStringLiteral("%1").arg(n, 64, 16, QLatin1Char('0')).toStdString());
        }
        REQUIRE(laptop.sync->joinLibrary(QString::fromStdString(seventhslide::sync::invite_code(invite, admin))).isEmpty());
        const auto joined = laptop.await(QStringLiteral("join"));
        CHECK_FALSE(joined.value(QStringLiteral("ok")).toBool());
        CHECK_THAT(joined.value(QStringLiteral("error")).toString().toStdString(),
                   ContainsSubstring("larger than any is"));
    }
    CHECK(folders() == before);
    CHECK(laptop.facade.libraries()->libraries() == listed);
}

TEST_CASE("A join goes on until the computer the invite came from is reached, through a restart",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto code = church.invite_code(QStringLiteral("editor"));
    const auto port = church.sync->node().port();
    church.sync.reset();  // the church PC is switched off

    const auto id = laptop.begin_join(code);
    run_events_for(1500);
    CHECK(laptop.state_of(id) == QStringLiteral("waiting"));
    // Not here yet: it cannot be opened, so nothing of the laptop's own goes
    // into it.
    CHECK_THAT(laptop.facade.libraries()->switchLibrary(id).toStdString(), ContainsSubstring("on its way"));

    // The laptop restarts, then the church PC comes back where it was.
    laptop.start();
    REQUIRE(arriving(laptop, id));
    church.start(port);
    REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("uptodate"); }, 60000));
    REQUIRE(wait_until([&] { return !arriving(laptop, id); }));
    REQUIRE(laptop.facade.libraries()->switchLibrary(id).isEmpty());
    settle(church, laptop);
    seventhslide::test::check_same_records(laptop.db(), church.db());
}

TEST_CASE("A join cut off as the library's list came goes on after a restart, or says that its invite ran out",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto uid = church.library_uid();
    const auto at_church = seventhslide::library::sync_root(church.sync->open_sync()->root());
    const bool runs_out = GENERATE(false, true);
    auto code = church.invite_code(QStringLiteral("editor"));
    const auto expires = QDateTime::currentDateTimeUtc().addMSecs(seventhslide::test::scaled(5000));
    if (runs_out) {
        const seventhslide::sync::Identity me{q_machine(church).toStdString(), "Church PC",
                                              seventhslide::library::load_computer_key(church.dir.path)};
        seventhslide::test::MemberLog log(church.sync->open_sync()->store(), me, uid);
        const auto admin = log.unlock_admin(k_password);
        REQUIRE(admin);
        const auto until = expires.toString(QStringLiteral("yyyy-MM-dd'T'HH:mm:ss'Z'")).toStdString();
        code = QString::fromStdString(log.invite(seventhslide::sync::Role::Editor, until, *admin));
    }
    const auto port = church.sync->node().port();
    church.sync.reset();
    const auto id = laptop.begin_join(code);
    const auto addresses = laptop.dir.path / "sync_addresses.json";
    const auto machine = laptop.sync->node().library(uid)->machine();
    const auto noted = [&] {
        std::ifstream in(addresses);
        return std::string(std::istreambuf_iterator<char>(in), {}).find(machine) != std::string::npos;
    };
    REQUIRE(wait_until(noted));

    // The list came, and the connection ended before the church had the laptop's join.
    laptop.sync.reset();
    const auto root = laptop.facade.open_library().registry()->find(id.toStdString())->root;
    seventhslide::sync::FolderStore from(at_church);
    seventhslide::sync::FolderStore to(seventhslide::library::sync_root(root));
    seventhslide::test::copy_member_entries(from, to);
    laptop.start();
    if (!runs_out) {
        church.start(port);
        REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("uptodate"); }, long_wait()));
        REQUIRE(wait_until([&] { return laptop.facade.libraries()->switchLibrary(id).isEmpty(); }));
        settle(church, laptop);
        const auto list = church.sync->open_sync()->files().view()->members;
        CHECK(list.known().find(q_machine(laptop).toStdString()) != nullptr);
        seventhslide::test::check_same_records(laptop.db(), church.db());
        return;
    }
    REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("waiting"); }));
    REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("problem"); }));
    const auto state = laptop.sync->libraryStates().value(id).toMap();
    CHECK(state.value(QStringLiteral("text")).toString()
          == QStringLiteral("The invite ran out before the library could be reached. Remove this library here, and "
                            "ask for a new invite."));
    CHECK(state.value(QStringLiteral("trouble")).toBool());
    CHECK(laptop.sync->node().status()["libraries"][0]["standing"] == "ran_out");
    // Where it cannot be told whether it was let in, it waits for the others.
    laptop.sync.reset();
    std::filesystem::remove(addresses);
    laptop.start();
    REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("waiting"); }));
    // The church is there, and does not know this one.
    church.start(port);
    const auto key = seventhslide::library::load_computer_key(church.dir.path).public_key();
    laptop.sync->node().reach().set_typed_addresses(key.fingerprint(), {"127.0.0.1:" + std::to_string(port)});
    REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("problem"); }, long_wait()));
    CHECK(laptop.sync->libraryStates().value(id).toMap().value(QStringLiteral("text")).toString()
          == QStringLiteral("The other computers don’t share this library with this one: they haven’t heard that it "
                            "joined, or it was removed. Connect every computer of the library. If that doesn’t "
                            "help, remove this library here, and ask for a new invite."));
    const auto standing = [&] { return laptop.sync->node().status()["libraries"][0]["standing"]; };
    CHECK(standing() == "left_out");
    // Connected for a library they do share, it is said on.
    const seventhslide::test::TempDir second;
    const std::string school(32, 'e');
    const seventhslide::sync::Identity founder{"church", "Church PC",
                                               seventhslide::library::load_computer_key(church.dir.path)};
    const auto theirs = std::make_shared<seventhslide::sync::FolderStore>(second.path / "church" / "sync");
    const auto ours = std::make_shared<seventhslide::sync::FolderStore>(second.path / "laptop" / "sync");
    seventhslide::test::MemberLog log(*theirs, founder, school);
    const auto founded = log.found(k_password, seventhslide::crypto::k_box_params_quick);
    const auto invite = seventhslide::sync::read_invite(
        log.invite(seventhslide::sync::Role::Editor, "2099-01-01T00:00:00Z", founded.admin));
    const auto own = seventhslide::library::load_computer_key(laptop.dir.path);
    const seventhslide::sync::Identity joiner{
        seventhslide::sync::joined_id(invite.invite.proof, own.public_key()), "Laptop", own};
    seventhslide::test::copy_member_entries(*theirs, *ours);
    seventhslide::test::MemberLog(*ours, joiner, school).join(invite);
    seventhslide::test::copy_member_entries(*ours, *theirs);
    // Started again, it does not know yet that the church leaves it out.
    laptop.start();
    church.sync->link().add_library({school, founder.machine, theirs, second.path / "church" / "media", {}, {}, {}});
    laptop.sync->link().add_library({school, joiner.machine, ours, second.path / "laptop" / "media", {}, {}, {}});
    laptop.sync->node().reach().set_typed_addresses(key.fingerprint(), {"127.0.0.1:" + std::to_string(port)});
    REQUIRE(wait_until([&] {
        const auto peers = laptop.sync->link().peers();
        return std::ranges::any_of(peers, [&](const auto* peer) { return peer->told(school); });
    }, long_wait()));
    laptop.sync->node().reach().check();  // its join is offered over that connection
    settle(church, laptop);
    CHECK(wait_until([&] { return standing() == "left_out"; }, long_wait()));
    laptop.sync->link().remove_library(school);
    // Another computer told the church.
    church.sync.reset();
    seventhslide::test::copy_member_entries(to, from);
    church.start(port);
    CHECK(wait_until([&] { return laptop.state_of(id) == QStringLiteral("uptodate"); }, long_wait()));
}

TEST_CASE("Where the founder lost its founding and another's join, both computers say why they do not sync", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    AppComputer office(QStringLiteral("Office PC"));
    join(church, office, QStringLiteral("editor"));
    settle(church, laptop);
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const auto at_church = seventhslide::library::sync_root(church.sync->open_sync()->root());
    const auto at_laptop = seventhslide::library::sync_root(laptop.sync->open_sync()->root());
    const auto joined = q_machine(laptop).toStdString();
    const auto port = church.sync->node().port();
    church.sync.reset();
    seventhslide::sync::FolderStore store(at_church);
    for (const auto& name : store.entries()) {
        if (name.machine == joined || name.sequence == 1) {
            store.set_aside_entry(name);
        }
    }
    church.start(port);
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")) == QStringLiteral("problem"); }));
    CHECK(church.state().value(QStringLiteral("text")).toString().toStdString()
          == "This computer has no place of its own in this synced library here: stop syncing it, then join it again by "
             "a new invite, or share it again if no other computer can invite.");

    const auto reach_from_laptop = [&](AppComputer& to) {
        laptop.sync->node().reach().set_typed_addresses(
            seventhslide::library::load_computer_key(to.dir.path).public_key().fingerprint(),
            {"127.0.0.1:" + std::to_string(to.sync->node().port())});
    };
    const auto connected = [&](AppComputer& to) {
        const auto key = seventhslide::library::load_computer_key(to.dir.path).public_key();
        return std::ranges::any_of(laptop.sync->link().peers(), [&](const auto* peer) {
            return peer->key() == key && peer->told(laptop.library_uid());
        });
    };
    // Not in the first minute.
    office.sync.reset();
    laptop.left_out_ms = 60000;
    laptop.start();
    const QSignalSpy left_out(&laptop.sync->link(), &seventhslide::link::Link::left_out);
    reach_from_laptop(church);
    REQUIRE(wait_until([&] { return !left_out.empty(); }, long_wait()));
    CHECK_FALSE(laptop.state().value(QStringLiteral("trouble")).toBool());
    // Nor while one that shares it is connected.
    office.start();
    laptop.left_out_ms = 1000;
    laptop.start();
    reach_from_laptop(office);
    REQUIRE(wait_until([&] { return laptop.sync->node().reach().left_out(joined) && connected(office); }, long_wait()));
    CHECK_FALSE(laptop.state().value(QStringLiteral("trouble")).toBool());
    CHECK(laptop.sync->node().status()["libraries"][0]["standing"] == "member");
    office.sync.reset();
    REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("problem"); }, long_wait()));
    CHECK(laptop.state().value(QStringLiteral("trouble")).toBool());
    CHECK(laptop.state().value(QStringLiteral("text")).toString()
          == QStringLiteral("The other computers don’t share this library with this one: they haven’t heard that it "
                            "joined, or it was removed. Connect every computer of the library. If that doesn’t help, "
                            "stop syncing this library here, then join again with a new invite. Your copy stays here "
                            "as a library of its own."));
    CHECK(laptop.sync->node().status()["libraries"][0]["standing"] == "left_out");
    // Its disk put right, the church shares it again.
    church.sync.reset();
    seventhslide::sync::FolderStore from(at_laptop);
    seventhslide::test::copy_member_entries(from, store);
    church.start(port);
    CHECK(wait_until([&] { return laptop.state_of(id) == QStringLiteral("uptodate"); }, long_wait()));
}

TEST_CASE("A library part of whose list of computers is lost stops syncing here, and can be shared again", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    REQUIRE(laptop.sync->setComputerName(QStringLiteral("Laptop at home")).isEmpty());
    settle(church, laptop);
    const auto id = church.facade.libraries()->activeLibraryId();
    const auto uid = church.library_uid();
    const auto at_church = seventhslide::library::sync_root(church.sync->open_sync()->root());
    const auto joined = q_machine(laptop).toStdString();
    laptop.sync.reset();
    church.sync.reset();
    seventhslide::sync::FolderStore store(at_church);
    for (const auto& name : store.entries()) {
        if (name.machine == joined && name.sequence == 1) {
            store.set_aside_entry(name);
        }
    }
    church.start();
    const auto text = [&] { return church.state().value(QStringLiteral("text")).toString().toStdString(); };
    REQUIRE(wait_until([&] { return church.state_of(id) == QStringLiteral("problem"); }));
    CHECK(text()
          == "Part of this library's list of computers is missing on this computer. Nothing of the library syncs until "
             "it has come from another computer. If it doesn't come, stop syncing the library here, then join again "
             "with a new invite, or share it again if no other computer can invite.");

    // Not while the list cannot be read: it may be whole, and this computer's leave can go on it then.
    move_folder(at_church / "members", church.dir.path / "members");
    write_file_bytes(at_church / "members", "");
    REQUIRE(church.sync->stopSyncing(id).isEmpty());
    const auto refused = church.await(QStringLiteral("stopSyncing"));
    CHECK_FALSE(refused.value(QStringLiteral("ok")).toBool());
    CHECK_THAT(refused.value(QStringLiteral("error")).toString().toStdString(), ContainsSubstring("before then"));
    std::filesystem::remove(at_church / "members");
    move_folder(church.dir.path / "members", at_church / "members");

    const auto songs = church.text("SELECT group_concat(title || lyrics) FROM songs");
    const auto items = church.text("SELECT group_concat(data) FROM service_items");
    REQUIRE(church.sync->stopSyncing(id).isEmpty());
    const auto stopped = church.await(QStringLiteral("stopSyncing"));
    INFO(stopped.value(QStringLiteral("error")).toString().toStdString());
    REQUIRE(stopped.value(QStringLiteral("ok")).toBool());
    CHECK_FALSE(stopped.value(QStringLiteral("heard")).toBool());
    CHECK_FALSE(church.sync->openLibrary().value(QStringLiteral("synced")).toBool());
    CHECK(church.facade.libraries()->activeLibraryId() == id);
    CHECK(church.text("SELECT group_concat(title || lyrics) FROM songs") == songs);
    CHECK(church.text("SELECT group_concat(data) FROM service_items") == items);

    church.done(church.sync->putOnline(k_password), QStringLiteral("putOnline"));
    CHECK(church.library_uid() != uid);
    AppComputer office(QStringLiteral("Office PC"));
    join(church, office, QStringLiteral("editor"));
    settle(church, office);
    seventhslide::test::check_same_records(office.db(), church.db());
}

TEST_CASE("One that joined through a computer that is gone since is let in by the computer that invited it",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer office(QStringLiteral("Office PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    join(church, office, QStringLiteral("editor"));
    const auto port = church.sync->link().port();
    for (auto* computer : {&church, &office}) {
        computer->sync->node().set_addresses({"127.0.0.1:" + std::to_string(computer->sync->link().port())});
        REQUIRE(wait_until([&] {
            const auto list = church.sync->open_sync()->members();
            const auto* member = list ? list->find(computer->sync->open_sync()->machine()) : nullptr;
            return member != nullptr && !member->addresses.empty();
        }));
    }
    const auto code = church.invite_code(QStringLiteral("editor"));
    settle(church, office);
    // Off while the laptop joins; the office goes for good before it is on again.
    church.sync.reset();
    const auto joined = laptop.begin_join(code);
    REQUIRE(wait_until([&] { return laptop.facade.libraries()->switchLibrary(joined).isEmpty(); }, long_wait()));
    settle(office, laptop);
    laptop.sync->node().reach().check();  // that the office has it is known from here on
    office.sync.reset();
    laptop.db().exec("INSERT INTO songs (title, lyrics) VALUES ('Written meanwhile', '[V1]\nline')");
    laptop.facade.refresh_library();
    church.start(port);
    const bool came = wait_until(
        [&] { return church.text("SELECT COUNT(*) FROM songs WHERE title = 'Written meanwhile'") == "1"; },
        long_wait());
    CHECK(came);
}

TEST_CASE("A joined library is not taken for all here in a pause while a sync waits for its end", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto uid = church.library_uid();
    const auto code = church.invite_code(QStringLiteral("editor"));
    const auto port = church.sync->node().port();
    church.sync.reset();
    const auto id = laptop.begin_join(code);
    auto& node = laptop.sync->node();
    auto* lib = node.library(uid);
    // The pause begins as the last of it is in, and something more is to be synced.
    bool paused = false;
    const auto pause = QObject::connect(lib, &seventhslide::link::LibrarySync::reportChanged, lib, [&] {
        const auto report = lib->report();
        if (!paused && report.arrived && report.settled && !lib->busy() && node.link().has_all_of(uid)) {
            paused = true;
            node.set_paused(true);
            lib->sync_now();
        }
    });
    church.start(port);
    REQUIRE(wait_until([&] { return paused; }, long_wait()));
    QObject::disconnect(pause);
    CHECK(lib->put_off());
    CHECK_FALSE(lib->busy());
    CHECK_FALSE(laptop.facade.libraries()->switchLibrary(id).isEmpty());
    CHECK(arriving(laptop, id));
    node.set_paused(false);
    REQUIRE(wait_until([&] { return !arriving(laptop, id); }, long_wait()));
    CHECK(laptop.facade.libraries()->switchLibrary(id).isEmpty());
}

TEST_CASE("A library being joined shows in the bar's list of work, its row in Settings says it is on its way, "
          "and nothing opens it once it has come",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    put_online(church);
    const auto name = church.facade.libraries()->activeLibraryName();
    const auto code = church.invite_code(QStringLiteral("editor"));
    const auto port = church.sync->node().port();
    church.sync.reset();  // the church PC is switched off: the join waits for it

    seventhslide::test::OperatorUi ui(laptop.facade, QStringLiteral("songs"), laptop.sync.get());
    REQUIRE(ui.window() != nullptr);
    QObject* bar = ui.find_component("AppBar");
    REQUIRE(bar != nullptr);
    auto* button = ui.window()->findChild<QQuickItem*>(QStringLiteral("jobsButton"));
    REQUIRE(button != nullptr);
    const auto words = [&] {
        QStringList out;
        for (const auto* item : button->findChildren<QQuickItem*>()) {
            if (item->inherits("QQuickText")) {
                out << item->property("text").toString();
            }
        }
        return out;
    };
    const auto own = laptop.facade.libraries()->activeLibraryId();
    CHECK_FALSE(button->isVisible());

    const auto id = laptop.begin_join(code);

    // In the bar: the ring, what it is, and in its list the library by name,
    // with how it is getting on.
    REQUIRE(wait_until([&] { return button->isVisible(); }));
    CHECK(words().contains(QStringLiteral("Joining a library")));
    const auto join_row = [&] {
        const auto joins = bar->property("joins").toList();
        return joins.size() == 1 ? joins.front().toMap() : QVariantMap();
    };
    REQUIRE(wait_until([&] {
        return join_row().value(QStringLiteral("note")).toString()
               == QStringLiteral("Waiting for another computer that shares this library. Open SeventhSlide there. The "
                                 "library can be opened here after that.");
    }));
    CHECK(join_row().value(QStringLiteral("title")).toString() == name);
    CHECK_FALSE(join_row().value(QStringLiteral("trouble")).toBool());

    // Its row in Libraries & Profiles says only that it is on its way.
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    REQUIRE(QMetaObject::invokeMethod(dialog, "openPage", Q_ARG(QVariant, QStringLiteral("library"))));
    auto* panel = qobject_cast<QQuickItem*>(ui.built_component("SettingsLibraryPanel"));
    REQUIRE(panel != nullptr);
    const auto subtitle = [&] {
        for (auto* row : seventhslide::test::visible_qml_items_of(panel, "PickRow")) {
            if (row->property("rowId").toString() == id) {
                return row->property("subtitle").toString();
            }
        }
        return QString();
    };
    REQUIRE(wait_until([&] { return subtitle() == QStringLiteral("On its way"); }));

    // The church PC comes back: all of it comes, its row in the bar goes, and
    // the laptop's own library stays open.
    church.start(port);
    REQUIRE(wait_until([&] { return !button->isVisible(); }, 60000));
    CHECK_FALSE(arriving(laptop, id));
    CHECK_FALSE(subtitle().isEmpty());
    CHECK(subtitle() != QStringLiteral("On its way"));
    CHECK(laptop.facade.libraries()->activeLibraryId() == own);
    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("Stopping says when it could not be done, and when no other computer heard", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const std::filesystem::path root = laptop.facade.libraries()->active_library_path().toStdString();
    church.sync.reset();  // no one to hear the laptop leave

#ifndef _WIN32
    // The library's folder cannot be written to: its sync folder stays.
    std::filesystem::permissions(root, std::filesystem::perms::owner_write, std::filesystem::perm_options::remove);
    REQUIRE(laptop.sync->stopSyncing(id).isEmpty());
    const auto refused = laptop.await(QStringLiteral("stopSyncing"));
    std::filesystem::permissions(root, std::filesystem::perms::owner_write, std::filesystem::perm_options::add);
    CHECK_FALSE(refused.value(QStringLiteral("ok")).toBool());
    CHECK_THAT(refused.value(QStringLiteral("error")).toString().toStdString(),
               ContainsSubstring("could not be moved aside"));
    // Still synced here, with this computer off the list: it can be tried again.
    REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("removed"); }, 5000));
#endif

    REQUIRE(laptop.sync->stopSyncing(id).isEmpty());
    const auto stopped = laptop.await(QStringLiteral("stopSyncing"));
    REQUIRE(stopped.value(QStringLiteral("ok")).toBool());
    CHECK_FALSE(stopped.value(QStringLiteral("heard")).toBool());
    CHECK_FALSE(laptop.sync->openLibrary().value(QStringLiteral("synced")).toBool());
    CHECK(laptop.library_uid() != church.library_uid());
}

TEST_CASE("The Sync page's password cards hand on what was typed", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    fill(church.db());
    seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
    REQUIRE(ui.window() != nullptr);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    REQUIRE(QMetaObject::invokeMethod(dialog, "openPage", Q_ARG(QVariant, QStringLiteral("sync"))));
    QObject* page = ui.find_component("SettingsSyncState");
    REQUIRE(page != nullptr);
    const auto input_of = [](QObject* field) {
        QQuickItem* input = nullptr;
        for (QQuickItem* child : qobject_cast<QQuickItem*>(field)->childItems()) {
            if (child->inherits("QQuickTextInput")) {
                input = child;
            }
        }
        REQUIRE(input != nullptr);
        return input;
    };

    constexpr int k_hidden = 2;  // TextInput.Password
    // Put online: the new password, twice.
    REQUIRE(QMetaObject::invokeMethod(page, "putOnline"));
    QObject* card = seventhslide::test::open_dialog(ui.window(), "AppDialog");
    REQUIRE(card != nullptr);
    // Typed into each field's input, as a person does, then the field left:
    // what was typed must stay there (the field puts its own text back when
    // it loses the focus).
    int typed = 0;
    for (QObject* field : card->findChildren<QObject*>()) {
        if (QString::fromLatin1(field->metaObject()->className()).startsWith(QStringLiteral("DialogField_QMLTYPE_"))
            && field->property("password").toBool()) {
            QQuickItem* input = input_of(field);
            input->forceActiveFocus();
            CHECK(input->property("echoMode").toInt() == k_hidden);  // while it is typed, too
            input->setProperty("text", QString::fromLatin1(k_password));
            input->setFocus(false);
            CHECK(input->property("text").toString() == QString::fromLatin1(k_password));
            ++typed;
        }
    }
    REQUIRE(typed == 2);
    REQUIRE(QMetaObject::invokeMethod(card, "submit"));
    REQUIRE(church.await(QStringLiteral("putOnline")).value(QStringLiteral("ok")).toBool());
    run_events_for(100);
    for (QObject* field : card->findChildren<QObject*>()) {
        if (field->property("password").toBool()) {
            CHECK(field->property("text").toString().isEmpty());  // not kept once closed
        }
    }

    // Changed: the current password hidden as the new ones are; a recovery
    // code, read off paper, not.
    for (const auto& [ask, plain] : {std::pair{"changePassword", 0}, std::pair{"recoverPassword", 1}}) {
        INFO(ask);
        REQUIRE(QMetaObject::invokeMethod(page, ask));
        int shown = 0;
        for (QObject* field : card->findChildren<QObject*>()) {
            if (QString::fromLatin1(field->metaObject()->className()).startsWith(QStringLiteral("DialogField_QMLTYPE_"))) {
                shown += input_of(field)->property("echoMode").toInt() == k_hidden ? 0 : 1;
            }
        }
        CHECK(shown == plain);
        REQUIRE(QMetaObject::invokeMethod(card, "close"));
    }

    // An invite: the admin password.
    REQUIRE(QMetaObject::invokeMethod(page, "invite", Q_ARG(QVariant, QStringLiteral("viewer"))));
    QObject* prompt = seventhslide::test::open_dialog(ui.window(), "AppPromptDialog");
    REQUIRE(prompt != nullptr);
    CHECK(prompt->property("password").toBool());
    prompt->setProperty("value", QString::fromLatin1(k_password));
    REQUIRE(QMetaObject::invokeMethod(prompt, "submit"));
    const auto invite = church.await(QStringLiteral("invite"));
    CHECK(invite.value(QStringLiteral("ok")).toBool());
    CHECK(invite.value(QStringLiteral("error")).toString().isEmpty());
    run_events_for(100);
    CHECK(prompt->property("value").toString().isEmpty());
    CHECK(ui.warnings().empty());
}

TEST_CASE("An invite pasted to join a library is kept no longer than its card is open", "[syncapp]")
{
    AppComputer laptop(QStringLiteral("Laptop"));
    seventhslide::test::OperatorUi ui(laptop.facade, QStringLiteral("songs"), laptop.sync.get());
    REQUIRE(ui.window() != nullptr);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    REQUIRE(QMetaObject::invokeMethod(dialog, "openPage", Q_ARG(QVariant, QStringLiteral("library"))));
    QObject* page = ui.find_component("SettingsLibraryState");
    REQUIRE(page != nullptr);
    seventhslide::sync::Invite invite;
    invite.library = "0123456789abcdef0123456789abcdef";
    invite.expires = "2001-01-01T00:00:00Z";
    invite.id = "0000000000000000";
    invite.founding = std::string(64, '0');
    invite.name = "Kids";
    const auto code =
        QString::fromStdString(seventhslide::sync::invite_code(invite, seventhslide::crypto::SigningKey::generate()));
    const auto pasted = [&] {
        REQUIRE(QMetaObject::invokeMethod(page, "askJoinLibrary"));
        page->setProperty("inviteCode", code);
        return seventhslide::test::open_dialog(ui.window(), "AppDialog");
    };
    const auto forgotten = [&] { return page->property("inviteCode").toString().isEmpty(); };

    QObject* card = pasted();
    REQUIRE(card != nullptr);
    REQUIRE(QMetaObject::invokeMethod(card, "close"));
    CHECK(wait_until(forgotten));

    // Refused: the code is read before it is forgotten.
    REQUIRE(pasted() == card);
    REQUIRE(QMetaObject::invokeMethod(card, "submit"));
    CHECK(dialog->property("errorText").toString() == QStringLiteral("This invite has expired. Ask for a new one."));
    CHECK(wait_until(forgotten));
    CHECK(ui.warnings().empty());
}

TEST_CASE("The Sync page's address controls and Edit card do what they say", "[syncapp]")
{
    Joined pair(QStringLiteral("viewer"));
    auto& [church, laptop] = pair;
    seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
    REQUIRE(ui.window() != nullptr);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    REQUIRE(dialog != nullptr);
    REQUIRE(QMetaObject::invokeMethod(dialog, "openPage", Q_ARG(QVariant, QStringLiteral("sync"))));
    QObject* page = ui.find_component("SettingsSyncState");
    REQUIRE(page != nullptr);
    const auto open_prompt = [&] { return seventhslide::test::open_dialog(ui.window(), "AppPromptDialog"); };
    const auto answer = [&](const QString& value) {
        QObject* prompt = open_prompt();
        REQUIRE(prompt != nullptr);
        prompt->setProperty("value", value);
        REQUIRE(QMetaObject::invokeMethod(prompt, "submit"));
    };
    const auto computer = [&](const QString& machine) {
        for (const auto& c : church.sync->openLibrary().value(QStringLiteral("computers")).toList()) {
            if (c.toMap().value(QStringLiteral("machine")).toString() == machine) {
                return c.toMap();
            }
        }
        return QVariantMap{};
    };
    const auto machine = q_machine(laptop);

    // Its own address and port; what will not do is said.
    QSignalSpy reported(page, SIGNAL(reported(QString)));
    REQUIRE(QMetaObject::invokeMethod(page, "setReachAddresses", Q_ARG(QVariant, QStringLiteral("slides.example.org"))));
    CHECK(church.sync->reachAddresses() == QStringList{QStringLiteral("slides.example.org")});
    REQUIRE(QMetaObject::invokeMethod(page, "setChosenPort", Q_ARG(QVariant, QStringLiteral("not a port"))));
    CHECK(reported.back().front().toString() == QStringLiteral("A port is a whole number from 1 to 65535."));
    CHECK(dialog->property("errorText") == reported.back().front());
    REQUIRE(QMetaObject::invokeMethod(page, "setChosenPort", Q_ARG(QVariant, QStringLiteral("9001"))));
    CHECK(church.sync->chosenPort() == 9001);
    CHECK(church.sync->portPending());
    // Put right, it is said no more.
    CHECK(dialog->property("errorText").toString().isEmpty());
    // A size limit that is none is said before the password is asked for.
    REQUIRE(QMetaObject::invokeMethod(page, "setLimit", Q_ARG(QVariant, QStringLiteral("lots"))));
    CHECK_FALSE(dialog->property("errorText").toString().isEmpty());
    CHECK(open_prompt() == nullptr);
    // Leaving a field as it was clears no error but its own.
    const auto limit_error = dialog->property("errorText").toString();
    int left = 0;
    for (QObject* field : ui.find_component("SettingsSyncPanel")->findChildren<QObject*>()) {
        if (QString::fromLatin1(field->metaObject()->className()).startsWith(QStringLiteral("DialogField_QMLTYPE_"))) {
            REQUIRE(QMetaObject::invokeMethod(field, "committed", Q_ARG(QString, field->property("text").toString())));
            ++left;
        }
    }
    CHECK(left == 5);  // the four settings, and the size limit
    CHECK(dialog->property("errorText").toString() == limit_error);
    REQUIRE(QMetaObject::invokeMethod(page, "setChosenPort", Q_ARG(QVariant, QStringLiteral("not a port"))));
    CHECK(dialog->property("errorText").toString() == QStringLiteral("A port is a whole number from 1 to 65535."));
    REQUIRE(QMetaObject::invokeMethod(page, "setUploadCap", Q_ARG(QVariant, church.sync->uploadCap())));
    CHECK_FALSE(dialog->property("errorText").toString().isEmpty());
    REQUIRE(QMetaObject::invokeMethod(page, "setChosenPort", Q_ARG(QVariant, QStringLiteral("9001"))));
    CHECK(dialog->property("errorText").toString().isEmpty());
    REQUIRE(QMetaObject::invokeMethod(page, "setLimit", Q_ARG(QVariant, QStringLiteral("lots"))));
    REQUIRE(QMetaObject::invokeMethod(page, "setLimit", Q_ARG(QVariant, QStringLiteral("0.5"))));
    CHECK(dialog->property("errorText").toString().isEmpty());
    answer(k_password);
    REQUIRE(church.await(QStringLiteral("limit")).value(QStringLiteral("ok")).toBool());
    CHECK(church.sync->openLibrary().value(QStringLiteral("sizeLimit")).toDouble() == 0.5e9);
    CHECK(church.sync->openLibrary().value(QStringLiteral("utilization")).toString().endsWith(
        QStringLiteral(" of %1 GB used").arg(QLocale().toString(0.5, 'f', 1))));

    // When each joined, for the Edit card to say.
    CHECK_FALSE(computer(machine).value(QStringLiteral("joined")).toString().isEmpty());

    // The Edit card: open for another computer, not for this one.
    const auto open_card = [&] { return seventhslide::test::open_dialog(ui.window(), "ComputerEditDialog"); };
    const auto strings = [](const QVariant& v) { return v.toStringList(); };
    const auto is_open = [](QObject* o) { return o->property("open").toBool(); };
    page->setProperty("selectedKey", q_machine(church));
    CHECK_FALSE(page->property("canEditSelected").toBool());
    page->setProperty("selectedKey", machine);
    REQUIRE(wait_until([&] { return page->property("canEditSelected").toBool(); }));
    /// The card opened afresh for the computer picked, as Edit… opens it.
    const auto fresh_card = [&]() -> QObject* {
        if (QObject* was = open_card()) {
            was->setProperty("open", false);
        }
        REQUIRE(QMetaObject::invokeMethod(page, "editSelected"));
        QObject* opened = open_card();
        REQUIRE(opened != nullptr);
        return opened;
    };
    QObject* card = fresh_card();
    CHECK(card->property("role").toString() == QStringLiteral("viewer"));
    CHECK(strings(card->property("typed")).isEmpty());

    // Under its name, when it joined, as the short date with the year in
    // full; the first computer founded it; nothing when its entry's time is
    // not one.
    {
        const QLocale locale;
        QString full_year = locale.dateFormat(QLocale::ShortFormat);
        full_year.replace(QRegularExpression(QStringLiteral("y+")), QStringLiteral("yyyy"));
        const auto date = [&](const QString& iso) {
            return locale.toString(QDateTime::fromString(iso, Qt::ISODate).toLocalTime().date(), full_year);
        };
        QVariantMap row = card->property("row").toMap();
        CHECK_FALSE(row.value(QStringLiteral("founded")).toBool());
        row[QStringLiteral("joined")] = QStringLiteral("2026-11-23T06:00:18Z");
        card->setProperty("row", row);
        CHECK(card->property("subtitle").toString()
              == QStringLiteral("Joined this library on ") + date(QStringLiteral("2026-11-23T06:00:18Z")));
        CHECK(card->property("subtitle").toString().contains(QStringLiteral("2026")));
        row[QStringLiteral("founded")] = true;
        card->setProperty("row", row);
        CHECK(card->property("subtitle").toString().startsWith(QStringLiteral("Founded this library on ")));
        row[QStringLiteral("joined")] = QStringLiteral("not a time");
        card->setProperty("row", row);
        CHECK(card->property("subtitle").toString().isEmpty());
    }

    // An address it was learned at is listed, and stays: picked, neither the
    // toolbar nor the keyboard takes it away. One added here, picked, the
    // same key takes away.
    {
        card = fresh_card();
        QVariantMap row = card->property("row").toMap();
        row[QStringLiteral("addresses")] = QStringList{QStringLiteral("192.168.1.42:8766")};
        card->setProperty("row", row);
        card->setProperty("typed", QStringList{QStringLiteral("stage.example.org:8766")});
        const auto rows = card->property("addressRows").toList();
        REQUIRE(rows.size() == 2);
        CHECK(rows.front().toMap().value(QStringLiteral("learned")).toBool());
        CHECK_FALSE(rows.back().toMap().value(QStringLiteral("learned")).toBool());
        card->setProperty("selectedAddress", QStringLiteral("192.168.1.42:8766"));
        CHECK_FALSE(card->property("canRemoveSelected").toBool());
        REQUIRE(QMetaObject::invokeMethod(card, "removeSelected"));
        QTest::keyClick(ui.window(), Qt::Key_Backspace);
        QTest::keyClick(ui.window(), Qt::Key_Delete);
        CHECK(card->property("addressRows").toList().size() == 2);
        CHECK(card->property("selectedAddress").toString() == QStringLiteral("192.168.1.42:8766"));
        card->setProperty("selectedAddress", QStringLiteral("stage.example.org:8766"));
        REQUIRE(card->property("canRemoveSelected").toBool());
        QTest::keyClick(ui.window(), Qt::Key_Backspace);
        CHECK(card->property("addressRows").toList().size() == 1);
        CHECK(strings(card->property("typed")).isEmpty());
    }

    // Closed unchanged, it closes at once; changed, each way of closing
    // (Escape, a click outside, Cancel) asks first, and Discard keeps nothing.
    {
        card = fresh_card();
        QObject* confirm = card->findChild<QObject*>(QStringLiteral("computerDiscardConfirm"));
        REQUIRE(confirm != nullptr);
        // The window's own Cancel, not the prompt's or the confirm's.
        QObject* shell = nullptr;
        for (QObject* child : card->children()) {
            if (QByteArray(child->metaObject()->className()).startsWith("WindowShell_QMLTYPE_")) {
                shell = child;
            }
        }
        REQUIRE(shell != nullptr);
        QQuickItem* cancel = nullptr;
        for (auto* item : shell->findChildren<QQuickItem*>()) {
            if (QByteArray(item->metaObject()->className()).startsWith("AppButton_QMLTYPE_")
                && item->property("label").toString() == QStringLiteral("Cancel")) {
                cancel = item;
            }
        }
        REQUIRE(cancel != nullptr);
        const auto click = [&](QPointF at) {
            QTest::mouseClick(ui.window(), Qt::LeftButton, {}, at.toPoint());
        };
        // Outside the window, over Settings; and the middle of Cancel.
        const QPointF outside(5, 5);
        const auto cancel_at = [&] { return cancel->mapToScene(QPointF(cancel->width() / 2, cancel->height() / 2)); };

        click(cancel_at());
        CHECK_FALSE(is_open(card));
        CHECK_FALSE(is_open(confirm));
        card = fresh_card();
        click(outside);
        CHECK_FALSE(is_open(card));
        CHECK_FALSE(is_open(confirm));

        card = fresh_card();
        card->setProperty("role", QStringLiteral("editor"));
        card->setProperty("typed", QStringList{QStringLiteral("stage.example.org:8766")});
        const std::vector<std::pair<const char*, std::function<void()>>> ways{
            {"Escape", [&] { QTest::keyClick(ui.window(), Qt::Key_Escape); }},
            {"a click outside", [&] { click(outside); }},
            {"Cancel", [&] { click(cancel_at()); }},
        };
        for (const auto& [way, close] : ways) {
            INFO(way);
            close();
            CHECK(is_open(card));
            CHECK(is_open(confirm));
            // Escape over the confirm closes it alone.
            QTest::keyClick(ui.window(), Qt::Key_Escape);
            CHECK_FALSE(is_open(confirm));
            CHECK(is_open(card));
        }
        // Discarded: closed, and nothing Save would set is set (a role
        // changed would have asked the password).
        REQUIRE(QMetaObject::invokeMethod(card, "requestCancel"));
        REQUIRE(is_open(confirm));
        REQUIRE(QMetaObject::invokeMethod(confirm, "submit"));
        CHECK_FALSE(is_open(card));
        CHECK(open_prompt() == nullptr);
        CHECK(computer(machine).value(QStringLiteral("role")).toString() == QStringLiteral("viewer"));
        CHECK(strings(computer(machine).value(QStringLiteral("typedAddresses"))).isEmpty());

        // Put back as it was, there is nothing to lose.
        card = fresh_card();
        card->setProperty("role", QStringLiteral("editor"));
        card->setProperty("role", QStringLiteral("viewer"));
        QVariant changed;
        REQUIRE(QMetaObject::invokeMethod(card, "hasChanges", Q_RETURN_ARG(QVariant, changed)));
        CHECK_FALSE(changed.toBool());
        // The admin key given to the viewer is one.
        card->setProperty("holds", true);
        REQUIRE(QMetaObject::invokeMethod(card, "hasChanges", Q_RETURN_ARG(QVariant, changed)));
        CHECK(changed.toBool());
    }

    // Closed, it hands the keys back to Settings, even when what held them
    // is gone (a row of the computers list, made again meanwhile): Escape
    // then reaches Settings.
    {
        card = fresh_card();
        card->setProperty("_restoreFocus", QVariant::fromValue<QObject*>(nullptr));
        REQUIRE(QMetaObject::invokeMethod(card, "requestCancel"));
        REQUIRE_FALSE(is_open(card));
        const auto* settings = qobject_cast<QQuickItem*>(dialog);
        REQUIRE(settings != nullptr);
        bool in_settings = false;
        for (auto* item = ui.window()->activeFocusItem(); item != nullptr; item = item->parentItem()) {
            in_settings = in_settings || item == settings;
        }
        CHECK(in_settings);
    }

    // Grown past the room it has, it scrolls; shrunk to fit again, the
    // scrollbar goes, with no margin left to scroll.
    {
        card = fresh_card();
        QObject* scroll = seventhslide::test::qml_object(card, "ScrollPage");
        REQUIRE(scroll != nullptr);
        QObject* bar = nullptr;
        for (QObject* o : card->findChildren<QObject*>()) {
            if (QByteArray(o->metaObject()->className()).startsWith("AppScrollBar_QMLTYPE_")
                && o->property("flick").value<QObject*>() == scroll) {
                bar = o;
            }
        }
        REQUIRE(bar != nullptr);
        // The bar follows what the page holds a moment after the card is laid
        // out, which on a busy computer can be well after it opens.
        CHECK(wait_until([&] { return !bar->property("barShown").toBool(); }, 5000));
        QStringList many;
        for (int i = 0; i < 60; ++i) {
            many.push_back(QStringLiteral("host%1.example.org:8766").arg(i));
        }
        card->setProperty("typed", many);
        REQUIRE(wait_until([&] { return bar->property("reservedWidth").toInt() > 0; }));
        CHECK(bar->property("overflowing").toBool());
        card->setProperty("typed", QStringList{});
        REQUIRE(wait_until([&] { return !bar->property("barShown").toBool(); }));
        CHECK(bar->property("reservedWidth").toInt() == 0);
        CHECK(scroll->property("bottomMargin").toReal() == 0);
    }

    // An address added, as Add… does: the prompt reads what is typed, and
    // Add is off while it will not do, saying why.
    card = fresh_card();
    REQUIRE(QMetaObject::invokeMethod(card, "askAddress", Q_ARG(QVariant, QString())));
    QObject* add = open_prompt();
    REQUIRE(add != nullptr);
    CHECK(add->property("title").toString() == QStringLiteral("Add an address"));
    CHECK_FALSE(add->property("acceptEnabled").toBool());
    add->setProperty("value", QStringLiteral("stage.example.org:notaport"));
    CHECK_FALSE(add->property("acceptEnabled").toBool());
    CHECK_FALSE(add->property("read").toMap().value(QStringLiteral("error")).toString().isEmpty());
    // Escape over the prompt closes it alone.
    QTest::keyClick(ui.window(), Qt::Key_Escape);
    CHECK(open_prompt() == nullptr);
    CHECK(is_open(card));
    CHECK(strings(card->property("typed")).isEmpty());
    REQUIRE(QMetaObject::invokeMethod(card, "askAddress", Q_ARG(QVariant, QString())));
    add = open_prompt();
    REQUIRE(add != nullptr);
    add->setProperty("value", QStringLiteral("stage.example.org"));
    REQUIRE(add->property("acceptEnabled").toBool());
    REQUIRE(QMetaObject::invokeMethod(add, "submit"));
    CHECK(open_prompt() == nullptr);
    CHECK(strings(card->property("typed")) == QStringList{QStringLiteral("stage.example.org:8766")});
    CHECK(card->property("selectedAddress").toString() == QStringLiteral("stage.example.org:8766"));
    // The same again will not do.
    REQUIRE(QMetaObject::invokeMethod(card, "askAddress", Q_ARG(QVariant, QStringLiteral("stage.example.org"))));
    add = open_prompt();
    REQUIRE(add != nullptr);
    CHECK_FALSE(add->property("acceptEnabled").toBool());
    CHECK(add->property("read").toMap().value(QStringLiteral("error")).toString().contains(QStringLiteral("added already")));
    REQUIRE(QMetaObject::invokeMethod(add, "close"));
    CHECK(is_open(card));
    CHECK(strings(card->property("typed")).size() == 1);

    // Set on Save, with no password, as the role is the same.
    REQUIRE(QMetaObject::invokeMethod(card, "submit"));
    CHECK(open_prompt() == nullptr);
    REQUIRE(wait_until([&] {
        return strings(computer(machine).value(QStringLiteral("typedAddresses")))
               == QStringList{QStringLiteral("stage.example.org:8766")};
    }));

    // Opened again, once the page has it, it shows what was added; the admin
    // key for the viewer, and the address taken away, on one Save: the
    // password for the key.
    REQUIRE(wait_until([&] {
        return strings(page->property("selectedComputer").toMap().value(QStringLiteral("typedAddresses")))
               == QStringList{QStringLiteral("stage.example.org:8766")};
    }));
    REQUIRE(QMetaObject::invokeMethod(page, "editSelected"));
    card = open_card();
    REQUIRE(card != nullptr);
    CHECK(strings(card->property("typed")) == QStringList{QStringLiteral("stage.example.org:8766")});
    CHECK_FALSE(card->property("holds").toBool());
    card->setProperty("holds", true);
    // Taken away as the keyboard does: picked, then Backspace (a Mac's Delete).
    card->setProperty("selectedAddress", QStringLiteral("stage.example.org:8766"));
    REQUIRE(card->property("canRemoveSelected").toBool());
    QTest::keyClick(ui.window(), Qt::Key_Backspace);
    CHECK(strings(card->property("typed")).isEmpty());
    REQUIRE(QMetaObject::invokeMethod(card, "submit"));
    REQUIRE(open_prompt() != nullptr);
    CHECK(open_prompt()->property("password").toBool());
    answer(QString::fromLatin1(k_password));
    REQUIRE(church.await(QStringLiteral("role")).value(QStringLiteral("ok")).toBool());
    REQUIRE(wait_until([&] { return computer(machine).value(QStringLiteral("holdsAdminKey")).toBool(); }));
    CHECK(strings(computer(machine).value(QStringLiteral("typedAddresses"))).isEmpty());

    // Made an editor, then a viewer again: a viewer without the admin key, as
    // the card shows it, unless it is asked for.
    const auto selected_role = [&] {
        return page->property("selectedComputer").toMap().value(QStringLiteral("role")).toString();
    };
    // Edit waits, as its button does, while the page is busy.
    const auto edit = [&] {
        REQUIRE(wait_until([&] { return !page->property("working").toBool(); }));
        REQUIRE(QMetaObject::invokeMethod(page, "editSelected"));
    };
    const auto make = [&](const QString& role) {
        edit();
        card = open_card();
        REQUIRE(card != nullptr);
        card->setProperty("role", role);
        REQUIRE(QMetaObject::invokeMethod(card, "submit"));
        answer(QString::fromLatin1(k_password));
        REQUIRE(church.await(QStringLiteral("role")).value(QStringLiteral("ok")).toBool());
        REQUIRE(wait_until([&] { return selected_role() == role; }));
    };
    make(QStringLiteral("editor"));
    edit();
    card = open_card();
    REQUIRE(card != nullptr);
    CHECK_FALSE(card->property("holds").toBool());
    card->setProperty("open", false);
    make(QStringLiteral("viewer"));
    CHECK_FALSE(computer(machine).value(QStringLiteral("holdsAdminKey")).toBool());

    // An invite: a row of its own, where Edit says where its computer is, no
    // password asked; then withdrawn, with the password.
    REQUIRE(QMetaObject::invokeMethod(page, "invite", Q_ARG(QVariant, QStringLiteral("viewer"))));
    answer(QString::fromLatin1(k_password));
    const auto made = church.await(QStringLiteral("invite"));
    REQUIRE(made.value(QStringLiteral("ok")).toBool());
    const auto id = QString::fromStdString(
        seventhslide::sync::read_invite(made.value(QStringLiteral("code")).toString().toStdString()).invite.id);
    wait_until([&] { return open_prompt() == nullptr; }, 1000);
    page->setProperty("selectedKey", QStringLiteral("invite:") + id);
    REQUIRE(wait_until([&] { return page->property("canEditSelected").toBool(); }));
    REQUIRE(QMetaObject::invokeMethod(page, "editSelected"));
    card = open_card();
    REQUIRE(card != nullptr);
    CHECK(card->property("invite").toBool());
    // When it expires: the short date with the year in full, a comma, then
    // the short time.
    {
        const QLocale locale;
        QString full_year = locale.dateFormat(QLocale::ShortFormat);
        full_year.replace(QRegularExpression(QStringLiteral("y+")), QStringLiteral("yyyy"));
        const auto expires = QDateTime::fromString(card->property("row").toMap().value(QStringLiteral("expires")).toString(),
                                                   Qt::ISODate)
                                 .toLocalTime();
        REQUIRE(expires.isValid());
        CHECK(card->property("subtitle").toString()
              == QStringLiteral("Invitation expires %1, %2")
                     .arg(locale.toString(expires.date(), full_year), locale.toString(expires.time(), QLocale::ShortFormat)));
    }
    card->setProperty("typed", QStringList{QStringLiteral("far.example.org:9000")});
    REQUIRE(QMetaObject::invokeMethod(card, "submit"));
    CHECK(open_prompt() == nullptr);
    CHECK(church.sync->node().reach().invite_addresses(church.sync->open_sync()->uid(), id.toStdString())
          == std::vector<std::string>{"far.example.org:9000"});

    REQUIRE(page->property("canRemoveSelected").toBool());
    REQUIRE(QMetaObject::invokeMethod(page, "removeSelected"));
    QObject* confirm = nullptr;
    for (QObject* o : ui.window()->findChildren<QObject*>()) {
        if (o->property("action").toString() == QStringLiteral("withdraw") && o->property("open").toBool()) {
            confirm = o;
        }
    }
    REQUIRE(confirm != nullptr);
    REQUIRE(QMetaObject::invokeMethod(confirm, "submit"));
    REQUIRE(open_prompt() != nullptr);
    answer(QString::fromLatin1(k_password));
    REQUIRE(church.await(QStringLiteral("withdraw")).value(QStringLiteral("ok")).toBool());
    REQUIRE(wait_until([&] { return !page->property("canEditSelected").toBool(); }));
    CHECK(ui.warnings().empty());
}

TEST_CASE("Media over the size limit: the import says so, and the library's state", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    put_online(church);
    // 1000 bytes.
    church.done(church.sync->admin()->setSizeLimit(QStringLiteral("0.000001"), k_password),
                QStringLiteral("limit"));
    REQUIRE(wait_until([&] { return church.sync->openLibrary().value(QStringLiteral("sizeLimit")).toDouble() == 1000; }));
    // Synced with it, so the import is held to it: what the sync last
    // measured is what an import is told of.
    church.sync->syncNow();
    REQUIRE(wait_until([&] { return church.sync->open_sync()->report().media.limit == 1000; },
                       seventhslide::test::scaled(20000)));

    const auto source = church.dir.path / "Prelude in G.mp3";
    std::ofstream(source, std::ios::binary) << std::string(5000, 'x');
    QSignalSpy told(church.facade.media(), &seventhslide::app::MediaController::errorOccurred);
    QSignalSpy finished(church.facade.media(), &seventhslide::app::MediaController::importFinished);
    church.facade.media()->import_files(seventhslide::db::MediaKind::Audio,
                                       {QString::fromStdString(source.string())}, -1);
    REQUIRE(wait_until([&] { return finished.size() == 1; }));
    REQUIRE(told.size() == 1);
    CHECK_THAT(told.front().front().toString().toStdString(), ContainsSubstring("“Prelude in G.mp3” is imported"));
    CHECK_THAT(told.front().front().toString().toStdString(), ContainsSubstring("won't sync"));

    // Once synced, the library says what does not.
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() == QStringLiteral("full"); }));
    CHECK_THAT(church.state().value(QStringLiteral("text")).toString().toStdString(),
               ContainsSubstring("“Prelude in G.mp3” isn't syncing"));
    CHECK(church.state().value(QStringLiteral("trouble")).toBool());

    // Room made: it goes.
    church.done(church.sync->admin()->setSizeLimit(QStringLiteral("1"), k_password), QStringLiteral("limit"));
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() != QStringLiteral("full"); }));
    CHECK(church.sync->openLibrary().value(QStringLiteral("sizeUsed")).toDouble() >= 5000);
}

TEST_CASE("A record too large to sync: the library's state says that it does not sync, and what to do", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    put_online(church);
    // Some 13 MB of lyrics.
    church.db().exec("INSERT INTO songs (title, lyrics) VALUES ('Psalm 119', "
                     "'[V1]\n' || substr(hex(randomblob(6600000)), 1, 13000000))");
    church.sync->syncNow();
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() == QStringLiteral("problem"); },
                       30000));
    CHECK(church.state().value(QStringLiteral("text")).toString()
          == QStringLiteral("“Psalm 119” is too large to sync, so this library doesn’t sync on this computer. Make it "
                            "smaller or delete it."));
    CHECK(church.state().value(QStringLiteral("trouble")).toBool());
    CHECK_FALSE(church.facade.libraryHeld());

    // Made smaller: it goes.
    church.db().exec("UPDATE songs SET lyrics = '[V1]\nGreat peace' WHERE title = 'Psalm 119'");
    church.sync->syncNow();
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() != QStringLiteral("problem"); },
                       30000));
}

TEST_CASE("A snapshot that cannot be written: the library's state and the status say why, and that sync goes on",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    put_online(church);
    auto* open = church.sync->open_sync();
    const auto me = q_machine(church).toStdString();
    REQUIRE(wait_until([&] {
        return !open->store().sequences(seventhslide::sync::Numbered::Changes, me).empty() && !open->busy();
    }));
    // Its first change file let go of with no snapshot here: one is due at
    // once. Where parts go is a file, so none can be written.
    open->store().drop_changes_through(me, 1);
    std::ofstream(seventhslide::library::sync_root(open->root()) / "snapshot_parts") << "not a folder";
    church.sync->syncNow();
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() == QStringLiteral("problem"); },
                       30000));
    const auto said = church.state().value(QStringLiteral("text")).toString();
    CHECK(said.startsWith(QStringLiteral("A snapshot's part could not be written: ")));
    CHECK(said.endsWith(QStringLiteral(".json. Old change files are kept until a snapshot can be written. Sync goes on.")));
    CHECK(church.state().value(QStringLiteral("snapshotProblem")).toString() == said);
    CHECK(church.state().value(QStringLiteral("trouble")).toBool());

    // In the status a server gives too.
    const auto status = church.sync->node().status();
    REQUIRE(status["libraries"].size() == 1);
    CHECK_THAT(status["libraries"][0]["snapshot_problem"].get<std::string>(),
               ContainsSubstring("A snapshot's part could not be written: "));
}

TEST_CASE("What no computer connected can give yet is waited for calmly, and comes by an editor's snapshot", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    // The laptop let go of an edit's file before it had written it into a snapshot,
    // and something is live there for now.
    const auto port = church.sync->node().port();
    church.sync.reset();
    laptop.db().exec("INSERT INTO songs (title, lyrics) VALUES ('Be Thou My Vision', '[V1]\nline')");
    laptop.sync->syncNow();
    auto* open = laptop.sync->open_sync();
    const auto machine = q_machine(laptop).toStdString();
    REQUIRE(wait_until([&] {
        return !open->store().sequences(seventhslide::sync::Numbered::Changes, machine).empty() && !busy(laptop);
    }));
    open->store().drop_changes_through(
        machine, open->store().sequences(seventhslide::sync::Numbered::Changes, machine).back());
    open->set_paused(true);
    // Read again, as after the library's next turn.
    bool read = false;
    QObject reading;
    open->files().refresh(&reading, [&read] { read = true; });
    REQUIRE(wait_until([&read] { return read; }));
    church.start(port);
    const bool blocked =
        wait_until([&] { return church.state().value(QStringLiteral("state")).toString() == QStringLiteral("blocked"); });
    const auto text = church.state().value(QStringLiteral("text")).toString();
    INFO(text.toStdString());
    REQUIRE(blocked);
    CHECK(text == QStringLiteral("Waiting for another computer that can edit this library. Open SeventhSlide there."));
    CHECK_FALSE(church.state().value(QStringLiteral("trouble")).toBool());

    open->set_paused(false);
    REQUIRE(wait_until([&] { return church.text("SELECT COUNT(*) FROM songs WHERE title = 'Be Thou My Vision'") == "1"; },
                       30000));
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() == QStringLiteral("uptodate"); },
                       30000));
}

TEST_CASE("What only a viewer has is said with the name of the computer to make an editor", "[syncapp]")
{
    Joined pair(QStringLiteral("viewer"));
    auto& [church, laptop] = pair;
    settle(church, laptop);
    // A tablet joined and edited, and only the laptop met it before the church took
    // it off the list with that edit counted.
    auto& store = church.sync->open_sync()->store();
    const auto uid = church.library_uid();
    const auto code = church.invite_code(QStringLiteral("editor"));
    const auto tablet = seventhslide::test::named("tablet", "Tablet");
    const seventhslide::sync::Identity me{q_machine(church).toStdString(), "Church PC",
                                          seventhslide::library::load_computer_key(church.dir.path)};
    seventhslide::sync::MemberLog log(store, me, uid);
    const auto admin = log.unlock_admin(k_password);
    REQUIRE(admin);
    seventhslide::test::detail::remember_admin(*admin);
    seventhslide::sync::MemberLog(store, tablet, uid)
        .join(seventhslide::test::made_for(tablet.machine, seventhslide::sync::read_invite(code.toStdString())));
    auto held = church.sync->open_sync()->report().held;
    held[tablet.machine] = 1;
    log.remove(tablet.machine, held, *admin);
    church.sync->syncNow();
    settle(church, laptop);
    // The laptop says that it has the file, which it let go of.
    const auto at_laptop = seventhslide::library::sync_root(laptop.sync->open_sync()->root());
    laptop.sync.reset();
    seventhslide::sync::FolderStore(at_laptop).drop_changes_through(tablet.machine, 1);
    laptop.start();

    const auto said = QStringLiteral("Some changes are only on “Laptop”, which only views this library. Make it an "
                                     "editor to get them.");
    CHECK(wait_until([&] { return church.state().value(QStringLiteral("text")).toString() == said; }));
    INFO(church.state().value(QStringLiteral("text")).toString().toStdString());
    CHECK(church.state().value(QStringLiteral("state")).toString() == QStringLiteral("blocked"));
    CHECK(church.state().value(QStringLiteral("trouble")).toBool());
}

TEST_CASE("Saving Settings keeps a change another computer made meanwhile", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
    REQUIRE(ui.window() != nullptr);
    QObject* dialog = ui.find_component("AppSettingsDialog");
    QObject* general = ui.find_component("SettingsGeneralState");
    REQUIRE(dialog != nullptr);
    REQUIRE(general != nullptr);
    REQUIRE(QMetaObject::invokeMethod(dialog, "openDialog"));

    // While the dialog is open, the licence number changes underneath (as a
    // sync would bring it), and the operator changes only the name.
    REQUIRE(church.facade.updateAppSettings({{QStringLiteral("ccliLicenceNumber"), QStringLiteral("998877")}})
                .isEmpty());
    general->setProperty("organizationName", QStringLiteral("Grace Church"));
    REQUIRE(QMetaObject::invokeMethod(dialog, "save"));
    const auto saved = church.facade.getAppSettings();
    CHECK(saved.value(QStringLiteral("organizationName")).toString() == QStringLiteral("Grace Church"));
    CHECK(saved.value(QStringLiteral("ccliLicenceNumber")).toString() == QStringLiteral("998877"));
}

TEST_CASE("The Sync page's admin work, with the password", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    CHECK_FALSE(church.sync->passphraseProblem(QStringLiteral("short")).isEmpty());
    CHECK(church.sync->putOnline(QStringLiteral("short")).size() > 0);
    put_online(church);
    CHECK_FALSE(church.sync->putOnline(k_password).isEmpty());  // online already

    REQUIRE(church.sync->admin()->invite(QStringLiteral("editor"), 7, QStringLiteral("not the password")).isEmpty());
    const auto wrong = church.await(QStringLiteral("invite"));
    CHECK_FALSE(wrong.value(QStringLiteral("ok")).toBool());
    CHECK(wrong.value(QStringLiteral("error")).toString() == QStringLiteral("That is not the library's admin password."));

    for (const auto& none : {"", "lots", "inf", "nan", "-1", "1000001", "1.5.2"}) {
        INFO(none);
        CHECK_FALSE(church.sync->admin()->setSizeLimit(QString::fromLatin1(none), k_password).isEmpty());
    }
    const auto limit_set = [&](const char* typed) {
        INFO(typed);
        church.done(church.sync->admin()->setSizeLimit(QString::fromLatin1(typed), k_password),
                    QStringLiteral("limit"));
        return church.sync->openLibrary().value(QStringLiteral("sizeLimit")).toDouble();
    };
    CHECK(limit_set(" 50 ") == 50e9);
    {
        // As numbers are written where the window is.
        const auto put_back = qScopeGuard([was = QLocale()] { QLocale::setDefault(was); });
        QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
        CHECK(limit_set("1,5") == 1.5e9);
        CHECK(limit_set("2.5") == 2.5e9);
        QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
        // Neither 1500 nor 1.5: which was meant is not for this to say.
        for (const auto& none : {"1,500", "1,5"}) {
            INFO(none);
            CHECK_FALSE(church.sync->admin()->setSizeLimit(QString::fromLatin1(none), k_password).isEmpty());
        }
    }

    REQUIRE(church.sync->admin()->changePassword(k_password, QStringLiteral("consider the ravens now"), false).isEmpty());
    const auto changed = church.await(QStringLiteral("password"));
    REQUIRE(changed.value(QStringLiteral("ok")).toBool());
    CHECK_FALSE(changed.contains(QStringLiteral("recoveryCode")));
    REQUIRE(church.sync->admin()->newRecoveryCode(QStringLiteral("consider the ravens now")).isEmpty());
    const auto code = church.await(QStringLiteral("recovery")).value(QStringLiteral("recoveryCode")).toString();
    REQUIRE(code.size() > 40);
    REQUIRE(church.sync->admin()->changePassword(code, QStringLiteral("the sparrows are fed"), true).isEmpty());
    const auto recovered = church.await(QStringLiteral("password"));
    REQUIRE(recovered.value(QStringLiteral("ok")).toBool());
    CHECK(recovered.value(QStringLiteral("recoveryCode")).toString() != code);

    CHECK_FALSE(church.sync->joinLibrary(QStringLiteral("not an invite")).isEmpty());
    // A signage machine's invite: said where it goes, and not joined here.
    REQUIRE(church.sync->admin()->invite(QStringLiteral("signage"), 7, QStringLiteral("the sparrows are fed")).isEmpty());
    const auto for_sign = church.await(QStringLiteral("invite"));
    REQUIRE(for_sign.value(QStringLiteral("ok")).toBool());
    const auto sign_code = for_sign.value(QStringLiteral("code")).toString();
    CHECK_THAT(church.sync->readInvite(sign_code).value(QStringLiteral("error")).toString().toStdString(),
               ContainsSubstring("for a signage machine"));
    CHECK_THAT(church.sync->joinLibrary(sign_code).toStdString(), ContainsSubstring("for a signage machine"));
    CHECK_FALSE(church.sync->setInviteAddresses(QStringLiteral("feedfacefeedface"), {QStringLiteral("a:b:c d")}).isEmpty());
    CHECK(church.sync->setComputerName(QStringLiteral("  ")).size() > 0);
    REQUIRE(church.sync->setComputerName(QStringLiteral("Booth PC")).isEmpty());
    CHECK(church.sync->computerName() == QStringLiteral("Booth PC"));
}

// Hidden: the Sync page, Libraries & Profiles and the bottom bar of a synced
// library, drawn to SEVENTHSLIDE_SHOTS_DIR to look at.
TEST_CASE("Sync shots", "[.syncshots]")
{
    const char* out = std::getenv("SEVENTHSLIDE_SHOTS_DIR");
    REQUIRE(out != nullptr);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    AppComputer church(QStringLiteral("Church PC"));
    AppComputer laptop(QStringLiteral("Laptop"));
    const auto shoot = [&](AppComputer& c, const char* tab, const std::string& name,
                           const std::function<void(seventhslide::test::OperatorUi&)>& prepare = {}) {
        seventhslide::test::OperatorUi ui(c.facade, QStringLiteral("songs"), c.sync.get());
        REQUIRE(ui.window() != nullptr);
        ui.window()->resize(1400, tab != nullptr ? 900 : 1100);
        ui.window()->show();
        if (tab != nullptr) {
            QObject* dialog = ui.find_component("AppSettingsDialog");
            REQUIRE(dialog != nullptr);
            QMetaObject::invokeMethod(dialog, "openPage", Q_ARG(QVariant, QString::fromLatin1(tab)));
        }
        if (prepare) {
            prepare(ui);
        }
        run_events_for(800);
        REQUIRE(ui.window()->grabWindow().save(QString::fromStdString(std::string(out) + "/" + name + ".png")));
        std::cout << ui.warnings();
    };
    const auto to_the_end = [](seventhslide::test::OperatorUi& ui) {
        QObject* panel = ui.find_component("SettingsSyncPanel");
        QCoreApplication::processEvents();  // laid out
        panel->setProperty("contentY", panel->property("contentHeight").toReal() - panel->property("height").toReal());
    };
    shoot(church, "sync", "sync_offline");
    {
        Updated earlier(QStringLiteral("Laptop"), "editor");
        REQUIRE(earlier.facade.libraries()->switchLibrary(earlier.id).isEmpty());
        shoot(earlier, nullptr, "sync_earlier_notice");
        earlier.sync->told();
        shoot(earlier, "sync", "sync_earlier", to_the_end);
        shoot(earlier, "sync", "sync_earlier_put_online", [](seventhslide::test::OperatorUi& ui) {
            QMetaObject::invokeMethod(ui.find_component("SettingsSyncState"), "putOnline");
        });
        shoot(earlier, "library", "sync_earlier_line");
    }
    {
        Updated viewer(QStringLiteral("Stage display"), "viewer");
        REQUIRE(viewer.facade.libraries()->switchLibrary(viewer.id).isEmpty());
        viewer.sync->told();
        shoot(viewer, "sync", "sync_earlier_viewer", to_the_end);
    }
    put_online(church);
    join(church, laptop, QStringLiteral("viewer"));
    settle(church, laptop);
    shoot(church, "sync", "sync_online");
    REQUIRE(church.sync->setReachAddresses(QStringLiteral("slides.example.org")).isEmpty());
    shoot(church, "sync", "sync_reached_at");
    shoot(church, "sync", "sync_computers", [&](seventhslide::test::OperatorUi& ui) {
        ui.find_component("SettingsSyncState")->setProperty("selectedKey", q_machine(laptop));
        ui.find_component("SettingsSyncPanel")->setProperty("contentY", 535);
    });
    // Where the laptop says it takes connections, which the church learns; and
    // two added on the church.
    REQUIRE(laptop.sync->setReachAddresses(QStringLiteral("192.168.1.42")).isEmpty());
    REQUIRE(wait_until([&] {
        for (const auto& c : church.sync->openLibrary().value(QStringLiteral("computers")).toList()) {
            if (c.toMap().value(QStringLiteral("machine")).toString() == q_machine(laptop)) {
                return !c.toMap().value(QStringLiteral("addresses")).toStringList().isEmpty();
            }
        }
        return false;
    }));
    REQUIRE(church.sync->setComputerAddresses(q_machine(laptop), {QStringLiteral("laptop.example.org"),
                                                                 QStringLiteral("203.0.113.7:9000")})
                .isEmpty());
    // The Edit window, an address added here picked; then adding another.
    const auto edit_card = [&](seventhslide::test::OperatorUi& ui) -> QObject* {
        QObject* state = ui.find_component("SettingsSyncState");
        state->setProperty("selectedKey", q_machine(laptop));
        REQUIRE(QMetaObject::invokeMethod(state, "editSelected"));
        return seventhslide::test::qml_object(ui.window(), "ComputerEditDialog");
    };
    shoot(church, "sync", "sync_edit_computer", [&](seventhslide::test::OperatorUi& ui) {
        QObject* card = edit_card(ui);
        REQUIRE(card != nullptr);
        card->setProperty("selectedAddress", QStringLiteral("laptop.example.org:8766"));
    });
    shoot(church, "sync", "sync_edit_add_address", [&](seventhslide::test::OperatorUi& ui) {
        QObject* card = edit_card(ui);
        REQUIRE(card != nullptr);
        REQUIRE(QMetaObject::invokeMethod(card, "askAddress", Q_ARG(QVariant, QStringLiteral("10.0.0.25"))));
    });
    REQUIRE(church.sync->setComputerAddresses(q_machine(laptop), {}).isEmpty());
    REQUIRE(laptop.sync->setReachAddresses(QString()).isEmpty());
    REQUIRE(church.sync->admin()->invite(QStringLiteral("viewer"), 7, k_password).isEmpty());
    const auto waiting = church.await(QStringLiteral("invite"));
    const auto waiting_id = QString::fromStdString(
        seventhslide::sync::read_invite(waiting.value(QStringLiteral("code")).toString().toStdString()).invite.id);
    REQUIRE(church.sync->setInviteAddresses(waiting_id, {QStringLiteral("cloud.example.org")}).isEmpty());
    shoot(church, "sync", "sync_invite_row", [&](seventhslide::test::OperatorUi& ui) {
        ui.find_component("SettingsSyncState")->setProperty("selectedKey", QStringLiteral("invite:") + waiting_id);
        ui.find_component("SettingsSyncPanel")->setProperty("contentY", 535);
    });
    shoot(church, "sync", "sync_edit_invite", [&](seventhslide::test::OperatorUi& ui) {
        QObject* state = ui.find_component("SettingsSyncState");
        state->setProperty("selectedKey", QStringLiteral("invite:") + waiting_id);
        REQUIRE(QMetaObject::invokeMethod(state, "editSelected"));
    });
    REQUIRE(church.sync->setReachAddresses(QString()).isEmpty());
    shoot(church, "library", "sync_libraries");
    shoot(laptop, nullptr, "sync_viewer_window");
    shoot(laptop, "sync", "sync_viewer_page", to_the_end);

    // Removing the synced library, kept and then deleted for its typed name.
    const auto joined = laptop.facade.libraries()->activeLibraryId();
    REQUIRE(laptop.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    const auto remove = [&](bool delete_folder, const QString& typed) {
        return [=](seventhslide::test::OperatorUi& ui) {
            QObject* state = ui.find_component("SettingsLibraryState");
            REQUIRE(state != nullptr);
            REQUIRE(QMetaObject::invokeMethod(state, "chooseLibrary", Q_ARG(QVariant, joined)));
            REQUIRE(QMetaObject::invokeMethod(state, "beginRemoveLibrary"));
            REQUIRE(state->setProperty("deleteFolder", delete_folder));
            REQUIRE(state->setProperty("deleteTyped", typed));
        };
    };
    shoot(laptop, "library", "remove_library", remove(false, {}));
    shoot(laptop, "library", "remove_library_delete", remove(true, QStringLiteral("Def")));
}

TEST_CASE("Collaboration shots", "[.syncshots]")
{
    using seventhslide::app::CollaborationLog;
    const char* out = std::getenv("SEVENTHSLIDE_SHOTS_DIR");
    REQUIRE(out != nullptr);
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    AppComputer church(QStringLiteral("John's MacBook"));
    AppComputer laptop(QStringLiteral("Jane's PC"));
    put_online(church);
    join(church, laptop, QStringLiteral("editor"));
    REQUIRE(church.sync->setComputerPicture(QStringLiteral("song"), QStringLiteral("#2fb3a0")).isEmpty());
    auto* log = church.sync->log();
    REQUIRE(wait_until([&] { return log->canPost() && laptop.sync->log()->canPost() && log->rowCount() > 0; }));
    const auto rows = [&](int n) { REQUIRE(wait_until([&] { return log->rowCount() == n; })); };
    const int had = log->rowCount();
    REQUIRE(log->send(QStringLiteral("Hey, could you update the wording on “Amazing Grace”? There are some typos."))
                .isEmpty());
    rows(had + 1);
    REQUIRE(laptop.sync->log()->send(QStringLiteral("Sure, I'll go do that!")).isEmpty());
    rows(had + 2);
    // Two songs in one statement, so they go in one send.
    laptop.db().exec("UPDATE songs SET"
                     " lyrics = CASE WHEN title = 'Amazing Grace' THEN '[V1]\nfixed line' ELSE lyrics END,"
                     " key = CASE WHEN title = 'Amazing Grace' THEN 'A' ELSE key END,"
                     " copyright = CASE WHEN title = 'It Is Well' THEN 'Public domain' ELSE copyright END");
    rows(had + 3);
    REQUIRE(log->send(QStringLiteral("That looks great, thanks!")).isEmpty());
    rows(had + 4);
    settle(church, laptop);
    log->setExpanded(log->data(log->index(had + 2), CollaborationLog::EntryIdRole).toString(), true);

    // Before the window is opened: the dot on the bar's button.
    {
        seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
        REQUIRE(ui.window() != nullptr);
        ui.window()->resize(1400, 900);
        ui.window()->show();
        run_events_for(800);
        REQUIRE(ui.window()->grabWindow().save(QString::fromStdString(std::string(out) + "/collaboration_unread.png")));
    }

    const auto shoot = [&](AppComputer& c, const char* tab, const std::string& name, bool picker = false,
                           bool scrolled = false) {
        seventhslide::test::OperatorUi ui(c.facade, QStringLiteral("songs"), c.sync.get());
        REQUIRE(ui.window() != nullptr);
        ui.window()->resize(1400, tab != nullptr ? 900 : 1100);
        ui.window()->show();
        if (tab != nullptr) {
            QObject* dialog = ui.find_component("AppSettingsDialog");
            REQUIRE(dialog != nullptr);
            QMetaObject::invokeMethod(dialog, "openPage", Q_ARG(QVariant, QString::fromLatin1(tab)));
        } else {
            QObject* window = ui.find_component("CollaborationWindow");
            REQUIRE(window != nullptr);
            REQUIRE(QMetaObject::invokeMethod(window, "show"));
        }
        if (scrolled) {
            run_events_for(300);
            QObject* page = ui.find_component("SettingsSyncPanel");
            REQUIRE(page != nullptr);
            page->setProperty("contentY", page->property("contentHeight").toReal() - page->property("height").toReal());
        }
        if (picker) {
            run_events_for(300);
            QObject* button = ui.find_component("PicturePickerButton");
            REQUIRE(button != nullptr);
            REQUIRE(QMetaObject::invokeMethod(button, "clicked"));
        }
        run_events_for(800);
        REQUIRE(ui.window()->grabWindow().save(QString::fromStdString(std::string(out) + "/" + name + ".png")));
        std::cout << ui.warnings();
    };
    shoot(church, nullptr, "collaboration_window");
    shoot(church, "sync", "collaboration_sync_page");
    shoot(church, "sync", "collaboration_picture_menu", true);
    shoot(church, "sync", "collaboration_computers", false, true);
}

TEST_CASE("A computer that moved to a new machine id while an admin removed it shows it was removed", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto uid = laptop.library_uid();
    const auto from = laptop.sync->open_sync()->machine();
    const auto laptop_store = seventhslide::library::sync_root(laptop.sync->open_sync()->root());
    const auto church_store = seventhslide::library::sync_root(church.sync->open_sync()->root());
    laptop.sync.reset();

    // The church removes the laptop; the laptop, not having heard, moves to a
    // new id; then it hears.
    church.done(church.sync->admin()->removeComputer(QString::fromStdString(from), k_password),
                QStringLiteral("remove"));
    seventhslide::sync::FolderStore at_laptop(laptop_store);
    const auto key = seventhslide::library::load_computer_key(laptop.dir.path);
    const seventhslide::sync::Identity moved{seventhslide::sync::moved_id(from, key.public_key()), "Laptop", key};
    seventhslide::sync::MemberLog(at_laptop, moved, uid).move(from, 0);
    REQUIRE(laptop.facade.open_library().machine_store()->set_machine_id_in(uid, moved.machine));
    seventhslide::sync::FolderStore at_church(church_store);
    for (const auto& machine : entry_machines(at_church)) {
        const auto have = entry_numbers(at_laptop, machine);
        for (const auto n : entry_numbers(at_church, machine)) {
            if (std::ranges::find(have, n) == have.end()) {
                keep_entry(at_laptop, entry_text(at_church, machine, n));
            }
        }
    }
    const auto list = seventhslide::sync::read_members(at_laptop, uid);
    REQUIRE(list.find(moved.machine) == nullptr);

    laptop.start();
    REQUIRE(wait_until(
        [&] { return laptop.state().value(QStringLiteral("state")).toString() == QStringLiteral("removed"); }));
    CHECK(laptop.state().value(QStringLiteral("trouble")).toBool());
}

TEST_CASE("A synced library put back from an older copy catches up, or says so and sends nothing", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto root = laptop.sync->open_sync()->root();
    const auto machine = q_machine(laptop);
    const auto uid = laptop.library_uid();
    const auto older = laptop.dir.path / "older";
    laptop.db().exec("VACUUM INTO '" + older.string() + "'");

    // An edit after the copy was made: the church has it.
    laptop.db().exec("INSERT INTO songs (title, lyrics) VALUES ('Be Thou My Vision', '[V1]\nline')");
    REQUIRE(wait_until([&] { return church.text("SELECT COUNT(*) FROM songs WHERE title = 'Be Thou My Vision'") == "1"; }));
    settle(church, laptop);

    // The copy is put back.
    laptop.sync.reset();
    const auto id = laptop.facade.libraries()->activeLibraryId();
    REQUIRE(laptop.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    const auto file = seventhslide::library::database_file(root);
    for (const auto* beside : {"-wal", "-shm"}) {
        std::filesystem::remove(file.string() + beside);
    }
    std::filesystem::copy_file(older, file, std::filesystem::copy_options::overwrite_existing);
    const auto sent = seventhslide::library::sync_root(root) / "changes" / machine.toStdString();
    REQUIRE(std::filesystem::exists(sent));

    // What it sent since is in its sync folder, or in the church's alone, or in none.
    const std::string where = GENERATE("its folder", "the church's", "none");
    CAPTURE(where);
    if (where != "its folder") {
        std::filesystem::remove_all(sent);
    }
    if (where != "none") {
        laptop.start();
        REQUIRE(wait_until([&] { return laptop.facade.libraries()->switchLibrary(id).isEmpty(); }));
        CHECK(wait_until(
            [&] { return laptop.text("SELECT COUNT(*) FROM songs WHERE title = 'Be Thou My Vision'") == "1"; }));
        REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("uptodate"); }));
        seventhslide::test::check_same_records(laptop.db(), church.db());
        return;
    }
    auto& at_church = church.sync->open_sync()->store();
    const auto numbers = at_church.sequences(seventhslide::sync::Numbered::Changes, machine.toStdString());
    at_church.drop_changes_through(machine.toStdString(), numbers.back());
    church.sync->syncNow();
    REQUIRE(wait_until([&] { return church.sync->open_sync()->report().snapshots_written > 0 && !busy(church); }));
    laptop.start();
    REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("problem"); }));
    const auto state = laptop.sync->libraryStates().value(id).toMap();
    CHECK(state.value(QStringLiteral("text")).toString()
          == QStringLiteral("This library was put back from an older copy. Stop syncing it here, then join again with a "
                            "new invite. Your copy stays here as a library of its own."));
    CHECK(state.value(QStringLiteral("trouble")).toBool());
    CHECK(laptop.sync->node().library(uid)->report().changes_sent == 0);
    CHECK(QString::fromStdString(laptop.sync->node().library(uid)->machine()) == machine);
    CHECK(church.text("SELECT COUNT(*) FROM songs WHERE title = 'Be Thou My Vision'") == "1");
}

TEST_CASE("A library folder put back and edited before it meets the others says so", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const auto root = laptop.sync->open_sync()->root();
    const auto older = laptop.dir.path / "older";
    const auto close = [&] {
        laptop.sync.reset();
        REQUIRE(laptop.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    };
    const auto open = [&] {
        laptop.start();
        REQUIRE(wait_until([&] { return laptop.facade.libraries()->switchLibrary(id).isEmpty(); }));
    };
    /// A song, sent in a file of its own.
    const auto add = [&](const std::string& title) {
        const auto sent = changes_sent(laptop);
        laptop.db().exec("INSERT INTO songs (title, lyrics) VALUES ('" + title + "', '[V1]\nline')");
        REQUIRE(wait_until([&] { return changes_sent(laptop) > sent && !busy(laptop); }));
    };
    close();
    std::filesystem::copy(root, older, std::filesystem::copy_options::recursive);
    open();
    add("Lost 1");
    add("Lost 2");
    REQUIRE(wait_until([&] { return church.text("SELECT COUNT(*) FROM songs WHERE title LIKE 'Lost%'") == "2"; }));
    settle(church, laptop);

    // The whole folder is put back, and edited with the church's computer off.
    close();
    std::filesystem::remove_all(root);
    std::filesystem::copy(older, root, std::filesystem::copy_options::recursive);
    const auto port = church.sync->link().port();
    church.sync.reset();
    open();
    const int edits = GENERATE(0, 1, 2, 3);
    CAPTURE(edits);
    for (int i = 1; i <= edits; ++i) {
        add("New " + std::to_string(i));
    }
    church.start(port);

    if (edits == 0) {
        CHECK(wait_until([&] { return laptop.text("SELECT COUNT(*) FROM songs WHERE title LIKE 'Lost%'") == "2"; }));
        CHECK(wait_until([&] { return laptop.state_of(id) == QStringLiteral("uptodate"); }));
        seventhslide::test::check_same_records(laptop.db(), church.db());
        return;
    }
    const auto says_so = [&] {
        return laptop.sync->libraryStates().value(id).toMap().value(QStringLiteral("text")).toString().startsWith(
            QStringLiteral("This library was put back from an older copy."));
    };
    const auto all_here = [&] {
        CHECK(church.text("SELECT COUNT(*) FROM songs WHERE title LIKE 'Lost%'") == "2");
        CHECK(laptop.text("SELECT COUNT(*) FROM songs WHERE title LIKE 'New%'") == std::to_string(edits));
    };
    CHECK(wait_until(says_so));
    settle(church, laptop);
    CHECK(says_so());
    all_here();
    // Started again, with the files the other sent since in its folder.
    close();
    open();
    CHECK(wait_until(says_so));
    all_here();
}

TEST_CASE("While a large library is put online a save in it never waits long, and does again after", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    fill(church.db());
    // More than a sync takes in hand without saying so (``SyncWith::long_go_bytes``).
    church.db().exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 30) "
                     "INSERT INTO songs (title, lyrics) SELECT 'Song ' || i, hex(zeroblob(500000)) FROM n");
    church.facade.refresh_library();
    int held = 0;
    qint64 waited = 0;
    QString text;
    const auto on_held = QObject::connect(&church.facade, &SessionFacade::libraryHeldChanged, church.sync.get(), [&] {
        if (!church.facade.libraryHeld()) {
            return;
        }
        ++held;
        QElapsedTimer save;
        save.start();
        // Refused, or made before the sync has the library.
        try {
            church.db().exec("UPDATE services SET name = 'Divine Service'");
        } catch (const seventhslide::db::DatabaseError&) {
        }
        waited = save.elapsed();
        CHECK_FALSE(church.facade.updateAppSettings({{QStringLiteral("organizationName"), QStringLiteral("Grace")}})
                        .isEmpty());
        text = church.state().value(QStringLiteral("text")).toString();
    });
    church.done(church.sync->putOnline(k_password), QStringLiteral("putOnline"));
    REQUIRE(wait_until([&] { return church.sync->open_sync()->report().shared; }, 60000));
    REQUIRE(wait_until([&] { return held > 0 && !church.facade.libraryHeld(); }));
    QObject::disconnect(on_held);
    CHECK(waited < seventhslide::db::k_busy_timeout_ms / 2);
    CHECK(text == QStringLiteral("Putting the library online…"));

    OtherWrite other(seventhslide::library::database_file(church.sync->open_sync()->root()));
    other.end_after(std::chrono::seconds(1));
    CHECK_NOTHROW(church.db().exec("INSERT INTO songs (title, lyrics) VALUES ('Doxology', '[V1]\nline')"));
}

TEST_CASE("A library that cannot be opened here is not left with less counted than it has", "[syncapp]")
{
    Joined pair;
    auto& [church, laptop] = pair;
    settle(church, laptop);
    const auto file = seventhslide::library::database_file(laptop.sync->open_sync()->root());
    const auto id = laptop.facade.libraries()->activeLibraryId();
    const auto machine = laptop.sync->open_sync()->machine();
    laptop.sync.reset();
    REQUIRE(laptop.facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    for (const auto* beside : {"-wal", "-shm"}) {
        std::filesystem::remove(file.string() + beside);
    }
    std::ofstream(file, std::ios::binary | std::ios::trunc) << std::string(8192, 'x');
    laptop.start();
    REQUIRE(wait_until([&] { return laptop.state_of(id) == QStringLiteral("problem"); }));

    REQUIRE(laptop.sync->stopSyncing(id).isEmpty());
    const auto stopped = laptop.await(QStringLiteral("stopSyncing"));
    CHECK_FALSE(stopped.value(QStringLiteral("ok")).toBool());
    CHECK_THAT(stopped.value(QStringLiteral("error")).toString().toStdString(),
               ContainsSubstring("could not be opened")
                   && ContainsSubstring("To stop syncing it here, remove the library from this computer"));
    CHECK_FALSE(church.sync->open_sync()->members()->find(machine)->removed);
}

TEST_CASE("What a sync did to a library is told one below the other", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
    REQUIRE(ui.window() != nullptr);
    auto* dialog = ui.window()->findChild<QObject*>(QStringLiteral("syncNoticeDialog"));
    REQUIRE(dialog != nullptr);
    emit church.sync->noticed(QStringLiteral("One."));
    emit church.sync->noticed(QStringLiteral("Two."));
    CHECK(dialog->property("open").toBool());
    CHECK(dialog->property("blurb").toString() == QStringLiteral("One.\n\nTwo."));
    // Closed, they have been read.
    dialog->setProperty("open", false);
    emit church.sync->noticed(QStringLiteral("Three."));
    CHECK(dialog->property("blurb").toString() == QStringLiteral("Three."));
}

TEST_CASE("What a sync did to a library is told once nothing is live, as its message has the keys", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    put_online(church);
    church.live_grace_ms = 600;
    church.start();
    seventhslide::test::OperatorUi ui(church.facade, QStringLiteral("songs"), church.sync.get());
    REQUIRE(ui.window() != nullptr);
    auto* dialog = ui.window()->findChild<QObject*>(QStringLiteral("syncNoticeDialog"));
    REQUIRE(dialog != nullptr);
    const auto shown = [&] { return dialog->property("open").toBool(); };
    const auto song = std::stoll(church.text("SELECT id FROM songs WHERE title = 'Amazing Grace'"));
    const auto go_live = [&] { REQUIRE(church.facade.library_show().live()->playSong(song)); };
    const auto clear_live = [&] { church.facade.library_show().stacks()->clearAllStacks(); };

    go_live();
    emit church.sync->open_sync()->unsent_dropped();
    CHECK_FALSE(shown());
    // Nor between two items.
    clear_live();
    emit church.sync->open_sync()->rebuilt();
    CHECK_FALSE(shown());
    go_live();
    run_events_for(800);
    CHECK_FALSE(shown());
    clear_live();
    REQUIRE(wait_until([&] { return shown(); }));
    const auto name = church.facade.libraries()->activeLibraryName();
    CHECK(dialog->property("blurb").toString()
          == QStringLiteral("This computer only views “%1” now. Changes made here that had not reached the other "
                            "computers yet are gone.\n\n“%1” was loaded again from what the other computers have.")
                 .arg(name));
    // With nothing live, at once.
    dialog->setProperty("open", false);
    emit church.sync->open_sync()->rebuilt();
    CHECK(shown());
}

TEST_CASE("Putting a library online that failed says why, holds back no save, and is tried again by itself", "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    fill(church.db());
    church.facade.refresh_library();
    REQUIRE(church.sync->putOnline(k_password).isEmpty());
    // Where its change files go is a file: none can be written.
    const std::filesystem::path root = church.facade.libraries()->active_library_path().toStdString();
    const auto changes = seventhslide::library::sync_root(root) / "changes";
    REQUIRE_FALSE(std::filesystem::exists(changes));
    std::filesystem::create_directories(changes.parent_path());
    std::ofstream(changes) << "not a folder";
    REQUIRE(church.await(QStringLiteral("putOnline")).value(QStringLiteral("ok")).toBool());
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() == QStringLiteral("problem"); }));
    CHECK(church.state().value(QStringLiteral("trouble")).toBool());
    CHECK_FALSE(church.sync->open_sync()->report().shared);

    // A write of a second is waited for.
    CHECK_FALSE(church.facade.libraryHeld());
    {
        OtherWrite other(seventhslide::library::database_file(root));
        other.end_after(std::chrono::seconds(1));
        CHECK_NOTHROW(church.db().exec("INSERT INTO songs (title, lyrics) VALUES ('Doxology', '[V1]\nline')"));
    }
    std::filesystem::remove(changes);
    REQUIRE(wait_until([&] { return church.sync->open_sync()->report().shared; }, 30000));
    REQUIRE(wait_until([&] { return church.state().value(QStringLiteral("state")).toString() != QStringLiteral("problem"); }));
}

TEST_CASE("A library whose list of computers cannot be read says so, decides nothing by it, and goes on once it can",
          "[syncapp]")
{
    AppComputer church(QStringLiteral("Church PC"));
    put_online(church);
    const auto id = church.facade.libraries()->activeLibraryId();
    const std::filesystem::path root = church.facade.libraries()->active_library_path().toStdString();
    // An entry of another computer's that no read gets: a folder in its place.
    const auto entry =
        seventhslide::test::unread_entry(seventhslide::library::sync_root(root) / "members");
    std::filesystem::create_directories(entry);
    // Read again, as after the library's next turn.
    bool read = false;
    QObject reading;
    church.sync->open_sync()->files().refresh(&reading, [&read] { read = true; });
    REQUIRE(wait_until([&read] { return read; }));
    const auto state = church.state();
    CHECK(state.value(QStringLiteral("state")).toString() == QStringLiteral("problem"));
    const auto text = state.value(QStringLiteral("text")).toString();
    CHECK_THAT(text.toStdString(), ContainsSubstring(entry.string()));
    QVariantMap open;
    CHECK_NOTHROW(open = church.sync->openLibrary());
    CHECK(open.value(QStringLiteral("synced")).toBool());
    // An edit: the library's own sync finds the same; the window's timers go
    // on meanwhile, and a throw out of one would end the test here.
    church.db().exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(wait_until([&] { return church.sync->open_sync()->report().problem == text.toStdString(); }));
    CHECK(church.state_of(id) == QStringLiteral("problem"));

    // Nothing that goes by the list: it is not left.
    REQUIRE(church.sync->stopSyncing(id).isEmpty());
    const auto stopped = church.await(QStringLiteral("stopSyncing"));
    CHECK_FALSE(stopped.value(QStringLiteral("ok")).toBool());
    const auto why = stopped.value(QStringLiteral("error")).toString().toStdString();
    CHECK_THAT(why, ContainsSubstring(entry.string()));
    CHECK_THAT(why, ContainsSubstring("remove the library from this computer"));
    CHECK(church.sync->openLibrary().value(QStringLiteral("synced")).toBool());

    std::filesystem::remove_all(entry.parent_path());
    REQUIRE(wait_until([&] { return church.state_of(id) != QStringLiteral("problem"); }));
    CHECK(church.sync->open_sync()->report().problem.empty());
}
