// The key a song is played in; see seventhslide/layout/song_key.hpp.

#include "seventhslide/layout/song_key.hpp"

#include "seventhslide/layout/chords.hpp"
#include "seventhslide/music/key.hpp"
#include "seventhslide/music/note.hpp"

namespace seventhslide::layout {

music::Transposition song_transposition(const model::Song& song)
{
    music::Transposition t{song.transpose, music::parse_key(song.key), song.play_spelling};
    // Reading every chord is for a song that is moved and says no key.
    if (!t.written && music::pitch_mod(t.semitones) != 0) {
        const auto chords = chords_in(song.lyrics);
        if (const auto guess = music::guess_key(chords)) {
            t.written = guess->key;
        }
    }
    return t;
}

std::string playing_key_text(const model::Song& song)
{
    const auto written = music::parse_key(song.key);
    if (!written || music::pitch_mod(song.transpose) == 0) {
        return song.key;
    }
    return music::key_display(music::transposed_key(*written, song.transpose, song.play_spelling));
}

}  // namespace seventhslide::layout
