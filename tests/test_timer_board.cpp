// The timers as they run (timer_board.hpp): what each reads, and the
// operator's start, pause and reset.
#include <catch2/catch_test_macros.hpp>

#include <seventhslide/scene/chrome_text.hpp>
#include <seventhslide/session/timer_board.hpp>

#include <QDateTime>
#include <QTimeZone>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using seventhslide::canvas::ClockEnd;
using seventhslide::canvas::ClockFollows;
using seventhslide::canvas::ClockTimer;
using seventhslide::library::TimerRun;
using seventhslide::library::TimerRuns;
using seventhslide::model::Timer;
using seventhslide::model::TimerKind;
using seventhslide::scene::ClockReading;
using seventhslide::scene::format_timer;
using seventhslide::session::TimerBoard;
using seventhslide::session::TimerReading;
using seventhslide::session::TimerState;

namespace {

constexpr std::int64_t k_second = 1000;
constexpr std::int64_t k_minute = 60 * k_second;
constexpr std::int64_t k_hour = 60 * k_minute;

const QDateTime k_ten(QDate(2026, 12, 20), QTime(10, 0));

QDateTime after(std::int64_t ms)
{
    return k_ten.addMSecs(ms);
}

Timer countdown(int minutes)
{
    return {.uid = "a", .name = "Sermon", .length_s = minutes * 60};
}

Timer elapsed(int limit_minutes)
{
    return {.uid = "a", .name = "Sermon", .kind = TimerKind::Elapsed, .limit_s = limit_minutes * 60};
}

Timer countdown_to(QTime time)
{
    return {.uid = "a",
            .name = "Doors",
            .kind = TimerKind::CountdownTo,
            .time_of_day_s = QTime(0, 0).secsTo(time)};
}

TimerBoard board_with(Timer timer)
{
    TimerBoard board;
    (void)board.set_timers({std::move(timer)}, k_ten);
    return board;
}

TimerReading read(const TimerBoard& board, const QDateTime& now, std::string_view uid = "a")
{
    const auto reading = board.read(uid, now);
    REQUIRE(reading);
    return *reading;
}

/// What a clock shows; "nothing" when it shows nothing.
std::string shown(const TimerBoard& board, const ClockTimer& clock, const QDateTime& now)
{
    const auto reading = board.read_clock(clock, now.toMSecsSinceEpoch());
    return reading ? reading->text : "nothing";
}

} // namespace

TEST_CASE("A countdown counts down while it runs, and holds while paused", "[session][timers]")
{
    auto board = board_with(countdown(5));
    CHECK(read(board, k_ten).state == TimerState::Idle);
    CHECK(read(board, after(k_hour)).left_ms == 5 * k_minute);  // no time passes for it

    REQUIRE(board.start("a", k_ten));
    CHECK_FALSE(board.start("a", after(k_second)));  // it runs already
    CHECK(read(board, after(90 * k_second)).state == TimerState::Running);
    CHECK(read(board, after(90 * k_second)).left_ms == 210 * k_second);
    CHECK(read(board, after(90 * k_second)).elapsed_ms == 90 * k_second);

    REQUIRE(board.pause("a", after(90 * k_second)));
    CHECK_FALSE(board.pause("a", after(k_hour)));
    CHECK(read(board, after(k_hour)).state == TimerState::Paused);
    CHECK(read(board, after(k_hour)).left_ms == 210 * k_second);

    REQUIRE(board.start("a", after(k_hour)));
    CHECK(read(board, after(k_hour + 10 * k_second)).left_ms == 200 * k_second);

    REQUIRE(board.reset("a"));
    CHECK_FALSE(board.reset("a"));
    CHECK(read(board, after(k_hour)).state == TimerState::Idle);
    CHECK(read(board, after(k_hour)).left_ms == 5 * k_minute);
}

TEST_CASE("A timer past its time counts on into overtime", "[session][timers]")
{
    const auto after_six_minutes = [](Timer timer) {
        auto board = board_with(std::move(timer));
        REQUIRE(board.start("a", k_ten));
        return read(board, after(6 * k_minute));
    };
    SECTION("a countdown")
    {
        const auto r = after_six_minutes(countdown(5));
        CHECK(r.state == TimerState::Running);
        CHECK(r.left_ms == -k_minute);
    }
    SECTION("a count up past its limit")
    {
        const auto r = after_six_minutes(elapsed(5));
        CHECK(r.elapsed_ms == 6 * k_minute);
        CHECK(r.left_ms == -k_minute);
    }
    SECTION("a count up with no limit has no end")
    {
        const auto r = after_six_minutes(elapsed(0));
        CHECK(r.state == TimerState::Running);
        CHECK(r.elapsed_ms == 6 * k_minute);
        CHECK_FALSE(r.left_ms);
        CHECK_FALSE(r.length_ms);
    }
}

TEST_CASE("Two clocks on one timer each do their own at its end", "[session][timers][clock]")
{
    const auto clock = [](ClockEnd at_end) {
        return ClockTimer{.follows = ClockFollows::Library, .name = "Sermon", .at_end = at_end};
    };
    SECTION("a countdown")
    {
        auto board = board_with(countdown(5));
        REQUIRE(board.start("a", k_ten));
        for (const auto at_end : {ClockEnd::Stop, ClockEnd::KeepCounting, ClockEnd::Hide}) {
            CHECK(shown(board, clock(at_end), after(5 * k_minute - 1)) == "0:01");
        }
        const auto late = after(5 * k_minute + 45 * k_second);
        CHECK(shown(board, clock(ClockEnd::Stop), late) == "0:00");
        CHECK(shown(board, clock(ClockEnd::KeepCounting), late) == "-0:45");
        CHECK(shown(board, clock(ClockEnd::Hide), late) == "nothing");
        // Stopped, it stands still, and is not in overtime.
        const auto stopped = board.read_clock(clock(ClockEnd::Stop), late.toMSecsSinceEpoch());
        REQUIRE(stopped);
        CHECK(stopped->changes_in_ms == 0);
        CHECK_FALSE(stopped->over);
        const auto counting = board.read_clock(clock(ClockEnd::KeepCounting), late.toMSecsSinceEpoch());
        REQUIRE(counting);
        CHECK(counting->over);
        // Nor is one that goes on until it reads past its end.
        const auto at_zero = after(5 * k_minute + 999);
        CHECK(shown(board, clock(ClockEnd::KeepCounting), at_zero) == "0:00");
        CHECK_FALSE(board.read_clock(clock(ClockEnd::KeepCounting), at_zero.toMSecsSinceEpoch())->over);

        // Made a minute longer, each counts again.
        (void)board.set_timers({countdown(6)}, late);
        for (const auto at_end : {ClockEnd::Stop, ClockEnd::KeepCounting, ClockEnd::Hide}) {
            CHECK(shown(board, clock(at_end), late) == "0:15");
        }
        // Not started, none is at an end.
        REQUIRE(board.reset("a"));
        CHECK(shown(board, clock(ClockEnd::Hide), late) == "6:00");
    }
    SECTION("a count up at its limit")
    {
        auto board = board_with(elapsed(5));
        REQUIRE(board.start("a", k_ten));
        CHECK(shown(board, clock(ClockEnd::Stop), after(6 * k_minute)) == "5:00");
        CHECK(shown(board, clock(ClockEnd::KeepCounting), after(6 * k_minute)) == "6:00");
        CHECK(shown(board, clock(ClockEnd::Hide), after(6 * k_minute)) == "nothing");
    }
    SECTION("a count up with no limit never ends")
    {
        auto board = board_with(elapsed(0));
        REQUIRE(board.start("a", k_ten));
        CHECK(shown(board, clock(ClockEnd::Hide), after(6 * k_minute)) == "6:00");
    }
}

TEST_CASE("A countdown to a time runs by itself, to the next day's four hours after it", "[session][timers]")
{
    auto board = board_with(countdown_to(QTime(10, 30)));
    CHECK(read(board, k_ten).state == TimerState::Running);
    CHECK(read(board, k_ten).left_ms == 30 * k_minute);
    CHECK_FALSE(read(board, k_ten).length_ms);
    CHECK(read(board, after(k_hour)).left_ms == -30 * k_minute);
    CHECK(read(board, after(4 * k_hour + 30 * k_minute)).left_ms == -4 * k_hour);
    CHECK(*read(board, after(4 * k_hour + 31 * k_minute)).left_ms > 19 * k_hour);

    // Nobody works it.
    CHECK_FALSE(board.start("a", k_ten));
    CHECK_FALSE(board.pause("a", k_ten));
    CHECK(board.runs().empty());
}

TEST_CASE("A countdown to a time just before midnight is over just after it", "[session][timers]")
{
    const QDateTime half_past_midnight(QDate(2026, 12, 21), QTime(0, 30));
    const auto board = board_with(countdown_to(QTime(23, 30)));
    CHECK(read(board, half_past_midnight).left_ms == -k_hour);
}

TEST_CASE("The time a countdown counts to is local, whatever clock it is read by", "[session][timers]")
{
    const auto board = board_with(countdown_to(QTime(10, 30)));
    CHECK(read(board, k_ten.toUTC()).left_ms == 30 * k_minute);
}

TEST_CASE("The service's start is counted down to while a service with a date is open", "[session][timers]")
{
    constexpr auto start = seventhslide::model::k_service_start_timer;
    TimerBoard board;
    CHECK_FALSE(board.read(start, k_ten));
    board.set_open_service(1, after(2 * 24 * k_hour));
    CHECK(read(board, k_ten, start).left_ms == 2 * 24 * k_hour);
    CHECK(read(board, after(3 * 24 * k_hour), start).left_ms == -24 * k_hour);
    CHECK_FALSE(board.start(start, k_ten));
    board.set_open_service(1, std::nullopt);
    CHECK_FALSE(board.read(start, k_ten));
}

TEST_CASE("A run goes on under its timer's new length, and goes with its timer", "[session][timers]")
{
    auto board = board_with(countdown(5));
    REQUIRE(board.start("a", k_ten));
    CHECK_FALSE(board.set_timers({countdown(10)}, k_ten));
    CHECK(read(board, after(k_minute)).left_ms == 9 * k_minute);

    SECTION("counting another way")
    {
        CHECK(board.set_timers({elapsed(10)}, after(k_minute)));
        CHECK(read(board, after(k_minute)).state == TimerState::Idle);
    }
    SECTION("deleted")
    {
        CHECK(board.set_timers({}, after(k_minute)));
        CHECK_FALSE(board.read("a", k_ten));
        CHECK_FALSE(board.start("a", k_ten));
    }
    CHECK(board.runs().empty());
}

TEST_CASE("Runs kept are taken up where the clock has them", "[session][timers]")
{
    auto board = board_with(countdown(60));
    REQUIRE(board.start("a", k_ten));
    const auto kept = board.runs();

    auto again = board_with(countdown(60));
    SECTION("as if it had never closed")
    {
        again.restore(kept, after(20 * k_minute));
        CHECK(read(again, after(20 * k_minute)) == read(board, after(20 * k_minute)));
        CHECK(read(again, after(20 * k_minute)).left_ms == 40 * k_minute);
    }
    SECTION("not one of another day")
    {
        again.restore(kept, after(26 * k_hour));
        CHECK(read(again, after(26 * k_hour)).state == TimerState::Idle);
    }
    SECTION("with the clock not yet set, right once it is")
    {
        const QDateTime unset(QDate(1970, 1, 2), QTime(0, 0));
        again.restore(kept, unset);
        CHECK(read(again, unset).left_ms == 60 * k_minute);
        CHECK(read(again, after(20 * k_minute)).left_ms == 40 * k_minute);
    }
    SECTION("but for a timer no longer there")
    {
        TimerBoard empty;
        empty.restore(kept, after(k_minute));
        CHECK(empty.runs().empty());
    }
}

TEST_CASE("A timer in overtime made longer is back within its time", "[session][timers]")
{
    auto board = board_with(countdown(5));
    REQUIRE(board.start("a", k_ten));
    CHECK_FALSE(board.set_timers({countdown(20)}, after(8 * k_minute)));
    CHECK(read(board, after(9 * k_minute)).state == TimerState::Running);
    CHECK(read(board, after(9 * k_minute)).left_ms == 11 * k_minute);
}

TEST_CASE("A run is another day's a day after its end, open or closed", "[session][timers]")
{
    // Read by the board it ran on, and by one that takes it up then.
    const auto state_after = [](Timer timer, std::int64_t ms) {
        auto board = board_with(timer);
        REQUIRE(board.start("a", k_ten));
        auto again = board_with(timer);
        again.restore(board.runs(), after(ms));
        CHECK(read(again, after(ms)) == read(board, after(ms)));
        return read(board, after(ms)).state;
    };
    constexpr auto day = 24 * k_hour;
    CHECK(state_after(countdown(5), day + 4 * k_minute) == TimerState::Running);
    CHECK(state_after(countdown(5), day + 6 * k_minute) == TimerState::Idle);
    // One of two days is still running on its second.
    CHECK(state_after(countdown(50 * 60), 49 * k_hour) == TimerState::Running);
    CHECK(state_after(elapsed(0), day - k_minute) == TimerState::Running);
    CHECK(state_after(elapsed(0), day + k_minute) == TimerState::Idle);

    // It starts from the top then.
    auto board = board_with(countdown(5));
    REQUIRE(board.start("a", k_ten));
    REQUIRE(board.start("a", after(2 * day)));
    CHECK(read(board, after(2 * day)).left_ms == 5 * k_minute);
}

TEST_CASE("A run does not jump when the computer's clock is set", "[session][timers]")
{
    auto board = board_with(countdown(60));
    REQUIRE(board.start("a", k_ten));
    // Ten minutes in, it is put right by half an hour, either way.
    for (const auto by : {30 * k_minute, -30 * k_minute}) {
        auto moved = board;
        CHECK(moved.clock_moved(after(10 * k_minute).toMSecsSinceEpoch(), by));
        CHECK(read(moved, after(10 * k_minute + by)).left_ms == 50 * k_minute);
    }
    // One worked by a clock ahead of this one is by the right clock already.
    CHECK_FALSE(board.clock_moved(after(-k_hour).toMSecsSinceEpoch(), k_hour));
    CHECK(read(board, after(10 * k_minute)).left_ms == 50 * k_minute);
}

TEST_CASE("A countdown to a time is to that hour across daylight saving", "[session][timers]")
{
    // The change is this computer's own zone's, found as tests run in any.
    const auto zone = QTimeZone::systemTimeZone();
    const auto changes = zone.transitions(QDateTime(QDate(2026, 1, 1), QTime(0, 0)), QDateTime(QDate(2027, 1, 1), QTime(0, 0)));
    if (changes.isEmpty()) {
        SKIP("no daylight saving here");
    }
    for (const auto& change : changes) {
        const auto noon_before = QDateTime(change.atUtc.toLocalTime().date().addDays(-1), QTime(12, 0));
        const auto day_of = noon_before.date().addDays(1);
        auto board = board_with(countdown_to(QTime(7, 0)));
        // 19 hours by the clock on the wall, but more or fewer to wait.
        const auto left = *read(board, noon_before).left_ms;
        CHECK(noon_before.addMSecs(left) == QDateTime(day_of, QTime(7, 0)));
        CHECK(left != 19 * k_hour);
    }
}

TEST_CASE("A timer's time is written the way it is said", "[scene][timers]")
{
    CHECK(format_timer(0) == "0:00");
    CHECK(format_timer(9) == "0:09");
    CHECK(format_timer(245) == "4:05");
    CHECK(format_timer(3845) == "1:04:05");
    CHECK(format_timer(100 * 3600) == "100:00:00");
    CHECK(format_timer(-45) == "-0:45");
    CHECK(format_timer(-3661) == "-1:01:01");
}

TEST_CASE("A length of time is read as people type one", "[scene][timers]")
{
    using seventhslide::scene::parse_timer;
    CHECK(parse_timer("30") == 1800);
    CHECK(parse_timer(" 4:05 ") == 245);
    CHECK(parse_timer("90:00") == 5400);
    CHECK(parse_timer("1:04:05") == 3845);
    CHECK(parse_timer("0") == 0);
    CHECK(parse_timer("99:59:59") == seventhslide::model::k_timer_max_length_s);
    for (const char* wrong : {"", " ", ":", "4:", ":30", "4:60", "1:60:00", "1:2:3:4", "-5", "4.5", "5m", "100:00:00",
                              "99999999999999999999"}) {
        INFO(wrong);
        CHECK_FALSE(parse_timer(wrong));
    }
}

TEST_CASE("A clock counts to the service, and at its start does what the clock is set to", "[session][timers][clock]")
{
    TimerBoard board;
    const ClockTimer stop;
    const ClockTimer hide{.at_end = ClockEnd::Hide};
    const ClockTimer over{.at_end = ClockEnd::KeepCounting};
    CHECK(shown(board, stop, k_ten) == "nothing");  // no service open
    board.set_open_service(1, std::nullopt);
    CHECK(shown(board, stop, k_ten) == "nothing");  // no date on it

    board.set_open_service(1, after(5 * k_minute));
    for (const auto& clock : {stop, hide, over}) {
        CHECK(shown(board, clock, k_ten) == "5:00");
        CHECK(shown(board, clock, after(5 * k_minute - 1)) == "0:01");
    }
    const auto over_at = [&](const ClockTimer& clock, std::int64_t ms) {
        const auto reading = board.read_clock(clock, after(ms).toMSecsSinceEpoch());
        REQUIRE(reading);
        return reading->over;
    };
    CHECK_FALSE(over_at(over, 5 * k_minute));
    CHECK(over_at(over, 5 * k_minute + 45 * k_second));
    CHECK_FALSE(over_at(stop, 5 * k_minute + 45 * k_second));

    // One clock's end is its own: the foldback's goes on where the
    // projector's is gone.
    const auto late = after(5 * k_minute + 45 * k_second);
    CHECK(shown(board, stop, late) == "0:00");
    CHECK(shown(board, hide, late) == "nothing");
    CHECK(shown(board, over, late) == "-0:45");
    CHECK(shown(board, over, after(k_hour)) == "-55:00");

    // Last week's service, opened again to look at.
    CHECK(shown(board, over, after(26 * k_hour)) == "nothing");
    CHECK(shown(board, stop, after(26 * k_hour)) == "0:00");
}

TEST_CASE("A clock finds its timer by name, at its own level and in the service open", "[session][timers][clock]")
{
    const auto timer = [](std::string uid, std::string name, std::optional<std::int64_t> service, int minutes) {
        return Timer{.uid = std::move(uid), .service_id = service, .name = std::move(name), .length_s = minutes * 60};
    };
    TimerBoard board;
    (void)board.set_timers({timer("a", "Sermon", 1, 30), timer("b", " sermon ", 2, 40), timer("c", "Sermon", {}, 50),
                            timer("d", "Break", {}, 10), timer("e", "Prayer", 2, 5)},
                           k_ten);
    const auto service = [](std::string name) {
        return ClockTimer{.follows = ClockFollows::Service, .name = std::move(name)};
    };
    const auto library = [](std::string name) {
        return ClockTimer{.follows = ClockFollows::Library, .name = std::move(name)};
    };
    // None open: the library's own is no stand-in for a service's.
    CHECK(shown(board, service("Sermon"), k_ten) == "nothing");
    CHECK(shown(board, library("Sermon"), k_ten) == "50:00");

    board.set_open_service(1, std::nullopt);
    CHECK(shown(board, service("Sermon"), k_ten) == "30:00");
    CHECK(shown(board, service("Prayer"), k_ten) == "nothing");  // another service's
    CHECK(shown(board, service("Break"), k_ten) == "nothing");   // the library's
    CHECK(shown(board, service(""), k_ten) == "nothing");

    board.set_open_service(2, std::nullopt);
    CHECK(shown(board, service("SERMON"), k_ten) == "40:00");
    CHECK(shown(board, library(" break"), k_ten) == "10:00");
    CHECK(shown(board, library("Prayer"), k_ten) == "nothing");

    // It shows how that one runs.
    REQUIRE(board.start("e", k_ten));
    CHECK(shown(board, service("Prayer"), after(k_minute)) == "4:00");
}

TEST_CASE("A clock says when its time next changes, to the millisecond", "[session][timers][clock]")
{
    using seventhslide::session::clock_reading;
    // Each reading holds until just before its change, and has gone at it.
    const auto check = [](const TimerBoard& board, const Timer& timer, std::int64_t ms) {
        INFO(ms);
        const auto at = [&](std::int64_t t) { return clock_reading(timer, read(board, after(t))); };
        const auto now = at(ms);
        REQUIRE(now.changes_in_ms >= 1);
        REQUIRE(now.changes_in_ms <= k_second);
        CHECK(at(ms + now.changes_in_ms - 1).text == now.text);
        CHECK(at(ms + now.changes_in_ms).text != now.text);
    };
    const auto down = countdown(1);
    auto board = board_with(down);
    CHECK(clock_reading(down, read(board, k_ten)).changes_in_ms == 0);  // not started
    REQUIRE(board.start("a", k_ten));
    for (const std::int64_t ms : {0, 1, 999, 1000, 58'999, 59'000, 59'999, 60'001, 60'999, 61'000, 61'001}) {
        check(board, down, ms);
    }
    const auto up = elapsed(0);
    board = board_with(up);
    REQUIRE(board.start("a", k_ten));
    for (const std::int64_t ms : {0, 1, 999, 1000, 60'000}) {
        check(board, up, ms);
    }
    REQUIRE(board.pause("a", after(k_minute + 500)));
    CHECK(clock_reading(up, read(board, after(k_hour))) == ClockReading{.text = "1:00"});
}
