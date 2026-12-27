#include <catch2/catch_test_macros.hpp>

#include <seventhslide/music/chord.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/music/note.hpp>
#include <seventhslide/music/transpose.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace seventhslide::music;

namespace {

[[nodiscard]] Key key(std::string_view text)
{
    const auto parsed = parse_key(text);
    REQUIRE(parsed);
    return *parsed;
}

[[nodiscard]] std::string spelled(int pitch, std::string_view in)
{
    return note_text(spell_in_key(pitch, key(in)));
}

/// ``chords`` (stored text), written in ``written``, moved ``semitones``.
[[nodiscard]] std::vector<std::string> moved(const std::vector<std::string>& chords,
                                             std::string_view written,
                                             int semitones)
{
    std::vector<std::string> out;
    for (const auto& chord : chords) {
        out.push_back(transpose_chord_text(chord, {semitones, key(written), Spelling::Auto}));
    }
    return out;
}

/// The note ``letters`` letters and ``semitones`` semitones above ``from``,
/// worked out here rather than by the code under test.
[[nodiscard]] Note step_above(Note from, int letters, int semitones)
{
    static constexpr int k_natural[] = {0, 2, 4, 5, 7, 9, 11};
    const int letter = (static_cast<int>(from.letter) + letters) % k_letters;
    const int pitch = k_natural[static_cast<int>(from.letter)] + from.accidental + semitones;
    int accidental = ((pitch - k_natural[letter]) % 12 + 12) % 12;
    if (accidental > 6) {
        accidental -= 12;
    }
    return {static_cast<Letter>(letter), accidental};
}

/// Every major and minor key by its usual names, both names where two are
/// as usual (F# and Gb).
[[nodiscard]] std::vector<Key> every_key()
{
    std::vector<Key> keys;
    for (int tonic = 0; tonic < k_pitch_classes; ++tonic) {
        for (const bool minor : {false, true}) {
            for (const auto ties : {Spelling::Sharps, Spelling::Flats}) {
                const Key k = conventional_key(tonic, minor, ties);
                if (std::find(keys.begin(), keys.end(), k) == keys.end()) {
                    keys.push_back(k);
                }
            }
        }
    }
    return keys;
}

[[nodiscard]] std::vector<Chord> chord_list(std::initializer_list<std::string_view> names)
{
    std::vector<Chord> chords;
    for (const auto name : names) {
        const auto chord = parse_chord(name);
        REQUIRE(chord);
        chords.push_back(*chord);
    }
    return chords;
}

}  // namespace

TEST_CASE("notes are read, sounded and written", "[music][note]")
{
    const auto f_sharp = read_note("F#m7");
    REQUIRE(f_sharp);
    CHECK(f_sharp->note == Note{Letter::F, 1});
    CHECK(f_sharp->length == 2);
    const auto b_flat = read_note("B♭maj7");
    REQUIRE(b_flat);
    CHECK(b_flat->note == Note{Letter::B, -1});
    CHECK(b_flat->length == 4);
    CHECK(read_note("Ebb")->note == Note{Letter::E, -2});
    CHECK(read_note("F♯♯")->note == Note{Letter::F, 2});
    // A sign the other way is no part of the note.
    CHECK(read_note("Bb#")->length == 2);
    CHECK_FALSE(read_note("g"));
    CHECK_FALSE(read_note("H"));
    CHECK_FALSE(read_note(""));

    CHECK(pitch_class({Letter::C, 0}) == 0);
    CHECK(pitch_class({Letter::B, 1}) == 0);
    CHECK(pitch_class({Letter::C, -1}) == 11);
    CHECK(pitch_class({Letter::G, -1}) == pitch_class({Letter::F, 1}));
    CHECK(fifths({Letter::F, 1}) == 6);
    CHECK(fifths({Letter::B, -1}) == -2);

    CHECK(note_text({Letter::F, 1}) == "F#");
    CHECK(note_text({Letter::E, -2}) == "Ebb");
    CHECK(note_display({Letter::B, -1}) == "B♭");
    CHECK(note_text(plain_spelling(10, 1)) == "A#");
    CHECK(note_text(plain_spelling(10, -1)) == "Bb");
    CHECK(note_text(plain_spelling(10, 0)) == "Bb");
    CHECK(note_text(plain_spelling(-11, 0)) == "C#");
}

TEST_CASE("chord names are read into root, quality and bass", "[music][chord]")
{
    const auto chord = parse_chord("F#m7/C#");
    REQUIRE(chord);
    CHECK(chord->root == Note{Letter::F, 1});
    CHECK(chord->quality == "m7");
    CHECK(chord->bass == Note{Letter::C, 1});
    CHECK_FALSE(chord->optional);

    const auto six_nine = parse_chord("C6/9");
    REQUIRE(six_nine);
    CHECK(six_nine->quality == "6/9");
    CHECK_FALSE(six_nine->bass);
    CHECK(parse_chord("C6/9/E")->bass == Note{Letter::E, 0});

    const auto maybe = parse_chord("(Ab)");
    REQUIRE(maybe);
    CHECK(maybe->optional);
    CHECK(maybe->root == Note{Letter::A, -1});

    for (const auto* name : {"G", "Em", "Cmaj7", "CM7", "Dsus4", "Dsus2/F#", "Cadd9", "C2", "E5",
                             "Bm7b5", "Cdim7", "C°", "Cø", "Caug", "C+", "G7alt", "Gm7(b9)",
                             "Cmaj7(#11)", "Ebmaj7", "Cmi7", "C-7", "CΔ7", "Csus4add9", "Bb13",
                             "C7#9", "Cmaj9no3", "C7omit5", " G ", "CMaj7", "CMA7", "CMa7",
                             "Ebma7", "C^7", "Bbo7", "Cmaj7(#11,13)", "Cm(maj7)", "Fmaj7#11"}) {
        INFO(name);
        CHECK(parse_chord(name));
    }
    for (const auto* name : {"", "break", "Chorus", "x2", "2x", "Repeat", "H", "g", "C/", "Bad",
                             "Am I", "N.C.", "=G", "|", "G,", "Go", "Do", "C)", "Cm7(b5",
                             "C(", "G,C"}) {
        INFO(name);
        CHECK_FALSE(parse_chord(name));
    }
    CHECK(is_no_chord("N.C."));
    CHECK(is_no_chord("nc"));
    CHECK_FALSE(is_no_chord("G"));
}

TEST_CASE("chord names are written as stored and as shown", "[music][chord]")
{
    for (const auto* name : {"F#m7/C#", "(G)", "C6/9", "Dsus2/F#", "Bbmaj7", "Gm7(b9)"}) {
        INFO(name);
        CHECK(chord_text(*parse_chord(name)) == name);
    }
    CHECK(chord_text(*parse_chord("B♭")) == "Bb");
    CHECK(chord_text(*parse_chord("  G ")) == "G");

    CHECK(chord_display(*parse_chord("F#m7/C#")) == "F♯m7/C♯");
    CHECK(chord_display(*parse_chord("Bbmaj7")) == "B♭maj7");
    CHECK(chord_display(*parse_chord("C7#9")) == "C7♯9");
    CHECK(chord_display(*parse_chord("Bm7b5")) == "Bm7♭5");
    CHECK(chord_display(*parse_chord("(Ab)")) == "(A♭)");
    CHECK(chord_display(*parse_chord("Ebb")) == "E♭♭");
    CHECK(chord_display(*parse_chord("BbMaj7")) == "B♭Maj7");
    CHECK(chord_display(*parse_chord("F#MA7")) == "F♯MA7");
    CHECK(chord_display(*parse_chord("Ebma7")) == "E♭ma7");
    CHECK(chord_display(*parse_chord("Bbo7")) == "B♭o7");

    // A sharp or flat right after the root is no part of it: the numbers
    // altered there stand in parentheses, and read back as the same chord.
    const std::vector<std::array<const char*, 3>> altered = {
        {"Bb#5", "Bb(#5)", "B♭(♯5)"},       {"B♭♯5", "Bb(♯5)", "B♭(♯5)"},
        {"F#b5b9", "F#(b5b9)", "F♯(♭5♭9)"}, {"Bb#9sus4/F", "Bb(#9)sus4/F", "B♭(♯9)sus4/F"},
        {"(Bb#5)", "(Bb(#5))", "(B♭(♯5))"}, {"F#(#5)", "F#(#5)", "F♯(♯5)"},
        {"Abb5", "Ab(b5)", "A♭(♭5)"},       {"F♯♯5b9/C#", "F#(♯5b9)/C#", "F♯(♯5♭9)/C♯"},
        {"Bbb#5", "Bbb(#5)", "B♭♭(♯5)"},    {"Cbb7", "Cbb7", "C♭♭7"},
        {"Bb7#5", "Bb7#5", "B♭7♯5"},        {"F#5", "F#5", "F♯5"},
    };
    for (const auto& [name, stored, shown] : altered) {
        INFO(name);
        const auto chord = parse_chord(name);
        REQUIRE(chord);
        CHECK(chord_text(*chord) == stored);
        CHECK(chord_display(*chord) == shown);
        const auto again = parse_chord(stored);
        REQUIRE(again);
        CHECK(again->root == chord->root);
        CHECK(again->bass == chord->bass);
        CHECK(chord_text(*again) == stored);
    }

    // A label is shown for any marker; only a chord name gets signs.
    CHECK(chord_label("Bb") == "B♭");
    CHECK(chord_label("break") == "break");
    CHECK(chord_label("#1") == "#1");
    CHECK(chord_label("N.C.") == "N.C.");
    CHECK(chord_label("") == "");
}

TEST_CASE("a chord's quality says its family", "[music][chord]")
{
    const auto family = [](std::string_view name) { return chord_family(*parse_chord(name)); };
    for (const auto* name : {"C", "C7", "Cmaj7", "CM7", "CΔ7", "Cadd9", "C2", "C6/9", "CMaj7", "CMA7",
                             "Cma7", "C^7", "C7b5"}) {
        INFO(name);
        CHECK(family(name) == ChordFamily::Major);
    }
    for (const auto* name : {"Cm", "Cm7", "Cmin", "Cmi7", "C-7", "Cmadd9", "Cm(maj7)"}) {
        INFO(name);
        CHECK(family(name) == ChordFamily::Minor);
    }
    for (const auto* name : {"Cdim", "Cdim7", "C°", "Cø", "Cm7b5", "Cm7(b5)", "Cmi7b5", "C-7b5",
                             "Cm7♭5", "Co7"}) {
        INFO(name);
        CHECK(family(name) == ChordFamily::Diminished);
    }
    for (const auto* name : {"Csus4", "Csus2", "Caug", "C+", "C5"}) {
        INFO(name);
        CHECK(family(name) == ChordFamily::Other);
    }
}

TEST_CASE("keys are read the ways people write them", "[music][key]")
{
    CHECK(key("G") == Key{{Letter::G, 0}, false});
    CHECK(key("Em") == Key{{Letter::E, 0}, true});
    CHECK(key("F#m") == Key{{Letter::F, 1}, true});
    CHECK(key("B♭") == Key{{Letter::B, -1}, false});
    CHECK(key("bb") == Key{{Letter::B, -1}, false});
    CHECK(key("e") == Key{{Letter::E, 0}, false});
    CHECK(key(" Bb minor ") == Key{{Letter::B, -1}, true});
    CHECK(key("F sharp minor") == Key{{Letter::F, 1}, true});
    CHECK(key("E flat") == Key{{Letter::E, -1}, false});
    CHECK(key("G major") == Key{{Letter::G, 0}, false});
    CHECK(key("Gmaj") == Key{{Letter::G, 0}, false});
    CHECK(key("A min") == Key{{Letter::A, 0}, true});
    CHECK(key("A-") == Key{{Letter::A, 0}, true});
    for (const auto* text : {"", "H", "Am7", "Cool", "key of G", "G#b"}) {
        INFO(text);
        CHECK_FALSE(parse_key(text));
    }

    CHECK(key_text(key("F sharp minor")) == "F#m");
    CHECK(key_display(key("Bb")) == "B♭");
    CHECK(key_signature(key("C")) == 0);
    CHECK(key_signature(key("Am")) == 0);
    CHECK(key_signature(key("G")) == 1);
    CHECK(key_signature(key("Em")) == 1);
    CHECK(key_signature(key("F")) == -1);
    CHECK(key_signature(key("Dm")) == -1);
    CHECK(key_signature(key("F#")) == 6);
    CHECK(key_signature(key("Ebm")) == -6);
}

TEST_CASE("keys are the same by sound, however each is named", "[music][key]")
{
    CHECK(same_sounding_key(key("A#"), key("Bb")));
    CHECK(same_sounding_key(key("D#m"), key("Ebm")));
    CHECK_FALSE(same_sounding_key(key("Em"), key("G")));
    CHECK_FALSE(same_sounding_key(key("E"), key("Em")));
}

TEST_CASE("a key spells its own notes by its signature, and borrowed ones as written",
          "[music][key]")
{
    CHECK(spelled(10, "F") == "Bb");
    CHECK(spelled(6, "G") == "F#");
    CHECK(spelled(5, "G") == "F");    // the flat seventh: F in G
    CHECK(spelled(8, "C") == "Ab");   // the flat sixth
    CHECK(spelled(10, "C") == "Bb");  // the flat seventh
    CHECK(spelled(6, "C") == "F#");   // the raised fourth
    CHECK(spelled(1, "C") == "Db");
    CHECK(spelled(2, "E") == "D");
    CHECK(spelled(5, "F#") == "E#");  // in F#'s signature
    CHECK(spelled(5, "B") == "F");    // E# is not in B's
    CHECK(spelled(2, "Db") == "D");   // not E double flat
    CHECK(spelled(11, "Gb") == "Cb");  // in Gb's signature
    CHECK(spelled(3, "Em") == "D#");  // the leading note of E minor
    CHECK(spelled(8, "Am") == "G#");
    CHECK(spelled(1, "Am") == "C#");  // the third of the major chord on the tonic

    CHECK(reads_well({Letter::F, 1}, 0));
    CHECK(reads_well({Letter::E, 1}, 6));   // E# in F#
    CHECK_FALSE(reads_well({Letter::E, 1}, 5));
    CHECK(reads_well({Letter::C, -1}, -6));  // Cb in Gb
    CHECK_FALSE(reads_well({Letter::C, -1}, -5));
    CHECK_FALSE(reads_well({Letter::F, 2}, 7));  // no double sharps

    for (const Key& k : every_key()) {
        INFO(key_text(k));
        std::set<Letter> letters;
        for (int pitch = 0; pitch < k_pitch_classes; ++pitch) {
            const Note note = spell_in_key(pitch, k);
            CHECK(pitch_class(note) == pitch);
            CHECK(std::abs(note.accidental) <= 1);
        }
        // The seven notes of the scale take seven letters.
        const auto steps = k.minor ? std::vector<int>{0, 2, 3, 5, 7, 8, 10} : std::vector<int>{0, 2, 4, 5, 7, 9, 11};
        for (const int step : steps) {
            letters.insert(spell_in_key(pitch_class(k.tonic) + step, k).letter);
        }
        CHECK(letters.size() == 7);
    }
}

TEST_CASE("a key is named the usual way, and a tie the way the song leans", "[music][key]")
{
    const auto name = [](const Key& k) { return key_text(k); };
    CHECK(name(conventional_key(1, false, Spelling::Auto)) == "Db");
    CHECK(name(conventional_key(11, false, Spelling::Flats)) == "B");
    CHECK(name(conventional_key(6, false, Spelling::Auto)) == "F#");
    CHECK(name(conventional_key(6, false, Spelling::Flats)) == "Gb");
    CHECK(name(conventional_key(3, true, Spelling::Sharps)) == "D#m");
    CHECK(name(conventional_key(3, true, Spelling::Flats)) == "Ebm");
    CHECK(name(conventional_key(10, true, Spelling::Sharps)) == "Bbm");

    CHECK(name(transposed_key(key("G"), 2, Spelling::Auto)) == "A");
    CHECK(name(transposed_key(key("G"), -1, Spelling::Auto)) == "F#");
    CHECK(name(transposed_key(key("G"), -1, Spelling::Flats)) == "Gb");
    CHECK(name(transposed_key(key("F"), 1, Spelling::Auto)) == "Gb");
    CHECK(name(transposed_key(key("C"), 1, Spelling::Auto)) == "Db");
    CHECK(name(transposed_key(key("B"), 1, Spelling::Auto)) == "C");
    CHECK(name(transposed_key(key("Bb"), 2, Spelling::Auto)) == "C");
    CHECK(name(transposed_key(key("Am"), 2, Spelling::Auto)) == "Bm");
    CHECK(name(transposed_key(key("Am"), -1, Spelling::Auto)) == "G#m");
    CHECK(name(transposed_key(key("Em"), 1, Spelling::Auto)) == "Fm");
    // Whole octaves leave the key as written, odd name and all.
    CHECK(name(transposed_key(key("Gb"), 0, Spelling::Sharps)) == "Gb");
    CHECK(name(transposed_key(key("C#"), 12, Spelling::Auto)) == "C#");
}

TEST_CASE("a song keeps a move, a capo and a spelling it can play", "[music][transpose]")
{
    CHECK(transpose_amount(0) == 0);
    CHECK(transpose_amount(5) == 5);
    CHECK(transpose_amount(-5) == -5);
    CHECK(transpose_amount(11) == 11);
    CHECK(transpose_amount(12) == 0);
    CHECK(transpose_amount(13) == 1);
    CHECK(transpose_amount(-14) == -2);
    CHECK(transpose_amount(-24) == 0);

    CHECK(capo_fret(-1) == 0);
    CHECK(capo_fret(0) == 0);
    CHECK(capo_fret(7) == 7);
    CHECK(capo_fret(11) == 11);
    CHECK(capo_fret(12) == 11);

    for (const auto spelling : {Spelling::Auto, Spelling::Sharps, Spelling::Flats}) {
        CHECK(spelling_named(spelling_name(spelling)) == spelling);
    }
    CHECK(spelling_name(Spelling::Auto).empty());
    CHECK(spelling_name(Spelling::Auto).data() != nullptr);
    CHECK(spelling_name(Spelling::Sharps) == "sharps");
    CHECK(spelling_name(Spelling::Flats) == "flats");
    CHECK(spelling_named("Flats") == Spelling::Auto);
    CHECK(spelling_named("b") == Spelling::Auto);
}

TEST_CASE("chords move with the song and are spelled for its new key", "[music][transpose]")
{
    const std::vector<std::string> in_g = {"G", "C", "D/F#", "Em7", "Am7", "Cadd9", "Dsus4", "(G)"};
    CHECK(moved(in_g, "G", 2)
          == std::vector<std::string>{"A", "D", "E/G#", "F#m7", "Bm7", "Dadd9", "Esus4", "(A)"});
    CHECK(moved(in_g, "G", -2)
          == std::vector<std::string>{"F", "Bb", "C/E", "Dm7", "Gm7", "Bbadd9", "Csus4", "(F)"});

    // Chords from outside the key keep the step they are written as.
    CHECK(moved({"C", "Bb", "Ab", "F/A", "E/G#"}, "C", 2)
          == std::vector<std::string>{"D", "C", "Bb", "G/B", "F#/A#"});
    CHECK(moved({"E", "B/D#", "C#m", "A"}, "E", -1)
          == std::vector<std::string>{"Eb", "Bb/D", "Cm", "Ab"});
    // A raised step leading up stays raised: the passing diminished chords.
    CHECK(moved({"C", "C#dim7", "Dm7", "G7"}, "C", 7)
          == std::vector<std::string>{"G", "G#dim7", "Am7", "D7"});
    CHECK(moved({"C", "C#dim7", "Dm7", "G#dim7", "Am"}, "C", 5)
          == std::vector<std::string>{"F", "F#dim7", "Gm7", "C#dim7", "Dm"});
    CHECK(moved({"G#dim7", "Am", "F#m7b5", "B7"}, "C", 2)
          == std::vector<std::string>{"A#dim7", "Bm", "G#m7b5", "C#7"});
    CHECK(moved({"Am", "G#dim7", "E7"}, "Am", 3) == std::vector<std::string>{"Cm", "Bdim7", "G7"});
    // A step that would read badly in the new key is spelled for it: the
    // raised sixth of C is B# in D, written C.
    CHECK(moved({"A#dim"}, "C", 2) == std::vector<std::string>{"Cdim"});
    CHECK(moved({"Bb"}, "B", 1) == std::vector<std::string>{"B"});  // Cb in C: B
    // The third of a chord in the bass keeps its letter.
    CHECK(moved({"B/D#", "Em"}, "G", 2) == std::vector<std::string>{"C#/E#", "F#m"});
    CHECK(moved({"E/G#", "Am"}, "C", 4) == std::vector<std::string>{"G#/B#", "C#m"});
    // Another bass that reads badly is spelled from its root.
    CHECK(moved({"C/E#"}, "C", 2) == std::vector<std::string>{"D/G"});
    // A key written oddly moves into one with its usual name: A# up two is C.
    CHECK(moved({"A#", "Bb", "D#"}, "A#", 2) == std::vector<std::string>{"C", "C", "F"});

    // A chord on a flat with a raised fifth stays one on a sharp or a natural.
    CHECK(moved({"Eb", "Bb#5"}, "Eb", -4) == std::vector<std::string>{"B", "F#(#5)"});
    CHECK(moved({"Eb", "Bb#5"}, "Eb", 2) == std::vector<std::string>{"F", "C(#5)"});
    CHECK(moved({"F", "C(#5)", "(C(#5)/E)"}, "F", -6)
          == std::vector<std::string>{"B", "F#(#5)", "(F#(#5)/A#)"});
    CHECK(moved({"Abb5", "Ab(b5)"}, "Ab", 2) == std::vector<std::string>{"Bb(b5)", "Bb(b5)"});
    CHECK(moved({"F##5"}, "B", 1) == std::vector<std::string>{"G(#5)"});

    // Where the new key has two names, the spelling picks one.
    CHECK(transpose_chord_text("G", {-1, key("G"), Spelling::Flats}) == "Gb");
    CHECK(transpose_chord_text("D/F#", {-1, key("G"), Spelling::Flats}) == "Db/F");
    CHECK(transpose_chord_text("G", {-1, key("G"), Spelling::Auto}) == "F#");
    CHECK(playing_key({-1, key("G"), Spelling::Flats}) == key("Gb"));
    CHECK(playing_key({2, key("Em"), Spelling::Auto}) == key("F#m"));
    CHECK_FALSE(playing_key({2, std::nullopt, Spelling::Auto}));

    // No key: the plain spellings, or the sharps or flats asked for.
    CHECK(transpose_chord_text("G", {3, std::nullopt, Spelling::Auto}) == "Bb");
    CHECK(transpose_chord_text("A", {1, std::nullopt, Spelling::Auto}) == "Bb");
    CHECK(transpose_chord_text("A", {1, std::nullopt, Spelling::Sharps}) == "A#");
    CHECK(transpose_chord_text("E", {-1, std::nullopt, Spelling::Flats}) == "Eb");
    CHECK(transpose_chord_text("E/G#", {1, std::nullopt, Spelling::Auto}) == "F/A");

    // What is no chord stays as it was; a move of nothing keeps the spelling.
    CHECK(transpose_chord_text("N.C.", {2, key("G"), Spelling::Auto}) == "N.C.");
    CHECK(transpose_chord_text("break", {2, key("G"), Spelling::Auto}) == "break");
    CHECK(transpose_chord_text("A#dim", {0, key("C"), Spelling::Auto}) == "A#dim");
    CHECK(transpose_chord_text("A#dim", {12, key("C"), Spelling::Auto}) == "A#dim");
}

TEST_CASE("a chord keeps its step of the scale when moved, in every key", "[music][transpose]")
{
    // Each step from the tonic as letters and semitones up: 1, #1, b2, 2,
    // #2, b3, 3, 4, #4, b5, 5, #5, b6, 6, b7, 7.
    const std::vector<std::pair<int, int>> steps = {{0, 0}, {0, 1}, {1, 1}, {1, 2}, {1, 3}, {2, 3},
                                                    {2, 4}, {3, 5}, {3, 6}, {4, 6}, {4, 7}, {4, 8},
                                                    {5, 8}, {5, 9}, {6, 10}, {6, 11}};
    for (const Key& from : every_key()) {
        for (const auto& [letters, semitones] : steps) {
            Chord chord;
            chord.root = step_above(from.tonic, letters, semitones);
            if (std::abs(chord.root.accidental) > 1) {
                continue;  // no one writes it so (F## in B)
            }
            chord.quality = "7";
            // Over its third, two letters and four semitones up.
            if (const Note third = step_above(chord.root, 2, 4); std::abs(third.accidental) <= 1) {
                chord.bass = third;
            }
            for (int move = -11; move <= 11; ++move) {
                if (move == 0) {
                    continue;
                }
                const Transposition t{move, from, Spelling::Auto};
                const Key to = transposed_key(from, move, Spelling::Auto);
                CHECK(playing_key(t) == to);
                INFO(chord_text(chord) << " in " << key_text(from) << " moved " << move << " into "
                                       << key_text(to));
                const Chord there = transpose_chord(chord, t);
                CHECK(pitch_class(there.root) == pitch_mod(pitch_class(chord.root) + move));
                CHECK(std::abs(there.root.accidental) <= 1);
                CHECK(there.quality == chord.quality);
                const Note step = step_above(to.tonic, letters, semitones);
                if (reads_well(step, key_signature(to))) {
                    CHECK(there.root == step);
                } else {
                    CHECK(reads_well(there.root, key_signature(to)));
                }
                CHECK(there.bass.has_value() == chord.bass.has_value());
                if (chord.bass && there.bass) {
                    CHECK(pitch_class(*there.bass) == pitch_mod(pitch_class(*chord.bass) + move));
                    CHECK(std::abs(there.bass->accidental) <= 1);
                }
                // Moved back from where it was spelled as written, it is as it was.
                if (there.root == step && reads_well(chord.root, key_signature(from))
                    && transposed_key(to, -move, Spelling::Auto) == from) {
                    CHECK(transpose_chord(there, {-move, to, Spelling::Auto}).root == chord.root);
                }
            }
        }
    }
}

TEST_CASE("a song's key is guessed from its chords", "[music][key]")
{
    const auto guess = [](std::initializer_list<std::string_view> names) {
        const auto chords = chord_list(names);
        const auto guessed = guess_key(chords);
        REQUIRE(guessed);
        return *guessed;
    };
    const auto g = guess({"G", "C", "D", "Em", "G"});
    CHECK(key_text(g.key) == "G");
    CHECK(g.fit == 1.0);
    CHECK(key_text(guess({"Am", "F", "C", "G", "Am"}).key) == "Am");
    CHECK(key_text(guess({"F", "Bb", "C", "Dm", "F"}).key) == "F");
    CHECK(key_text(guess({"E", "A", "B7", "E"}).key) == "E");
    CHECK(key_text(guess({"Dm", "Gm", "A7", "Dm"}).key) == "Dm");
    // Named as the song spells it.
    CHECK(key_text(guess({"Gb", "Cb", "Db", "Gb"}).key) == "Gb");
    CHECK(key_text(guess({"C#", "F#", "G#", "C#"}).key) == "C#");
    // Without its tonic chord, it is named the way the others lean.
    CHECK(key_text(guess({"Cb", "Db", "Bbm", "Abm", "Db"}).key) == "Gb");

    const auto loose = guess({"G", "Bb", "F", "C#"});
    CHECK(loose.fit < 1.0);
    CHECK_FALSE(guess_key(std::vector<Chord>{}));
}

TEST_CASE("a key is offered only when enough of the chords belong to it", "[music][key]")
{
    const auto offered = [](std::initializer_list<std::string_view> names) {
        const auto chords = chord_list(names);
        return suggested_key(chords);
    };
    const auto g = offered({"G", "C", "D", "Em", "G"});
    REQUIRE(g);
    CHECK(key_text(*g) == "G");
    CHECK_FALSE(offered({}));
    // guess_key still names one, but no key has more than three of these.
    const auto scattered = chord_list({"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"});
    const auto guessed = guess_key(scattered);
    REQUIRE(guessed);
    REQUIRE(guessed->fit < k_suggest_fit);
    CHECK_FALSE(suggested_key(scattered));
}

TEST_CASE("a song that is not moved keeps no choice of key name", "[music][transpose]")
{
    CHECK(play_spelling_for(2, Spelling::Flats) == Spelling::Flats);
    CHECK(play_spelling_for(0, Spelling::Flats) == Spelling::Auto);
    CHECK(play_spelling_for(12, Spelling::Sharps) == Spelling::Auto);
    CHECK(play_spelling_for(-1, Spelling::Sharps) == Spelling::Sharps);
}
