#include <seventhslide/util/reorder.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using seventhslide::util::reorder_by_key;

namespace {

struct Row {
    std::string key;
    int payload = 0;

    bool operator==(const Row&) const = default;
};

const auto k_key_of = [](const Row& r) { return r.key; };

}  // namespace

TEST_CASE("reorder_by_key applies a full order", "[util][reorder]")
{
    std::vector<Row> rows{{"a", 1}, {"b", 2}, {"c", 3}};
    REQUIRE(reorder_by_key(rows, std::vector<std::string>{"c", "a", "b"}, k_key_of));
    REQUIRE(rows == std::vector<Row>{{"c", 3}, {"a", 1}, {"b", 2}});
}

TEST_CASE("reorder_by_key refuses any other order and moves nothing", "[util][reorder]")
{
    const std::vector<Row> before{{"a", 1}, {"b", 2}, {"c", 3}};
    auto rows = before;

    REQUIRE_FALSE(reorder_by_key(rows, std::vector<std::string>{"a", "b"}, k_key_of));
    REQUIRE_FALSE(reorder_by_key(rows, std::vector<std::string>{"b", "b", "a"}, k_key_of));
    REQUIRE_FALSE(reorder_by_key(rows, std::vector<std::string>{"b", "x", "a"}, k_key_of));
    REQUIRE(rows == before);
}

TEST_CASE("reorder_by_key never drops an element that shares a key", "[util][reorder]")
{
    // Two elements with one key cannot both be named, so no order is complete.
    const std::vector<Row> before{{"a", 1}, {"a", 2}, {"b", 3}};
    auto rows = before;
    REQUIRE_FALSE(reorder_by_key(rows, std::vector<std::string>{"b", "a", "a"}, k_key_of));
    REQUIRE(rows == before);
}
