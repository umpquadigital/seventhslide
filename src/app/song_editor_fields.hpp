#pragma once

// A song as the song editor reads and writes it, by QML name: a library song
// (LibraryController) and a song row's copy of one (RundownController) alike.
//
// The words are translated in a context of their own, "SongEditor", as they
// belong to no one class.

#include <seventhslide/model/content.hpp>

#include <nlohmann/json.hpp>

#include <QString>
#include <QVariant>
#include <QVariantMap>

#include <optional>
#include <string>

namespace seventhslide::app {

/// ``song`` for the song editor. The theme map is shown compacted.
[[nodiscard]] QVariantMap song_to_qml(const model::Song& song);

/// ``song`` with the fields ``fields`` names replaced. Core reads them, so it
/// normalises the credits and the author roles, not QML. Callers then set the
/// words from ``read_song_words``, so ``fields`` cannot skip its checks.
[[nodiscard]] model::Song song_with_qml_fields(const model::Song& song, const QVariantMap& fields);

/// How ``song`` is played, by QML name: ``{transpose, capo, playSpelling}``.
[[nodiscard]] QVariantMap song_play_to_qml(const model::Song& song);

/// Set in a song row's ``data`` how it is played, from QML's ``{transpose?,
/// capo?, playSpelling?}``, as core normalises them.
void apply_song_play(nlohmann::json& data, const QVariantMap& play);

/// A song's (or a song row's) theme arrangements from QML, as stored.
[[nodiscard]] nlohmann::json song_theme_map_from_qvariant(const QVariant& v);

/// The words of a song as the editor sends them: the title and verse order
/// trimmed, the lyrics as typed.
struct SongWords {
    std::string title;
    std::string lyrics;
    std::string verse_order;
};

/// ``SongWords`` from the editor in ``out``, or why they cannot be saved.
[[nodiscard]] std::optional<QString> read_song_words(const QString& title,
                                                     const QString& lyrics,
                                                     const QString& verse_order,
                                                     SongWords& out);

}  // namespace seventhslide::app
