#pragma once

// Signage programs as they are made: a new one, and a copy of another.
//
// Seam: plain C++20 + std::filesystem (a duplicate's theme files).

#include "seventhslide/model/signage_program.hpp"
#include "seventhslide/theme/theme_library.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::signage {

/// A program as every program starts: named ``name``, its times in
/// ``time_zone``; one output at the reference canvas with the Base themes;
/// one stack, Main, with Loop on; and an empty schedule.
[[nodiscard]] model::SignageProgram new_program(std::string name, std::string time_zone);

/// A theme background a duplicate's theme still shares with the original's,
/// to copy off the GUI thread and give the theme with
/// ``theme::set_owned_theme_asset``.
struct ThemeFileCopy {
    std::string output_id;
    std::string theme_id;
    theme::PendingAssetCopy copy;
};

struct DuplicatedProgram {
    /// None when it cannot be made yet (``refusal``).
    std::optional<model::SignageProgram> program;
    /// Why not, for people; empty when it was made.
    std::string refusal;
    /// Where the filesystem has no hard links: the backgrounds left to copy.
    std::vector<ThemeFileCopy> copies;
};

/// Whether the file at ``path`` under the media folder ("theme_backgrounds/
/// <name>") is on its way from another computer.
using StillComing = std::function<bool(const std::string& path)>;

/// A copy of ``from`` named ``name``, a program of its own: new output ids
/// and theme ids, everything that named the old ones (its entries' decks
/// and theme picks, its mixer's strips, an output's category defaults)
/// naming the new, and its entries new rows. Each of its themes owns its
/// backgrounds under the media folder ``media_dir``, as hard links where the
/// filesystem has them; ``copies`` lists the rest. Refused, and no file made,
/// while a background it would copy is ``still_coming``, as the library
/// refuses to duplicate such a theme: the two would share it. Not stored:
/// its row and its entries' are made when it is, and should that fail,
/// ``delete_theme_files`` takes the files made for it.
[[nodiscard]] DuplicatedProgram duplicate_program(const model::SignageProgram& from,
                                                  std::string name,
                                                  const std::filesystem::path& media_dir,
                                                  const StillComing& still_coming);

/// Delete every file ``program``'s themes own under the media folder
/// ``media_dir``: a program deleted, or a duplicate not stored.
void delete_theme_files(const model::SignageProgram& program,
                        const std::filesystem::path& media_dir);

}  // namespace seventhslide::signage
