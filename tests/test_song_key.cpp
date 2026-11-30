// The key a song is played in: how its chords are moved, and its {key}.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/song_key.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/music/key.hpp>

#include <string>
#include <utility>

using seventhslide::layout::capo_shapes_key;
using seventhslide::layout::capo_shapes_transposition;
using seventhslide::layout::lyrics_as_played;
using seventhslide::layout::playing_key;
using seventhslide::layout::playing_key_text;
using seventhslide::layout::song_transposition;
using seventhslide::layout::transpose_to_match;
using seventhslide::model::Song;
using seventhslide::music::Spelling;
using seventhslide::music::parse_key;

namespace {

[[nodiscard]] Song song_in(std::string key, int transpose)
{
    Song song;
    song.key = std::move(key);
    song.transpose = transpose;
    song.lyrics = "---[Verse:1]---\n[E]Amazing [A]grace how [E]sweet the [B7]sound\n[E]that saved";
    return song;
}

}  // namespace

TEST_CASE("A song's chords move from the key it is written in", "[layout][song_key]")
{
    auto song = song_in("E", 1);
    song.play_spelling = Spelling::Sharps;
    const auto t = song_transposition(song);
    CHECK(t.semitones == 1);
    CHECK(t.written == parse_key("E"));
    CHECK(t.spelling == Spelling::Sharps);

    // No key, or one that names none: the key the chords suggest.
    CHECK(song_transposition(song_in("", 1)).written == parse_key("E"));
    CHECK(song_transposition(song_in("Key of E", 1)).written == parse_key("E"));
    // Not moved: nothing is read, and nothing guessed.
    CHECK_FALSE(song_transposition(song_in("", 0)).written);
    CHECK_FALSE(song_transposition(song_in("", 12)).written);
    // No chords to guess from.
    auto words = song_in("", 3);
    words.lyrics = "---[Verse:1]---\nAmazing grace";
    CHECK_FALSE(song_transposition(words).written);
}

TEST_CASE("A song's {key} is the key it is played in", "[layout][song_key]")
{
    CHECK(playing_key_text(song_in("E", 0)) == "E");
    CHECK(playing_key_text(song_in("E", 2)) == "F♯");
    CHECK(playing_key_text(song_in("E", -1)) == "E♭");
    CHECK(playing_key_text(song_in("F#m", 1)) == "Gm");
    auto flats = song_in("F", 1);
    flats.play_spelling = Spelling::Sharps;
    CHECK(playing_key_text(flats) == "F♯");
    // As typed when not moved, or when what is typed names no key; a key the
    // chords only suggest is not shown.
    CHECK(playing_key_text(song_in("e minor", 0)) == "e minor");
    CHECK(playing_key_text(song_in("Key of E", 2)) == "Key of E");
    CHECK(playing_key_text(song_in("", 2)).empty());
}

TEST_CASE("A song is played in its key moved, and a capo gives the shapes under it",
          "[layout][song_key]")
{
    CHECK(playing_key(song_in("G", 0)) == parse_key("G"));
    CHECK(playing_key(song_in("G", 2)) == parse_key("A"));
    CHECK(playing_key(song_in("Em", -2)) == parse_key("Dm"));
    CHECK_FALSE(playing_key(song_in("", 2)));
    CHECK_FALSE(playing_key(song_in("Key of E", 0)));

    // A in G shapes with a capo on 2; Ab with one on 1 is played in G shapes.
    auto capo = song_in("G", 2);
    capo.capo = 2;
    CHECK(capo_shapes_key(capo) == parse_key("G"));
    capo = song_in("G", 1);
    capo.capo = 1;
    CHECK(capo_shapes_key(capo) == parse_key("G"));
    capo = song_in("Bm", 0);
    capo.capo = 2;
    CHECK(capo_shapes_key(capo) == parse_key("Am"));
    // No capo, or no key to work from.
    CHECK_FALSE(capo_shapes_key(song_in("G", 2)));
    capo = song_in("", 2);
    capo.capo = 2;
    CHECK_FALSE(capo_shapes_key(capo));
}

TEST_CASE("A song's chords are written out as they are played", "[layout][song_key]")
{
    auto song = song_in("E", 2);
    song.lyrics = "---[Verse:1]---\n[E]Amazing [break]grace [B7/D#]how\n---[Chorus:1]---\n[A]sweet";
    CHECK(lyrics_as_played(song)
          == "---[Verse:1]---\n[F#]Amazing [break]grace [C#7/E#]how\n---[Chorus:1]---\n[B]sweet");
    // Not moved: as it was.
    CHECK(lyrics_as_played(song_in("E", 0)) == song_in("E", 0).lyrics);
    // No key: moved from the key the chords suggest, with Windows line ends kept.
    auto plain = song_in("", -2);
    plain.lyrics = "---[Verse:1]---\r\n[E]Amazing [A]grace\r\n[B7]sound";
    CHECK(lyrics_as_played(plain) == "---[Verse:1]---\r\n[D]Amazing [G]grace\r\n[A7]sound");

    // A change of key is written out in the key it is played in too.
    auto up = song_in("G", 2);
    up.lyrics = "---[Verse:1]---\n[G]One\n---[Chorus:2]---\n[=A]\n[A]Higher";
    CHECK(lyrics_as_played(up) == "---[Verse:1]---\n[A]One\n---[Chorus:2]---\n[=B]\n[B]Higher");
}

TEST_CASE("Capo shapes follow a change of key", "[layout][song_key]")
{
    // Written in F, played up 3 in A-flat, a capo on 1: G shapes, and after
    // the change to G, A shapes. D is the sixth of F (E in G) and the fifth
    // of G (E in A).
    auto song = song_in("F", 3);
    song.capo = 1;
    song.lyrics = "[F]One [D]two\n[=G][D]Up [G]high";
    CHECK(seventhslide::layout::transpose_lyrics(song.lyrics, capo_shapes_transposition(song))
          == "[G]One [E]two\n[=A][E]Up [A]high");
    CHECK(lyrics_as_played(song) == "[Ab]One [F]two\n[=Bb][F]Up [Bb]high");
}

// A service's copy keeps the key and chords it was added with; the library
// song may since have been written out in another key.
TEST_CASE("A copy of a song is moved to play in the key the library song does",
          "[layout][song_key]")
{
    // Unchanged: the library's own move.
    CHECK(transpose_to_match(song_in("G", 0), song_in("G", 2)) == 2);
    // Rewritten from G +2 into A: the copy in G still goes up 2.
    CHECK(transpose_to_match(song_in("G", 5), song_in("A", 0)) == 2);
    CHECK(transpose_to_match(song_in("A", 0), song_in("G", 0)) == -2);
    // A minor key is its relative major.
    CHECK(transpose_to_match(song_in("G", 0), song_in("Em", 3)) == 3);
    // No Key field: the key the chords suggest (E here).
    CHECK(transpose_to_match(song_in("", 0), song_in("F#", 1)) == 3);
    // Neither key known: the library's move as it is.
    auto bare = song_in("", 0);
    bare.lyrics = "---[Verse:1]---\nWords";
    CHECK(transpose_to_match(bare, song_in("G", 4)) == 4);
    CHECK(transpose_to_match(song_in("G", 0), [&] {
              auto lib = bare;
              lib.transpose = -3;
              return lib;
          }()) == -3);
}

TEST_CASE("A song's chords move to the shapes played with its capo", "[layout][song_key]")
{
    // Played in A with a capo on 2: G shapes, as written.
    auto song = song_in("G", 2);
    song.capo = 2;
    auto t = capo_shapes_transposition(song);
    CHECK(seventhslide::music::pitch_mod(t.semitones) == 0);
    REQUIRE(t.written);
    // Played as written in E with a capo on 4: C shapes.
    song = song_in("E", 0);
    song.capo = 4;
    t = capo_shapes_transposition(song);
    CHECK(t.semitones == -4);
    const auto shapes = seventhslide::music::playing_key(t);
    REQUIRE(shapes);
    REQUIRE(capo_shapes_key(song));
    CHECK(*shapes == *capo_shapes_key(song));
    CHECK(seventhslide::music::key_text(*shapes) == "C");
    // Named as capo_shapes_key names them: in Db (flats) with a capo on 1,
    // C shapes; on 3, Bb shapes, leaning to flats as Db does.
    song = song_in("C", 1);
    song.play_spelling = Spelling::Flats;
    for (const int capo : {1, 3, 6}) {
        song.capo = capo;
        const auto named = seventhslide::music::playing_key(capo_shapes_transposition(song));
        const auto expected = capo_shapes_key(song);
        REQUIRE(named);
        REQUIRE(expected);
        CHECK(*named == *expected);
    }
    song.capo = 3;
    CHECK(seventhslide::music::key_text(*capo_shapes_key(song)) == "Bb");
    // No Key field: from the key the chords suggest (E), down 1 to Eb shapes.
    song = song_in("", 0);
    song.capo = 1;
    t = capo_shapes_transposition(song);
    REQUIRE(t.written);
    CHECK(seventhslide::music::key_text(*t.written) == "E");
    CHECK(t.semitones == -1);
    // No capo: the chords as they sound.
    CHECK(capo_shapes_transposition(song_in("G", 2)) == seventhslide::layout::song_transposition(song_in("G", 2)));
}
