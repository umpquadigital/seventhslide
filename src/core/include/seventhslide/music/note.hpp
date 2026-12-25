#pragma once

// Notes as chord names and keys spell them: a letter and its sharps or
// flats. One sound can be spelled two ways (F# and Gb); ``pitch_class``
// says which sound a spelling is.
// Seam: plain C++20 (no Qt).

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::music {

/// The seven letters, in scale order from C.
enum class Letter : std::uint8_t { C, D, E, F, G, A, B };

inline constexpr int k_letters = 7;
inline constexpr int k_pitch_classes = 12;

/// The most sharps or flats a note is written with: a double sharp or flat.
inline constexpr int k_max_accidental = 2;

/// The signs as shown: ``♯`` and ``♭``. Lyrics store ``#`` and ``b``.
inline constexpr std::string_view k_sharp_sign = "♯";
inline constexpr std::string_view k_flat_sign = "♭";

/// A spelled note: ``F#`` is F with one sharp, ``Bb`` is B with one flat.
struct Note {
    Letter letter = Letter::C;
    /// Sharps (positive) or flats (negative). A note read or given back by
    /// this module has at most ``k_max_accidental``; ``note_on_letter`` alone
    /// makes more, for its callers to turn down.
    int accidental = 0;

    [[nodiscard]] bool operator==(const Note&) const noexcept = default;
};

/// ``n`` as one of the twelve sounds, 0 to 11, whatever its sign.
[[nodiscard]] constexpr int pitch_mod(int n) noexcept
{
    return ((n % k_pitch_classes) + k_pitch_classes) % k_pitch_classes;
}

/// The sound ``note`` names, 0 (C) to 11 (B): ``B#`` is 0, ``Gb`` is 6.
[[nodiscard]] int pitch_class(Note note) noexcept;

/// Where ``note`` sits on the circle of fifths, counted from C: G is 1, D
/// is 2, F is -1, Bb is -2, F# is 6. A key's signature has as many sharps
/// (or flats, when negative) as its major tonic's count.
[[nodiscard]] int fifths(Note note) noexcept;

/// The note ``text`` begins with, and how many bytes it took.
struct NoteRead {
    Note note;
    std::size_t length = 0;
};

/// The note at the start of ``text``: a capital letter A to G, then up to
/// ``most`` sharps (``#`` or ``♯``) or flats (``b`` or ``♭``). Nullopt when
/// ``text`` does not begin with one.
[[nodiscard]] std::optional<NoteRead> read_note(std::string_view text,
                                                int most = k_max_accidental) noexcept;

/// ``note`` as stored in lyrics: ``F#``, ``Bb``, ``Ebb``.
[[nodiscard]] std::string note_text(Note note);

/// ``note`` as shown: ``F♯``, ``B♭``.
[[nodiscard]] std::string note_display(Note note);

/// The note on ``letter`` that sounds ``pitch``, with as many sharps or
/// flats as that takes, up to six either way: 6 on F is ``F#``, 6 on G is
/// ``Gb``, 0 on B is ``B#``, 5 on A is ``Abbbb``. Whoever spells a note
/// this way checks that it reads well before giving it out.
[[nodiscard]] Note note_on_letter(int pitch, Letter letter) noexcept;

/// Sound ``pitch`` spelled with no key to go by: a white key as its
/// letter, a black key with a sharp when ``direction`` is above 0, a flat
/// when it is below, and when it is 0 as it is most often written (C#, Eb,
/// F#, Ab, Bb).
[[nodiscard]] Note plain_spelling(int pitch, int direction) noexcept;

}  // namespace seventhslide::music
