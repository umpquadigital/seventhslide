#pragma once

// The fixtures under fixtures/ in the source tree: the golden files tests
// check against, and the videos they play.

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <string_view>

namespace seventhslide::test {

/// ``fixtures/<sub>`` in the source tree.
[[nodiscard]] inline std::filesystem::path fixtures_dir(std::string_view sub)
{
    return std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR} / sub;
}

/// The layout oracle's songs and their manifest (fixtures/oracle).
[[nodiscard]] inline std::filesystem::path oracle_dir()
{
    return fixtures_dir("oracle");
}

/// The JSON in ``path``, which must be there.
[[nodiscard]] inline nlohmann::json load_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    REQUIRE(in);
    nlohmann::json j;
    in >> j;
    return j;
}

/// Copy the video ``fixtures/video/<fixture>`` to ``to``, making its folder.
inline void copy_video(std::string_view fixture, const std::filesystem::path& to)
{
    std::filesystem::create_directories(to.parent_path());
    std::filesystem::copy_file(fixtures_dir("video") / fixture, to);
}

}  // namespace seventhslide::test
