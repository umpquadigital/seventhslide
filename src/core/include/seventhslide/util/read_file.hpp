#pragma once

// Read a whole file into memory, in one read of the size it has.
//
// Plain C++20 (no Qt).

#include <filesystem>
#include <optional>
#include <string>

namespace seventhslide::util {

/// The bytes of ``path``; nullopt when it is not there, is not a file (a
/// folder, say), or cannot be read; at once for what is not a file. On
/// Windows, where a file another program holds a moment (a virus scanner, a
/// move of it finishing) refuses to be read, a file is tried again for about
/// a second.
[[nodiscard]] std::optional<std::string> read_file(const std::filesystem::path& path);

}  // namespace seventhslide::util
