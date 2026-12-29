// The open library's timers in the application (timers_controller.hpp): how
// they run outlives it, and they follow the service open.
#include <catch2/catch_test_macros.hpp>

#include "facade_helpers.hpp"
#include "row_signals.hpp"
#include "row_values.hpp"
#include "rundown_adds.hpp"
#include "service_item_model.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "timers_controller.hpp"

#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/library/timer_run_store.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/render/text_painter.hpp>

#include <QCoreApplication>
#include <QDateTime>
#include <QSignalSpy>
#include <QTest>
#include <QThread>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using seventhslide::app::SessionFacade;
using seventhslide::app::TimerListModel;
using seventhslide::app::TimersController;
using seventhslide::model::Timer;
using seventhslide::model::TimerKind;
using seventhslide::session::TimerReading;
using seventhslide::session::TimerState;
using seventhslide::test::LibrariesFacade;
using seventhslide::test::MemoryFacade;
using seventhslide::test::after_sync;
using seventhslide::test::role_values;
using seventhslide::test::values_of;

namespace {

constexpr std::int64_t k_minute = 60'000;

/// A timer made in the library open, as the application has it.
Timer add_timer(SessionFacade& facade, Timer timer)
{
    (void)seventhslide::db::TimerRepository(*facade.open_library().database()).create(timer);
    facade.timers()->refresh();
    return timer;
}

/// What timer ``uid`` reads by the computer's clock.
std::optional<TimerReading> read(SessionFacade& facade, std::string_view uid)
{
    return facade.timers()->snapshot()->read(uid, QDateTime::currentDateTime());
}

/// The computer's clocks as a test turns them, for ``timers`` to read in place
/// of the computer's. Turn them only while it lives.
class TestClocks {
public:
    explicit TestClocks(TimersController& timers) : timers_(timers)
    {
        timers_.set_clocks([this] { return clocks_; });
        look();
    }
    /// Time passes.
    void pass(std::int64_t ms)
    {
        clocks_.since_boot_ms += ms;
        set(ms);
    }
    /// The computer's clock is set ``by_ms`` later.
    void set(std::int64_t by_ms)
    {
        clocks_.now = clocks_.now.addMSecs(by_ms);
        look();
    }

private:
    /// Have the timers read them, as they do each second.
    void look() { timers_.read_times(); }

    TimersController& timers_;
    TimersController::Clocks clocks_{QDateTime(QDate(2026, 12, 20), QTime(10, 0)), 0};
};

} // namespace

TEST_CASE("A running timer runs on after the application is closed and opened", "[app][timers]")
{
    const seventhslide::test::TempDir tmp;
    std::string uid;
    {
        LibrariesFacade facade(tmp.path);
        uid = add_timer(facade, {.name = "Sermon", .length_s = 1800}).uid;
        QSignalSpy changed(facade.timers(), &TimersController::timersChanged);
        QSignalSpy ran(facade.timers(), &TimersController::runChanged);
        facade.timers()->resetTimer(QString::fromStdString(uid));
        CHECK(ran.count() == 0);  // nothing to reset
        facade.timers()->startOrPause(QString::fromStdString(uid));
        CHECK(ran.count() == 1);
        CHECK(changed.count() == 0);
    }
    // Ten minutes go by with it closed.
    const seventhslide::library::TimerRunStore store(tmp.path);
    auto runs = store.load("default");
    REQUIRE(runs.contains(uid));
    runs.at(uid).at_ms -= 10 * k_minute;
    REQUIRE(store.save("default", runs));

    LibrariesFacade again(tmp.path);
    const auto reading = read(again, uid);
    REQUIRE(reading);
    CHECK(reading->state == TimerState::Running);
    REQUIRE(reading->left_ms);
    CHECK(*reading->left_ms <= 20 * k_minute);
    CHECK(*reading->left_ms > 19 * k_minute);

    // Another library's timers are its own, and these still run after it.
    REQUIRE(again.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    REQUIRE(again.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    CHECK_FALSE(read(again, uid));
    CHECK(store.load("default").contains(uid));
    const auto game = add_timer(again, {.name = "Game"}).uid;
    again.timers()->startOrPause(QString::fromStdString(game));
    CHECK(read(again, game)->state == TimerState::Running);
    REQUIRE(again.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    REQUIRE(read(again, uid));
    CHECK(read(again, uid)->state == TimerState::Running);
    REQUIRE(again.libraries()->removeLibrary(QStringLiteral("kids")).isEmpty());
    again.timers()->finish_saving();
    CHECK(store.load("kids").empty());

    again.timers()->resetTimer(QString::fromStdString(uid));
    again.timers()->finish_saving();
    CHECK(store.load("default").empty());
}

TEST_CASE("A service's timers run on while another is open, and go when it is deleted", "[app][timers]")
{
    MemoryFacade facade;
    const auto first = facade.library()->createService(QStringLiteral("First"));
    const auto uid = add_timer(facade, {.service_id = first, .name = "Sermon"}).uid;
    facade.timers()->startOrPause(QString::fromStdString(uid));
    REQUIRE(facade.library()->createService(QStringLiteral("Second")) > 0);
    CHECK(read(facade, uid)->state == TimerState::Running);
    REQUIRE(facade.library()->deleteService(first).isEmpty());
    CHECK_FALSE(read(facade, uid));
}

TEST_CASE("What is said of the timers is said once, and only when it changed", "[app][timers]")
{
    MemoryFacade facade;
    const auto service = facade.library()->createService(QStringLiteral("Sabbath"));
    const auto uid = add_timer(facade, {.service_id = service, .name = "Sermon"}).uid;
    QSignalSpy changed(facade.timers(), &TimersController::timersChanged);
    QSignalSpy ran(facade.timers(), &TimersController::runChanged);

    facade.timers()->refresh();
    facade.timers()->follow_service(service);
    after_sync(facade, {"services"});
    CHECK(changed.count() == 0);
    CHECK(ran.count() == 0);
}

TEST_CASE("Timers another computer edited go on as they are set now", "[app][timers][sync]")
{
    MemoryFacade facade;
    const auto service = facade.library()->createService(QStringLiteral("Sabbath"));
    const auto kept = add_timer(facade, {.name = "Doors"}).uid;
    const auto gone = add_timer(facade, {.service_id = service, .name = "Sermon"}).uid;
    facade.timers()->startOrPause(QString::fromStdString(kept));
    facade.timers()->startOrPause(QString::fromStdString(gone));
    CHECK(read(facade, gone)->state == TimerState::Running);

    QSignalSpy changed(facade.timers(), &TimersController::timersChanged);
    auto& db = *facade.open_library().database();
    db.exec("UPDATE timers SET length_s = 1200 WHERE name = 'Doors'");
    after_sync(facade, {"timers"});
    CHECK(changed.count() == 1);
    REQUIRE(read(facade, kept));
    CHECK(read(facade, kept)->state == TimerState::Running);
    CHECK(read(facade, kept)->length_ms == 20 * k_minute);

    // The service deleted there takes its timer, and its start.
    db.exec("DELETE FROM services");
    after_sync(facade, {"timers", "services"});
    CHECK_FALSE(read(facade, gone));
    CHECK(read(facade, kept));
    CHECK_FALSE(read(facade, seventhslide::model::k_service_start_timer));
}

TEST_CASE("A timer made to count another way has no run left after a restart", "[app][timers]")
{
    const seventhslide::test::TempDir tmp;
    std::string uid;
    {
        LibrariesFacade facade(tmp.path);
        auto timer = add_timer(facade, {.name = "Sermon"});
        uid = timer.uid;
        facade.timers()->startOrPause(QString::fromStdString(uid));
        CHECK(read(facade, uid)->state == TimerState::Running);
        seventhslide::db::TimerRepository repo(*facade.open_library().database());
        for (const auto kind : {TimerKind::Elapsed, TimerKind::Countdown}) {
            timer.kind = kind;
            REQUIRE(repo.update(timer));
            facade.timers()->refresh();
            CHECK(read(facade, uid)->state == TimerState::Idle);
        }
    }
    LibrariesFacade again(tmp.path);
    REQUIRE(read(again, uid));
    CHECK(read(again, uid)->state == TimerState::Idle);
}

TEST_CASE("Timers that could not be read lose nothing kept, and are read again", "[app][timers]")
{
    const seventhslide::test::TempDir tmp;
    LibrariesFacade facade(tmp.path);
    const auto uid = add_timer(facade, {.name = "Sermon"}).uid;
    facade.timers()->startOrPause(QString::fromStdString(uid));
    facade.timers()->finish_saving();

    auto& db = *facade.open_library().database();
    db.exec("ALTER TABLE timers RENAME TO away");
    QSignalSpy failed(facade.timers(), &TimersController::errorOccurred);
    facade.timers()->library_closing();
    facade.timers()->library_opened("default");
    CHECK(failed.count() == 1);
    CHECK_FALSE(read(facade, uid));
    facade.timers()->finish_saving();
    CHECK(seventhslide::library::TimerRunStore(tmp.path).load("default").contains(uid));

    db.exec("ALTER TABLE away RENAME TO timers");
    facade.timers()->refresh();
    REQUIRE(read(facade, uid));
    CHECK(read(facade, uid)->state == TimerState::Running);
}

TEST_CASE("A second copy on the data folder leaves the first's timers as they run", "[app][timers]")
{
    const seventhslide::test::TempDir tmp;
    LibrariesFacade first(tmp.path);
    const auto uid = add_timer(first, {.name = "Sermon"}).uid;
    first.timers()->startOrPause(QString::fromStdString(uid));
    first.timers()->finish_saving();
    const seventhslide::library::TimerRunStore store(tmp.path);
    const auto kept = store.load("default");

    SessionFacade second;
    second.load_libraries(tmp.path, QStringLiteral("another has it"));
    REQUIRE(second.open_active_library());
    REQUIRE(read(second, uid));
    CHECK(read(second, uid)->state == TimerState::Running);
    second.timers()->resetTimer(QString::fromStdString(uid));
    CHECK(read(second, uid)->state == TimerState::Idle);
    second.timers()->finish_saving();
    CHECK(store.load("default") == kept);
}

TEST_CASE("A running timer does not jump when the computer's clock is set", "[app][timers]")
{
    MemoryFacade facade;
    auto& timers = *facade.timers();
    TestClocks clocks(timers);
    const auto shown = [&] { return timers.globalList()->rows().front().time.toStdString(); };
    timers.startOrPause(QString::fromStdString(add_timer(facade, {.name = "Sermon", .length_s = 1800}).uid));
    clocks.pass(10 * k_minute);
    CHECK(shown() == "20:00");

    QSignalSpy changed(&timers, &TimersController::timersChanged);
    clocks.set(60 * k_minute);
    CHECK(shown() == "20:00");
    CHECK(changed.count() == 1);
    clocks.set(-60 * k_minute);
    CHECK(shown() == "20:00");
    CHECK(changed.count() == 2);
    clocks.pass(k_minute);
    CHECK(shown() == "19:00");
    // Less than a second is the two drifting apart, and is time passing.
    clocks.set(900);
    clocks.set(900);
    CHECK(changed.count() == 2);
    CHECK(shown() == "18:59");
}

namespace {

/// Play a Freeform slide of one clock that follows ``timer`` in the library's
/// show.
void play_clock(SessionFacade& facade, const seventhslide::canvas::ClockTimer& timer)
{
    auto doc = seventhslide::freeform::make_document(
        "Clock", {facade.library_show().session().primary_output()->id});
    seventhslide::freeform::Object clock;
    clock.type = seventhslide::freeform::ObjectType::Clock;
    clock.w = 400;
    clock.h = 100;
    clock.clock_mode = seventhslide::canvas::ClockMode::Timer;
    clock.clock_timer = timer;
    doc.decks[0].slides[0].objects.push_back(clock);
    seventhslide::model::FreeformItem item{.name = "Clock", .document = doc.to_json()};
    const auto id = facade.freeform_repo()->create_item(item);
    facade.refresh_library();
    REQUIRE(facade.library_show().live()->playFreeform(static_cast<qint64>(id)));
    QCoreApplication::processEvents();  // the pass that queued
}

/// The library show's first output, as its window is handed its frames.
class Output {
public:
    explicit Output(SessionFacade& facade)
        : id_(seventhslide::test::first_output_id(facade))
    {
        facade.set_output_host(&host_);
        presenter_ = host_.hold_presenter(id_);
    }
    ~Output() { host_.release_presenter(id_); }

    /// Call ``changed`` each time it is presented, while the handle is kept
    /// (``ScenePresenter::watch``).
    [[nodiscard]] std::shared_ptr<void> watch(std::function<void()> changed) const
    {
        return presenter_->watch(std::move(changed));
    }

    /// What its clock reads now; "nothing" when it shows nothing.
    [[nodiscard]] std::string clock() const
    {
        const auto* frame = presenter_->current_frame();
        REQUIRE(frame != nullptr);
        for (const auto& object : frame->objects) {
            if (object.object && object.object->type == seventhslide::canvas::ObjectType::Clock) {
                const auto face =
                    seventhslide::render::clock_face(*object.object, {.clock_timers = frame->clock_timers.get()});
                return face ? face->text : "nothing";
            }
        }
        FAIL("no clock on the output");
        return {};
    }

private:
    seventhslide::render::OutputWindowHost host_;
    QString id_;
    seventhslide::render::ScenePresenter* presenter_ = nullptr;
};

} // namespace

TEST_CASE("A clock on an output follows the open service's timer of its name", "[app][timers][clock]")
{
    MemoryFacade facade;
    const auto first = facade.library()->createService(QStringLiteral("Sabbath"));
    const auto one = add_timer(facade, {.service_id = first, .name = "Sermon", .length_s = 1800}).uid;
    const auto second = facade.library()->createService(QStringLiteral("Vespers"));
    (void)add_timer(facade, {.service_id = second, .name = "Sermon", .length_s = 600});

    const Output output(facade);
    // Opening a service clears what is live: the same clock is played in each.
    const seventhslide::canvas::ClockTimer sermon{.follows = seventhslide::canvas::ClockFollows::Service,
                                                 .name = "Sermon"};
    REQUIRE(facade.library_show().rundown()->openService(second));
    play_clock(facade, sermon);
    CHECK(output.clock() == "10:00");
    REQUIRE(facade.library_show().rundown()->openService(first));
    play_clock(facade, sermon);
    CHECK(output.clock() == "30:00");

    // What the operator does to it is on the output at once.
    facade.timers()->startOrPause(QString::fromStdString(one));
    CHECK(read(facade, one)->state == TimerState::Running);
    auto lengthened = facade.timers()->fieldsOfService(first).front().toMap();
    lengthened[QStringLiteral("lengthS")] = 2100;
    REQUIRE(facade.library()
                ->updateService(first, {{QStringLiteral("timers"),
                                         QVariantMap{{QStringLiteral("kept"), QVariantList{lengthened}},
                                                     {QStringLiteral("removed"), QStringList{}}}}})
                .isEmpty());
    CHECK(QStringList{"35:00", "34:59", "34:58"}.contains(QString::fromStdString(output.clock())));

    // Renamed, it is another timer's name to the clock.
    seventhslide::db::TimerRepository timers(*facade.open_library().database());
    for (auto timer : timers.list_all()) {
        if (timer.uid == one) {
            timer.name = "Message";
            REQUIRE(timers.update(timer));
        }
    }
    facade.timers()->refresh();
    CHECK(output.clock() == "nothing");
}

TEST_CASE("A clock on an output counts to the service open", "[app][timers][clock]")
{
    MemoryFacade facade;
    const Output output(facade);
    // Made with today's date and time on it; taken off, it has none.
    const auto service = facade.library()->createService(QStringLiteral("Sabbath"));
    REQUIRE(facade.library()->updateService(service, {{QStringLiteral("at"), QString()}}).isEmpty());
    play_clock(facade, {.at_end = seventhslide::canvas::ClockEnd::KeepCounting});
    CHECK(output.clock() == "nothing");

    const auto starts = [&](int in_seconds) {
        const auto at = QDateTime::currentDateTime().addSecs(in_seconds).toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
        REQUIRE(facade.library()->updateService(service, {{QStringLiteral("at"), at}}).isEmpty());
    };
    starts(2 * 3600 + 30);
    CHECK(output.clock().starts_with("2:00:"));
    starts(-3600 - 30);
    CHECK(output.clock().starts_with("-1:00:"));
}

TEST_CASE("A clock that changes while its frames are handed out is presented again at once",
          "[app][timers][clock]")
{
    MemoryFacade facade;
    const auto service = facade.library()->createService(QStringLiteral("Sabbath"));
    const auto uid = add_timer(facade, {.service_id = service, .name = "Sermon", .length_s = 1800}).uid;
    const Output output(facade);
    REQUIRE(facade.library_show().rundown()->openService(service));
    play_clock(facade, {.follows = seventhslide::canvas::ClockFollows::Service, .name = "Sermon"});
    facade.timers()->startOrPause(QString::fromStdString(uid));
    REQUIRE(read(facade, uid)->state == TimerState::Running);

    // The output takes its frame, and handing it on lasts into the clock's next
    // second.
    int presented = 0;
    const auto watch = output.watch([&] {
        if (++presented > 1) {
            return;
        }
        const auto painted = output.clock();
        while (output.clock() == painted) {
            QThread::yieldCurrentThread();
        }
    });
    facade.library_show().engine().present();
    REQUIRE(presented == 1);
    // Due by now, so before a timer started here, however slow the computer:
    // not the second after, 1000 ms on.
    QTimer half_second;
    half_second.setSingleShot(true);
    half_second.setTimerType(Qt::PreciseTimer);
    half_second.start(500);
    REQUIRE(seventhslide::test::wait_until([&] { return presented > 1 || !half_second.isActive(); }));
    CHECK(presented > 1);
}

namespace {

using seventhslide::model::TimerAction;
using seventhslide::model::TimerWork;

/// Add a song to the service open, with ``actions``. Its row's id.
qint64 add_row(SessionFacade& facade, const char* title, const std::vector<seventhslide::model::Action>& actions)
{
    auto& show = facade.library_show();
    REQUIRE(seventhslide::test::rundown_adds::add_song(
        *show.rundown(), static_cast<qint64>(seventhslide::test::insert_song(facade, title, "v1\nLine", ""))));
    const auto id = *show.session().service_items().back().item_id;
    REQUIRE(show.rundown()->set_item_actions(id, actions).isEmpty());
    return id;
}

} // namespace

TEST_CASE("An item's actions start, pause and reset timers as it goes live", "[app][timers][actions]")
{
    MemoryFacade facade;
    const auto service = facade.library()->createService(QStringLiteral("Sabbath"));
    const auto sermon = add_timer(facade, {.service_id = service, .name = "Sermon", .length_s = 1800}).uid;
    const auto doors = add_timer(facade, {.name = "Doors", .length_s = 600}).uid;
    (void)add_row(facade, "Start", {TimerAction{TimerWork::Start, sermon}, TimerAction{TimerWork::Start, doors}});
    (void)add_row(facade, "Pause", {TimerAction{TimerWork::Pause, sermon}});
    (void)add_row(facade, "Again", {TimerAction{TimerWork::Reset, sermon}, TimerAction{TimerWork::Start, sermon}});
    TestClocks clocks(*facade.timers());
    const auto play = [&facade](int row) { REQUIRE(facade.library_show().live()->selectServiceItem(row)); };
    const auto elapsed = [&facade](const std::string& uid) {
        return facade.timers()->snapshot()->read(uid, facade.timers()->time())->elapsed_ms;
    };
    const auto state = [&facade](const std::string& uid) {
        return facade.timers()->snapshot()->read(uid, facade.timers()->time())->state;
    };

    play(0);
    CHECK(state(sermon) == TimerState::Running);
    CHECK(state(doors) == TimerState::Running);
    clocks.pass(k_minute);
    play(0);  // running already
    CHECK(elapsed(sermon) == k_minute);
    play(1);
    CHECK(state(sermon) == TimerState::Paused);
    CHECK(state(doors) == TimerState::Running);
    clocks.pass(k_minute);
    CHECK(elapsed(sermon) == k_minute);

    // Reset, then started: said once.
    QSignalSpy ran(facade.timers(), &TimersController::runChanged);
    play(2);
    CHECK(state(sermon) == TimerState::Running);
    CHECK(elapsed(sermon) == 0);
    CHECK(ran.count() == 1);
}

TEST_CASE("A row has the actions its timers leave it", "[app][timers][actions]")
{
    MemoryFacade facade;
    const auto service = facade.library()->createService(QStringLiteral("Sabbath"));
    const auto uid = add_timer(facade, {.name = "Doors"}).uid;
    const auto row = add_row(facade, "Welcome", {TimerAction{TimerWork::Start, uid}});
    auto& rundown = *facade.library_show().rundown();
    const auto has = [&] {
        return seventhslide::test::rundown_row(facade, 0, seventhslide::app::ServiceItemModel::HasActionsRole).toBool();
    };
    CHECK(has());
    CHECK(values_of(rundown.itemActions(row).value(QStringLiteral("timers")).toList(), "name") == QStringList{"Doors"});

    // Another service open meanwhile makes no difference to it.
    (void)facade.library()->createService(QStringLiteral("Vespers"));
    REQUIRE(rundown.openService(service));
    CHECK(has());

    auto fields = facade.timers()->globalFields().front().toMap();
    QSignalSpy changed(rundown.items(), &QAbstractItemModel::dataChanged);
    fields[QStringLiteral("kind")] = QStringLiteral("countdown_to");
    REQUIRE(facade.timers()->keepTimer(fields).isEmpty());
    CHECK_FALSE(has());
    CHECK(changed.count() == 1);
    CHECK(rundown.itemActions(row).value(QStringLiteral("timers")).toList().isEmpty());
    CHECK_FALSE(rundown.set_item_actions(row, {TimerAction{TimerWork::Start, uid}}).isEmpty());
    fields[QStringLiteral("kind")] = QStringLiteral("countdown");
    REQUIRE(facade.timers()->keepTimer(fields).isEmpty());
    CHECK(has());
    REQUIRE(facade.timers()->deleteTimer(QString::fromStdString(uid)).isEmpty());
    CHECK_FALSE(has());
}

TEST_CASE("A timer an action starts is presented with the item that has the action", "[app][timers][actions][clock]")
{
    MemoryFacade facade;
    const auto service = facade.library()->createService(QStringLiteral("Sabbath"));
    const auto uid = add_timer(facade, {.service_id = service, .name = "Sermon", .length_s = 1800}).uid;
    (void)add_row(facade, "Welcome", {TimerAction{TimerWork::Start, uid}});
    const Output output(facade);
    play_clock(facade, {.follows = seventhslide::canvas::ClockFollows::Service, .name = "Sermon"});

    int presented = 0;
    const auto watch = output.watch([&] { ++presented; });
    REQUIRE(facade.library_show().live()->selectServiceItem(0));
    REQUIRE(read(facade, uid)->state == TimerState::Running);
    CHECK(presented == 0);
    QCoreApplication::processEvents();  // the pass that queued
    CHECK(presented == 1);
}

TEST_CASE("The Timers panel lists the open service's timers and the library's apart", "[app][timers][panel]")
{
    MemoryFacade facade;
    auto& timers = *facade.timers();
    auto& own = *timers.serviceList();
    auto& global = *timers.globalList();
    using Names = QStringList;
    const auto listed = [](const TimerListModel& list) { return role_values(list, TimerListModel::NameRole); };
    const auto picked = [&](const char* role) { return own.picked().value(QLatin1StringView(role)); };
    CHECK_FALSE(timers.serviceOpen());
    CHECK(global.picked().isEmpty());
    (void)add_timer(facade, {.name = "Doors", .length_s = 1800});
    CHECK(listed(global) == Names{"Doors"});
    CHECK(own.rows().empty());

    const auto service = facade.library()->createService(QStringLiteral("Sabbath"));
    CHECK(timers.serviceOpen());
    CHECK(picked("name") == QStringLiteral("Service start"));
    // A service's may be called what a global one is.
    const auto uid = QString::fromStdString(add_timer(facade, {.service_id = service, .name = "Doors"}).uid);
    const auto sermon = QString::fromStdString(add_timer(facade, {.service_id = service, .name = "Sermon"}).uid);
    CHECK(listed(own) == Names{"Service start", "Doors", "Sermon"});
    CHECK(listed(global) == Names{"Doors"});

    // The first that can be started, until another is picked. Each list has
    // its own.
    CHECK(picked("uid") == uid);
    own.pick(sermon);
    CHECK(picked("uid") == sermon);
    CHECK(global.picked().value(QStringLiteral("time")) == QStringLiteral("30:00"));

    CHECK(picked("time") == QStringLiteral("5:00"));
    CHECK_FALSE(picked("started").toBool());
    timers.startOrPause(sermon);
    CHECK(picked("running").toBool());
    CHECK(picked("started").toBool());
    timers.startOrPause(sermon);
    CHECK_FALSE(picked("running").toBool());
    timers.resetTimer(sermon);
    // A minute past its five.
    TestClocks clocks(timers);
    timers.startOrPause(sermon);
    clocks.pass(6 * k_minute);
    timers.startOrPause(sermon);
    CHECK(picked("time") == QStringLiteral("-1:00"));
    CHECK(picked("progress") == 1.0);
    timers.resetTimer(sermon);
    CHECK(picked("progress") == 0.0);
    CHECK(picked("time") == QStringLiteral("5:00"));
    CHECK_FALSE(picked("started").toBool());

    // Its timer gone, the first is picked again.
    REQUIRE(facade.library()->updateService(service, {{QStringLiteral("at"), QString()}}).isEmpty());
    CHECK(listed(own) == Names{"Doors", "Sermon"});
    REQUIRE(facade.library()->deleteService(service).isEmpty());
    CHECK(own.picked().isEmpty());
}

TEST_CASE("The Timers panel opens on the tab it was left on", "[app][timers][panel]")
{
    {
        SessionFacade facade;
        facade.timers()->setShownTab(QStringLiteral("global"));
    }
    SessionFacade facade;
    CHECK(facade.timers()->shownTab() == QStringLiteral("global"));
    facade.timers()->setShownTab(QStringLiteral("nowhere"));
    CHECK(facade.timers()->shownTab() == QStringLiteral("service"));
}

TEST_CASE("The library's own timers are added, edited, moved and deleted at once", "[app][timers]")
{
    MemoryFacade facade;
    auto& timers = *facade.timers();
    using Names = QStringList;
    const auto names = [&] { return values_of(timers.globalFields(), "name"); };
    const auto fields = [&](const char* name) {
        auto out = timers.newFields();
        out[QStringLiteral("name")] = QString::fromUtf8(name);
        return out;
    };
    CHECK_FALSE(timers.keepTimer(fields("  ")).isEmpty());
    REQUIRE(timers.keepTimer(fields("Doors")).isEmpty());
    REQUIRE(timers.keepTimer(fields("Break")).isEmpty());
    CHECK_FALSE(timers.keepTimer(fields("doors ")).isEmpty());
    CHECK(names() == Names{"Doors", "Break"});

    auto edited = timers.globalFields().front().toMap();
    const auto first = edited.value(QStringLiteral("uid")).toString();
    REQUIRE(timers.moveTimer(first, 1).isEmpty());
    CHECK(names() == Names{"Break", "Doors"});
    REQUIRE(timers.moveTimer(first, 1).isEmpty());  // last already
    CHECK(names() == Names{"Break", "Doors"});
    edited[QStringLiteral("name")] = QStringLiteral("DOORS");
    edited[QStringLiteral("kind")] = QStringLiteral("elapsed");
    REQUIRE(timers.keepTimer(edited).isEmpty());
    CHECK(timers.globalList()->rows().back().time == QStringLiteral("0:00"));
    edited[QStringLiteral("limitS")] = 480;
    REQUIRE(timers.keepTimer(edited).isEmpty());
    TestClocks clocks(timers);
    timers.startOrPause(first);
    clocks.pass(4 * k_minute);
    CHECK(timers.globalList()->rows().back().progress == 0.5);
    CHECK(timers.globalList()->rows().back().time == QStringLiteral("4:00"));
    edited[QStringLiteral("name")] = QStringLiteral("Break");
    CHECK_FALSE(timers.keepTimer(edited).isEmpty());
    REQUIRE(timers.deleteTimer(first).isEmpty());
    CHECK(names() == Names{"Break"});
    CHECK(timers.deleteTimer(first).isEmpty());
    CHECK_FALSE(timers.keepTimer(edited).isEmpty());  // gone
}

TEST_CASE("The panel's times run", "[app][timers][panel]")
{
    MemoryFacade facade;
    auto& timers = *facade.timers();
    const auto uid = add_timer(facade, {.name = "Up", .kind = TimerKind::Elapsed}).uid;
    timers.startOrPause(QString::fromStdString(uid));
    auto* list = timers.globalList();
    // Not which time: a busy machine may miss a second.
    CHECK(QTest::qWaitFor([&] { return list->rows().front().time != QStringLiteral("0:00"); }, 5000));
}

TEST_CASE("Service Settings keeps the service's timers with its other changes, or none", "[app][timers]")
{
    MemoryFacade facade;
    auto& timers = *facade.timers();
    const auto service = facade.library()->createService(QStringLiteral("Sabbath"));
    const auto welcome = QString::fromStdString(add_timer(facade, {.service_id = service, .name = "Welcome"}).uid);
    const auto sermon = QString::fromStdString(add_timer(facade, {.service_id = service, .name = "Sermon"}).uid);
    timers.startOrPause(sermon);

    auto changed = timers.fieldsOfService(service).back().toMap();
    changed[QStringLiteral("lengthS")] = 2400;
    auto added = timers.newFields();
    added[QStringLiteral("name")] = QStringLiteral("Prayer");
    const auto save = [&](const QVariantList& kept, const QStringList& removed) {
        return facade.library()->updateService(
            service, {{QStringLiteral("name"), QStringLiteral("Vespers")},
                      {QStringLiteral("timers"),
                       QVariantMap{{QStringLiteral("kept"), kept}, {QStringLiteral("removed"), removed}}}});
    };
    const auto title = [&] { return facade.library()->serviceDetails(service).value(QStringLiteral("name")).toString(); };

    // Two of one name: nothing at all is kept.
    auto twice = added;
    twice[QStringLiteral("name")] = QStringLiteral("sermon");
    CHECK_FALSE(save({changed, twice}, {welcome}).isEmpty());
    CHECK(title() == QStringLiteral("Sabbath"));
    CHECK(timers.fieldsOfService(service).size() == 2);

    REQUIRE(save({added, changed}, {welcome}).isEmpty());
    CHECK(title() == QStringLiteral("Vespers"));
    const auto kept = timers.fieldsOfService(service);
    REQUIRE(kept.size() == 2);
    CHECK(kept[0].toMap().value(QStringLiteral("name")) == QStringLiteral("Prayer"));
    CHECK(kept[1].toMap().value(QStringLiteral("uid")) == sermon);
    CHECK(read(facade, sermon.toStdString())->state == TimerState::Running);
}

TEST_CASE("Renaming or deleting a timer says which clocks lose it", "[app][timers]")
{
    MemoryFacade facade;
    CHECK(facade.timers()->clocksNote(QStringLiteral("Sermon"), true).isEmpty());
    play_clock(facade, {.follows = seventhslide::canvas::ClockFollows::Service, .name = "Sermon"});
    const auto note = facade.timers()->clocksNote(QStringLiteral("Sermon"), true);
    CHECK(note.contains(QStringLiteral("Clock")));
    CHECK(note.contains(QStringLiteral("Sermon")));
    CHECK(facade.timers()->clocksNote(QStringLiteral("Sermon"), false).isEmpty());
}
