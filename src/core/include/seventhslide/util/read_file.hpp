#pragma once

// Read a whole file into memory, in one read of the size it has.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace seventhslide::util {

/// Whether a link to a file is read as the file, or refused.
enum class Links { Follow, Refuse };

/// The bytes of ``path``; nullopt when it is not there, is not a file (a
/// folder, say), holds more than ``max_bytes``, or cannot be read; at once for
/// what is not a file or is too large. Give a file from outside the app the
/// most its kind can be, so its size is checked before it is allocated. On
/// Windows, where a file another program holds a moment (a virus scanner, a
/// move of it finishing) refuses to be read, a file is tried again for about
/// a second.
[[nodiscard]] std::optional<std::string> read_file(const std::filesystem::path& path,
                                                   std::uintmax_t max_bytes = UINTMAX_MAX,
                                                   Links links = Links::Follow);

}  // namespace seventhslide::util
