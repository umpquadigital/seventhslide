// Notes and their spellings; see seventhslide/music/note.hpp.

#include "seventhslide/music/note.hpp"

#include <array>
#include <cstdlib>

namespace seventhslide::music {
namespace {

/// Each letter's sound with no sharp or flat.
constexpr std::array<int, k_letters> k_natural_pitch = {0, 2, 4, 5, 7, 9, 11};

/// Each letter's place on the circle of fifths with no sharp or flat.
constexpr std::array<int, k_letters> k_natural_fifths = {0, 2, 4, -1, 1, 3, 5};

constexpr std::array<char, k_letters> k_letter_names = {'C', 'D', 'E', 'F', 'G', 'A', 'B'};

/// The sign at the start of ``text``: +1 a sharp, -1 a flat, 0 neither;
/// ``length`` is set to its bytes.
[[nodiscard]] int read_accidental(std::string_view text, std::size_t& length) noexcept
{
    if (text.starts_with('#')) {
        length = 1;
        return 1;
    }
    if (text.starts_with('b')) {
        length = 1;
        return -1;
    }
    if (text.starts_with(k_sharp_sign)) {
        length = k_sharp_sign.size();
        return 1;
    }
    if (text.starts_with(k_flat_sign)) {
        length = k_flat_sign.size();
        return -1;
    }
    length = 0;
    return 0;
}

[[nodiscard]] std::size_t letter_index(Letter letter) noexcept
{
    return static_cast<std::size_t>(letter);
}

[[nodiscard]] std::string spelled(Note note, std::string_view sharp, std::string_view flat)
{
    std::string out(1, k_letter_names[letter_index(note.letter)]);
    for (int i = 0; i < std::abs(note.accidental); ++i) {
        out += note.accidental > 0 ? sharp : flat;
    }
    return out;
}

}  // namespace

int pitch_class(Note note) noexcept
{
    return pitch_mod(k_natural_pitch[letter_index(note.letter)] + note.accidental);
}

int fifths(Note note) noexcept
{
    return k_natural_fifths[letter_index(note.letter)] + (k_letters * note.accidental);
}

std::optional<NoteRead> read_note(std::string_view text) noexcept
{
    if (text.empty() || text.front() < 'A' || text.front() > 'G') {
        return std::nullopt;
    }
    // 'A' and 'B' come after G in the alphabet but last in the scale.
    static constexpr std::array<Letter, k_letters> k_by_alphabet = {
        Letter::A, Letter::B, Letter::C, Letter::D, Letter::E, Letter::F, Letter::G};
    NoteRead read;
    read.note.letter = k_by_alphabet[static_cast<std::size_t>(text.front() - 'A')];
    read.length = 1;
    for (int count = 0; count < k_max_accidental; ++count) {
        std::size_t length = 0;
        const int sign = read_accidental(text.substr(read.length), length);
        // A second sign must go the same way: "Bb#" is B flat and a "#".
        if (sign == 0 || (read.note.accidental != 0 && (sign > 0) != (read.note.accidental > 0))) {
            break;
        }
        read.note.accidental += sign;
        read.length += length;
    }
    return read;
}

std::string note_text(Note note)
{
    return spelled(note, "#", "b");
}

std::string note_display(Note note)
{
    return spelled(note, k_sharp_sign, k_flat_sign);
}

Note note_on_letter(int pitch, Letter letter) noexcept
{
    const Note natural{letter, 0};
    int accidental = pitch_mod(pitch - pitch_class(natural));
    if (accidental > k_pitch_classes / 2) {
        accidental -= k_pitch_classes;
    }
    return {letter, accidental};
}

Note plain_spelling(int pitch, int direction) noexcept
{
    // The black keys: C#/Db, D#/Eb, F#/Gb, G#/Ab, A#/Bb.
    static constexpr std::array<Note, k_pitch_classes> k_sharps = {{
        {Letter::C, 0}, {Letter::C, 1}, {Letter::D, 0}, {Letter::D, 1},
        {Letter::E, 0}, {Letter::F, 0}, {Letter::F, 1}, {Letter::G, 0},
        {Letter::G, 1}, {Letter::A, 0}, {Letter::A, 1}, {Letter::B, 0},
    }};
    static constexpr std::array<Note, k_pitch_classes> k_flats = {{
        {Letter::C, 0}, {Letter::D, -1}, {Letter::D, 0}, {Letter::E, -1},
        {Letter::E, 0}, {Letter::F, 0}, {Letter::G, -1}, {Letter::G, 0},
        {Letter::A, -1}, {Letter::A, 0}, {Letter::B, -1}, {Letter::B, 0},
    }};
    static constexpr std::array<Note, k_pitch_classes> k_usual = {{
        {Letter::C, 0}, {Letter::C, 1}, {Letter::D, 0}, {Letter::E, -1},
        {Letter::E, 0}, {Letter::F, 0}, {Letter::F, 1}, {Letter::G, 0},
        {Letter::A, -1}, {Letter::A, 0}, {Letter::B, -1}, {Letter::B, 0},
    }};
    const auto& table = direction > 0 ? k_sharps : direction < 0 ? k_flats : k_usual;
    return table[static_cast<std::size_t>(pitch_mod(pitch))];
}

}  // namespace seventhslide::music
