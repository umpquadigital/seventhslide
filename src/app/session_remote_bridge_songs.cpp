// SessionRemoteBridge's commands that read and change songs: the library's,
// and the open service's own copies of them.

#include "session_remote_bridge.hpp"

#include "session_remote_bridge_internal.hpp"

#include "library_controller.hpp"
#include "qvariant_json.hpp"
#include "refusals.hpp"
#include "rundown_controller.hpp"
#include "session_facade.hpp"
#include "show_console.hpp"
#include "song_editor_fields.hpp"

#include <seventhslide/model/content.hpp>
#include <seventhslide/session/session.hpp>

#include <QString>
#include <QVariant>
#include <QVariantMap>

#include <cstdint>
#include <string>
#include <utility>

namespace seventhslide::app {

using remote::CommandResult;
using namespace bridge_internal;

namespace {

/// How the wire says the spelling a song leaves to its key, which it stores
/// as "": on the wire that would be a null, and a null is not sent.
constexpr const char* k_auto_spelling = "auto";

/// Each empty text of ``object`` made null, as the wire says "nothing".
void null_empties(nlohmann::json& object)
{
    for (auto& value : object) {
        if (value.is_string() && value.get_ref<const std::string&>().empty()) {
            value = nullptr;
        }
    }
}

/// A song as the wire has it, from the song editor's ``fields`` of it
/// (song_to_qml). Its theme picks are left out: the API names no theme.
nlohmann::json song_fields(QVariantMap fields)
{
    fields.remove(QStringLiteral("themeMap"));
    nlohmann::json song = to_json(fields);
    for (auto& author : song["authors"]) {
        for (auto& role : author["roles"]) {
            role.emplace("lang", nullptr);
        }
    }
    for (auto& book : song["songbooks"]) {
        null_empties(book);
    }
    if (song["playSpelling"] == "") {
        song["playSpelling"] = k_auto_spelling;
    }
    // A song always has a title and lyrics, though the lyrics may be empty.
    const nlohmann::json title = song["title"];
    const nlohmann::json lyrics = song["lyrics"];
    null_empties(song);
    song["title"] = title;
    song["lyrics"] = lyrics;
    return song;
}

/// The fields sent in ``args``, by the song editor's names, for a call that
/// takes them (song_with_qml_fields). One not sent is not in it, and so
/// stays; the title, the words and their order go beside it.
QVariantMap sent_song_fields(const nlohmann::json& args)
{
    QVariantMap out;
    for (const auto& [key, value] : args.items()) {
        if (value.is_null() || key == "song" || key == "item" || key == "title" || key == "lyrics"
            || key == "verseOrder") {
            continue;
        }
        out.insert(QString::fromStdString(key),
                   key == "playSpelling" && value == k_auto_spelling ? QVariant(QString())
                                                                    : to_qvariant(value));
    }
    return out;
}

/// ``args[key]``, or ``now`` when it is not sent.
QString sent_or(const nlohmann::json& args, const char* key, const std::string& now)
{
    return sent(args, key) ? qs(args, key) : QString::fromStdString(now);
}

} // namespace

CommandResult SessionRemoteBridge::invoke_song_command(remote::Command command,
                                                       const nlohmann::json& a)
{
    using remote::Command;
    auto* library = facade_.library();
    WireIds ids(facade_.open_library().database());

    switch (command) {
    // The library's songs
    case Command::SongGet: {
        const auto song = library->song(id_arg(ids, a, "song", "songs"));
        if (!song) {
            return refused(refusal::song_gone());
        }
        auto answer = song_fields(song_to_qml(*song));
        answer["song"] = a.at("song");
        return CommandResult::good(std::move(answer));
    }
    case Command::SongCreate: {
        const auto made = library->createSong(qs(a, "title"), qs(a, "lyrics"), qs(a, "verseOrder"),
                                              sent_song_fields(a));
        if (const auto error = made.value(QStringLiteral("error")).toString(); !error.isEmpty()) {
            return refused(error);
        }
        return CommandResult::good(nlohmann::json{
            {"song", ids.uid("songs", made.value(QStringLiteral("songId")).toLongLong())}});
    }
    case Command::SongUpdate: {
        const std::int64_t id = id_arg(ids, a, "song", "songs");
        const auto song = library->song(id);
        if (!song) {
            return refused(refusal::song_gone());
        }
        return from_error(library->updateSong(
            id, sent_or(a, "title", song->title), sent_or(a, "lyrics", song->lyrics),
            sent_or(a, "verseOrder", song->verse_order), sent_song_fields(a)));
    }
    case Command::SongDelete:
        return from_error(
            library->deleteSongs({QVariant::fromValue<qint64>(id_arg(ids, a, "song", "songs"))}));

    // The open service's copies: a change to the library's song does not
    // reach them, nor one here the library's.
    case Command::RundownGetSong:
    case Command::RundownUpdateSong: {
        auto& show = facade_.library_show();
        auto* rundown = show.rundown();
        if (!rundown->is_open()) {
            return refused(refusal::no_service_open());
        }
        const auto& items = show.session().service_items();
        const int row = item_row(ids, items, a);
        if (row < 0) {
            return refused(refusal::service_item_gone());
        }
        const auto& item = items[static_cast<std::size_t>(row)];
        if (item.item_type != model::k_item_type_song) {
            return refused(refusal::not_a_song());
        }
        const model::Song song = item.song();
        if (command == Command::RundownGetSong) {
            auto answer = song_fields(song_to_qml(song));
            answer["item"] = a.at("item");
            return CommandResult::good(std::move(answer));
        }
        return from_error(rundown->updateSongItem(
            item_arg(ids, items, a, "item"), sent_or(a, "title", song.title),
            sent_or(a, "lyrics", song.lyrics), sent_or(a, "verseOrder", song.verse_order), {},
            sent_song_fields(a)));
    }

    default:
        return refused(tr("SeventhSlide does not know that command."));
    }
}

} // namespace seventhslide::app
