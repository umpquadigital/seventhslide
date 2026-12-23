#pragma once

// SessionFacade - the application's composition root and QML entry point.
//
// Owns the open library (OpenLibrary) and everything that is the library's:
// its setup for the library show (LibrarySetup), the resources every show
// draws with (LibraryResources), the library tabs, the slide editor, the
// tools and the registry. It also owns the shows: the library show, whose
// session plays the services on this computer's outputs, and while one is
// open a second show beside it, previewed only and heard on Listen only.
// Each show is a ShowEngine (its session, what plays it, its present pass)
// worked through a ShowConsole (its live, stack, output, theme, rundown and
// mixer controllers). QML reaches the library's controllers through the
// properties below, and a show's through ``libraryShow`` and ``shownShow``.
//
// The controllers borrow what they share - the open library, a show's
// session and setup, the preview resources - and announce what changed with
// signals. A show's console decides what follows within the show;
// wire_controllers() is the one place that decides what follows across
// them: passing what changed in the library to the shows that hold it,
// reloading after sync, the fonts. Only switching libraries is a request
// back to this object (ILibrarySwitcher), because only it can rebuild
// everything that belongs to one library.
//
// The web remote works the library show (session_remote_bridge.cpp).

#include "library_resources.hpp"
#include "library_setup.hpp"
#include "library_switcher.hpp"
#include "open_library.hpp"
#include "preview_resources.hpp"
#include "schedule_controller.hpp"
#include "live_receiver.hpp"
#include "show_console.hpp"
#include "web_renderer.hpp"

#include <seventhslide/freeform/document.hpp>
#include <seventhslide/model/app_settings.hpp>
#include <seventhslide/model/machine_settings.hpp>
#include <seventhslide/model/output_config.hpp>

#include <QtQml/qqmlregistration.h>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <exception>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// The controllers are held by pointer, so this header names them only; moc
// still needs each one to register the properties below.
Q_MOC_INCLUDE("bible_library_controller.hpp")
Q_MOC_INCLUDE("font_controller.hpp")
Q_MOC_INCLUDE("freeform_library_controller.hpp")
Q_MOC_INCLUDE("library_controller.hpp")
Q_MOC_INCLUDE("library_registry_controller.hpp")
Q_MOC_INCLUDE("library_tab_layout.hpp")
Q_MOC_INCLUDE("controller_layout.hpp")
Q_MOC_INCLUDE("media_controller.hpp")
Q_MOC_INCLUDE("tools_controller.hpp")
Q_MOC_INCLUDE("app_updater.hpp")
Q_MOC_INCLUDE("release_notes.hpp")
Q_MOC_INCLUDE("convert_controller.hpp")
Q_MOC_INCLUDE("download_controller.hpp")
Q_MOC_INCLUDE("powerpoint_controller.hpp")
Q_MOC_INCLUDE("export_controller.hpp")
Q_MOC_INCLUDE("profile_controller.hpp")
Q_MOC_INCLUDE("service_thumbs.hpp")
Q_MOC_INCLUDE("slide_edit_session.hpp")
Q_MOC_INCLUDE("web_library_controller.hpp")
Q_MOC_INCLUDE("live_library_controller.hpp")
Q_MOC_INCLUDE("signage_machines_controller.hpp")
Q_MOC_INCLUDE("timers_controller.hpp")

namespace seventhslide::db {
class BibleRepository;
class Database;
class FreeformRepository;
class MediaRepository;
class ServiceRepository;
class SongRepository;
}  // namespace seventhslide::db

namespace seventhslide::sync {
class Changed;
}

namespace seventhslide::build {
struct SlideBuildInput;
}

namespace seventhslide::freeform {
struct Document;
}

namespace seventhslide::scene {
struct FreeformConvertOptions;
}

namespace seventhslide::audio {
class AudioEngine;
class DeviceWatch;
struct ListenDevice;
}

namespace seventhslide::render {
class OutputWindowHost;
}

namespace seventhslide::app {

class BackgroundThemeCopier;
class BibleLibraryController;
class IShowSetup;
class SlideEditSession;
class FreeformLibraryController;
class LibraryController;
class LibraryRegistryController;
class LibraryTabLayout;
class ControllerLayout;
class MediaController;
class ServiceThumbs;
class ToolsController;
class AppUpdater;
class ReleaseNotes;
class FontController;
class ConvertController;
class DownloadController;
class PowerPointController;
class ExportController;
class FreeformImportController;
class ProgramsController;
class SignageMachinesController;
class PointerConfinement;
class ProfileController;
class TimersController;
class WebLibraryController;
class LiveLibraryController;

class SessionFacade : public QObject,
                      public ILibrarySwitcher {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("main() creates the one session and hands it to the UI")

    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    /// Why the library database could not be opened, for the shell to show.
    /// Empty while the library is open.
    Q_PROPERTY(QString databaseError READ databaseError NOTIFY readyChanged)
    /// The open library is a viewer's (sync): nothing in it can be changed
    /// here, as nothing changed here would reach the other computers.
    Q_PROPERTY(bool readOnly READ readOnly NOTIFY readOnlyChanged)
    /// Why sync is off, for the Sync page; empty while it is
    /// not (and in tests without sync).
    Q_PROPERTY(QString syncOff READ syncOff NOTIFY syncOffChanged)
    Q_PROPERTY(bool remoteEnabled READ remoteEnabled NOTIFY appSettingsChanged)
    Q_PROPERTY(int remotePort READ remotePort NOTIFY appSettingsChanged)
    /// The port the remote uses unless told otherwise.
    Q_PROPERTY(int defaultRemotePort READ defaultRemotePort CONSTANT)
    Q_PROPERTY(QString remotePin READ remotePin NOTIFY appSettingsChanged)
    /// How receivers on other computers take this one's NDI sources: "auto",
    /// "rudp", "udp", "multi_tcp" or "tcp" (single TCP).
    Q_PROPERTY(QString ndiTransport READ ndiTransport NOTIFY appSettingsChanged)
    /// True while ``ndiTransport`` waits for the app to start again: the NDI
    /// runtime, once loaded, keeps what it loaded with.
    Q_PROPERTY(bool ndiTransportPending READ ndiTransportPending NOTIFY appSettingsChanged)
    /// Listen (the Audio Mixer's headphones) plays nowhere, as this
    /// computer's settings say.
    Q_PROPERTY(bool listenOff READ listenOff NOTIFY appSettingsChanged)
    /// Where Listen may play, for the Settings page: ``{key, label}`` for the
    /// system's default device (key ""), each sound device found on this
    /// computer, the device chosen when it is not there, and last Off
    /// (``off`` true). Read from what the device watch last found: never a
    /// listing.
    Q_PROPERTY(QVariantList listenDevices READ listenDevices NOTIFY listenDevicesChanged)
    /// The device Listen plays on now; empty while it plays on none.
    Q_PROPERTY(QString listenDeviceName READ listenDeviceName NOTIFY listenChanged)
    /// A device plays Listen now: off, its device not there or gone quiet,
    /// or the mixer on its timer (tests), it is false.
    Q_PROPERTY(bool listenPlaying READ listenPlaying NOTIFY listenChanged)
    /// The device Listen is set to play on, as a sound device's key: the one
    /// chosen, or the system's default as the device watch last found it;
    /// empty while Listen is off or the default is not known. A destination
    /// on it is heard on Listen too.
    Q_PROPERTY(QString listenDeviceKey READ listenDeviceKey NOTIFY listenDevicesChanged)
    /// The library show: its session plays the library's services on this
    /// computer's outputs, and the web remote works it.
    Q_PROPERTY(seventhslide::app::ShowConsole* libraryShow READ libraryShow CONSTANT)
    /// The show the operator works: the second show while one is open (a
    /// signage program), else the library show.
    Q_PROPERTY(seventhslide::app::ShowConsole* shownShow READ shownShow NOTIFY shownShowChanged)
    /// The show whose outputs and themes the slide editor designs for: the
    /// one a theme is open in, else the library show.
    Q_PROPERTY(seventhslide::app::ShowConsole* designedShow READ designedShow NOTIFY designedShowChanged)
    /// The library's signage programs (see programs_controller.hpp).
    Q_PROPERTY(seventhslide::app::ProgramsController* programs READ programs CONSTANT)
    /// The library's signage machines (see signage_machines_controller.hpp).
    Q_PROPERTY(seventhslide::app::SignageMachinesController* signageMachines READ signageMachines CONSTANT)
    /// The library's timers and how they run (see timers_controller.hpp).
    Q_PROPERTY(seventhslide::app::TimersController* timers READ timers CONSTANT)
    /// The signage program open as the second show; -1 while none is.
    Q_PROPERTY(qint64 openProgramId READ openProgramId NOTIFY openProgramChanged)
    /// Its name; empty while none is open.
    Q_PROPERTY(QString openProgramName READ openProgramName NOTIFY openProgramChanged)
    /// The slide editor: a Freeform item or a theme (see slide_edit_session.hpp).
    Q_PROPERTY(seventhslide::app::SlideEditSession* slideEdit READ slideEdit CONSTANT)
    /// The song and service library (see library_controller.hpp).
    Q_PROPERTY(seventhslide::app::LibraryController* library READ library CONSTANT)
    /// The library's Bibles (see bible_library_controller.hpp).
    Q_PROPERTY(seventhslide::app::BibleLibraryController* bibles READ bibles CONSTANT)
    /// How the Library panel's tabs are laid out on this computer (see
    /// library_tab_layout.hpp).
    Q_PROPERTY(seventhslide::app::LibraryTabLayout* libraryTabLayout READ libraryTabLayout CONSTANT)
    /// How the Controller is laid out on this computer (see
    /// controller_layout.hpp).
    Q_PROPERTY(seventhslide::app::ControllerLayout* controllerLayout READ controllerLayout CONSTANT)
    /// The image, video and audio library (see media_controller.hpp).
    Q_PROPERTY(seventhslide::app::MediaController* media READ media CONSTANT)
    /// The open library's fonts.
    Q_PROPERTY(seventhslide::app::FontController* fonts READ fonts CONSTANT)
    /// The Freeform document library (see freeform_library_controller.hpp).
    Q_PROPERTY(seventhslide::app::FreeformLibraryController* freeformLibrary READ freeformLibrary CONSTANT)
    /// The Browser tab's web pages (see web_library_controller.hpp).
    Q_PROPERTY(seventhslide::app::WebLibraryController* webLibrary READ webLibrary CONSTANT)
    /// The Live tab's sources (see live_library_controller.hpp).
    Q_PROPERTY(seventhslide::app::LiveLibraryController* liveLibrary READ liveLibrary CONSTANT)
    /// Saved style profiles of the open library (see profile_controller.hpp).
    Q_PROPERTY(seventhslide::app::ProfileController* profiles READ profiles CONSTANT)
    /// The registered libraries and which is open (see library_registry_controller.hpp).
    Q_PROPERTY(seventhslide::app::LibraryRegistryController* libraries READ libraries CONSTANT)
    /// The Services window's thumbnails (see service_thumbs.hpp).
    Q_PROPERTY(seventhslide::app::ServiceThumbs* serviceThumbs READ serviceThumbs CONSTANT)
    /// ffmpeg, ffprobe and yt-dlp: where they are, and the jobs that run
    /// them (see tools_controller.hpp).
    Q_PROPERTY(seventhslide::app::ToolsController* tools READ tools CONSTANT)
    /// SeventhSlide's own updates from GitHub (see app_updater.hpp).
    Q_PROPERTY(seventhslide::app::AppUpdater* updates READ updates CONSTANT)
    /// The notes of one release, by its version (see release_notes.hpp).
    Q_PROPERTY(seventhslide::app::ReleaseNotes* releaseNotes READ releaseNotes CONSTANT)
    /// Convert: library files re-encoded into new ones (convert_controller.hpp).
    Q_PROPERTY(seventhslide::app::ConvertController* convert READ convert CONSTANT)
    /// Download from the internet with yt-dlp (download_controller.hpp).
    Q_PROPERTY(seventhslide::app::DownloadController* download READ download CONSTANT)
    /// A PowerPoint presentation brought in as an image folder, by the
    /// PowerPoint installed here (powerpoint_controller.hpp).
    Q_PROPERTY(seventhslide::app::PowerPointController* powerPoint READ powerPoint CONSTANT)
    /// Export: slides as images, songs as XML, media files back out
    /// (export_controller.hpp).
    Q_PROPERTY(seventhslide::app::ExportController* exporter READ exporter CONSTANT)
    Q_PROPERTY(seventhslide::app::FreeformImportController* freeformImport READ freeformImport CONSTANT)

public:
    explicit SessionFacade(QObject* parent = nullptr);
    ~SessionFacade() override;

    /// Open or create the library at ``path``, check its schema, load outputs and
    /// seed profiles. ``library_id`` is its entry in the registry; a file
    /// opened without one (tests) is never read-only, and its mixer is not
    /// kept.
    bool open_database(const std::filesystem::path& path, const std::string& library_id = {});
    /// In-memory DB. Tests only: the app never substitutes one for a library
    /// that failed to open (that would silently lose the session's work).
    bool open_memory_database();
    /// Why the library could not be opened; empty while it is open.
    [[nodiscard]] QString databaseError() const { return ready_ ? QString() : open_library_.last_error(); }
    /// Skip DB; install the library show's outputs directly (tests /
    /// headless). None is allowed.
    void set_outputs(std::vector<model::OutputConfig> outputs);

    /// The audience output host: the screens, devices and streams the
    /// library show paints to.
    void set_output_host(render::OutputWindowHost* host);
    /// How web pages are drawn (main() hands in Qt WebEngine's where it is
    /// built); without one a page live shows a black plate.
    void set_web_renderer_factory(WebRendererFactory factory);
    /// Open persisted display / NDI / camera destinations. Call after the QML
    /// engine has a window, so audience surfaces share a live graphics stack.
    void set_audience_outputs_enabled(bool on);
    /// Play the Audio Mixer's Listen mix where this computer's settings say:
    /// the default sound device, one chosen, or none (the mixer keeps time on
    /// a silent timer then, and while the device will not open). Until this
    /// is called the mixer runs on the timer and a change to the setting
    /// waits for it, so tests and headless runs make no sound. Call once the
    /// app's window is up.
    void start_listen_device();
    /// Watch this computer's sound devices with ``watch``: main() hands in
    /// the system's, tests one that lists devices of their own. When they
    /// change, Listen opens its device again if it had gone quiet. The watch
    /// stops before anything it tells goes.
    void watch_sound_devices(std::unique_ptr<audio::DeviceWatch> watch);

    // --- Shows ---
    /// The library show: the open library's services on this computer's
    /// outputs, and what the web remote works.
    [[nodiscard]] ShowConsole& library_show() noexcept { return *library_console_; }
    [[nodiscard]] const ShowConsole& library_show() const noexcept { return *library_console_; }
    /// The show the operator works: the second show while one is open, else
    /// the library show.
    [[nodiscard]] ShowConsole& shown_show() noexcept;
    [[nodiscard]] ShowConsole* libraryShow() noexcept { return library_console_.get(); }
    [[nodiscard]] ShowConsole* shownShow() noexcept { return &shown_show(); }
    /// Open a second show set up by ``setup`` beside the library show, and
    /// show it: previewed only, heard on Listen only, so the library show
    /// keeps its outputs and what is live on them. One open before is closed
    /// first. Null, and nothing opens, while no library is open.
    /// ``fit_out`` gives its console what it has beyond any show's (a
    /// program's schedule) before anything shows it.
    ShowConsole* open_show(std::unique_ptr<IShowSetup> setup,
                           const std::function<void(ShowConsole&)>& fit_out = {});
    /// Close the second show (if one is open) and show the library show.
    void close_show();
    /// The second show; null while none is open.
    [[nodiscard]] ShowConsole* other_show() noexcept;
    /// The show open named ``id`` (``ShowConsole::id``); null for none.
    [[nodiscard]] ShowConsole* find_show(const QString& id) noexcept;
    /// The one clock and Listen device every show's sound plays through.
    [[nodiscard]] audio::AudioEngine& audio() noexcept { return *audio_; }

    [[nodiscard]] bool ready() const noexcept { return ready_; }
    [[nodiscard]] bool readOnly() const noexcept { return open_library_.read_only(); }
    /// Make the open library one nothing is written to (a viewer's): the
    /// database refuses every write on this connection; sync still applies
    /// the others' changes on its own. Undone when another library opens.
    /// Made writable while open, it takes what opening it left unwritten.
    void set_read_only(bool read_only);
    /// Whether this computer only views library ``id``: sync's answer, from
    /// the library's member list. Asked as a library opens, before anything
    /// is written to it, and such a library opens read-only. An empty one
    /// says no.
    using ReadOnlyCheck = std::function<bool(const std::string& id)>;
    void set_read_only_check(ReadOnlyCheck check) { read_only_check_ = std::move(check); }
    [[nodiscard]] const QString& syncOff() const noexcept { return sync_off_; }
    /// Sync could not start, for ``why`` (``sync_is_off``).
    void set_sync_off(const QString& why);
    /// Tell the operator of ``problem`` through ``errorOccurred`` once the
    /// event loop runs, in one message with every other told so before that.
    void tell_at_start(const QString& problem);
    /// Whether anything is live in the library show, on any stack: sync
    /// waits for nothing to be, as it protects the running service. What a
    /// second show plays is a preview, and holds sync back for nothing.
    [[nodiscard]] bool anything_live() const;
    /// Sync wrote the other computers' changes into the ``changed`` records
    /// of the open library, on a connection of its own: read again what
    /// shows them, and nothing else (the songs by record, the other lists by
    /// table), and what is held here only to be written back (the outputs,
    /// the settings), so a later save cannot undo them. What is live stays
    /// as it is until the operator moves on.
    void reload_after_sync(const sync::Changed& changed);
    /// Library files ``paths`` ("<folder>/<name>" under the media folder)
    /// came from another computer, after what names them may have: whatever
    /// was shown or drawn without them is shown again with them, the outputs
    /// too.
    void media_arrived(const std::vector<std::string>& paths);
    /// The library's media files came or went: what waits for them, or plays
    /// them, looks again.
    void files_changed();
    [[nodiscard]] bool remoteEnabled() const noexcept
    {
        return open_library_.machine_settings().remote_enabled;
    }
    [[nodiscard]] int remotePort() const noexcept
    {
        return open_library_.machine_settings().remote_port;
    }
    [[nodiscard]] int defaultRemotePort() const noexcept { return model::k_default_remote_port; }
    /// ``port`` when the remote can use it, else the default (as saving does).
    Q_INVOKABLE int normalizeRemotePort(int port) const noexcept
    {
        return model::normalize_remote_port(port);
    }
    [[nodiscard]] QString remotePin() const
    {
        return QString::fromStdString(open_library_.machine_settings().remote_pin);
    }

    /// The open library's database, settings and media folder (C++ callers).
    [[nodiscard]] OpenLibrary& open_library() noexcept { return open_library_; }
    /// The library show's setup: its outputs, stacks and theme priority, and
    /// the key this computer keeps its own things under.
    [[nodiscard]] LibrarySetup& library_setup() noexcept { return library_setup_; }
    /// What every show draws and plays with.
    [[nodiscard]] LibraryResources& resources() noexcept { return resources_; }
    [[nodiscard]] db::SongRepository* song_repo() noexcept;
    [[nodiscard]] db::ServiceRepository* service_repo() noexcept;
    [[nodiscard]] db::BibleRepository* bible_repo() noexcept;
    [[nodiscard]] db::FreeformRepository* freeform_repo() noexcept;
    [[nodiscard]] db::MediaRepository* media_repo() noexcept;

    // --- Library panels ---
    void refresh_library();

    Q_INVOKABLE QVariantMap saveSongAsFreeform(qint64 song_id, const QString& name);
    /// Snapshot the current browse-selection passage as a Freeform item.
    Q_INVOKABLE QVariantMap saveBibleAsFreeform(int verse_start, int verse_end,
                                               const QString& name);
    /// The images directly in ``folder_ids``, then ``filenames``, as one
    /// Freeform item: a slide for each, as it plays.
    Q_INVOKABLE QVariantMap saveImagesAsFreeform(const QStringList& filenames,
                                                 const QVariantList& folder_ids,
                                                 const QString& name);
    [[nodiscard]] SlideEditSession* slideEdit() noexcept { return slide_edit_.get(); }
    [[nodiscard]] ProgramsController* programs() noexcept { return programs_.get(); }
    [[nodiscard]] TimersController* timers() noexcept { return timers_.get(); }
    [[nodiscard]] SignageMachinesController* signageMachines() noexcept { return signage_machines_.get(); }
    [[nodiscard]] ShowConsole* designedShow() noexcept;

    // --- Signage programs ---
    [[nodiscard]] qint64 openProgramId() const noexcept { return open_program_id_; }
    [[nodiscard]] QString openProgramName() const;
    /// Open signage program ``id`` as the second show and show it: its
    /// outputs, stacks and themes, previewed only, while the library show
    /// plays on. A show open before closes first. Empty when it opened; else
    /// why not.
    Q_INVOKABLE QString openProgram(qint64 id);
    /// Close the program open, and show the library show.
    Q_INVOKABLE void closeProgram();
    [[nodiscard]] const SlideEditSession* slideEdit() const noexcept { return slide_edit_.get(); }
    [[nodiscard]] LibraryController* library() noexcept { return library_.get(); }
    [[nodiscard]] BibleLibraryController* bibles() noexcept { return bibles_.get(); }
    [[nodiscard]] LibraryTabLayout* libraryTabLayout() noexcept { return library_tab_layout_.get(); }
    [[nodiscard]] ControllerLayout* controllerLayout() noexcept { return controller_layout_.get(); }
    [[nodiscard]] MediaController* media() noexcept { return media_.get(); }
    [[nodiscard]] FreeformLibraryController* freeformLibrary() noexcept
    {
        return freeform_library_.get();
    }
    [[nodiscard]] WebLibraryController* webLibrary() noexcept { return web_library_.get(); }
    [[nodiscard]] LiveLibraryController* liveLibrary() noexcept { return live_library_.get(); }
    /// How live sources are received (NDI's by default; the tests their own).
    void set_live_receiver_factory(LiveReceiverFactory factory);
    /// What holds the pointer on a web page worked from the Controller
    /// (main() hands in the windowing system's own; the tests theirs);
    /// without one, it is not held.
    void set_pointer_confinement(std::unique_ptr<PointerConfinement> confinement);
    [[nodiscard]] PointerConfinement* pointer_confinement() noexcept
    {
        return pointer_confinement_.get();
    }
    [[nodiscard]] ProfileController* profiles() noexcept { return profile_ctl_.get(); }
    [[nodiscard]] LibraryRegistryController* libraries() noexcept { return library_reg_.get(); }
    [[nodiscard]] ServiceThumbs* serviceThumbs() noexcept { return service_thumbs_.get(); }
    [[nodiscard]] ToolsController* tools() noexcept { return tools_.get(); }
    [[nodiscard]] AppUpdater* updates() noexcept { return updates_.get(); }
    [[nodiscard]] ReleaseNotes* releaseNotes() noexcept { return release_notes_.get(); }
    [[nodiscard]] FontController* fonts() noexcept { return fonts_.get(); }
    [[nodiscard]] ConvertController* convert() noexcept { return convert_.get(); }
    /// The fonts and measurer every preview draws with (OverlayTextItem).
    [[nodiscard]] PreviewResources& previews() noexcept { return previews_; }
    [[nodiscard]] DownloadController* download() noexcept { return download_.get(); }
    [[nodiscard]] PowerPointController* powerPoint() noexcept { return power_point_.get(); }
    [[nodiscard]] ExportController* exporter() noexcept { return exporter_.get(); }
    [[nodiscard]] FreeformImportController* freeformImport() noexcept { return freeform_import_.get(); }

    /// Where the open library keeps its media and theme assets. Opening a
    /// library sets it; the output windows and the preview cache follow.
    void set_media_root(std::filesystem::path root);
    [[nodiscard]] const std::filesystem::path& media_root() const noexcept
    {
        return open_library_.media_root();
    }

    // --- App settings ---
    /// The organization's name, the CCLI licence number and the theme
    /// priority, with this computer's remote settings (enabled, PIN, port)
    /// and where Listen plays (``listenDevice``, ``listenOff``).
    Q_INVOKABLE QVariantMap getAppSettings();
    /// Persist settings map. Empty return = ok. Where Listen plays changes
    /// at once.
    Q_INVOKABLE QString updateAppSettings(const QVariantMap& fields);
    [[nodiscard]] bool listenOff() const noexcept
    {
        return open_library_.machine_settings().listen_off;
    }
    [[nodiscard]] QVariantList listenDevices() const;
    [[nodiscard]] const QString& listenDeviceName() const noexcept { return listen_device_name_; }
    [[nodiscard]] bool listenPlaying() const noexcept { return listen_playing_; }
    [[nodiscard]] QString listenDeviceKey() const;
    [[nodiscard]] QString ndiTransport() const;
    [[nodiscard]] bool ndiTransportPending() const;
    /// Keep ``transport`` (an ``ndiTransport`` key) as this computer's NDI
    /// transport.
    /// Empty return = ok.
    Q_INVOKABLE QString setNdiTransport(const QString& transport);

    // --- Libraries: whole content collections (own database + media tree) ---
    /// Load the registry rooted at ``data_dir`` and this computer's
    /// settings, opening no library yet. A file of this computer's own that
    /// is there but cannot be read, or is damaged, is told through
    /// ``errorOccurred`` once the event loop runs. ``beside_another``: as
    /// ``OpenLibrary::load_registry``.
    void load_libraries(const std::filesystem::path& data_dir, const QString& beside_another = {});
    /// Open the registry's active library. False when it will not open
    /// (``databaseError`` says why).
    bool open_active_library();
    /// ``load_libraries``, then ``open_active_library``, with nothing between:
    /// for the tests that need no sync. The app makes its sync between the
    /// two (main.cpp), so a library it only views opens read-only.
    bool init_libraries(std::filesystem::path data_dir);

    // --- System ---
    /// Candidate LAN URLs for the web remote. Empty if none.
    QStringList list_remote_candidate_urls(int port = model::k_default_remote_port) const;

signals:
    void readyChanged();
    /// A program opened or closed, or the open one was renamed.
    void openProgramChanged();
    void designedShowChanged();
    void readOnlyChanged();
    void syncOffChanged();
    void appSettingsChanged();
    void shownShowChanged();
    /// ``listenDeviceName`` or ``listenPlaying`` changed.
    void listenChanged();
    /// The sound devices changed, or the device Listen is set to did.
    void listenDevicesChanged();
    /// An entry point failed and has no return value to carry the reason (its
    /// own, or one of its controllers'). The shell shows ``message`` to the
    /// operator; see entry_error.hpp.
    void errorOccurred(const QString& message);

private:
    /// A second show: its setup, the preview-only host it paints to, its
    /// engine and its console, each going before what it borrows.
    struct OtherShow;

    /// What a program's schedule borrows of the library.
    [[nodiscard]] ScheduleController::Sources schedule_sources();

    /// Connect what each controller announces to what follows from it.
    void wire_controllers();
    /// Connect what a show's console announces that reaches past the show,
    /// and give it what it borrows of the library context.
    void wire_show(ShowConsole& show);
    /// Every show open: the library show's console, then the second show's.
    [[nodiscard]] std::vector<ShowConsole*> shows();
    /// Something is live or cued in any show.
    [[nodiscard]] bool anything_live_in_any_show() const;
    /// The Freeform documents live or cued on any stack of any show.
    [[nodiscard]] std::vector<nlohmann::json> live_freeform_documents() const;
    /// Remove the staging files an interrupted copy left in the media root.
    void sweep_import_staging() const;
    /// Tell the operator (``tell_at_start``) of every store of this computer's
    /// own (destinations, console, Audio Mixer, machine.json) whose file is
    /// refused and has not been told of yet (store_problems.hpp).
    void tell_store_problems();
    /// Build ``in``'s slides on the library show's outputs and themes, and save
    /// them (``save_converted``) as ``name``, or ``title`` when it is blank.
    /// Refused while a font they name is on its way (``why_fonts_still_coming``).
    QVariantMap save_built(build::SlideBuildInput in,
                           scene::FreeformConvertOptions opts,
                           const QString& name,
                           const std::string& title);
    /// Save just-converted ``doc`` as a new item once its slides own their
    /// background files. The result's ``id`` is -1 with no
    /// ``error`` while a file is still being copied in; the item is saved
    /// when it is, and anything that went wrong goes to ``errorOccurred``.
    QVariantMap save_converted(freeform::Document doc);
    /// Why ``doc``, laid out just now, cannot be saved yet: a font it names is
    /// on its way, and its words were measured in the stand-in. Empty when it
    /// can.
    [[nodiscard]] QString why_fonts_still_coming(const freeform::Document& doc) const;
    /// Open ``db``, library ``library_id`` (``open_database``).
    bool finish_open_database(db::Database db, const std::string& library_id);
    /// Record why a library failed to open and drop to not-ready, letting go
    /// of whatever of it was attached; returns false.
    bool fail_open_database(const std::exception& ex);
    /// The controllers let go of the open database, it closes, nothing
    /// resolves files against its media folder any more, and nothing of it is
    /// still listed or cached for previews. Not ready after; the caller says
    /// so (``readyChanged``).
    void release_library();
    // --- ILibrarySwitcher ---
    /// Tear down every per-library object so another database can be opened.
    void close_library() override;
    /// Point media/theme roots at ``entry`` and open its database.
    [[nodiscard]] bool open_library(const library::LibraryEntry& entry) override;
    /// Re-read everything a profile switch just rewrote and repaint.
    void apply_profile_switch();
    /// Write what opening the library put right while it was read-only: the
    /// outputs and a profile made active. Failures go to ``errorOccurred``.
    void write_open_repairs();
    /// Give ``show`` what the library sets for every show: the CCLI licence,
    /// the audio files' fades, and its own setup's theme priority and stacks.
    void apply_library_settings(ShowConsole& show);
    /// The open program changed, here or on another computer: show it as it
    /// is now, or close it when it was deleted.
    void reload_program();
    void load_app_settings();
    void apply_app_settings_live(bool rebuild);
    /// Where this computer's settings say Listen plays.
    [[nodiscard]] audio::ListenDevice listen_choice() const;
    /// The sound devices changed (told by ``device_watch_``, on this thread):
    /// what plays on a device and has gone quiet opens it again.
    void on_sound_devices_changed();
    /// Read again where Listen plays now, and say so when it changed. Cheap:
    /// the engine keeps whether its device plays.
    void refresh_listen();

    /// Before the shows, which measure with ``previews_``; the controllers
    /// below borrow both.
    PreviewResources previews_;
    OpenLibrary open_library_;
    /// The library show's setup: the open library's outputs and stacks.
    LibrarySetup library_setup_{open_library_};
    LibraryResources resources_{open_library_, previews_};
    /// Every show's sound. Before the shows, whose mixers it runs.
    std::unique_ptr<audio::AudioEngine> audio_;
    /// Tells this object of every change on its own thread: it goes first.
    std::unique_ptr<audio::DeviceWatch> device_watch_;
    std::unique_ptr<ToolsController> tools_;
    std::unique_ptr<AppUpdater> updates_;
    std::unique_ptr<ReleaseNotes> release_notes_;
    std::unique_ptr<FontController> fonts_;
    /// The library show's session and players. Before the library tabs: the
    /// Freeform tiles are drawn for its outputs.
    std::unique_ptr<ShowEngine> library_engine_;
    std::unique_ptr<LibraryController> library_;
    std::unique_ptr<BibleLibraryController> bibles_;
    std::unique_ptr<LibraryTabLayout> library_tab_layout_;
    std::unique_ptr<ControllerLayout> controller_layout_;
    std::unique_ptr<MediaController> media_;
    /// Copies background themes into Freeform slides.
    std::unique_ptr<BackgroundThemeCopier> bg_copier_;
    std::unique_ptr<FreeformLibraryController> freeform_library_;
    std::unique_ptr<WebLibraryController> web_library_;
    std::unique_ptr<LiveLibraryController> live_library_;
    /// After the library tabs, which make what it plays and adds.
    std::unique_ptr<ShowConsole> library_console_;
    std::unique_ptr<PointerConfinement> pointer_confinement_;
    /// After the Freeform library, which stores the documents it edits, and
    /// the library show, whose themes it designs.
    std::unique_ptr<SlideEditSession> slide_edit_;
    std::unique_ptr<ProfileController> profile_ctl_;
    std::unique_ptr<LibraryRegistryController> library_reg_;
    std::unique_ptr<ServiceThumbs> service_thumbs_;
    /// After the tools and the media library it converts into.
    std::unique_ptr<ConvertController> convert_;
    std::unique_ptr<DownloadController> download_;
    std::unique_ptr<PowerPointController> power_point_;
    /// It reads from the library controllers above, and its worker stops
    /// before any of them goes.
    std::unique_ptr<ExportController> exporter_;
    std::unique_ptr<FreeformImportController> freeform_import_;
    std::unique_ptr<ProgramsController> programs_;
    std::unique_ptr<SignageMachinesController> signage_machines_;
    std::unique_ptr<TimersController> timers_;
    /// Last: it borrows everything above.
    std::unique_ptr<OtherShow> other_;

    bool ready_ = false;
    ReadOnlyCheck read_only_check_;
    QString sync_off_;
    /// Not told yet (``tell_at_start``).
    QStringList start_problems_;
    /// How many second shows have opened: each is named by its count.
    int shows_opened_ = 0;
    /// The program the second show is; -1 for none.
    std::int64_t open_program_id_ = -1;
    /// main() asked for a Listen device (``start_listen_device``). Until it
    /// does the mixer keeps to its timer and opens no device, whatever the
    /// settings say.
    bool listen_on_device_ = false;
    QString listen_device_name_;
    bool listen_playing_ = false;
};

} // namespace seventhslide::app
