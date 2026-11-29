#pragma once

// The key a song is played in: how its chords are moved from how they are
// written, and what a theme's ``{key}`` shows for it.
// Seam: plain C++20 (no Qt).

#include "seventhslide/model/content.hpp"
#include "seventhslide/music/transpose.hpp"

#include <string>

namespace seventhslide::layout {

/// How ``song``'s chords are moved where it is shown: ``song.transpose``
/// semitones, spelled as ``song.play_spelling`` says, from the key
/// ``song.key`` names. Where that names no key, a song that is moved is
/// moved from the key its chords suggest (``music::guess_key``), so its
/// chords keep their steps of the scale all the same.
[[nodiscard]] music::Transposition song_transposition(const model::Song& song);

/// What ``song``'s ``{key}`` shows: the key it is played in, as shown
/// (``F♯m``), when it is moved and ``song.key`` names a key; otherwise
/// ``song.key`` as typed. A key the chords only suggest is never shown.
[[nodiscard]] std::string playing_key_text(const model::Song& song);

}  // namespace seventhslide::layout
