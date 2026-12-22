// A song as the song editor reads and writes it (see the header).

#include "song_editor_fields.hpp"

#include "qvariant_json.hpp"

#include <seventhslide/parse/lyrics_blocks.hpp>
#include <seventhslide/theme/song_theme_pack.hpp>

#include <QCoreApplication>

#include <algorithm>

namespace seventhslide::app {

namespace {

/// A song as the song editor reads and writes it, by QML name.
constexpr QmlField k_song_fields[] = {
    {"title", "title"},
    {"lyrics", "lyrics"},
    {"verseOrder", "verse_order"},
    {"authors", "authors"},
    {"songbooks", "songbooks"},
    {"copyright", "copyright"},
    {"ccliSongNumber", "ccli_song_number"},
    {"key", "key"},
    {"transpose", "transpose"},
    {"capo", "capo"},
    {"playSpelling", "play_spelling"},
    {"meter", "meter"},
    {"showCopyright", "show_copyright"},
    {"themeMap", "theme_map"},
    {"topics", "topics"},
    {"comments", "comments"},
};

/// How a song is played, which a song row's copy of it can change on its own.
constexpr QmlField k_song_play_fields[] = {
    {"transpose", "transpose"},
    {"capo", "capo"},
    {"playSpelling", "play_spelling"},
};

QVariantMap song_theme_map_to_qvariant(const nlohmann::json& raw)
{
    const auto v = to_qvariant(theme::SongThemeMap::from_json(raw).to_json());
    return v.isValid() ? v.toMap() : QVariantMap{};
}

}  // namespace

QVariantMap song_to_qml(const model::Song& song)
{
    auto out = to_qml_fields(song.to_json(), k_song_fields);
    out.insert(QStringLiteral("themeMap"), song_theme_map_to_qvariant(song.theme_map));
    return out;
}

model::Song song_with_qml_fields(const model::Song& song, const QVariantMap& fields)
{
    auto merged = song.to_json();
    apply_qml_fields(merged, fields, k_song_fields);
    auto out = model::Song::from_json(merged);
    out.id = song.id;
    if (fields.contains(QStringLiteral("themeMap"))) {
        out.theme_map = theme::SongThemeMap::from_json(out.theme_map).to_json();
    }
    return out;
}

nlohmann::json song_theme_map_from_qvariant(const QVariant& v)
{
    if (!v.isValid() || v.isNull()) {
        return nlohmann::json::object();
    }
    return theme::SongThemeMap::from_json(to_json(v)).to_json();
}

std::optional<QString> read_song_words(const QString& title,
                                       const QString& lyrics,
                                       const QString& verse_order,
                                       SongWords& out)
{
    out.title = title.trimmed().toStdString();
    // Headers and verses are told apart by "\n" (parse_verses). Another
    // program's text may have a line break of Windows' or an old Mac's.
    QString words = lyrics;
    words.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    words.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    out.lyrics = words.toStdString();
    out.verse_order = verse_order.trimmed().toStdString();
    if (out.title.empty()) {
        return QCoreApplication::translate("SongEditor", "Type a title.");
    }
    if (const auto err = parse::validate_no_blank_lines_in_verse(out.lyrics)) {
        return QString::fromStdString(*err);
    }
    if (std::ranges::all_of(parse::labelled_verses(out.lyrics),
                            [](const auto& verse) { return verse.content.empty(); })) {
        return QCoreApplication::translate("SongEditor", "Type the lyrics.");
    }
    if (!parse::has_verse_order(out.verse_order)) {
        return QCoreApplication::translate("SongEditor", "Give the song a verse order.");
    }
    if (const auto err = parse::validate_verse_order(out.verse_order, out.lyrics)) {
        return QString::fromStdString(*err);
    }
    return std::nullopt;
}

void apply_song_play(nlohmann::json& data, const QVariantMap& play)
{
    // As the theme map: the fields it names, as core normalises them.
    apply_qml_fields(data, play, k_song_play_fields);
    const auto normal = model::Song::from_json(data).to_json();
    for (const auto& field : k_song_play_fields) {
        const std::string key(field.key);
        data[key] = normal.at(key);
    }
}

}  // namespace seventhslide::app
