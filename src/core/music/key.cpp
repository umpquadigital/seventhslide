// Keys and spelling in a key; see seventhslide/music/key.hpp.

#include "seventhslide/music/key.hpp"

#include "seventhslide/util/enum_names.hpp"
#include "seventhslide/util/strings.hpp"

#include <array>
#include <cstdlib>

namespace seventhslide::music {
namespace {

constexpr util::Named<Spelling> k_spelling_names[] = {
    {Spelling::Auto, ""},
    {Spelling::Sharps, "sharps"},
    {Spelling::Flats, "flats"},
};

/// Sound ``pitch`` spelled as the step of the scale it is from ``tonic``:
/// 1, b2, 2, b3, 3, 4, #4, 5, b6, 6, b7, 7.
[[nodiscard]] Note spell_as_step(int pitch, Note tonic) noexcept
{
    // How many letters up from the tonic each of the twelve sounds is written.
    static constexpr std::array<int, k_pitch_classes> k_letters_up = {0, 1, 1, 2, 2, 3, 3, 4, 5, 5, 6, 6};
    const int interval = pitch_mod(pitch - pitch_class(tonic));
    const int letter = (static_cast<int>(tonic.letter) + k_letters_up[static_cast<std::size_t>(interval)]) % k_letters;
    return note_on_letter(pitch, static_cast<Letter>(letter));
}

/// E#, B#, Cb and Fb: spellings of a white key's sound.
[[nodiscard]] bool is_white_key_spelled_black(Note note) noexcept
{
    return (note.accidental == 1 && (note.letter == Letter::E || note.letter == Letter::B))
        || (note.accidental == -1 && (note.letter == Letter::C || note.letter == Letter::F));
}

/// Whether ``note`` is one of the seven a ``signature`` of sharps or flats
/// makes: the run of seven fifths from the major key's fourth step.
[[nodiscard]] bool in_signature(Note note, int signature) noexcept
{
    const int f = fifths(note);
    return f >= signature - 1 && f <= signature + 5;
}

[[nodiscard]] int sign_of(int n) noexcept
{
    return (n > 0) - (n < 0);
}

/// ``spelled`` when it reads well in a key with ``signature``, otherwise
/// ``pitch`` the plain way, with the signature's sharps or flats.
[[nodiscard]] Note readable(Note spelled, int pitch, int signature) noexcept
{
    return reads_well(spelled, signature) ? spelled : plain_spelling(pitch, sign_of(signature));
}

/// The text after a key's note: what is left once ``word`` is taken off
/// its front, or nullopt when it does not start with it (in any case).
[[nodiscard]] std::optional<std::string_view> after_word(std::string_view s, std::string_view word)
{
    if (!util::starts_with_ci(s, word)) {
        return std::nullopt;
    }
    return util::trim_view(s.substr(word.size()));
}

/// The chords a major or minor key is built from, by step from the tonic.
struct KeyChord {
    int interval = 0;
    ChordFamily family = ChordFamily::Major;
};

constexpr std::array<KeyChord, 7> k_major_chords = {{
    {0, ChordFamily::Major},
    {2, ChordFamily::Minor},
    {4, ChordFamily::Minor},
    {5, ChordFamily::Major},
    {7, ChordFamily::Major},
    {9, ChordFamily::Minor},
    {11, ChordFamily::Diminished},
}};

// The minor key's own chords, and the two that lead home from a raised
// seventh (E and G#dim in A minor), which minor songs use as often.
constexpr std::array<KeyChord, 9> k_minor_chords = {{
    {0, ChordFamily::Minor},
    {2, ChordFamily::Diminished},
    {3, ChordFamily::Major},
    {5, ChordFamily::Minor},
    {7, ChordFamily::Minor},
    {7, ChordFamily::Major},
    {8, ChordFamily::Major},
    {10, ChordFamily::Major},
    {11, ChordFamily::Diminished},
}};

/// How well a chord ``interval`` above the tonic, of ``family``, belongs to
/// the key: 1 when it is one of the key's chords, 0.5 when its root is in
/// the key but its family is not the key's there, 0 when its root is not.
[[nodiscard]] double belonging(int interval, ChordFamily family, bool minor) noexcept
{
    const auto check = [&](std::span<const KeyChord> chords) {
        double best = 0.0;
        for (const auto& chord : chords) {
            if (chord.interval != interval) {
                continue;
            }
            if (chord.family == family || family == ChordFamily::Other) {
                return 1.0;
            }
            best = 0.5;
        }
        return best;
    };
    return minor ? check(k_minor_chords) : check(k_major_chords);
}

}  // namespace

bool reads_well(Note note, int signature) noexcept
{
    return std::abs(note.accidental) <= 1 && (in_signature(note, signature) || !is_white_key_spelled_black(note));
}

std::string_view spelling_name(Spelling spelling) noexcept
{
    return util::name_of(k_spelling_names, spelling);
}

Spelling spelling_named(std::string_view name) noexcept
{
    return util::value_of(k_spelling_names, name);
}

std::optional<Key> parse_key(std::string_view text)
{
    const auto s = util::trim_view(text);
    if (s.empty()) {
        return std::nullopt;
    }
    std::string capital(s);
    capital.front() = util::to_upper(capital.front());
    const auto read = read_note(capital);
    if (!read) {
        return std::nullopt;
    }
    Key key;
    key.tonic = read->note;
    auto rest = util::trim_view(std::string_view(capital).substr(read->length));
    if (key.tonic.accidental == 0) {
        if (const auto after = after_word(rest, "sharp")) {
            key.tonic.accidental = 1;
            rest = *after;
        } else if (const auto after_flat = after_word(rest, "flat")) {
            key.tonic.accidental = -1;
            rest = *after_flat;
        }
    }
    if (rest.empty() || rest == "M" || util::iequals(rest, "maj") || util::iequals(rest, "major")) {
        return key;
    }
    if (rest == "m" || rest == "-" || util::iequals(rest, "mi") || util::iequals(rest, "min")
        || util::iequals(rest, "minor")) {
        key.minor = true;
        return key;
    }
    return std::nullopt;
}

std::string key_text(const Key& key)
{
    return note_text(key.tonic) + (key.minor ? "m" : "");
}

std::string key_display(const Key& key)
{
    return note_display(key.tonic) + (key.minor ? "m" : "");
}

bool same_sounding_key(const Key& a, const Key& b) noexcept
{
    return pitch_class(a.tonic) == pitch_class(b.tonic) && a.minor == b.minor;
}

std::optional<Key> key_change_named(std::string_view marker)
{
    const auto text = util::trim_view(marker);
    if (text.size() < 2 || text.front() != '=') {
        return std::nullopt;
    }
    return parse_key(text.substr(1));
}

std::string key_change_text(const Key& key)
{
    return "=" + key_text(key);
}

int key_signature(const Key& key) noexcept
{
    // A minor key has its relative major's signature, three fifths round.
    return fifths(key.tonic) - (key.minor ? 3 : 0);
}

Note spell_in_key(int pitch, const Key& key) noexcept
{
    return spell_from(pitch, key.tonic, key_signature(key));
}

Note spell_from(int pitch, Note from, int signature) noexcept
{
    return readable(spell_as_step(pitch, from), pitch, signature);
}

Key conventional_key(int tonic, bool minor, Spelling ties) noexcept
{
    Key best{plain_spelling(tonic, 0), minor};
    const bool flats_win = ties == Spelling::Flats;
    for (int letter = 0; letter < k_letters; ++letter) {
        const Note note = note_on_letter(tonic, static_cast<Letter>(letter));
        if (std::abs(note.accidental) > 1) {
            continue;
        }
        const Key key{note, minor};
        const int size = std::abs(key_signature(key));
        const int best_size = std::abs(key_signature(best));
        if (size < best_size || (size == best_size && key != best && (key_signature(key) < 0) == flats_win)) {
            best = key;
        }
    }
    return best;
}

Key transposed_key(const Key& key, int semitones, Spelling ties) noexcept
{
    if (pitch_mod(semitones) == 0) {
        return key;
    }
    if (ties == Spelling::Auto) {
        ties = key_signature(key) < 0 ? Spelling::Flats : Spelling::Sharps;
    }
    return conventional_key(pitch_class(key.tonic) + semitones, key.minor, ties);
}

std::optional<KeyGuess> guess_key(std::span<const Chord> chords)
{
    if (chords.empty()) {
        return std::nullopt;
    }
    int sharps = 0;
    int flats = 0;
    for (const auto& chord : chords) {
        for (const auto& note : {std::optional<Note>(chord.root), chord.bass}) {
            if (note && note->accidental > 0) {
                ++sharps;
            } else if (note && note->accidental < 0) {
                ++flats;
            }
        }
    }

    struct Scored {
        int tonic = 0;
        bool minor = false;
        double score = -1.0;
        int fits = 0;
    };
    Scored best;
    constexpr double k_tonic_bonus = 1.0;
    for (int tonic = 0; tonic < k_pitch_classes; ++tonic) {
        for (const bool minor : {false, true}) {
            Scored scored{tonic, minor, 0.0, 0};
            for (std::size_t i = 0; i < chords.size(); ++i) {
                const auto& chord = chords[i];
                const int interval = pitch_mod(pitch_class(chord.root) - tonic);
                const auto family = chord_family(chord);
                const double fit = belonging(interval, family, minor);
                scored.score += fit;
                scored.fits += fit >= 1.0 ? 1 : 0;
                const bool ends = i == 0 || i + 1 == chords.size();
                const bool tonic_chord = interval == 0
                    && (family == ChordFamily::Other
                        || family == (minor ? ChordFamily::Minor : ChordFamily::Major));
                if (ends && tonic_chord) {
                    scored.score += k_tonic_bonus;
                }
            }
            constexpr double k_alike = 1e-9;
            const bool better = scored.score > best.score + k_alike;
            const bool alike_and_major = scored.score > best.score - k_alike && !minor && best.minor;
            if (better || alike_and_major) {
                best = scored;
            }
        }
    }

    // The most sharps or flats a key's signature has: one on every letter.
    constexpr int k_max_signature = k_letters;
    // Named as the song spells its tonic chord, where it has one that
    // reads as a key; otherwise the usual name.
    Key key = conventional_key(best.tonic, best.minor, flats > sharps ? Spelling::Flats : Spelling::Sharps);
    for (const auto& chord : chords) {
        const Key spelled{chord.root, best.minor};
        if (pitch_class(chord.root) == best.tonic && std::abs(chord.root.accidental) <= 1
            && std::abs(key_signature(spelled)) <= k_max_signature) {
            key = spelled;
            break;
        }
    }
    return KeyGuess{key, static_cast<double>(best.fits) / static_cast<double>(chords.size())};
}

std::optional<Key> suggested_key(std::span<const Chord> chords)
{
    const auto guess = guess_key(chords);
    if (!guess || guess->fit < k_suggest_fit) {
        return std::nullopt;
    }
    return guess->key;
}

}  // namespace seventhslide::music
