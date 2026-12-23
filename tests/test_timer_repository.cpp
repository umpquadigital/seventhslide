// The timers in the library (timer_repository.hpp) and what they are held to.
#include <catch2/catch_test_macros.hpp>

#include <seventhslide/canvas/object.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/timer_names.hpp>
#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/freeform/doc_edit.hpp>

#include "test_qt_app.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using seventhslide::db::Database;
using seventhslide::db::TimerRepository;
using seventhslide::model::Timer;
using seventhslide::model::TimerKind;

namespace {

Database new_library()
{
    seventhslide::test::ensure_qt_application();
    auto db = Database::open_memory();
    seventhslide::db::ensure_schema(db);
    return db;
}

std::vector<std::string> names(TimerRepository& repo)
{
    std::vector<std::string> out;
    for (const auto& timer : repo.list_all()) {
        out.push_back(timer.name);
    }
    return out;
}

using Names = std::vector<std::string>;

} // namespace

TEST_CASE("A timer is read back as it was made and edited", "[db][timers]")
{
    auto db = new_library();
    TimerRepository repo(db);
    Timer timer{.name = "  Sermon ",
                .kind = TimerKind::Elapsed,
                .length_s = 1800,
                .limit_s = 2700,
                .time_of_day_s = 37800};
    const auto id = repo.create(timer);
    CHECK(timer.name == "Sermon");
    CHECK(timer.uid.size() == 32);
    CHECK(repo.list_all() == std::vector{timer});

    timer.name = "Message";
    timer.kind = TimerKind::CountdownTo;
    REQUIRE(repo.update(timer));
    CHECK(repo.list_all() == std::vector{timer});

    REQUIRE(repo.remove(id));
    CHECK_FALSE(repo.remove(id));
    CHECK_FALSE(repo.update(timer));
    CHECK(repo.list_all().empty());
}

TEST_CASE("Timers list the library's own first, each service's in its order", "[db][timers]")
{
    auto db = new_library();
    seventhslide::db::ServiceRepository services(db);
    const auto service = services.create_service("Sabbath");
    TimerRepository repo(db);
    std::vector<std::int64_t> own;
    for (const char* name : {"Welcome", "Sermon"}) {
        Timer timer{.service_id = service, .name = name};
        own.push_back(repo.create(timer));
    }
    Timer doors{.name = "Doors"};
    (void)repo.create(doors);
    CHECK(names(repo) == Names{"Doors", "Welcome", "Sermon"});
    std::ranges::reverse(own);
    repo.reorder(service, own);
    CHECK(names(repo) == Names{"Doors", "Sermon", "Welcome"});

    // A service's timers go with it, and only they.
    REQUIRE(services.delete_service(service));
    CHECK(names(repo) == Names{"Doors"});
}

TEST_CASE("A timer another computer wrote is held in range", "[db][timers]")
{
    auto db = new_library();
    db.exec("INSERT INTO timers (name, kind, length_s, limit_s, time_of_day_s) "
            "VALUES ('x', 'sundial', -5, -6, 999999)");
    const auto timers = TimerRepository(db).list_all();
    REQUIRE(timers.size() == 1);
    CHECK(timers[0].kind == TimerKind::Countdown);
    CHECK(timers[0].length_s == 1);
    CHECK(timers[0].limit_s == 0);
    CHECK(timers[0].time_of_day_s == seventhslide::model::k_seconds_a_day - 1);
}

TEST_CASE("A service's timers are kept as they were edited together", "[db][timers]")
{
    auto db = new_library();
    const auto service = seventhslide::db::ServiceRepository(db).create_service("Sabbath");
    TimerRepository repo(db);
    std::vector<Timer> made;
    for (const char* name : {"Welcome", "Sermon", "Offering"}) {
        made.push_back({.service_id = service, .name = name});
        (void)repo.create(made.back());
    }
    Timer global{.name = "Doors"};
    (void)repo.create(global);
    // One another computer adds while these are being edited.
    Timer arrived{.service_id = service, .name = "Baptism"};
    (void)repo.create(arrived);

    auto sermon = made[1];
    sermon.name = "Message";
    sermon.length_s = 2400;
    repo.save_service(service, {sermon, Timer{.name = "Prayer"}, made[0]}, {made[2].uid});
    CHECK(names(repo) == Names{"Doors", "Message", "Prayer", "Welcome", "Baptism"});
    const auto kept = repo.list(service);
    REQUIRE(kept.size() == 4);
    CHECK(kept[0].uid == made[1].uid);
    CHECK(kept[0].length_s == 2400);
    CHECK(kept[1].uid.size() == 32);
    CHECK(repo.list(std::nullopt).size() == 1);

    // One another computer deleted meanwhile is made again.
    REQUIRE(repo.remove(*made[0].id));
    repo.save_service(service, {made[0]}, {});
    CHECK(repo.list(service).front().name == "Welcome");
}

TEST_CASE("Two names are one timer's whatever their case and spaces", "[db][timers]")
{
    using seventhslide::db::shared_timer_name;
    using seventhslide::db::timer_name_key;
    CHECK(timer_name_key(" Sermon ") == timer_name_key("SERMON"));
    CHECK(timer_name_key("ÉGLISE") == timer_name_key("église"));
    CHECK(timer_name_key("Sermon 2") != timer_name_key("Sermon"));
    CHECK(shared_timer_name({{.name = "Sermon"}, {.name = "Prayer"}}).empty());
    CHECK(shared_timer_name({{.name = "Sermon"}, {.name = "Prayer"}, {.name = "sermon "}}) == "sermon ");
}

TEST_CASE("What has a clock that looks for a timer is found by the timer's name", "[db][timers]")
{
    namespace cv = seventhslide::canvas;
    auto db = new_library();
    seventhslide::db::FreeformRepository slides(db);
    const auto slide = [&](const std::string& name, cv::ClockMode mode, const cv::ClockTimer& timer) {
        auto doc = seventhslide::freeform::make_document(name, {"out-main"});
        seventhslide::freeform::Object clock;
        clock.type = seventhslide::freeform::ObjectType::Clock;
        clock.clock_mode = mode;
        clock.clock_timer = timer;
        doc.decks[0].slides[0].objects.push_back(clock);
        seventhslide::model::FreeformItem item;
        item.name = name;
        item.document = doc.to_json();
        (void)slides.create_item(item);
        return doc.to_json();
    };
    using cv::ClockFollows;
    const auto sermon = slide("Foldback card", cv::ClockMode::Timer, {.follows = ClockFollows::Service, .name = "sermon"});
    slide("Lobby", cv::ClockMode::Timer, {.follows = ClockFollows::Library, .name = "Sermon"});
    slide("Start", cv::ClockMode::Timer, {});
    // Set to the time of day again, it only remembers the timer.
    slide("Old", cv::ClockMode::WallClock, {.follows = ClockFollows::Service, .name = "Sermon"});

    using Where = std::vector<std::string>;
    const auto looking = [&](ClockFollows follows, const char* name) {
        return seventhslide::db::clocks_looking_for(db, follows, name);
    };
    CHECK(looking(ClockFollows::Service, "Sermon") == Where{"Foldback card"});
    CHECK(looking(ClockFollows::Library, "Sermon") == Where{"Lobby"});
    CHECK(looking(ClockFollows::Service, "Prayer").empty());
    CHECK(looking(ClockFollows::Service, "").empty());

    // A service holds its own copy of a slide.
    seventhslide::db::ServiceRepository services(db);
    const auto service = services.create_service("Sabbath");
    (void)services.add_item(service, "freeform", {{"document", sermon}});
    (void)services.add_item(service, "freeform", {{"document", sermon}});
    CHECK(looking(ClockFollows::Service, "Sermon") == Where{"Foldback card", "Sabbath"});
}
