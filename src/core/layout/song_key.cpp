// The key a song is played in; see seventhslide/layout/song_key.hpp.

#include "seventhslide/layout/song_key.hpp"

#include "seventhslide/layout/chords.hpp"
#include "seventhslide/music/key.hpp"
#include "seventhslide/music/note.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"

#include <string_view>

namespace seventhslide::layout {
namespace {

/// The key ``song``'s chords are written in: the one its Key field names,
/// else the one they suggest.
[[nodiscard]] std::optional<music::Key> written_or_suggested_key(const model::Song& song)
{
    if (auto key = music::parse_key(song.key)) {
        return key;
    }
    const auto chords = chords_in(song.lyrics);
    if (const auto guess = music::guess_key(chords)) {
        return guess->key;
    }
    return std::nullopt;
}

}  // namespace

music::Transposition song_transposition(const model::Song& song)
{
    // Reading every chord is for a song that is moved and says no key.
    if (music::pitch_mod(song.transpose) == 0) {
        return {song.transpose, music::parse_key(song.key), song.play_spelling};
    }
    return {song.transpose, written_or_suggested_key(song), song.play_spelling};
}

music::Transposition capo_shapes_transposition(const model::Song& song)
{
    const int capo = music::capo_fret(song.capo);
    if (capo == 0) {
        return song_transposition(song);
    }
    music::Transposition t{music::transpose_amount(song.transpose - capo),
                           written_or_suggested_key(song), music::Spelling::Auto};
    // The shapes are named as capo_shapes_key names them: leaning the way
    // the key it is played in does.
    if (const auto playing = music::playing_key({song.transpose, t.written, song.play_spelling})) {
        t.spelling = music::key_signature(*playing) < 0 ? music::Spelling::Flats : music::Spelling::Sharps;
    }
    return t;
}

std::optional<music::Key> playing_key(const model::Song& song)
{
    return music::playing_key({song.transpose, music::parse_key(song.key), song.play_spelling});
}

std::optional<music::Key> capo_shapes_key(const model::Song& song)
{
    const int capo = music::capo_fret(song.capo);
    if (capo == 0) {
        return std::nullopt;
    }
    const auto playing = playing_key(song);
    if (!playing) {
        return std::nullopt;
    }
    return music::transposed_key(*playing, -capo, music::Spelling::Auto);
}

std::string lyrics_as_played(const model::Song& song)
{
    const auto t = song_transposition(song);
    if (music::pitch_mod(t.semitones) == 0) {
        return song.lyrics;
    }
    const std::string_view lyrics = song.lyrics;
    std::string out;
    out.reserve(lyrics.size() + 16);
    std::size_t at = 0;
    while (at <= lyrics.size()) {
        const auto end = lyrics.find('\n', at);
        const auto line = lyrics.substr(at, end == std::string_view::npos ? std::string_view::npos
                                                                          : end - at);
        out += parse::is_verse_header(line) ? std::string(line) : transpose_chord_marks(line, t);
        if (end == std::string_view::npos) {
            break;
        }
        out += '\n';
        at = end + 1;
    }
    return out;
}

int transpose_to_match(const model::Song& copy, const model::Song& library)
{
    const auto from = written_or_suggested_key(copy);
    const auto to = written_or_suggested_key(library);
    if (!from || !to) {
        return library.transpose;
    }
    // By the major key each shares its notes with, so Em and G are one.
    const auto major_tonic = [](const music::Key& key) {
        return music::pitch_class(key.tonic) + (key.minor ? 3 : 0);
    };
    return music::transpose_amount(library.transpose + major_tonic(*to) - major_tonic(*from));
}

std::string playing_key_text(const model::Song& song)
{
    if (music::pitch_mod(song.transpose) == 0) {
        return song.key;
    }
    const auto playing = playing_key(song);
    return playing ? music::key_display(*playing) : song.key;
}

}  // namespace seventhslide::layout
