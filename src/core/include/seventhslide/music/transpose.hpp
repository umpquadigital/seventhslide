#pragma once

// Moving chords up or down: every note of a chord name moved by the same
// number of semitones and spelled for the key the song moves into.
// Seam: plain C++20 (no Qt).

#include "seventhslide/music/chord.hpp"
#include "seventhslide/music/key.hpp"
#include "seventhslide/music/note.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::music {

/// The furthest a song is moved either way: one semitone short of an
/// octave, as a move of an octave plays the same chords.
inline constexpr int k_max_transpose = k_pitch_classes - 1;

/// The highest fret a capo is put on.
inline constexpr int k_max_capo = k_pitch_classes - 1;

/// A move of ``semitones`` as a song keeps it: the same chords, within
/// ``k_max_transpose`` either way, in the direction it was made (13 is 1,
/// -14 is -2, 12 is 0).
[[nodiscard]] constexpr int transpose_amount(int semitones) noexcept
{
    return semitones % k_pitch_classes;
}

/// ``spelling`` as a song moved ``semitones`` keeps it: one that is not
/// moved names no key it is moved into, so keeps no choice of name.
[[nodiscard]] constexpr Spelling play_spelling_for(int semitones, Spelling spelling) noexcept
{
    return transpose_amount(semitones) == 0 ? Spelling::Auto : spelling;
}

/// ``fret`` as a song keeps a capo: from 0 (none) to ``k_max_capo``.
[[nodiscard]] constexpr int capo_fret(int fret) noexcept
{
    return fret < 0 ? 0 : (fret > k_max_capo ? k_max_capo : fret);
}

/// How a song's chords are moved from how they are written.
struct Transposition {
    /// Semitones up, or down when negative.
    int semitones = 0;
    /// The key the chords are written in; nullopt when the song does not
    /// say, or says what is no key (a caller may then pass ``guess_key``'s).
    std::optional<Key> written;
    /// With a written key, how to name the key moved into when it has two
    /// names (``transposed_key``). Without one, how to spell every black
    /// key: sharps, flats, or (``Auto``) as most often written.
    Spelling spelling = Spelling::Auto;

    [[nodiscard]] bool operator==(const Transposition&) const noexcept = default;
};

/// The key a song written in ``t.written`` is played in once moved
/// (``transposed_key``); nullopt when it has no written key.
[[nodiscard]] std::optional<Key> playing_key(const Transposition& t) noexcept;

/// ``chord``, as written, moved as ``t`` says.
///
/// With a written key, each note keeps the step of the scale it is
/// written as, so it moves as many letters as the key does: C# in C (the
/// raised first, leading up to Dm) is G# in G, not Ab, and Bb in C (the
/// flat seventh) is F in G. A root that would then read badly in the new
/// key (``reads_well``: a double sharp or flat, or B# where the key has
/// none) is spelled for the key (``spell_in_key``) instead. So is a bass,
/// but for the third of its chord, which keeps its letter (C#/E# in A).
///
/// Without one, the root is spelled the plain way (``plain_spelling``,
/// with ``t.spelling``'s sharps or flats) and the bass as the step it is
/// from the root (E/G#, F/A).
///
/// The quality is kept as written. A move of a whole number of octaves (0
/// among them) leaves ``chord`` as it was.
[[nodiscard]] Chord transpose_chord(const Chord& chord, const Transposition& t);

/// A chord marker's ``text`` moved as ``transpose_chord`` moves it, and
/// written back as stored (``chord_text``). Text that is no chord name
/// ("N.C.", "break") comes back as it was.
[[nodiscard]] std::string transpose_chord_text(std::string_view text, const Transposition& t);

}  // namespace seventhslide::music
