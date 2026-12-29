#pragma once

// IRemoteBridge - the entire surface src/remote is allowed to touch.
//
// src/app implements it over SessionFacade, so remote never links app or QML,
// and the protocol is tested against a fake bridge.

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::remote {

/// One independently-patchable region of the mirrored state.
///
/// Sections exist so a line-cursor move does not re-send the rundown. The
/// library is deliberately absent - it is paged over REST instead (see
/// IRemoteBridge::library_page).
enum class Section {
    Show,         ///< what is true of the whole show: every output's blank and freeze, the message
    Stacks,       ///< every stack, and what it holds
    Outputs,      ///< the outputs that are on: their blank and freeze, and the primary
    Destinations, ///< Live, and every output with where it goes and its state
    Rundown,      ///< the open service and its items
    AutoAdvance,  ///< per-stack auto-advance settings
    Mixer,        ///< the Audio Mixer: each stack's and output's level, mute and Listen
    Timers,       ///< the library's own timers and the open service's, and what each reads
    // The tab's Program, and its Preview, each as the other is sent:
    Program,        ///< what is live: cursor, show text, media and page state
    ProgramLines,   ///< its line map
    ProgramImages,  ///< its picture folder
    Preview,        ///< what is cued
    PreviewLines,
    PreviewImages,
};

/// Every section, in snapshot order.
[[nodiscard]] const std::vector<Section>& all_sections();

[[nodiscard]] std::string_view section_name(Section s) noexcept;

/// Something that happened in the show, which a client may ask to hear
/// (``subscribe``). Each is named as its wire name is, in Pascal case
/// (item.live is ItemLive). remote_schema.cpp's table describes each and its
/// data; the app raises them (RemoteServer::send_event).
enum class Event {
    ItemLive,        ///< something new is live on a stack
    ItemCued,        ///< something new is cued in a stack's Preview
    SlideChanged,    ///< what is live moved to another line or build
    MediaEnded,      ///< a video or sound live on a stack played to its end
    StackCleared,    ///< a side of a stack that held something holds nothing
    StackBlanked,
    StackFrozen,
    OutputBlanked,
    OutputFrozen,
    ServiceOpened,   ///< another service is open, or none
    RundownChanged,  ///< the open service's items changed
};

/// How many events there are: one past the last.
inline constexpr std::size_t k_event_count = static_cast<std::size_t>(Event::RundownChanged) + 1;

/// What a client calls ``event``: ``noun.pastTense`` (``item.live``).
[[nodiscard]] std::string_view event_name(Event event) noexcept;
[[nodiscard]] std::optional<Event> event_named(std::string_view name) noexcept;

/// Everything a client may ask the session to do. Each is named as its wire
/// name is, in Pascal case (slide.goTo is SlideGoTo):
/// tests/remote_web/commands.mjs goes from one to the other.
enum class Command {
    // Moving through what is showing
    SlideNext,
    SlidePrevious,
    SlideGoTo,
    SlideGoToVerse,
    SlideNextVerse,
    SlidePreviousVerse,
    PlaybackPlay,
    PlaybackPause,
    PlaybackSeek,
    PlaybackRestart,
    WebPageBack,
    WebPageReload,
    // The whole show
    ShowBlank,
    ShowFreeze,
    ShowClearBlankFreeze,
    ShowClear,
    ShowSetTakeFade,
    ShowSetLive,
    // The stage message
    MessageSend,
    MessageClear,
    // One output
    OutputBlank,
    OutputFreeze,
    OutputSetGain,
    OutputMute,
    OutputListen,
    OutputSetOn,
    // One destination: where an output goes
    DestinationSetOn,
    // One stack
    StackBlank,
    StackFreeze,
    StackTake,
    StackClear,
    StackSetAutoAdvance,
    StackSetGain,
    StackMute,
    StackListen,
    // The stack a connection follows
    TabSelect,
    // Library: play only, never change
    SongPlay,
    BiblePlay,
    FreeformPlay,
    ImagePlay,
    ImageFolderPlay,
    VideoPlay,
    AudioPlay,
    WebPagePlay,
    LiveSourcePlay,
    BibleResolve,
    BibleSuggestBooks,
    // The library's songs: read and change
    SongGet,
    SongCreate,
    SongUpdate,
    SongDelete,
    // The library's web pages: read and change
    WebPageGet,
    WebPageCreate,
    WebPageUpdate,
    WebPageMove,
    WebPageDelete,
    // The library's media files: rename, move and delete
    ImageRename,
    ImageMove,
    ImageDelete,
    VideoRename,
    VideoMove,
    VideoDelete,
    AudioRename,
    AudioMove,
    AudioDelete,
    // The library's Freeform items: rename, move and delete
    FreeformRename,
    FreeformMove,
    FreeformDelete,
    // The library's folders, of every kind
    FolderCreate,
    FolderRename,
    FolderMove,
    FolderDelete,
    // Files sent to the library
    UploadStart,
    UploadCancel,
    // Services
    ServiceOpen,
    ServiceClose,
    ServiceCreate,
    ServiceDuplicate,
    ServiceRename,
    ServiceSetDate,
    ServiceSetTags,
    ServiceDelete,
    // A service's section: the items under a divider
    SectionPlay,
    SectionStop,
    // The open service's rundown
    RundownPlay,
    RundownNext,
    RundownPrevious,
    RundownAddSong,
    RundownAddBible,
    RundownAddFreeform,
    RundownAddFreeformFolder,
    RundownAddImage,
    RundownAddImageFolder,
    RundownAddVideo,
    RundownAddVideoFolder,
    RundownAddAudio,
    RundownAddAudioFolder,
    RundownAddWebPage,
    RundownAddWebPageFolder,
    RundownAddLiveSource,
    RundownAddDivider,
    RundownSetDivider,
    RundownGetSong,
    RundownUpdateSong,
    RundownRemove,
    RundownMove,
    RundownReorder,
    RundownSetStack,
    RundownSetActions,
    // Timers
    TimerCreate,
    TimerUpdate,
    TimerMove,
    TimerDelete,
    TimerStart,
    TimerPause,
    TimerReset,
};

/// How many commands there are: one past the last.
inline constexpr std::size_t k_command_count =
    static_cast<std::size_t>(Command::TimerReset) + 1;

/// Why the server turned a request down. ``error_name`` is what a client is
/// told, over HTTP and the WebSocket alike.
enum class ErrorCode {
    UnknownCommand,  ///< no command has that name
    InvalidArgs,     ///< the arguments, or the request around them, are wrong
    Unauthorized,    ///< not signed in, or a token the app does not know
    /// Who asks may not: the token lacks the scope, the web remote's list
    /// does not have it, the web remote is off, or the address, host or
    /// origin is not one the server answers.
    Forbidden,
    Refused,         ///< the command cannot be done now, and why
    NotFound,        ///< what was named, by id or in the path, is not there
    TooLarge,
    TooMany,         ///< asked again too soon
    Busy,
    Failed,          ///< something went wrong here
};

[[nodiscard]] std::string_view error_name(ErrorCode code) noexcept;

/// Outcome of one command. ``data`` is what the command answers, if anything.
struct CommandResult {
    bool ok = true;
    std::string error;
    nlohmann::json data = nlohmann::json::object();
    /// Why it failed; not read while ``ok``.
    ErrorCode code = ErrorCode::Refused;

    [[nodiscard]] static CommandResult good(nlohmann::json payload = nlohmann::json::object())
    {
        return CommandResult{.data = std::move(payload)};
    }
    [[nodiscard]] static CommandResult fail(std::string message,
                                            ErrorCode code = ErrorCode::Refused)
    {
        return CommandResult{.ok = false, .error = std::move(message), .code = code};
    }
};

/// A page of library rows. ``kind`` is one of songs | freeform | bibles |
/// bible-books | bible-chapters | bible-verses | videos | images | audio |
/// web-pages | live-sources | services | service-tags.
struct LibraryQuery {
    std::string kind;
    std::string query;
    /// The uid of the folder to list (media, freeform, web-pages); empty for
    /// the top level.
    std::string folder;
    /// The uid of the Bible whose books, chapters or verses to list; of the
    /// last two, the ``book``; and of the last, the ``chapter``.
    std::string bible;
    std::string book;
    int chapter = 0;
    /// The tag whose services to list; empty for every service.
    std::string tag;
    int offset = 0;
    int limit = 50;
};

/// An image the remote wants to display. ``kind`` selects which of the
/// operator UI's QQuickImageProviders this mirrors.
struct ThumbRequest {
    std::string kind;   ///< output | media | freeform | web-page | live-source
    /// output id, media filename, Freeform document's or web page's uid, or
    /// live source's id
    std::string name;
    std::string sub;    ///< media kind (images|videos)
    /// output, one slide: the stack whose deck it is (empty, or a stack
    /// that is gone: the console's tab).
    std::string stack;
    /// output, one slide: the side of that stack whose deck it is
    /// ("preview", or empty for the Program's).
    std::string side;
    int slide_index = -1;
    int width = 320;
};

struct ThumbResult {
    bool ok = false;
    std::string mime;
    std::string bytes;  ///< raw encoded image; std::string keeps this Qt-free
};

/// One client's own place in the session: the stack tab it shows. Every
/// connected device has one, so two devices never move each other's tab, and
/// neither moves the console's. The server keeps it with the device, or makes
/// one for a single HTTP request; only the bridge changes what is in it.
struct View {
    std::string stack;  ///< empty until settled (IRemoteBridge::settle)
    /// Show ``stack`` whatever it holds. Otherwise a tab whose stack was left
    /// with nothing live or cued shows the frontmost one that has something.
    bool exact = false;
};

/// A thumbnail prepared and not yet made. What it shows is read from live
/// session state on the GUI thread; painting or decoding it and encoding the
/// result are most of the cost and need none of that, so the server runs
/// ``encode`` on a worker.
struct PendingThumb {
    /// Safe to call on any thread. Empty when there is no such thumbnail.
    std::function<ThumbResult()> encode;
};

/**
 * The operator session, as seen from the remote.
 *
 * Commands arrive from remote_protocol's whitelist, which owns the table of
 * what a remote may do and validates arguments before anything reaches here.
 * Implementations should still treat every argument as untrusted.
 */
class IRemoteBridge {
public:
    virtual ~IRemoteBridge() = default;

    IRemoteBridge() = default;
    IRemoteBridge(const IRemoteBridge&) = delete;
    IRemoteBridge& operator=(const IRemoteBridge&) = delete;

    /// Bring ``view`` up to date before it is used: a view with no tab yet,
    /// or whose tab was removed, takes the console's.
    virtual void settle(View& view) const = 0;

    /// Current JSON for one section of the mirrored state, as ``view`` sees
    /// it (settled).
    [[nodiscard]] virtual nlohmann::json section(Section s, const View& view) const = 0;

    /// How loud each strip of Section::Mixer is now: ``{stacks, outputs}``,
    /// nested as the section is.
    [[nodiscard]] virtual nlohmann::json meters() const = 0;

    /// Run ``command`` for the device whose (settled) view this is; picking a
    /// tab, or sending content live to another stack, moves ``view``. Its
    /// arguments have been checked against the protocol's spec for it:
    /// present, and of the right JSON types.
    [[nodiscard]] virtual CommandResult invoke(Command command,
                                               const nlohmann::json& args,
                                               View& view) = 0;

    /// One page of library rows, plus a total for the client's paging:
    /// ``{total, offset, rows}``. None when there is no such kind.
    [[nodiscard]] virtual std::optional<nlohmann::json> library_page(
        const LibraryQuery& q) const = 0;

    /// Add ``bytes`` to the file being sent as ``upload``
    /// (Command::UploadStart), which has ``offset`` bytes before them.
    /// ``answer`` is called once, on this thread, during this call or later:
    /// with ``{received, filename}``, the filename null until the whole file
    /// is in the library, or why the upload cannot go on. Bytes that do not
    /// follow those received are left out, and are no failure.
    virtual void receive_upload(const std::string& upload,
                                std::uint64_t offset,
                                std::string bytes,
                                std::function<void(CommandResult)> answer) = 0;

    /// The app's glyphs as an inline SVG sprite: one ``<symbol id="ic-NAME">``
    /// per glyph, painted in ``currentColor``. The server puts it into
    /// index.html, so the page draws the same art as the console.
    [[nodiscard]] virtual std::string glyph_sprite() const = 0;

    /// Prepare one thumbnail, on the GUI thread, without blocking. No encode,
    /// or a result with ok unset, yields a 404.
    [[nodiscard]] virtual PendingThumb thumb(const ThumbRequest& r) const = 0;
};

} // namespace seventhslide::remote
