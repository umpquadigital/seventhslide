#pragma once

// Names for the files the app writes outside the library (exports), made from
// titles people typed, which may hold anything.

#include "seventhslide/util/atomic_file.hpp"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace seventhslide::util {

/// The bytes ``portable_file_name`` keeps of a title, so a numbered prefix
/// and an extension still fit the 255 every common file system allows.
inline constexpr std::size_t k_portable_name_max_bytes = 160;

/**
 * ``title`` as a file or folder name that Windows, macOS and Linux all
 * accept, read as close to the title as they allow: ``:`` becomes ``.`` (so
 * "John 3:16" reads "John 3.16"), ``/ \ |`` become ``-``, ``"`` becomes
 * ``'``, ``* ? < >`` and control characters go; runs of spaces fold to one,
 * and spaces and dots are trimmed from the ends. A name Windows keeps for a
 * device (``CON``, ``NUL``, ``COM1``...) gets a ``_`` after it, and a name
 * longer than ``k_portable_name_max_bytes`` is cut on a character boundary.
 * ``fallback``, itself a portable name and never typed text, when nothing is
 * left.
 */
[[nodiscard]] std::string portable_file_name(std::string_view title,
                                             std::string_view fallback);

/// ``stem`` + ``extension`` (``".png"``, or empty) when ``taken``, a set of
/// lower-case names, does not hold it; otherwise the first of
/// ``stem 2``, ``stem 3``, ... + ``extension`` that it does not.
[[nodiscard]] std::string unique_file_name(std::string_view stem,
                                           std::string_view extension,
                                           const std::unordered_set<std::string>& taken);

/// What ``dir`` holds, by lower-case name: a first guess at the names taken in
/// it, for ``place_at_free_name``. Empty when it cannot be read.
[[nodiscard]] std::unordered_set<std::string> names_in_folder(const std::filesystem::path& dir);

/// Put something in a folder as ``stem`` + ``extension``, or under the first
/// free numbered name after it (``unique_file_name``), never over anything
/// there. ``taken``, what the folder was seen to hold, is only a first guess:
/// ``place`` puts it at one name in a step that refuses when that name is
/// taken, and ``There`` (taken since, or the same name to the folder's file
/// system in another case or another Unicode form) tries the next. Each name
/// placed or found taken is added to ``taken``. The name it went under; nullopt when
/// ``place`` failed, or no name was free.
[[nodiscard]] std::optional<std::string> place_at_free_name(
    std::unordered_set<std::string>& taken,
    std::string_view stem,
    std::string_view extension,
    const std::function<NewFile(const std::string& name)>& place);

}  // namespace seventhslide::util
