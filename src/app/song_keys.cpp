#include "song_keys.hpp"

#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/song_key.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/music/chord.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/music/note.hpp>
#include <seventhslide/music/transpose.hpp>

#include <QVariantList>

namespace seventhslide::app {
namespace {

/// A song as far as its key goes, from the editor's fields.
[[nodiscard]] model::Song key_song(const QString& key,
                                   const QString& lyrics,
                                   int transpose,
                                   const QString& spelling)
{
    model::Song song;
    song.key = key.toStdString();
    song.lyrics = lyrics.toStdString();
    song.transpose = music::transpose_amount(transpose);
    song.play_spelling = music::spelling_named(spelling.toStdString());
    return song;
}

[[nodiscard]] QString shown(const music::Key& key)
{
    return QString::fromStdString(music::key_display(key));
}

}  // namespace

QVariantMap SongKeys::describe(const QString& key,
                               const QString& lyrics,
                               int transpose,
                               const QString& spelling)
{
    auto song = key_song(key, lyrics, transpose, spelling);
    const auto written = music::parse_key(song.key);
    QVariantMap out{
        {QStringLiteral("readable"), written.has_value()},
        {QStringLiteral("written"), written ? shown(*written) : QString()},
        {QStringLiteral("suggested"), QString()},
        {QStringLiteral("suggestedLabel"), QString()},
        {QStringLiteral("from"), written ? key.trimmed() : QString()},
        {QStringLiteral("offset"), song.transpose},
        {QStringLiteral("moved"), music::pitch_mod(song.transpose) != 0},
        {QStringLiteral("playing"), QString()},
        {QStringLiteral("playingText"), QString()},
    };
    if (key.trimmed().isEmpty()) {
        const auto chords = layout::chords_in(song.lyrics);
        if (const auto guess = music::suggested_key(chords)) {
            song.key = music::key_text(*guess);
            const auto text = QString::fromStdString(song.key);
            out.insert(QStringLiteral("suggested"), text);
            out.insert(QStringLiteral("suggestedLabel"), shown(*guess));
            out.insert(QStringLiteral("from"), text);
        }
    }
    if (const auto playing = layout::playing_key(song)) {
        out.insert(QStringLiteral("playing"), shown(*playing));
        out.insert(QStringLiteral("playingText"), QString::fromStdString(music::key_text(*playing)));
    }
    return out;
}

QVariantList SongKeys::playChoices(const QString& key)
{
    constexpr int k_highest = 6;
    constexpr int k_lowest = -5;
    const auto written = music::parse_key(key.toStdString());
    QVariantList out;
    const auto add = [&out](int steps, music::Spelling spelling, const QString& label) {
        out.append(QVariantMap{
            {QStringLiteral("steps"), steps},
            {QStringLiteral("spelling"), QString::fromUtf8(music::spelling_name(spelling))},
            {QStringLiteral("label"), label},
        });
    };
    for (int steps = k_highest; steps >= k_lowest; --steps) {
        if (!written) {
            add(steps, music::Spelling::Auto, QString());
            continue;
        }
        const auto sharp = music::transposed_key(*written, steps, music::Spelling::Sharps);
        const auto flat = music::transposed_key(*written, steps, music::Spelling::Flats);
        if (sharp == flat) {
            add(steps, music::Spelling::Auto, shown(sharp));
        } else {
            add(steps, music::Spelling::Sharps, shown(sharp));
            add(steps, music::Spelling::Flats, shown(flat));
        }
    }
    return out;
}

QStringList SongKeys::capoShapes(const QString& key, int transpose, const QString& spelling)
{
    auto song = key_song(key, QString(), transpose, spelling);
    QStringList out;
    for (int fret = 0; fret <= music::k_max_capo; ++fret) {
        song.capo = fret;
        const auto shapes = layout::capo_shapes_key(song);
        out.append(shapes ? shown(*shapes) : QString());
    }
    return out;
}

QString SongKeys::lyricsAsPlayed(const QString& key,
                                 const QString& lyrics,
                                 int transpose,
                                 const QString& spelling)
{
    return QString::fromStdString(layout::lyrics_as_played(key_song(key, lyrics, transpose, spelling)));
}

bool SongKeys::isChord(const QString& text)
{
    return music::parse_chord(text.trimmed().toStdString()).has_value();
}

QString SongKeys::keyChangeName(const QString& text)
{
    const auto key = music::key_change_named(text.toStdString());
    return key ? QString::fromStdString(music::key_display(*key)) : QString();
}

}  // namespace seventhslide::app
