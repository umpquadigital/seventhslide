#pragma once

// The outputs an install's first library starts with: Main, Foldback and Lower
// Thirds, with their themes and backgrounds.
//
// Each is a file in packaging/default_outputs, written as an output is stored
// but with no ids, and with a background picture named by its file there. The
// first theme of each kind is the output's default.
//
// Seam: Qt Core. Call on the GUI thread.

#include <seventhslide/model/output_config.hpp>

#include <QString>

#include <filesystem>
#include <vector>

namespace seventhslide::app {

/// Where the program has them. The library its tests link has none, so a
/// test's first library starts with a plain Main.
inline constexpr auto k_default_outputs_dir = ":/default_outputs";

/// The outputs in ``dir``, Main first, with new ids and their backgrounds
/// copied into ``media_root``. None when there is no ``dir``. Throws when one
/// cannot be read or a background cannot be written, and leaves no copies.
[[nodiscard]] std::vector<model::OutputConfig> take_default_outputs(
    const QString& dir, const std::filesystem::path& media_root);

}  // namespace seventhslide::app
