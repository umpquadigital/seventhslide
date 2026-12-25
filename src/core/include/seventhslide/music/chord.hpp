#pragma once

// Chord names: what a ``[G]`` or ``[F#m7/C#]`` in lyrics says, read into
// its root, the rest of its name and its bass note, and written back out.
// Text in brackets that is no chord name ("break", "x2") reads as none.
// Seam: plain C++20 (no Qt).

#include "seventhslide/music/note.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::music {

/// A chord name read: ``F#m7/C#`` is root F#, quality ``m7`` and bass C#.
struct Chord {
    Note root;
    /// What follows the root, as written: ``m7``, ``sus4``, ``maj7(#11)``,
    /// ``6/9``. Empty for a plain major chord.
    std::string quality;
    /// The note after a slash, played under the chord.
    std::optional<Note> bass;
    /// Written in parentheses, ``(G)``: a chord to play or leave out.
    bool optional = false;

    [[nodiscard]] bool operator==(const Chord&) const = default;
};

/// ``text`` read as a chord name, spaces around it ignored. Nullopt for
/// anything else, "N.C." among them (see ``is_no_chord``).
///
/// A name is a root (``read_note``), then any run of quality parts: digits
/// and ``maj``, ``Maj``, ``MA``, ``Ma``, ``ma``, ``M``, ``min``, ``mi``,
/// ``m``, ``dim``, ``aug``, ``sus``, ``add``, ``alt``, ``omit``, ``no``,
/// ``+``, ``-``, ``°``, ``ø``, ``Δ``, ``^``, sharps and flats, ``(`` and
/// ``)`` in pairs, ``,`` inside them (``maj7(#11,13)``), and ``/`` or ``o``
/// before a digit (``6/9``, ``o7``); then perhaps ``/`` and a bass note.
/// Before a 5 the root takes one sign: ``Abb5`` is A flat with a flat fifth,
/// as nobody writes a bare fifth on a double flat; ``Cbb7`` is C double flat.
[[nodiscard]] std::optional<Chord> parse_chord(std::string_view text);

/// "N.C.", "N.C" or "NC" in any case: a place where no chord is played.
[[nodiscard]] bool is_no_chord(std::string_view text) noexcept;

/// ``chord`` as stored in lyrics, with ASCII sharps and flats on its notes:
/// ``F#m7/C#``, ``(Bb)``. Its quality is kept as written, but for a sharp or
/// flat right after the root, which goes in parentheses: ``F#(#5)``.
[[nodiscard]] std::string chord_text(const Chord& chord);

/// ``chord`` as shown over the lyrics: ``F♯m7/C♯``, ``F♯(♯5)``. A sharp in the
/// quality is shown as ♯, and a flat as ♭ where it alters a number (``m7♭5``).
[[nodiscard]] std::string chord_display(const Chord& chord);

/// What a chord marker's ``text`` shows over the lyrics: ``chord_display``
/// when it reads as a chord name, otherwise the text as written.
[[nodiscard]] std::string chord_label(std::string_view text);

/// The sort of chord a quality makes, as far as telling a song's key goes.
enum class ChordFamily {
    Major,
    Minor,
    Diminished,
    /// Augmented, suspended or a bare fifth: neither major nor minor.
    Other,
};

/// ``chord``'s family: ``m7`` minor; ``7``, ``maj7`` and ``ma7`` major;
/// ``dim``, ``o7``, ``ø`` and a minor seventh with a flat fifth (``m7b5``,
/// ``mi7(b5)``, ``-7b5``) diminished; ``sus4`` and ``aug`` other.
[[nodiscard]] ChordFamily chord_family(const Chord& chord);

/// How long the minor mark that starts chord quality ``quality`` is (``m``,
/// ``mi``, ``min`` or ``-``, read as ``chord_family`` reads it: ``madd9`` is
/// minor, ``maj7`` is not); 0 for none, or for no quality.
[[nodiscard]] std::size_t minor_mark_length(std::string_view quality);

}  // namespace seventhslide::music
