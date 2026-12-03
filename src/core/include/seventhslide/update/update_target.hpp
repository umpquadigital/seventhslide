#pragma once

// Which SeventhSlide a signage machine should run: the newest version run by
// an editor of its library that it has heard on its own network.
//
// Never one newer than that: ahead of its editors it would be cut off from
// them as surely as behind them. And never an older one: a machine newer
// than every editor it has heard stays as it is, and the editors are what
// needs updating.
//
// Seam: plain C++20 (no Qt).

#include "seventhslide/update/releases.hpp"

#include <optional>
#include <vector>

namespace seventhslide::update {

/// How a machine's version stands beside its editors'.
struct Standing {
    /// The version to update to; none when it is up to date, is ahead, or
    /// has heard no editor.
    std::optional<Version> target;
    /// It runs a newer version than every editor heard.
    bool ahead = false;

    [[nodiscard]] bool operator==(const Standing&) const = default;
};

/// How a machine running ``running`` stands beside ``editors``, the versions
/// run by the editors it has heard.
[[nodiscard]] Standing standing(const Version& running, const std::vector<Version>& editors);

}  // namespace seventhslide::update
