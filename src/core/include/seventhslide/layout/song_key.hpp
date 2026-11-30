#pragma once

// The key a song is played in: how its chords are moved from how they are
// written, and what a theme's ``{key}`` shows for it.
// Seam: plain C++20 (no Qt).

#include "seventhslide/model/content.hpp"
#include "seventhslide/music/transpose.hpp"

#include <optional>
#include <string>

namespace seventhslide::layout {

/// How ``song``'s chords are moved where it is shown: ``song.transpose``
/// semitones, spelled as ``song.play_spelling`` says, from the key
/// ``song.key`` names. Where that names no key, a song that is moved is
/// moved from the key its chords suggest (``music::guess_key``), so its
/// chords keep their steps of the scale all the same.
[[nodiscard]] music::Transposition song_transposition(const model::Song& song);

/// How ``song``'s chords are moved to show the shapes a guitarist plays them
/// with, a capo on fret ``song.capo``: ``song_transposition`` moved that many
/// semitones further down (G shapes for a song played in A with a capo on
/// 2), the key named as ``capo_shapes_key`` names it. With no capo, as
/// ``song_transposition``.
[[nodiscard]] music::Transposition capo_shapes_transposition(const model::Song& song);

/// The key ``song`` is played in: the key ``song.key`` names, moved
/// ``song.transpose`` semitones (``music::transposed_key``), or as written
/// when it is not moved. Nullopt when ``song.key`` names no key.
[[nodiscard]] std::optional<music::Key> playing_key(const model::Song& song);

/// The key whose shapes a guitarist plays ``song`` in with a capo on fret
/// ``song.capo``: G for a song played in A with a capo on 2. Nullopt with
/// no capo, or when ``song.key`` names no key.
[[nodiscard]] std::optional<music::Key> capo_shapes_key(const model::Song& song);

/// ``song.lyrics`` with every chord written as it is played
/// (``song_transposition``, by ``transpose_lyrics``), so the song needs no
/// moving; a change of key (``[=D]``) is moved with them. Section headers
/// (``---[Verse:1]---``) and text in brackets that is no chord stay as
/// they are.
[[nodiscard]] std::string lyrics_as_played(const model::Song& song);

/// The move that plays ``copy`` - a service's copy of a song, with the
/// key and chords it had when it was copied - in the key ``library`` is
/// played in now, though the library song's Key field or chords have
/// changed since: ``library.transpose``, less how far ``copy``'s written
/// key is from ``library``'s (each the key its Key field names, else the
/// one its chords suggest). A minor key counts as its relative major. With
/// either key unknown, ``library.transpose``.
[[nodiscard]] int transpose_to_match(const model::Song& copy, const model::Song& library);

/// What ``song``'s ``{key}`` shows: the key it is played in, as shown
/// (``F♯m``), when it is moved and ``song.key`` names a key; otherwise
/// ``song.key`` as typed. A key the chords only suggest is never shown.
[[nodiscard]] std::string playing_key_text(const model::Song& song);

}  // namespace seventhslide::layout
