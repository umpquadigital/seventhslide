// How a schedule entry plays (signage/schedule.hpp): what its speed means,
// the speeds and times it may have, and the data its row plays with.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/signage/schedule.hpp>

using seventhslide::model::SignageEntry;
using seventhslide::signage::default_speed_ms;
using seventhslide::signage::holds_forever;
using seventhslide::signage::is_local_time;
using seventhslide::signage::Pace;
using seventhslide::signage::pace_of;
using seventhslide::signage::play_data;
using seventhslide::signage::speed_refusal;
using seventhslide::signage::times_refusal;

TEST_CASE("Each kind of content has its pace and its starting speed", "[signage][schedule]")
{
    for (const auto* type : {"song", "bible", "freeform"}) {
        CHECK(pace_of(type) == Pace::Steps);
        CHECK(default_speed_ms(type) == 8000);
    }
    for (const auto* type : {"image", "web", "live"}) {
        CHECK(pace_of(type) == Pace::Hold);
        CHECK(default_speed_ms(type) == 10000);
    }
    for (const auto* type : {"video", "audio"}) {
        CHECK(pace_of(type) == Pace::Media);
        CHECK(default_speed_ms(type) == 0);
    }
    CHECK_FALSE(pace_of("divider"));
}

TEST_CASE("A step shows for a second or more; held content and media may also go on to the end",
          "[signage][schedule]")
{
    CHECK(speed_refusal("song", 1000).empty());
    CHECK_FALSE(speed_refusal("song", 999).empty());
    CHECK_FALSE(speed_refusal("song", 0).empty());
    CHECK(speed_refusal("image", 0).empty());
    CHECK(speed_refusal("video", 0).empty());
    CHECK_FALSE(speed_refusal("video", 500).empty());
    CHECK_FALSE(speed_refusal("image", 1500).empty());
    CHECK(speed_refusal("audio", 24LL * 60 * 60 * 1000).empty());
    CHECK_FALSE(speed_refusal("audio", 24LL * 60 * 60 * 1000 + 1000).empty());
    CHECK_FALSE(speed_refusal("divider", 8000).empty());
}

TEST_CASE("Starts and Ends are local times of real dates, and an end comes after its start",
          "[signage][schedule]")
{
    CHECK(is_local_time("2026-03-29T01:30:00"));
    CHECK(is_local_time("2028-02-29T23:59:59"));
    CHECK_FALSE(is_local_time("2027-02-29T10:00:00"));
    CHECK_FALSE(is_local_time("2026-03-29T24:00:00"));
    CHECK_FALSE(is_local_time("2026-03-29 01:30:00"));
    CHECK_FALSE(is_local_time("2026-3-29T01:30:00"));
    CHECK_FALSE(is_local_time("2026-03-29T01:30:60"));
    CHECK_FALSE(is_local_time("2026-03-29T01:60:00"));
    CHECK_FALSE(is_local_time("2026-03-29T01:30:0x"));
    CHECK_FALSE(is_local_time("2026-03-29T01:30:00Z"));
    CHECK_FALSE(is_local_time("2026-03-29T01:30:00.000"));
    CHECK_FALSE(is_local_time("0000-03-29T01:30:00"));
    CHECK_FALSE(is_local_time("\xEF\xBB\xBF" "2026-03-29T01:30:00"));
    CHECK_FALSE(is_local_time(""));
    CHECK(times_refusal("", "").empty());
    CHECK(times_refusal("2026-03-29T09:00:00", "").empty());
    CHECK(times_refusal("", "2026-03-29T09:00:00").empty());
    CHECK(times_refusal("2026-03-29T09:00:00", "2026-03-29T09:00:01").empty());
    CHECK_FALSE(times_refusal("2026-03-29T09:00:00", "2026-03-29T09:00:00").empty());
    CHECK_FALSE(times_refusal("2026-03-29T09:00:00", "2026-03-28T23:00:00").empty());
    CHECK_FALSE(times_refusal("tomorrow", "").empty());
}

TEST_CASE("Only held content Until it ends and Forever holds its stack", "[signage][schedule]")
{
    CHECK(holds_forever("image", 0, false));
    CHECK_FALSE(holds_forever("image", 0, true));
    CHECK_FALSE(holds_forever("image", 10000, false));
    CHECK_FALSE(holds_forever("video", 0, false));
    CHECK_FALSE(holds_forever("song", 0, false));
}

TEST_CASE("A row plays video or audio from the start, looping it only for a set time",
          "[signage][schedule]")
{
    SignageEntry e{.item_type = "video",
                   .data = {{"filename", "clip.mp4"}, {"loop", true}, {"stack_id", "main"}}};
    auto data = play_data(e);
    CHECK(data["autoplay"] == true);
    CHECK(data["loop"] == false);
    CHECK(data["stack_id"] == "main");
    e.speed_ms = 30000;
    CHECK(play_data(e)["loop"] == true);
    e.item_type = "song";
    e.data = {{"title", "Notices"}};
    CHECK(play_data(e) == e.data);
    CHECK(seventhslide::signage::content_data(data) ==
          nlohmann::json{{"filename", "clip.mp4"}, {"stack_id", "main"}});
}
