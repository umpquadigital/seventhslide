// The key a song is played in: how its chords are moved, and its {key}.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/layout/song_key.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/music/key.hpp>

#include <string>
#include <utility>

using seventhslide::layout::playing_key_text;
using seventhslide::layout::song_transposition;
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
