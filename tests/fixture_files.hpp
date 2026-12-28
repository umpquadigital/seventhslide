#pragma once

// The fixtures under fixtures/ in the source tree: the golden files tests
// check against, and the videos they play.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/util/zip_reader.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>

namespace seventhslide::test {

[[nodiscard]] inline std::filesystem::path fixtures_dir(std::string_view sub)
{
    return std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR} / sub;
}

/// The layout oracle's songs and their manifest (fixtures/oracle).
[[nodiscard]] inline std::filesystem::path oracle_dir()
{
    return fixtures_dir("oracle");
}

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

/// Put ``part`` of ``fixtures/libraries/beta4.zip`` in ``to``: what the code of
/// SeventhSlide 1.0.0-beta.4 left of a synced library, "editor" (three changes
/// of its own never synced), "viewer" and "arriving" its folder on a computer,
/// "server" and "signage" the data folder of a server and of a signage machine
/// (their keys left out).
inline void unpack_beta4(const std::string& part, const std::filesystem::path& to)
{
    std::string error;
    const auto zip = util::ZipReader::open(fixtures_dir("libraries/beta4.zip"), error);
    INFO(error);
    REQUIRE(zip);
    for (const auto& entry : zip->entries()) {
        if (!entry.name.starts_with(part + "/") || entry.name.ends_with('/')) {
            continue;
        }
        const auto file = to / entry.name.substr(part.size() + 1);
        std::filesystem::create_directories(file.parent_path());
        const auto bytes = zip->read(entry, 64U << 20U, error);
        REQUIRE(bytes);
        std::ofstream(file, std::ios::binary) << *bytes;
    }
    REQUIRE(std::filesystem::exists(to));
}

/// The files under ``root``, by their path there, and what is in each.
[[nodiscard]] inline std::map<std::string, std::string> files_under(const std::filesystem::path& root)
{
    std::map<std::string, std::string> out;
    for (const auto& file : std::filesystem::recursive_directory_iterator(root)) {
        if (file.is_regular_file()) {
            std::ifstream in(file.path(), std::ios::binary);
            out[file.path().lexically_relative(root).generic_string()] =
                std::string(std::istreambuf_iterator<char>(in), {});
        }
    }
    return out;
}

}  // namespace seventhslide::test
