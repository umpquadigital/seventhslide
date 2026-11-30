#include "song_keys.hpp"

#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/song_key.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/music/chord.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/music/note.hpp>
#include <seventhslide/music/transpose.hpp>

#include <QVariantList>

#include <optional>

#include <string>

namespace seventhslide::app {
namespace {

/// A song as far as its key goes, from the editor's fields.
[[nodiscard]] model::Song key_song(const QString& key,
                                   const QString& lyrics,
                                   int transpose,
                                   int capo,
                                   const QString& spelling)
{
    model::Song song;
    song.key = key.toStdString();
    song.lyrics = lyrics.toStdString();
    song.transpose = music::transpose_amount(transpose);
    song.capo = music::capo_fret(capo);
    song.play_spelling = music::spelling_named(spelling.toStdString());
    return song;
}

[[nodiscard]] QString shown(const music::Key& key)
{
    return QString::fromStdString(music::key_display(key));
}

/// The key ``chords`` suggest, when enough of them belong to it.
[[nodiscard]] std::optional<music::Key> suggestion(const std::string& lyrics)
{
    const auto chords = layout::chords_in(lyrics);
    const auto guess = music::guess_key(chords);
    if (!guess || guess->fit < SongKeys::k_suggest_fit) {
        return std::nullopt;
    }
    return guess->key;
}

/// ``[{value, label}]`` for the two names of the key ``playing`` is, sharps
/// first; empty when it has one.
[[nodiscard]] QVariantList spelling_choices(const music::Key& playing)
{
    const int tonic = music::pitch_class(playing.tonic);
    const auto sharp = music::conventional_key(tonic, playing.minor, music::Spelling::Sharps);
    const auto flat = music::conventional_key(tonic, playing.minor, music::Spelling::Flats);
    if (sharp == flat) {
        return {};
    }
    const auto choice = [](music::Spelling spelling, const music::Key& key) {
        return QVariantMap{{QStringLiteral("value"), QString::fromUtf8(music::spelling_name(spelling))},
                           {QStringLiteral("label"), shown(key)}};
    };
    return {choice(music::Spelling::Sharps, sharp), choice(music::Spelling::Flats, flat)};
}

}  // namespace

int SongKeys::maxCapo()
{
    return music::k_max_capo;
}

QVariantMap SongKeys::describe(const QString& key,
                               const QString& lyrics,
                               int transpose,
                               int capo,
                               const QString& spelling)
{
    const auto song = key_song(key, lyrics, transpose, capo, spelling);
    const auto written = music::parse_key(song.key);
    const bool moved = music::pitch_mod(song.transpose) != 0;
    QVariantMap out{
        {QStringLiteral("readable"), written.has_value()},
        {QStringLiteral("written"), written ? shown(*written) : QString()},
        {QStringLiteral("suggested"), QString()},
        {QStringLiteral("suggestedLabel"), QString()},
        {QStringLiteral("offset"), song.transpose},
        {QStringLiteral("moved"), moved},
        {QStringLiteral("playing"), QString()},
        {QStringLiteral("playingText"), QString()},
        {QStringLiteral("spellings"), QVariantList{}},
        {QStringLiteral("shapes"), QString()},
    };
    if (key.trimmed().isEmpty()) {
        if (const auto guess = suggestion(song.lyrics)) {
            out.insert(QStringLiteral("suggested"), QString::fromStdString(music::key_text(*guess)));
            out.insert(QStringLiteral("suggestedLabel"), shown(*guess));
        }
    }
    if (const auto playing = layout::playing_key(song)) {
        out.insert(QStringLiteral("playing"), shown(*playing));
        out.insert(QStringLiteral("playingText"), QString::fromStdString(music::key_text(*playing)));
        if (moved) {
            out.insert(QStringLiteral("spellings"), spelling_choices(*playing));
        }
    }
    if (const auto shapes = layout::capo_shapes_key(song)) {
        out.insert(QStringLiteral("shapes"), shown(*shapes));
    }
    return out;
}

int SongKeys::transposeAmount(int semitones)
{
    return music::transpose_amount(semitones);
}

QString SongKeys::lyricsAsPlayed(const QString& key,
                                 const QString& lyrics,
                                 int transpose,
                                 const QString& spelling)
{
    return QString::fromStdString(layout::lyrics_as_played(key_song(key, lyrics, transpose, 0, spelling)));
}

bool SongKeys::isChord(const QString& text)
{
    return music::parse_chord(text.trimmed().toStdString()).has_value();
}

}  // namespace seventhslide::app
