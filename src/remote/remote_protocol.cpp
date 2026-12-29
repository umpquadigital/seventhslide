#include <seventhslide/remote/remote_protocol.hpp>

#include "remote_failure_internal.hpp"

#include <seventhslide/json/parse.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/util/error_text.hpp>
#include <seventhslide/util/find.hpp>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <limits>
#include <utility>

namespace seventhslide::remote::protocol {

namespace {

using C = Command;
using A = ArgType;

std::vector<CommandSpec> build_table()
{
    // The stack a command works where one may be left out.
    const ArgSpec at_stack{"stack", A::String, false,
                           "The stack. Without it, the connection's tab, or the console's over "
                           "HTTP."};
    // The stack of a command that must name one.
    const ArgSpec stack{"stack", A::String, true, "The stack's id."};
    // The stack a play sends to.
    const ArgSpec to_stack{"stack", A::String, false,
                           "The stack to send to. Without it, where the console would send it."};
    // Past the Preview, as the console's Shift+double-click.
    const ArgSpec live{"live", A::Bool, false,
                       "Go live at once. Without it, on a stack with a Preview it is cued."};
    const ArgSpec side{"side", A::String, false,
                       "What is live (program, the default) or what is cued (preview).",
                       {"program", "preview"}};
    const ArgSpec on{"on", A::Bool, false, "On or off. Without it, it changes to the other."};
    const ArgSpec switched{"on", A::Bool, true, "On or off."};
    const ArgSpec output{"output", A::String, true, "The output's id."};
    const ArgSpec gain{"gainDb", A::Number, true,
                       "The level, in decibels: 0 is the most, and -96 is silence."};
    // Of a stack's sound: the strip under a stack with a Preview is the
    // Preview's.
    const ArgSpec sound_side{"side", A::String, false,
                             "The sound of what is live (program, the default) or of what is "
                             "cued (preview).",
                             {"program", "preview"}};
    const ArgSpec service{"service", A::String, true, "The service's id."};
    const ArgSpec item{"item", A::String, true, "The item's id, in the open service."};
    const ArgSpec index{"index", A::Int, false,
                        "Its place, counted from 0. Without it, the end."};
    const ArgSpec loop{"loop", A::Bool, false, "Start again at the end. Off without it."};
    const ArgSpec bible{"bible", A::String, true, "The Bible's id."};
    const ArgSpec book{"book", A::String, true, "The book, as the Bible names it."};
    const ArgSpec chapter{"chapter", A::Int, true, "The chapter."};
    const ArgSpec verse_start{"verseStart", A::Int, true, "The first verse."};
    const ArgSpec verse_end{"verseEnd", A::Int, true, "The last verse."};
    const ArgSpec page{"page", A::String, true, "The web page's id."};
    const ArgSpec source{"source", A::String, true, "The source's id, as the library lists it."};
    const ArgSpec freeform{"freeform", A::String, true, "The Freeform item's id."};
    const ArgSpec divider{"item", A::String, true, "The divider's id, in the open service."};
    const ArgSpec divider_title{"title", A::String, false, "What the divider says."};
    const ArgSpec section_interval{"intervalSec", A::Int, false,
                                   "How long each slide of its section stays when the section is "
                                   "played, in seconds: 1 to 3600."};
    const ArgSpec section_loop{"loop", A::Bool, false,
                               "Its section starts again after its last item."};
    const ArgSpec section_play_next{"playNext", A::Bool, false,
                                    "After its section's last item, the next section plays. "
                                    "Ignored while `loop` is on."};
    const ArgSpec song{"song", A::String, true, "The song's id."};
    const ArgSpec song_title{"title", A::String, false, "Its title."};
    const ArgSpec lyrics{"lyrics", A::String, false,
                         "Its words, with a header before each verse, or a blank line between "
                         "them."};
    const ArgSpec verse_order{"verseOrder", A::String, false,
                              "The verses in the order they play: V1 C1 V2 C1."};
    const auto required = [](ArgSpec arg) {
        arg.required = true;
        return arg;
    };
    const ArgSpec transpose{"transpose", A::Int, false,
                            "How many semitones up its chords are played from how they are "
                            "written; down when negative."};
    const std::vector<std::string_view> content_types(model::k_stack_type_keys.begin(),
                                                      model::k_stack_type_keys.end());
    const ArgSpec capo{"capo", A::Int, false, "The fret of the capo, 0 to 11; 0 for none."};
    const ArgSpec play_spelling{"playSpelling", A::String, false,
                                "How the key it is played in is named, when it is transposed to "
                                "one with two names.",
                                {"auto", "sharps", "flats"}};
    // The rest a library song has.
    const std::vector<ArgSpec> song_details{
        {"authors", A::ObjectArray, false, "Who is credited, all of them.", {},
         {{"name", A::String, true, "Their name."},
          {"roles", A::ObjectArray, false, "What for.", {},
           {{"type", A::String, true, "The credit.",
             {"words", "music", "translation", "arrangement", "other"}},
            {"lang", A::String, false, "A translation's language."}}}}},
        {"songbooks", A::ObjectArray, false, "The songbooks it is in, all of them.", {},
         {{"name", A::String, false, "The book."},
          {"entry", A::String, false, "Its number in the book, as printed."},
          {"tune", A::String, false, "The tune the book sets it to."}}},
        {"copyright", A::String, false, "Its copyright line."},
        {"ccliSongNumber", A::String, false, "Its CCLI song number."},
        {"showCopyright", A::Bool, false, "Whether its copyright shows on its slides."},
        {"key", A::String, false, "The key its chords are written in."},
        transpose,
        capo,
        play_spelling,
        {"meter", A::String, false, "Its hymn meter."},
        {"topics", A::StringArray, false, "Words that group songs, all of them."},
        {"comments", A::String, false, "Notes on it, never shown on an output."},
    };
    // The rest a web page has.
    const std::vector<ArgSpec> page_details{
        {"name", A::String, false, "Its name. Empty for its site's."},
        {"width", A::Int, false, "How wide it is drawn, in pixels, 160 to 7680."},
        {"height", A::Int, false, "How high it is drawn, in pixels, 160 to 7680."},
        {"zoom", A::Number, false, "How large what is on it is drawn, 0.25 to 5; 1 is as it is."},
    };
    const auto with = [](std::vector<ArgSpec> first, const std::vector<ArgSpec>& rest) {
        first.insert(first.end(), rest.begin(), rest.end());
        return first;
    };
    const ArgSpec filename{"filename", A::String, true, "The file's name in the library."};
    const ArgSpec folder{"folder", A::String, true, "The folder's id."};
    const ArgSpec in_folder{"folder", A::String, false,
                            "The folder's id. Without it, the top level."};
    const ArgSpec folder_name{"name", A::String, true, "The folder's name."};
    const ArgSpec title{"name", A::String, true, "Its new title. The file's extension stays."};
    const ArgSpec timer{"timer", A::String, true, "The timer's id."};
    const ArgSpec timer_name{"name", A::String, false, "Its name, which no other in its list may have."};
    const ArgSpec timer_kind{"kind", A::String, false,
                             "What it counts: down from a length (countdown), down to a time of day "
                             "(countdown_to), or up (elapsed).",
                             {"countdown", "countdown_to", "elapsed"}};
    const std::vector<ArgSpec> timer_times{
        {"lengthSec", A::Int, false, "What a countdown counts down from, in seconds: 1 to 359999, 300 in a new one."},
        {"limitSec", A::Int, false,
         "What an elapsed timer counts up to, in seconds, at most 359999; 0 for no limit, as in a "
         "new one."},
        {"timeOfDaySec", A::Int, false,
         "The time a countdown_to counts to, on this computer's clock, in seconds from midnight: "
         "36000 (10:00) in a new one."},
    };
    const ArgSpec folder_kind{"kind", A::String, true, "The library list the folder is in.",
                              {"images", "videos", "audio", "freeform", "web-pages"}};

    return {
        // ---- moving through what is showing ----
        {C::SlideNext, "slide.next", {at_stack, side}, Scope::Control,
         "Go to the next slide, or the next build on it. At the end, nothing happens."},
        {C::SlidePrevious, "slide.previous", {at_stack, side}, Scope::Control,
         "Go back one slide or build. At the start, nothing happens."},
        {C::SlideGoTo, "slide.goTo",
         {{"line", A::Int, true, "The line, or the picture in a picture folder, counted from 0."},
          {"step", A::Int, false,
           "The build on the line, counted from 0, gone to at once."},
          at_stack, side},
         Scope::Control,
         "Go to a line, or to a picture in a picture folder, or to a build on a line."},
        {C::SlideGoToVerse, "slide.goToVerse",
         {{"verse", A::String, true,
           "The verse, as V1, C2 or 3:16, or a type's letter alone for any of its numbers: V verse, "
           "C chorus, P pre-chorus, B bridge, I intro, E ending, O other, T title."},
          at_stack, side},
         Scope::Control,
         "Go to the first line of a verse. The library's settings say which one, when "
         "it is in the order more than once. When there is none, nothing happens."},
        {C::SlideNextVerse, "slide.nextVerse", {at_stack, side}, Scope::Control,
         "Go to the first line of the next verse. At the end, nothing happens."},
        {C::SlidePreviousVerse, "slide.previousVerse", {at_stack, side}, Scope::Control,
         "Go to the first line of the verse before. At the start, nothing happens."},
        {C::PlaybackPlay, "playback.play", {at_stack, side}, Scope::Control,
         "Play the video or sound."},
        {C::PlaybackPause, "playback.pause", {at_stack, side}, Scope::Control, "Pause it."},
        {C::PlaybackSeek, "playback.seek",
         {{"positionSec", A::Number, true, "The time to move to, in seconds."}, at_stack, side},
         Scope::Control, "Move to a time in it."},
        {C::PlaybackRestart, "playback.restart", {at_stack, side}, Scope::Control,
         "Play it from the start."},
        {C::WebPageBack, "webPage.back", {at_stack}, Scope::Control,
         "Go back to the page before."},
        {C::WebPageReload, "webPage.reload", {at_stack}, Scope::Control,
         "Load the live page again."},

        // ---- the whole show ----
        {C::ShowBlank, "show.blank", {on}, Scope::Control,
         "Blank every output that is not exempt."},
        {C::ShowFreeze, "show.freeze", {on}, Scope::Control,
         "Freeze every output that is not exempt."},
        {C::ShowClearBlankFreeze, "show.clearBlankFreeze", {}, Scope::Control,
         "Lift every blank and freeze, on outputs and stacks."},
        {C::ShowClear, "show.clear", {}, Scope::Control, "Clear every stack."},
        // This computer's, as Transition's menu on the console sets it.
        {C::ShowSetTakeFade, "show.setTakeFade",
         {{"durationMs", A::Int, true, "The length, in milliseconds."}},
         Scope::Control, "Set how long this computer's Fade takes."},
        {C::ShowSetLive, "show.setLive", {switched}, Scope::Setup,
         "Turn the console's Live button on or off. Off, no destination sends but those that "
         "ignore it."},

        // ---- the stage message ----
        {C::MessageSend, "message.send",
         {{"text", A::String, true, "The message, at most 500 characters. Line breaks become spaces."}},
         Scope::Control, "Put a stage message up, in place of the one that is."},
        {C::MessageClear, "message.clear", {}, Scope::Control, "Take the stage message down."},

        // ---- one output ----
        {C::OutputBlank, "output.blank", {output, on}, Scope::Control, "Blank one output."},
        {C::OutputFreeze, "output.freeze", {output, on}, Scope::Control, "Freeze one output."},
        {C::OutputSetGain, "output.setGain", {output, gain}, Scope::Control,
         "Set the level of an output's sound."},
        {C::OutputMute, "output.mute", {output, on}, Scope::Control, "Mute an output's sound."},
        {C::OutputListen, "output.listen", {output, on}, Scope::Control,
         "Hear an output's sound on this computer's Listen."},
        {C::OutputSetOn, "output.setOn", {output, switched}, Scope::Setup,
         "Switch an output on or off on this computer. One output is always on."},

        // ---- one destination: where an output goes ----
        {C::DestinationSetOn, "destination.setOn",
         {{"destination", A::String, true, "The destination's id."}, switched}, Scope::Setup,
         "Switch a destination on or off. On, it takes its screen or device from any other "
         "destination."},

        // ---- one stack ----
        {C::StackBlank, "stack.blank", {stack, side, on}, Scope::Control,
         "Blank one stack, or what is cued on it."},
        {C::StackFreeze, "stack.freeze", {stack, on}, Scope::Control, "Freeze one stack."},
        // The take: by the theme's transition, or by the one named.
        {C::StackTake, "stack.take",
         {stack,
          {"transition", A::String, false, "How it comes in. Without it, the theme's way.",
           {"cut", "fade", "fade_through_black", "push", "wipe", "split", "zoom", "cover",
            "reveal"}},
          {"durationMs", A::Int, false,
           "How long transition takes, in milliseconds: 500 without it, at most 60000."},
          {"direction", A::String, false,
           "Where transition comes from: right without it.", {"right", "left", "up", "down"}},
          {"easing", A::String, false, "How transition moves: ease_in_out without it.",
           {"ease_in_out", "linear"}}},
         Scope::Control,
         "Take what is cued live. What was live goes back to the Preview."},
        {C::StackClear, "stack.clear",
         {stack,
          {"side", A::String, false,
           "What is live (program, the default), what is cued (preview), or what is live and, "
           "with nothing live, what is cued (either).",
           {"program", "preview", "either"}}},
         Scope::Control, "Clear what is live on a stack, or what is cued."},
        {C::StackSetAutoAdvance, "stack.setAutoAdvance",
         {stack,
          {"enabled", A::Bool, false, "Whether it runs."},
          {"intervalSec", A::Int, false, "How long each slide stays, in seconds: 1 to 3600."},
          {"loop", A::Bool, false, "At the end, start again."}},
         Scope::Control,
         "Change a stack's auto-advance. What is left out stays as it is."},
        {C::StackSetGain, "stack.setGain", {stack, sound_side, gain}, Scope::Control,
         "Set the level of a stack's sound."},
        {C::StackMute, "stack.mute", {stack, sound_side, on}, Scope::Control,
         "Mute a stack's sound."},
        {C::StackListen, "stack.listen", {stack, sound_side, on}, Scope::Control,
         "Hear a stack's sound on this computer's Listen."},

        // ---- the stack a connection follows ----
        {C::TabSelect, "tab.select", {stack}, Scope::Read,
         "Choose the stack this connection follows. WebSocket only."},

        // ---- library: play only, never change ----
        {C::SongPlay, "song.play", {song, to_stack, live}, Scope::Control, "Play a song."},
        {C::BiblePlay, "bible.play",
         {bible, book, chapter, verse_start, verse_end, to_stack, live}, Scope::Control,
         "Play a Bible passage."},
        {C::FreeformPlay, "freeform.play", {freeform, to_stack, live}, Scope::Control,
         "Play a Freeform item."},
        {C::ImagePlay, "image.play", {filename, to_stack, live}, Scope::Control,
         "Show an image."},
        {C::ImageFolderPlay, "imageFolder.play",
         {folder, {"line", A::Int, false, "The picture to start at, counted from 0."}, to_stack,
          live},
         Scope::Control, "Show a folder of images."},
        {C::VideoPlay, "video.play", {filename, loop, to_stack, live}, Scope::Control,
         "Play a video."},
        {C::AudioPlay, "audio.play", {filename, loop, to_stack, live}, Scope::Control,
         "Play a sound."},
        {C::WebPagePlay, "webPage.play", {page, to_stack, live}, Scope::Control,
         "Show a web page."},
        {C::LiveSourcePlay, "liveSource.play", {source, to_stack, live}, Scope::Control,
         "Show a live source."},
        {C::BibleResolve, "bible.resolve",
         {bible, {"reference", A::String, true, "The reference, as typed."}}, Scope::Read,
         "Read a typed reference and return its passage."},
        {C::BibleSuggestBooks, "bible.suggestBooks",
         {bible, {"reference", A::String, true, "The reference, as typed so far."}}, Scope::Read,
         "Return the books a reference being typed could mean."},

        // ---- the library's songs: read and change ----
        {C::SongGet, "song.get", {song}, Scope::Read, "Return a song, words and all."},
        {C::SongCreate, "song.create",
         with({required(song_title), required(lyrics), required(verse_order)}, song_details),
         Scope::Library, "Add a song to the library."},
        {C::SongUpdate, "song.update", with({song, song_title, lyrics, verse_order}, song_details),
         Scope::Library, "Change a song of the library. What is left out stays as it is."},
        {C::SongDelete, "song.delete", {song}, Scope::Library, "Delete a song from the library."},

        // ---- the library's web pages: read and change ----
        {C::WebPageGet, "webPage.get", {page}, Scope::Read, "Return a web page's details."},
        {C::WebPageCreate, "webPage.create",
         with(with({{"url", A::String, true, "Its address, http or https."}}, page_details),
              {in_folder}),
         Scope::Library, "Add a web page to the library."},
        {C::WebPageUpdate, "webPage.update",
         with({page, {"url", A::String, false, "Its address, http or https."}}, page_details),
         Scope::Library, "Change a web page of the library. What is left out stays as it is."},
        {C::WebPageMove, "webPage.move", {page, in_folder, index}, Scope::Library,
         "Move a web page into a folder."},
        {C::WebPageDelete, "webPage.delete", {page}, Scope::Library,
         "Delete a web page from the library."},

        // ---- the library's media files: rename, move and delete ----
        {C::ImageRename, "image.rename", {filename, title}, Scope::Library, "Rename an image."},
        {C::ImageMove, "image.move", {filename, in_folder, index}, Scope::Library,
         "Move an image into a folder."},
        {C::ImageDelete, "image.delete", {filename}, Scope::Library,
         "Delete an image from the library."},
        {C::VideoRename, "video.rename", {filename, title}, Scope::Library, "Rename a video."},
        {C::VideoMove, "video.move", {filename, in_folder, index}, Scope::Library,
         "Move a video into a folder."},
        {C::VideoDelete, "video.delete", {filename}, Scope::Library,
         "Delete a video from the library."},
        {C::AudioRename, "audio.rename", {filename, title}, Scope::Library, "Rename a sound."},
        {C::AudioMove, "audio.move", {filename, in_folder, index}, Scope::Library,
         "Move a sound into a folder."},
        {C::AudioDelete, "audio.delete", {filename}, Scope::Library,
         "Delete a sound from the library."},

        // ---- the library's Freeform items: rename, move and delete ----
        {C::FreeformRename, "freeform.rename",
         {freeform, {"name", A::String, true, "Its new name."}}, Scope::Library,
         "Rename a Freeform item."},
        {C::FreeformMove, "freeform.move", {freeform, in_folder, index}, Scope::Library,
         "Move a Freeform item into a folder."},
        {C::FreeformDelete, "freeform.delete", {freeform}, Scope::Library,
         "Delete a Freeform item from the library."},

        // ---- the library's folders, of every kind ----
        {C::FolderCreate, "folder.create",
         {folder_kind,
          folder_name,
          {"folder", A::String, false, "The folder to make it in. Without it, the top level."}},
         Scope::Library, "Add a folder to the library."},
        {C::FolderRename, "folder.rename",
         {folder_kind, folder, folder_name}, Scope::Library,
         "Rename a folder."},
        {C::FolderMove, "folder.move",
         {folder_kind, folder,
          {"into", A::String, false, "The folder to move it into. Without it, the top level."},
          index},
         Scope::Library, "Move a folder, with all that is in it."},
        {C::FolderDelete, "folder.delete", {folder_kind, folder}, Scope::Library,
         "Delete a folder from the library, with all that is in it."},

        // ---- files sent to the library (POST /api/v1/uploads/<upload>) ----
        {C::UploadStart, "upload.start",
         {{"kind", A::String, true, "The library list it is for.", {"images", "videos", "audio"}},
          {"name", A::String, true,
           "The file's name, with its extension. The library shows it without that, as the title."},
          {"bytes", A::Number, true, "The file's size, in bytes: a whole number."},
          in_folder},
         Scope::Library, "Start sending a picture, video or sound to the library."},
        {C::UploadCancel, "upload.cancel",
         {{"upload", A::String, true, "The upload's id."}}, Scope::Library,
         "Stop sending a file, and drop what was sent of it."},

        // ---- services ----
        {C::ServiceOpen, "service.open", {service}, Scope::Control, "Open a service."},
        {C::ServiceClose, "service.close", {}, Scope::Control, "Close the open service."},
        // On the console a new service opens, which clears every stack. Making
        // one here runs no show, so it needs only the rundown scope.
        {C::ServiceCreate, "service.create",
         {{"name", A::String, true, "Its name."}}, Scope::Rundown,
         "Make an empty service, dated now. It does not open."},
        {C::ServiceDuplicate, "service.duplicate",
         {service, {"name", A::String, true, "The copy's name."}}, Scope::Rundown,
         "Copy a service with all its items. The copy is dated now, and does not open."},
        {C::ServiceRename, "service.rename",
         {service, {"name", A::String, true, "Its new name."}}, Scope::Rundown,
         "Rename a service."},
        {C::ServiceSetDate, "service.setDate",
         {service,
          {"serviceAt", A::String, true,
           "When it is held, as 2026-12-24T19:00:00, in this computer's time. Empty for no "
           "date."}},
         Scope::Rundown, "Set when a service is held."},
        {C::ServiceSetTags, "service.setTags",
         {service, {"tags", A::StringArray, true, "Every tag it is to have; empty for none."}},
         Scope::Rundown, "Set a service's tags."},
        {C::ServiceDelete, "service.delete", {service}, Scope::Rundown, "Delete a service."},

        // ---- a service's section: the items under a divider ----
        {C::SectionPlay, "section.play", {divider}, Scope::Control,
         "Play the items under a divider, one after another. They go live at once, past a "
         "stack's Preview. A section that plays already plays on."},
        {C::SectionStop, "section.stop", {divider}, Scope::Control,
         "Stop playing the items under a divider. What is live stays."},

        // ---- the open service's rundown ----
        {C::RundownPlay, "rundown.play",
         {item, {"line", A::Int, false, "The line to start at, counted from 0."},
          to_stack, live},
         Scope::Control, "Play an item. A divider is refused."},
        {C::RundownNext, "rundown.next", {at_stack, live}, Scope::Control,
         "Play the item after the one live on a stack: the next one in the rundown that "
         "plays there, past dividers. Refused when there is none, or when nothing of the "
         "service is live there."},
        {C::RundownPrevious, "rundown.previous", {at_stack, live}, Scope::Control,
         "Play the item before the one live on a stack: the one before it in the rundown "
         "that plays there, past dividers. Refused when there is none, or when nothing of the "
         "service is live there."},
        {C::RundownAddSong, "rundown.addSong", {song, index}, Scope::Rundown, "Add a song."},
        {C::RundownAddBible, "rundown.addBible",
         {bible, book, chapter, verse_start, verse_end, index}, Scope::Rundown,
         "Add a Bible passage."},
        {C::RundownAddFreeform, "rundown.addFreeform", {freeform, index}, Scope::Rundown,
         "Add a Freeform item."},
        {C::RundownAddFreeformFolder, "rundown.addFreeformFolder", {folder, index},
         Scope::Rundown, "Add a Freeform folder."},
        {C::RundownAddImage, "rundown.addImage", {filename, index}, Scope::Rundown,
         "Add an image."},
        {C::RundownAddImageFolder, "rundown.addImageFolder", {folder, index}, Scope::Rundown,
         "Add an image folder."},
        {C::RundownAddVideo, "rundown.addVideo", {filename, index}, Scope::Rundown,
         "Add a video."},
        {C::RundownAddVideoFolder, "rundown.addVideoFolder", {folder, index}, Scope::Rundown,
         "Add a video folder."},
        {C::RundownAddAudio, "rundown.addAudio", {filename, index}, Scope::Rundown,
         "Add a sound."},
        {C::RundownAddAudioFolder, "rundown.addAudioFolder", {folder, index}, Scope::Rundown,
         "Add an audio folder."},
        {C::RundownAddWebPage, "rundown.addWebPage", {page, index}, Scope::Rundown,
         "Add a web page."},
        {C::RundownAddWebPageFolder, "rundown.addWebPageFolder", {folder, index}, Scope::Rundown,
         "Add a folder of web pages."},
        {C::RundownAddLiveSource, "rundown.addLiveSource", {source, index}, Scope::Rundown,
         "Add a live source."},
        {C::RundownAddDivider, "rundown.addDivider",
         {divider_title, section_interval, section_loop, section_play_next, index}, Scope::Rundown,
         "Add a divider."},
        {C::RundownSetDivider, "rundown.setDivider",
         {divider, divider_title, section_interval, section_loop, section_play_next}, Scope::Rundown,
         "Change a divider. What is left out stays as it is."},
        {C::RundownGetSong, "rundown.getSong", {item}, Scope::Read,
         "Return a song item's own copy of its song."},
        {C::RundownUpdateSong, "rundown.updateSong",
         {item, song_title, lyrics, verse_order, transpose, capo, play_spelling}, Scope::Rundown,
         "Change a song item's own copy of its song. What is left out stays as it is."},
        {C::RundownRemove, "rundown.remove", {item}, Scope::Rundown, "Remove an item."},
        {C::RundownMove, "rundown.move",
         {item, {"index", A::Int, true, "Its new place, counted from 0."}}, Scope::Rundown,
         "Move an item to a place."},
        {C::RundownReorder, "rundown.reorder",
         {{"items", A::StringArray, true, "Every item's id, in the new order."}}, Scope::Rundown,
         "Put every item in this order."},
        {C::RundownSetStack, "rundown.setStack",
         {item,
          {"stack", A::String, true, "The stack's id. Empty for the one its type plays on."}},
         Scope::Rundown, "Choose the stack an item plays on."},
        {C::RundownSetActions, "rundown.setActions",
         {item,
          {"actions", A::ObjectArray, true, "Its actions, in order, at most 100. Each does one thing.", {},
           {{"play", A::String, false,
             "The id of the item to play. A divider plays its section, which starts after the other actions."},
            {"clear", A::String, false, "The id of the stack to clear."},
            {"startTimer", A::String, false, "The id of the timer to start."},
            {"pauseTimer", A::String, false, "The id of the timer to pause."},
            {"resetTimer", A::String, false, "The id of the timer to reset."},
            {"blank", A::Bool, false,
             "true to blank, false to lift it: the `output` or `stack` named, or every output that is on, "
             "except those that ignore a global blank."},
            {"freeze", A::Bool, false, "The same, to freeze."},
            {"gainDb", A::Number, false,
             "The level to set in the Audio Mixer, for the `output` or `stack` named, in decibels: 0 is the most, "
             "and -96 is silence. It stays set."},
            {"mute", A::Bool, false, "true to mute the `output` or `stack` named, false to unmute it."},
            {"output", A::String, false, "The id of the output to blank, freeze or change."},
            {"stack", A::String, false, "The id of the stack to blank, freeze, mute or set the level of."},
            {"sendMessage", A::String, false, "The stage message to put up, at most 500 characters."},
            {"clearMessage", A::Bool, false, "true to take the stage message down."},
            {"playMedia", A::String, false, "The id of the stack whose video or audio to play."},
            {"pauseMedia", A::String, false, "The id of the stack whose video or audio to pause."},
            {"restartMedia", A::String, false, "The id of the stack whose video or audio to play from its start."},
            {"seekMedia", A::String, false, "The id of the stack whose video or audio to move to `seconds`."},
            {"skipMedia", A::String, false, "The id of the stack whose video or audio to move by `seconds`."},
            {"seconds", A::Int, false, "Where `seekMedia` goes, or how far `skipMedia` does: below 0 goes back."},
            {"showStack", A::String, false, "The id of a stack `output` is to show from now on."},
            {"hideStack", A::String, false, "The id of a stack `output` is to leave out from now on."},
            {"showContent", A::String, false, "A content type `output` is to show from now on.", content_types},
            {"hideContent", A::String, false, "A content type `output` is to leave out from now on.", content_types},
            {"headerOnly", A::Bool, false,
             "A divider's only. true to run it when the section's header is used or the section is played, "
             "and not when an item starts the section."}}}},
         Scope::Rundown, "Set what else happens when an item is played or a section starts."},

        // ---- timers ----
        {C::TimerCreate, "timer.create",
         with({required(timer_name), required(timer_kind),
               {"service", A::String, false,
                "The id of the service it is for. Without it, it is the library's, for any service."}},
              timer_times),
         Scope::Rundown, "Add a timer, last in its list."},
        {C::TimerUpdate, "timer.update", with({timer, timer_name, timer_kind}, timer_times),
         Scope::Rundown,
         "Change a timer. What is left out stays as it is. It runs on, unless its kind changes."},
        {C::TimerMove, "timer.move",
         {timer, {"index", A::Int, true, "Its new place in its list, counted from 0."}},
         Scope::Rundown, "Move a timer to a place."},
        {C::TimerDelete, "timer.delete", {timer}, Scope::Rundown, "Delete a timer."},
        {C::TimerStart, "timer.start", {timer}, Scope::Control,
         "Start a timer, or go on from where it was paused."},
        {C::TimerPause, "timer.pause", {timer}, Scope::Control, "Pause a timer."},
        {C::TimerReset, "timer.reset", {timer}, Scope::Control, "Put a timer back to not started."},
    };
}

/// Whether ``v`` is a whole number from ``low`` (at most 0) to ``high`` (at
/// least 0). A JSON number with no sign is held unsigned, so it is read as
/// one: read signed, the largest would come back negative.
bool integer_within(const nlohmann::json& v, std::int64_t low, std::int64_t high)
{
    if (v.is_number_unsigned()) {
        return v.get<std::uint64_t>() <= static_cast<std::uint64_t>(high);
    }
    if (!v.is_number_integer()) {
        return false;
    }
    const auto value = v.get<std::int64_t>();
    return value >= low && value <= high;
}

bool type_matches(ArgType type, const nlohmann::json& v)
{
    switch (type) {
    case ArgType::Int:
        return integer_within(v, std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
    case ArgType::Number:
        return v.is_number();
    case ArgType::Bool:
        return v.is_boolean();
    case ArgType::String:
        return v.is_string();
    case ArgType::StringArray:
        return v.is_array() && std::ranges::all_of(v, &nlohmann::json::is_string);
    case ArgType::ObjectArray:
        return v.is_array() && std::ranges::all_of(v, &nlohmann::json::is_object);
    }
    return false;
}

std::string_view type_name(ArgType type)
{
    switch (type) {
    case ArgType::Int: return "an integer";
    case ArgType::Number: return "a number";
    case ArgType::Bool: return "a boolean";
    case ArgType::String: return "a string";
    case ArgType::StringArray: return "an array of strings";
    case ArgType::ObjectArray: return "an array of objects";
    }
    return "a value";
}

/// Why the object ``given`` does not satisfy ``specs``; empty when it does.
/// ``path`` is where it is in the arguments (``authors[0].``), which a
/// refusal names.
std::string object_problem(const std::vector<ArgSpec>& specs, const nlohmann::json& given,
                           const std::string& path)
{
    for (const ArgSpec& a : specs) {
        const std::string named = path + std::string(a.key);
        const auto it = given.find(std::string(a.key));
        if (it == given.end() || it->is_null()) {
            if (a.required) {
                return "missing required argument '" + named + "'";
            }
            continue;
        }
        if (!type_matches(a.type, *it)) {
            return "argument '" + named + "' must be " + std::string(type_name(a.type));
        }
        if (!a.values.empty()
            && std::ranges::find(a.values, it->get_ref<const std::string&>()) == a.values.end()) {
            std::string allowed;
            for (const std::string_view value : a.values) {
                allowed += (allowed.empty() ? "'" : ", '") + std::string(value) + "'";
            }
            return "argument '" + named + "' must be one of " + allowed;
        }
        if (a.type == ArgType::ObjectArray) {
            for (std::size_t i = 0; i < it->size(); ++i) {
                auto problem = object_problem(a.fields, (*it)[i],
                                              named + "[" + std::to_string(i) + "].");
                if (!problem.empty()) {
                    return problem;
                }
            }
        }
    }
    // Reject unknown keys so a typo fails loudly instead of being ignored.
    for (const auto& [key, value] : given.items()) {
        if (util::find_by(specs, std::string_view(key), &ArgSpec::key) == nullptr) {
            return "unknown argument '" + path + key + "'";
        }
    }
    return {};
}

} // namespace

const std::vector<CommandSpec>& command_table()
{
    static const std::vector<CommandSpec> table = build_table();
    return table;
}

const CommandSpec& command_spec(Command command)
{
    return command_table().at(static_cast<std::size_t>(command));
}

const CommandSpec* find_command(std::string_view name)
{
    return util::find_by(command_table(), name, &CommandSpec::name);
}

std::string validate_args(const CommandSpec& spec, const nlohmann::json& args)
{
    if (!args.is_object()) {
        return "arguments must be an object";
    }
    return object_problem(spec.args, args, {});
}

CommandResult dispatch(IRemoteBridge& bridge,
                       std::string_view name,
                       const nlohmann::json& args,
                       View& view)
{
    const CommandSpec* spec = find_command(name);
    if (spec == nullptr) {
        return CommandResult::fail("unknown command '" + std::string(name) + "'",
                                   ErrorCode::UnknownCommand);
    }
    if (std::string problem = validate_args(*spec, args); !problem.empty()) {
        return CommandResult::fail(std::move(problem), ErrorCode::InvalidArgs);
    }
    try {
        return bridge.invoke(spec->command, args, view);
    } catch (const std::exception& ex) {
        // The client is told in plain words; a database's own stay in the log.
        log_failure(std::string(spec->name).c_str());
        return CommandResult::fail(util::message_for_people(ex), ErrorCode::Failed);
    } catch (...) {
        log_failure(std::string(spec->name).c_str());
        return CommandResult::fail("The command failed.", ErrorCode::Failed);
    }
}

DecodedMessage decode_client_message(std::string_view text)
{
    // Limited in depth: the arguments are copied, which recurses once for
    // each level.
    const std::optional<nlohmann::json> parsed = json::parse_limited(text, json::k_max_depth);
    if (!parsed) {
        return {std::nullopt, "malformed message"};
    }
    const nlohmann::json& doc = *parsed;
    if (!doc.is_object()) {
        return {std::nullopt, "message must be an object"};
    }
    ClientMessage msg;
    msg.type = json::str_or(doc, "type");
    msg.id = json::str_or(doc, "id");
    msg.name = json::str_or(doc, "name");
    msg.token = json::str_or(doc, "token");
    // Kept as sent: validate_args reports a non-object with a proper reason.
    if (const auto* args = json::find(doc, "args"); args != nullptr && !args->is_null()) {
        msg.args = *args;
    }
    // Kept as sent too: read_subscription says what is wrong with it.
    msg.events = doc.value("events", nlohmann::json());
    if (const auto* on = json::find(doc, "on"); on != nullptr && on->is_boolean()) {
        msg.on = on->get<bool>();
    }
    return {std::move(msg), {}};
}

Subscription read_subscription(const nlohmann::json& names)
{
    if (!type_matches(ArgType::StringArray, names)) {
        return {{}, "events must be a list of event names"};
    }
    Subscription out;
    for (const nlohmann::json& name : names) {
        const std::string& text = name.get_ref<const std::string&>();
        const auto event = event_named(text);
        if (!event) {
            // A typing mistake does not go unseen, as with arguments.
            return {{}, "No event is named \"" + text + "\"."};
        }
        out.events.insert(*event);
    }
    return out;
}

nlohmann::json hello_frame(std::string_view boot, std::chrono::milliseconds tick)
{
    return {
        {"type", "hello"},
        {"version", k_api_version},
        {"boot", std::string(boot)},
        {"tickSec", static_cast<double>(tick.count()) / 1000.0},
    };
}

nlohmann::json section_bodies(const IRemoteBridge& bridge, const View& view,
                              const std::vector<Section>& sections)
{
    nlohmann::json bodies = nlohmann::json::object();
    for (const Section s : sections) {
        bodies[std::string(section_name(s))] = bridge.section(s, view);
    }
    return bodies;
}

nlohmann::json snapshot_frame(const IRemoteBridge& bridge, const View& view,
                              const std::vector<Section>& sections)
{
    return {{"type", "snapshot"}, {"sections", section_bodies(bridge, view, sections)}};
}

nlohmann::json result_body(const CommandResult& result)
{
    nlohmann::json msg{{"ok", result.ok}};
    if (!result.ok) {
        msg["error"] = result.error;
        msg["code"] = error_name(result.code);
    } else if (!result.data.empty()) {
        msg["data"] = result.data;
    }
    return msg;
}

nlohmann::json ack_frame(const std::string& id, const CommandResult& result)
{
    nlohmann::json msg = result_body(result);
    msg["type"] = "ack";
    msg["id"] = id;
    return msg;
}

nlohmann::json tick_frame()
{
    return {{"type", "tick"}};
}

nlohmann::json error_frame(ErrorCode code, std::string_view why)
{
    return {{"type", "error"}, {"code", error_name(code)}, {"error", why}};
}

nlohmann::json event_frame(Event event, const nlohmann::json& data)
{
    return {{"type", "event"}, {"name", std::string(event_name(event))}, {"data", data}};
}

nlohmann::json meters_frame(nlohmann::json readings)
{
    readings["type"] = "meters";
    return readings;
}

} // namespace seventhslide::remote::protocol
