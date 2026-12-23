// Which connection each media file is asked of (media_plan.hpp): worked out
// from the connections' routes and the fetch table alone. Plain C++, no
// connection.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <seventhslide/link/media_plan.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using seventhslide::db::MediaDigest;
using seventhslide::link::FetchTable;
using seventhslide::link::goes_before;
using seventhslide::link::k_large_at_once;
using seventhslide::link::k_large_media;
using seventhslide::link::k_media_at_once;
using seventhslide::link::k_media_lost_seconds;
using seventhslide::link::k_media_stretch;
using seventhslide::link::MediaAsk;
using seventhslide::link::MediaOnWay;
using seventhslide::link::MediaSource;
using seventhslide::link::MediaWanted;
using seventhslide::link::plan_media;
using seventhslide::link::Route;
using Said = FetchTable::Said;

namespace {

const std::string k_lib = "lib";
const FetchTable::Time k_start{};
const char k_one_peer = 'a';
const char k_other_peer = 'b';
const char k_third_peer = 'c';
const FetchTable::Owner k_one = &k_one_peer;
const FetchTable::Owner k_other = &k_other_peer;
const FetchTable::Owner k_third = &k_third_peer;

/// A megabyte a second, well under what a stretch of anything large takes.
constexpr double k_rate = 1'000'000;
constexpr auto k_nothing = std::nullopt;

MediaDigest file(const std::string& name, std::int64_t size = 1000)
{
    return {name, size, "root"};
}

std::string held(const std::string& name)
{
    return "media/" + name;
}

MediaSource source(FetchTable::Owner by, Route route, std::size_t files = 0)
{
    return {.by = by, .libraries = {k_lib}, .route = route, .files = files};
}

/// What went where: the file, who is asked for it, and who lets go of it.
using Given = std::vector<std::tuple<std::string, FetchTable::Owner, FetchTable::Owner>>;

struct Media {
    FetchTable table;
    std::set<std::pair<std::string, std::string>> at_work;
    std::vector<MediaSource> sources;
    std::vector<MediaWanted> wanted;
    std::vector<MediaOnWay> on_way;
    FetchTable::Time now = k_start;

    /// ``count`` files of ``size`` bytes wanted: "<name>0", "<name>1", ...
    void want(int count, const std::string& name = "f", std::int64_t size = 1000, const std::string& library = k_lib)
    {
        wanted.push_back({library, {}});
        for (int i = 0; i < count; ++i) {
            wanted.back().files.push_back(file(name + std::to_string(i), size));
        }
    }
    /// A file on its way over ``by`` since the start, ``unwritten`` bytes of it
    /// not written yet.
    void coming(const std::string& name, FetchTable::Owner by, std::int64_t unwritten = 0, std::int64_t size = 1000)
    {
        REQUIRE(table.claim(k_lib, held(name), by, k_start));
        on_way.push_back({k_lib, file(name, size), unwritten});
    }
    [[nodiscard]] std::vector<MediaAsk> asks() const
    {
        return plan_media({table, at_work, sources, wanted, on_way, now});
    }
    [[nodiscard]] Given given() const
    {
        Given out;
        for (const auto& ask : asks()) {
            out.emplace_back(ask.file.path, ask.of, ask.from);
        }
        return out;
    }
    /// How many files ``by`` is asked for.
    [[nodiscard]] std::size_t asked_of(FetchTable::Owner by) const
    {
        std::size_t n = 0;
        for (const auto& ask : asks()) {
            n += ask.of == by ? 1 : 0;
        }
        return n;
    }
};

/// Two connections: ``k_one`` fetching a file with ten stretches of work left,
/// its stretch just over, and ``k_other`` with nothing to do.
Media stretch_over(Route one, Route other)
{
    Media m;
    m.sources = {source(k_one, one, 1), source(k_other, other)};
    m.sources[0].left = static_cast<std::int64_t>(10 * k_rate) * k_media_stretch.count();
    m.coming("video", k_one);
    m.now = k_start + k_media_stretch;
    return m;
}

const Given k_moved{{"video", k_other, k_one}};

}  // namespace

TEST_CASE("A connection is asked for a few files at a time, in order, and two large ones at most", "[link][mediaplan]")
{
    Media m;
    m.sources = {source(k_one, {false, k_nothing})};
    SECTION("nothing on its way")
    {
        m.want(3, "large", k_large_media);
        m.want(20);
        const auto given = m.given();
        REQUIRE(given.size() == k_media_at_once);
        CHECK(given[0] == Given::value_type{"large0", k_one, nullptr});
        CHECK(given[k_large_at_once - 1] == Given::value_type{"large1", k_one, nullptr});
        // The third large one waits, and holds none of the others back.
        CHECK(given[k_large_at_once] == Given::value_type{"f0", k_one, nullptr});
        CHECK(given.back() == Given::value_type{"f13", k_one, nullptr});
    }
    SECTION("some on their way")
    {
        m.sources[0].files = k_media_at_once - 2;
        m.sources[0].large = k_large_at_once;
        m.want(1, "large", k_large_media);
        m.want(1, "under", k_large_media - 1);
        m.want(5);
        CHECK(m.given() == Given{{"under0", k_one, nullptr}, {"f0", k_one, nullptr}});
    }
    SECTION("no room")
    {
        m.sources[0].files = k_media_at_once;
        m.want(1);
        CHECK(m.given().empty());
    }
}

TEST_CASE("A connection's room is over all its libraries, and it is asked only for those it shares",
          "[link][mediaplan]")
{
    Media m;
    m.sources = {source(k_one, {false, k_rate}), source(k_other, {false, k_rate})};
    m.sources[0].libraries = {k_lib, "school"};
    m.want(3, "s", 1000, "school");
    m.want(3);
    for (const auto& ask : m.asks()) {
        if (ask.library == "school") {
            CHECK(ask.of == k_one);
        }
    }
    CHECK(m.asked_of(k_one) == 3);
    CHECK(m.asked_of(k_other) == 3);
    // Neither shares it.
    m.wanted.clear();
    m.want(1, "x", 1000, "another");
    CHECK(m.given().empty());
}

TEST_CASE("Files go to the connection that is clearly better, and to the next once it is full", "[link][mediaplan]")
{
    Media m;
    m.want(static_cast<int>(k_media_at_once) + 4);
    SECTION("on this network, however fast the other")
    {
        m.sources = {source(k_one, {false, 100 * k_rate}), source(k_other, {true, k_rate})};
        CHECK(m.asked_of(k_other) == k_media_at_once);
        CHECK(m.asked_of(k_one) == 4);
    }
    SECTION("twice as fast")
    {
        m.sources = {source(k_one, {false, k_rate}), source(k_other, {false, 2 * k_rate})};
        CHECK(m.asked_of(k_other) == k_media_at_once);
        CHECK(m.asked_of(k_one) == 4);
    }
    SECTION("about as fast: shared out alike, whichever has fewer")
    {
        m.sources = {source(k_one, {false, k_rate}, 2), source(k_other, {false, 1.9 * k_rate})};
        CHECK(m.asked_of(k_one) == k_media_at_once / 2 + 1);
        CHECK(m.asked_of(k_other) == k_media_at_once / 2 + 3);
    }
}

TEST_CASE("A connection that was never measured is tried with a file", "[link][mediaplan]")
{
    Media m;
    m.want(5);
    m.sources = {source(k_one, {false, 100 * k_rate}), source(k_other, {false, k_nothing})};
    SECTION("before one that was, while it has nothing to fetch")
    {
        CHECK(m.given().front() == Given::value_type{"f0", k_other, nullptr});
    }
    SECTION("alike with it once it has some")
    {
        m.sources[1].files = 1;
        CHECK(m.given().front() == Given::value_type{"f0", k_one, nullptr});
    }
    SECTION("not before one on this network")
    {
        m.sources[0].route.close = true;
        CHECK(m.asked_of(k_one) == 5);
    }
}

TEST_CASE("Of any connections there is one no other goes before, so a file one has is always asked for",
          "[link][mediaplan]")
{
    std::vector<MediaSource> all;
    for (const bool close : {false, true}) {
        for (const auto rate : std::vector<std::optional<double>>{k_nothing, 0, 1, 1.5, 2, 3, 4, 8}) {
            for (const std::size_t files : {std::size_t{0}, std::size_t{1}}) {
                all.push_back(source(nullptr, {close, rate}, files));
            }
        }
    }
    int both_ways = 0;
    int not_given = 0;
    int to_one_outdone = 0;
    for (auto a : all) {
        for (auto b : all) {
            both_ways += goes_before(a, b) && goes_before(b, a) ? 1 : 0;
            for (auto c : all) {
                a.by = k_one;
                b.by = k_other;
                c.by = k_third;
                const std::vector sources{a, b, c};
                const auto asks = plan_media({FetchTable{}, {}, sources, {{k_lib, {file("f")}}}, {}, k_start});
                if (asks.size() != 1) {
                    ++not_given;
                    continue;
                }
                const auto& to = asks[0].of == k_one ? a : asks[0].of == k_other ? b : c;
                to_one_outdone += goes_before(a, to) || goes_before(b, to) || goes_before(c, to) ? 1 : 0;
            }
        }
    }
    CHECK(both_ways == 0);
    CHECK(not_given == 0);
    CHECK(to_one_outdone == 0);
}

TEST_CASE("A file is not asked of a connection that has not got it, or sent it wrong, nor asked for twice",
          "[link][mediaplan]")
{
    Media m;
    m.sources = {source(k_one, {false, k_rate}), source(k_other, {true, k_rate})};
    m.want(1);
    SECTION("said of it: another is asked, however good a way it is")
    {
        m.table.say(k_lib, k_other, held("f0"), GENERATE(Said::Missing, Said::Refused));
        CHECK(m.given() == Given{{"f0", k_one, nullptr}});
        m.table.say(k_lib, k_one, held("f0"), Said::Refused);
        CHECK(m.given().empty());
    }
    SECTION("on its way already")
    {
        REQUIRE(m.table.claim(k_lib, held("f0"), k_one, k_start));
        CHECK(m.given().empty());
    }
    SECTION("its part being worked on")
    {
        m.at_work.emplace(k_lib, "f0");
        CHECK(m.given().empty());
    }
    SECTION("wanted twice")
    {
        m.want(1);
        CHECK(m.given().size() == 1);
    }
    SECTION("wanted over one connection only")
    {
        m.wanted[0].only = k_one;
        CHECK(m.given() == Given{{"f0", k_one, nullptr}});
        m.table.say(k_lib, k_one, held("f0"), Said::Missing);
        CHECK(m.given().empty());
    }
}

TEST_CASE("A file on its way goes to a clearly better connection once its stretch is over", "[link][mediaplan]")
{
    const Route by_far{false, k_rate};
    SECTION("one on this network")
    {
        CHECK(stretch_over(by_far, {true, k_nothing}).given() == k_moved);
    }
    SECTION("one twice as fast")
    {
        CHECK(stretch_over(by_far, {false, 2 * k_rate}).given() == k_moved);
    }
    SECTION("one never measured, to see")
    {
        CHECK(stretch_over(by_far, {false, k_nothing}).given() == k_moved);
    }
    SECTION("from one never measured, as nothing comes over it")
    {
        CHECK(stretch_over({false, k_nothing}, {true, k_nothing}).given() == k_moved);
    }
    SECTION("not before then")
    {
        auto m = stretch_over(by_far, {true, k_nothing});
        m.now -= std::chrono::milliseconds(1);
        CHECK(m.given().empty());
    }
    SECTION("not to one about as fast")
    {
        CHECK(stretch_over(by_far, {false, 1.9 * k_rate}).given().empty());
        CHECK(stretch_over({true, k_rate}, {false, 100 * k_rate}).given().empty());
    }
    SECTION("not when what is left there is soon done")
    {
        auto m = stretch_over(by_far, {true, k_nothing});
        m.sources[0].left = static_cast<std::int64_t>(k_rate) * k_media_stretch.count() - 1;
        CHECK(m.given().empty());
    }
    SECTION("not when much of it came and is not written yet")
    {
        auto m = stretch_over(by_far, {true, k_nothing});
        m.on_way[0].unwritten = static_cast<std::int64_t>(k_media_lost_seconds * k_rate);
        CHECK(m.given() == k_moved);
        ++m.on_way[0].unwritten;
        CHECK(m.given().empty());
    }
    SECTION("not when anything came over one never measured, or nothing a second")
    {
        auto m = stretch_over({false, GENERATE(as<std::optional<double>>{}, k_nothing, 0.0)}, {true, k_nothing});
        CHECK(m.given() == k_moved);
        m.on_way[0].unwritten = 1;
        CHECK(m.given().empty());
    }
    SECTION("not to one that has not got it")
    {
        auto m = stretch_over(by_far, {true, k_nothing});
        m.table.say(k_lib, k_other, held("video"), Said::Missing);
        CHECK(m.given().empty());
    }
    SECTION("not to one with no room")
    {
        auto m = stretch_over(by_far, {true, k_nothing});
        m.sources[1].files = k_media_at_once;
        CHECK(m.given().empty());
        m.sources[1].files = 0;
        m.sources[1].large = k_large_at_once;
        CHECK(m.given() == k_moved);
        m.on_way[0].file.size = k_large_media;
        CHECK(m.given().empty());
    }
    SECTION("not from one that is not asked for media now")
    {
        auto m = stretch_over(by_far, {true, k_nothing});
        m.sources.erase(m.sources.begin());
        CHECK(m.given().empty());
    }
}

TEST_CASE("What no one is fetching has the better connection's room before what is on its way", "[link][mediaplan]")
{
    auto m = stretch_over({false, k_rate}, {true, k_nothing});
    m.sources[1].files = k_media_at_once - 1;
    m.want(1);
    CHECK(m.given() == Given{{"f0", k_other, nullptr}});
    m.sources[1].files = k_media_at_once - 2;
    CHECK(m.given() == Given{{"f0", k_other, nullptr}, {"video", k_other, k_one}});
}

TEST_CASE("Two connections do not pass a file to and fro", "[link][mediaplan]")
{
    // Judged slow and left, a connection keeps the measure it was judged by.
    // The one the file went to is measured as it comes.
    const auto left_at = k_rate;
    const auto now_over_the_other = [&](double rate) {
        return stretch_over({false, rate}, {false, left_at}).given();
    };
    REQUIRE(stretch_over({false, left_at}, {false, 2 * left_at}).given() == k_moved);
    // It stays, though the other turns out no faster, or slower.
    CHECK(now_over_the_other(2 * left_at).empty());
    CHECK(now_over_the_other(left_at).empty());
    CHECK(now_over_the_other(0.6 * left_at).empty());
    // Only a file worse off than it was goes back.
    CHECK(now_over_the_other(0.5 * left_at) == k_moved);
}
