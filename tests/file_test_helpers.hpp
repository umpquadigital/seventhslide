#pragma once

// What the tests share to make the files they work on and read them back, each
// failing the test when the file cannot be made or read, and to list a folder.
// A test that reads a file which may be missing, expecting nothing, or writes
// one without making its folder, uses ``file_bytes`` and ``write_file_bytes``
// (store_file_helpers.hpp), which check nothing.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace seventhslide::test {

/// The bytes of ``path``, as they are. The test fails when it cannot be
/// opened.
[[nodiscard]] inline std::string read_file(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.is_open());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// ``bytes`` as the whole of ``path``, its folder made first. The test fails
/// when it cannot be written.
inline void write_file(const std::filesystem::path& path, const std::string& bytes)
{
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path());
    }
    std::ofstream out(path, std::ios::binary);
    out << bytes;
    out.close();
    REQUIRE(out.good());
}

/// ``size`` bytes of ``filler`` as the whole of ``path``, written 64 KiB at a
/// time, its folder made first. The test fails when it cannot be written.
inline void write_filler_file(const std::filesystem::path& path, std::size_t size, char filler)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    const std::string block(64u * 1024u, filler);
    for (std::size_t done = 0; done < size; done += block.size()) {
        out.write(block.data(), static_cast<std::streamsize>(std::min(block.size(), size - done)));
    }
    out.close();
    REQUIRE(out.good());
}

/// What is in ``folder``; none when it is not there.
[[nodiscard]] inline std::vector<std::filesystem::path> files_in(const std::filesystem::path& folder)
{
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        out.push_back(entry.path());
    }
    return out;
}

}  // namespace seventhslide::test
