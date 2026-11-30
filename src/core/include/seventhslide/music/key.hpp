#pragma once

// Keys: the note a song is built around and whether it is major or minor;
// how a key spells each of the twelve sounds; which name a key takes when
// a song moves into it; and a guess at a song's key from its chords.
// Seam: plain C++20 (no Qt).

#include "seventhslide/music/chord.hpp"
#include "seventhslide/music/note.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace seventhslide::music {

/// The most sharps or flats a key's signature has: one on every letter.
inline constexpr int k_max_signature = k_letters;

struct Key {
    Note tonic;
    bool minor = false;

    [[nodiscard]] bool operator==(const Key&) const noexcept = default;
};

/// How to name a key that has two common names, such as F# and Gb major.
enum class Spelling : std::uint8_t {
    /// Sharps, unless there is a reason to choose (see ``transposed_key``).
    Auto,
    Sharps,
    Flats,
};

/// ``spelling`` as a song stores it: ``""`` (``Auto``), ``"sharps"`` or
/// ``"flats"``. Never a null view, so it is stored as text, not as NULL.
[[nodiscard]] std::string_view spelling_name(Spelling spelling) noexcept;

/// The spelling a song stores as ``name`` (``spelling_name``); ``Auto`` for
/// anything else.
[[nodiscard]] Spelling spelling_named(std::string_view name) noexcept;

/// ``text`` read as a key: a letter in either case, then sharps or flats
/// (as in ``read_note``, or the word "sharp" or "flat"), then nothing or
/// "major", "maj" or "M" for major, or "m", "mi", "min", "minor" or "-" for
/// minor. Spaces between the parts and around them are allowed: "G", "Em",
/// "F#m", "B♭", "bb", "Bb minor", "F sharp minor", "G major". Nullopt for
/// anything else.
[[nodiscard]] std::optional<Key> parse_key(std::string_view text);

/// ``key`` as typed into a song: ``G``, ``F#m``, ``Bb``.
[[nodiscard]] std::string key_text(const Key& key);

/// ``key`` as shown: ``F♯m``, ``B♭``.
[[nodiscard]] std::string key_display(const Key& key);

/// Whether ``a`` and ``b`` are one key by sound, however each is named: A#
/// and B-flat major, E minor and E minor, not E minor and G major.
[[nodiscard]] bool same_sounding_key(const Key& a, const Key& b) noexcept;

/// The key a change of key's marker names. OpenLP writes ``[=D]`` in the
/// words where the chords go on in D, so ``=D`` (spaces around it allowed)
/// names D. Nullopt for any other text, a chord among them, and for ``=``
/// before what is no key.
[[nodiscard]] std::optional<Key> key_change_named(std::string_view marker);

/// The marker, without its brackets, of a change to ``key``: ``=D``.
[[nodiscard]] std::string key_change_text(const Key& key);

/// The sharps (positive) or flats (negative) in ``key``'s signature: G
/// major and E minor 1, F major and D minor -1.
[[nodiscard]] int key_signature(const Key& key) noexcept;

/// Whether ``note`` reads well in a key with ``signature`` sharps (or
/// flats, when negative): one sharp or flat at most, and not E#, B#, Cb or
/// Fb unless the signature has it (E# in F#, Cb in Gb).
[[nodiscard]] bool reads_well(Note note, int signature) noexcept;

/// Sound ``pitch`` spelled for a chord root in ``key``.
///
/// Each sound is spelled as the step of the scale it is from the tonic:
/// 1, b2, 2, b3, 3, 4, #4, 5, b6, 6, b7, 7. So the notes of the key take
/// its signature (Bb in F, F# in G), and the chords borrowed from outside
/// it are spelled as musicians write them (F in G, Ab in C, D in E). A
/// spelling that would need a double sharp or flat, or that would be E#,
/// B#, Cb or Fb with the key's signature not having it, is written the
/// plain way instead (``plain_spelling``), with sharps in a sharp key and
/// flats in a flat key.
[[nodiscard]] Note spell_in_key(int pitch, const Key& key) noexcept;

/// Sound ``pitch`` spelled as the step of the scale it is from ``from``,
/// as ``spell_in_key`` spells it from a tonic, and written the plain way
/// when that reads badly with ``signature`` sharps or flats (see
/// ``spell_in_key``). A bass note is spelled from its chord's root: G# in
/// E/G#, Bb in C/Bb.
[[nodiscard]] Note spell_from(int pitch, Note from, int signature) noexcept;

/// The usual name of the major (or minor) key on sound ``tonic``: the one
/// with the fewest sharps or flats (Db, not C#; B, not Cb). Where two
/// names have as many (F# and Gb major, D# and Eb minor), ``ties`` picks
/// one; ``Auto`` picks sharps.
[[nodiscard]] Key conventional_key(int tonic, bool minor, Spelling ties) noexcept;

/// The key a song in ``key`` is in once moved ``semitones`` up (down when
/// negative), as ``conventional_key`` names it. ``Auto`` settles a tie the
/// way ``key`` leans: Gb from F, F# from G. A move of a whole number of
/// octaves (0 among them) leaves ``key`` as it was.
[[nodiscard]] Key transposed_key(const Key& key, int semitones, Spelling ties) noexcept;

/// What ``guess_key`` thinks.
struct KeyGuess {
    Key key;
    /// The share of the chords that belong to ``key``, from 0 to 1.
    double fit = 0.0;

    [[nodiscard]] bool operator==(const KeyGuess&) const noexcept = default;
};

/// The key ``chords`` (a song's, in order) are most likely in: the one
/// whose own chords they most are, with the first and last chord counting
/// for more, as songs most often start and end on their key's chord. A
/// major key wins over its relative minor (G over Em) when they score
/// alike. The key is named as the chords spell its tonic (C# from a C#
/// chord), or else as ``conventional_key`` names it, with flats when the
/// chords use more flats than sharps. Nullopt when ``chords`` is empty. A
/// suggestion only: a song can be in a key its chords do not show.
[[nodiscard]] std::optional<KeyGuess> guess_key(std::span<const Chord> chords);

/// The least share of a song's chords (``KeyGuess::fit``) that must belong
/// to a key for it to be offered as the song's key.
inline constexpr double k_suggest_fit = 0.5;

/// The key ``chords`` suggest to someone filling in a song's key: what
/// ``guess_key`` thinks, when at least ``k_suggest_fit`` of them belong to
/// it; nullopt otherwise.
[[nodiscard]] std::optional<Key> suggested_key(std::span<const Chord> chords);

}  // namespace seventhslide::music
