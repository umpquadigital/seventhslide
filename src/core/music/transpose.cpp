// Moving chords; see seventhslide/music/transpose.hpp.

#include "seventhslide/music/transpose.hpp"

#include <cstdlib>

namespace seventhslide::music {
namespace {

[[nodiscard]] int letter_of(Note note) noexcept
{
    return static_cast<int>(note.letter);
}

/// ``note`` moved ``semitones`` and ``letters`` up: the same step from a
/// tonic moved as far.
[[nodiscard]] Note moved(Note note, int semitones, int letters) noexcept
{
    const int letter = (letter_of(note) + letters) % k_letters;
    return note_on_letter(pitch_class(note) + semitones, static_cast<Letter>(letter));
}

/// Whether ``bass`` is the third of a chord on ``root``: two letters up,
/// three or four semitones.
[[nodiscard]] bool is_third(Note root, Note bass) noexcept
{
    const int letters = (letter_of(bass) - letter_of(root) + k_letters) % k_letters;
    const int interval = pitch_mod(pitch_class(bass) - pitch_class(root));
    constexpr int k_minor_third = 3;
    constexpr int k_major_third = 4;
    return letters == 2 && (interval == k_minor_third || interval == k_major_third);
}

[[nodiscard]] int direction_of(Spelling spelling) noexcept
{
    switch (spelling) {
    case Spelling::Sharps:
        return 1;
    case Spelling::Flats:
        return -1;
    case Spelling::Auto:
        break;
    }
    return 0;
}

}  // namespace

std::optional<Key> playing_key(const Transposition& t) noexcept
{
    if (!t.written) {
        return std::nullopt;
    }
    return transposed_key(*t.written, t.semitones, t.spelling);
}

Chord transpose_chord(const Chord& chord, const Transposition& t)
{
    if (pitch_mod(t.semitones) == 0) {
        return chord;
    }
    Chord out = chord;
    const int root_pitch = pitch_class(chord.root) + t.semitones;
    if (!t.written) {
        // A sharp, flat or plain direction spells as a key of one sharp,
        // one flat or none would.
        const int direction = direction_of(t.spelling);
        out.root = plain_spelling(root_pitch, direction);
        if (chord.bass) {
            out.bass = spell_from(pitch_class(*chord.bass) + t.semitones, out.root, direction);
        }
        return out;
    }
    const Key& from = *t.written;
    const Key to = transposed_key(from, t.semitones, t.spelling);
    const int signature = key_signature(to);
    const int letters = (letter_of(to.tonic) - letter_of(from.tonic) + k_letters) % k_letters;
    const Note root = moved(chord.root, t.semitones, letters);
    out.root = reads_well(root, signature) ? root : spell_in_key(root_pitch, to);
    if (chord.bass) {
        const Note bass = moved(*chord.bass, t.semitones, letters);
        const bool keeps = reads_well(bass, signature) || (std::abs(bass.accidental) <= 1 && is_third(out.root, bass));
        out.bass = keeps ? bass : spell_from(pitch_class(*chord.bass) + t.semitones, out.root, signature);
    }
    return out;
}

std::string transpose_chord_text(std::string_view text, const Transposition& t)
{
    if (const auto chord = parse_chord(text)) {
        return chord_text(transpose_chord(*chord, t));
    }
    return std::string(text);
}

}  // namespace seventhslide::music
