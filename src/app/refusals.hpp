#pragma once

// The refusals more than one command gives, worded once.
//
// A command a view calls says why it refused in a sentence for the operator
// (entry_error.hpp). Most refusals are a command's own and are written where
// it refuses; these are the ones many commands share. Most name what the
// operator can see: a library that is not open, or a record the view still
// shows that is no longer there (another computer deleted it, or this one did
// in another window). The rest answer what a view should not have asked for
// (a kind of media there is not), still in words the operator can read.

#include <QCoreApplication>
#include <QString>

namespace seventhslide::app {

struct refusal {
    Q_DECLARE_TR_FUNCTIONS(Refusal)

public:
    [[nodiscard]] static QString no_library() { return tr("No library is open."); }

    /// The library is a viewer's here (sync opens it with nothing to be
    /// written).
    [[nodiscard]] static QString view_only()
    {
        return tr("This library is view only on this computer: it receives the library from "
                  "the others, and nothing changed here would reach them.");
    }

    [[nodiscard]] static QString library_gone() { return tr("That library is no longer on this computer."); }

    /// The library an import was asked for has closed, or another opened.
    [[nodiscard]] static QString library_changed()
    {
        return tr("The library changed before the import was done.");
    }

    /// The slide editor has nothing open to change.
    [[nodiscard]] static QString nothing_open() { return tr("Nothing is open to edit."); }

    [[nodiscard]] static QString song_gone() { return tr("That song is no longer in the library."); }
    [[nodiscard]] static QString bible_gone() { return tr("That Bible is no longer in the library."); }
    [[nodiscard]] static QString service_gone() { return tr("That service is no longer in the library."); }
    [[nodiscard]] static QString no_service_open() { return tr("No service is open."); }

    /// An item of the open service (a row of the rundown).
    [[nodiscard]] static QString service_item_gone() { return tr("That item is no longer in the service."); }

    [[nodiscard]] static QString not_a_song() { return tr("That item is not a song."); }
    [[nodiscard]] static QString not_audio() { return tr("That item is not an audio file."); }
    [[nodiscard]] static QString not_a_divider() { return tr("That item is not a divider."); }
    [[nodiscard]] static QString program_gone() { return tr("That program is no longer in the library."); }

    /// An entry of the open program's schedule.
    [[nodiscard]] static QString entry_gone() { return tr("That entry is no longer in the schedule."); }

    [[nodiscard]] static QString freeform_gone()
    {
        return tr("That Freeform item is no longer in the library.");
    }

    [[nodiscard]] static QString web_page_gone() { return tr("That page is no longer in the library."); }

    /// A media file of the library (a picture, a video, a sound).
    [[nodiscard]] static QString media_file_gone() { return tr("That file is no longer in the library."); }

    /// An NDI source, a capture device or a saved stream.
    [[nodiscard]] static QString live_source_gone() { return tr("That live source is no longer there."); }

    /// A folder of one of the library's lists (songs, media, Freeform, pages).
    [[nodiscard]] static QString folder_gone() { return tr("That folder is no longer in the library."); }

    [[nodiscard]] static QString profile_gone() { return tr("That profile is no longer in the library."); }
    [[nodiscard]] static QString output_gone() { return tr("That output is no longer there."); }
    [[nodiscard]] static QString theme_gone() { return tr("That theme is no longer there."); }

    /// One of an output's destinations (a window, a stream, a device).
    [[nodiscard]] static QString destination_gone() { return tr("That destination is no longer there."); }

    [[nodiscard]] static QString stack_gone() { return tr("That stack is no longer there."); }
    [[nodiscard]] static QString no_preview() { return tr("That stack has no Preview."); }
    [[nodiscard]] static QString no_bible_chosen() { return tr("Choose a Bible first."); }

    /// A book, chapter or verses the chosen Bible does not have.
    [[nodiscard]] static QString passage_not_found() { return tr("That passage is not in this Bible."); }

    [[nodiscard]] static QString name_required() { return tr("Type a name."); }

    [[nodiscard]] static QString unknown_media_kind()
    {
        return tr("That is not a kind of media file SeventhSlide keeps.");
    }

    /// A background theme's file slot the view named that is not one ("bg",
    /// "bg_video").
    [[nodiscard]] static QString unknown_asset_slot()
    {
        return tr("That is not a place in a theme for a picture or a video.");
    }

    /// A command of the API that nothing here handles.
    [[nodiscard]] static QString unknown_command() { return tr("SeventhSlide does not know that command."); }

    [[nodiscard]] static QString items_gone() { return tr("Some of those items are no longer there."); }
};

} // namespace seventhslide::app
