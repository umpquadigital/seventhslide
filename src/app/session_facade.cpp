// SessionFacade: construction, the shows, the open library, and application
// settings.
//
// The class is declared in session_facade.hpp. This file holds the object's
// own lifetime and wiring, opening and closing the second show, opening and
// switching libraries, applying a style profile switch (ProfileController
// keeps the profiles), and app settings; saving songs and
// passages as Freeform items is session_facade_freeform_convert.cpp.

#include "session_facade.hpp"

#include "background_theme_copier.hpp"
#include "bible_library_controller.hpp"

#include "font_controller.hpp"

#include "entry_error.hpp"
#include "refusals.hpp"
#include "slide_edit_session.hpp"
#include "freeform_library_controller.hpp"
#include "library_controller.hpp"
#include "lan_addresses.hpp"
#include "library_registry_controller.hpp"
#include "library_tab_layout.hpp"
#include "controller_layout.hpp"
#include "media_controller.hpp"
#include "mixer_controller.hpp"
#include "tools_controller.hpp"
#include "app_updater.hpp"
#include "release_notes.hpp"
#include "convert_controller.hpp"
#include "download_controller.hpp"
#include "powerpoint_controller.hpp"
#include "export_controller.hpp"
#include "freeform_import_controller.hpp"
#include "programs_controller.hpp"
#include "signage_machines_controller.hpp"
#include "signage_setup.hpp"
#include "media_thumb_cache.hpp"
#include "theme_thumb_cache.hpp"
#include "output_settings_controller.hpp"
#include "pointer_confinement.hpp"
#include "profile_controller.hpp"
#include "qvariant_json.hpp"
#include "rundown_controller.hpp"
#include "schedule_controller.hpp"
#include "service_thumbs.hpp"
#include "show_engine.hpp"
#include "stack_controller.hpp"
#include "store_problems.hpp"
#include "theme_controller.hpp"
#include "timers_controller.hpp"
#include "web_library_controller.hpp"
#include "live_library_controller.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/device_watch.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/platform/paths.hpp>
#include <seventhslide/platform/tools.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/sync/changed.hpp>
#include <seventhslide/theme/theme_library.hpp>
#include <seventhslide/util/atomic_file.hpp>

#include <QCoreApplication>
#include <QMetaObject>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>

#include <filesystem>
#include <optional>
#include <type_traits>
#include <string>
#include <algorithm>
#include <string_view>
#include <initializer_list>
#include <iterator>
#include <map>
#include <vector>
#include <utility>

namespace seventhslide::app {

struct SessionFacade::OtherShow {
    std::unique_ptr<IShowSetup> setup;
    /// Its outputs are previewed only: a screen or device stays the library
    /// show's.
    render::OutputWindowHost host{render::OutputWindowHost::Kind::PreviewOnly};
    ShowEngine engine;
    ShowConsole console;

    OtherShow(QString id,
              std::unique_ptr<IShowSetup> kept,
              LibraryResources& resources,
              audio::AudioEngine& audio,
              LibraryTabs tabs,
              OpenLibrary& library)
        : setup(std::move(kept))
        , engine(resources, *setup, audio, ShowEngine::Sound::ListenOnly)
        , console(std::move(id), engine, tabs, library)
    {
    }
};

SessionFacade::SessionFacade(QObject* parent)
    : QObject(parent)
    , audio_(std::make_unique<audio::AudioEngine>())
    , tools_(std::make_unique<ToolsController>(
          platform::ToolSearch::from(platform::Paths{},
                                     QCoreApplication::applicationDirPath().toStdString()),
          this))
    , updates_(std::make_unique<AppUpdater>(this))
    , release_notes_(std::make_unique<ReleaseNotes>(this))
    , fonts_(std::make_unique<FontController>(open_library_, previews_, this))
    , library_engine_(std::make_unique<ShowEngine>(resources_, library_setup_, *audio_,
                                                   ShowEngine::Sound::Outputs, this))
    , library_(std::make_unique<LibraryController>(this))
    , bibles_(std::make_unique<BibleLibraryController>(this))
    , library_tab_layout_(std::make_unique<LibraryTabLayout>(this))
    , controller_layout_(std::make_unique<ControllerLayout>(this))
    , media_(std::make_unique<MediaController>(open_library_, this))
    , freeform_library_(std::make_unique<FreeformLibraryController>(
          open_library_, library_engine_->session(), previews_,
          [this] { return live_freeform_documents(); }, this))
    , web_library_(std::make_unique<WebLibraryController>(open_library_, this))
    , live_library_(std::make_unique<LiveLibraryController>(open_library_, this))
    , library_console_(std::make_unique<ShowConsole>(
          QString::fromLatin1(ShowConsole::k_library_id), *library_engine_,
          LibraryTabs{*library_, *bibles_, *freeform_library_, *media_, *web_library_,
                      *live_library_},
          open_library_, this))
    , slide_edit_(std::make_unique<SlideEditSession>(library_engine_->session(), previews_,
                                                     *freeform_library_,
                                                     *library_console_->themes(), this))
    , profile_ctl_(std::make_unique<ProfileController>(open_library_, this))
    , library_reg_(std::make_unique<LibraryRegistryController>(open_library_, *this, this))
    , service_thumbs_(std::make_unique<ServiceThumbs>(library_engine_->session(), *library_, open_library_,
                                                      previews_, this))
    , convert_(std::make_unique<ConvertController>(*tools_, open_library_, *media_, this))
    , download_(std::make_unique<DownloadController>(*tools_, open_library_, *media_, this))
    , power_point_(std::make_unique<PowerPointController>(*tools_, open_library_, *media_, this))
    , exporter_(std::make_unique<ExportController>(library_engine_->session(), previews_,
                                                   open_library_, *library_, *bibles_,
                                                   *freeform_library_, *media_, this))
    , freeform_import_(std::make_unique<FreeformImportController>(
          library_engine_->session(), open_library_, *freeform_library_, *media_, *fonts_,
          *library_, this))
    , programs_(std::make_unique<ProgramsController>(open_library_, this))
    , signage_machines_(std::make_unique<SignageMachinesController>(open_library_, this))
    , timers_(std::make_unique<TimersController>(open_library_, this))
{
    // The shipped Bibles' calls the sync code makes on the library reach
    // the Bibles.
    library_->set_bibles(bibles_.get());
    bg_copier_ = std::make_unique<BackgroundThemeCopier>(library_engine_->session(), open_library_,
                                                         *media_, this);
    slide_edit_->set_background_copier(bg_copier_.get());
    slide_edit_->set_media(media_.get());
    live_library_->set_receiver_factory(resources_.live_receiver_factory());
    live_library_->set_live_sources(library_console_->live_sources());
    // Until main() asks for a device, the shows' sound keeps time on a timer.
    audio_->start_timer();
    wire_controllers();
}

SessionFacade::~SessionFacade()
{
    // Its thread tells this object of changes: it stops first, and the
    // output host, which outlives this, lets go of it.
    if (auto* host = library_engine_->output_host(); host != nullptr) {
        host->set_device_watch(nullptr);
    }
    device_watch_.reset();
    // A copy still coming in has nowhere to land.
    slide_edit_->set_background_copier(nullptr);
    // The clock stops before the players it reads are taken down.
    audio_->stop();
    // The second show borrows the library context, and goes first.
    other_.reset();
}

void SessionFacade::start_listen_device()
{
    listen_on_device_ = true;
    const auto listen = listen_choice();
    if (audio_->start(listen)) {
        qInfo("SeventhSlide: Listen plays on %s", audio_->device_name().c_str());
    } else if (listen.off) {
        qInfo("SeventhSlide: Listen is off; the mixer runs on its timer");
    } else {
        qWarning("SeventhSlide: no sound device opened; the mixer runs on its timer");
    }
    // A device unplugged, or whose sound server has gone, stops asking
    // without a word: the engine notices, and this reads it every second.
    auto* poll = new QTimer(this);
    connect(poll, &QTimer::timeout, this, &SessionFacade::refresh_listen);
    poll->start(1000);
    refresh_listen();
}

void SessionFacade::watch_sound_devices(std::unique_ptr<audio::DeviceWatch> watch)
{
    // The one before stops before the next is kept.
    auto* host = library_engine_->output_host();
    if (host != nullptr) {
        host->set_device_watch(nullptr);
    }
    device_watch_.reset();
    device_watch_ = std::move(watch);
    if (!device_watch_) {
        return;
    }
    // The sound-device destinations are named and found by what it lists.
    if (host != nullptr) {
        host->set_device_watch(device_watch_.get());
    }
    // Told on the watch's thread, so passed to this one. The watch goes
    // before this object does, so nothing is posted to it once gone.
    device_watch_->set_on_change([this] {
        QMetaObject::invokeMethod(this, [this] { on_sound_devices_changed(); },
                                  Qt::QueuedConnection);
    });
    // A first listing done before the call was set is not told.
    if (device_watch_->generation() != 0) {
        on_sound_devices_changed();
    }
}

void SessionFacade::on_sound_devices_changed()
{
    // A device plugged back in, or its sound server back, plays again. Off,
    // or before main() asked for a device, the engine opens none.
    if (listen_on_device_) {
        audio_->retry_listen_device();
    }
    // And so do the destinations' sound devices.
    if (auto* host = library_engine_->output_host(); host != nullptr) {
        host->retry_sounds();
    }
    refresh_listen();
    emit listenDevicesChanged();
}

void SessionFacade::refresh_listen()
{
    const bool playing = audio_->listen_playing();
    const QString name = playing ? QString::fromStdString(audio_->device_name()) : QString();
    if (playing == listen_playing_ && name == listen_device_name_) {
        return;
    }
    listen_playing_ = playing;
    listen_device_name_ = name;
    emit listenChanged();
}

QString SessionFacade::listenDeviceKey() const
{
    const auto listen = listen_choice();
    if (listen.off) {
        return {};
    }
    if (!listen.key.empty() || !device_watch_) {
        return QString::fromStdString(listen.key);
    }
    for (const auto& device : device_watch_->devices()) {
        if (device.is_default) {
            return QString::fromStdString(device.id);
        }
    }
    return {};
}

audio::ListenDevice SessionFacade::listen_choice() const
{
    const auto& settings = open_library_.machine_settings();
    return {.off = settings.listen_off, .key = settings.listen_device};
}

QVariantList SessionFacade::listenDevices() const
{
    const auto row = [](const QString& key, const QString& label) {
        return QVariantMap{{QStringLiteral("key"), key}, {QStringLiteral("label"), label}};
    };
    QVariantList rows{row({}, tr("System default"))};
    const auto& settings = open_library_.machine_settings();
    const auto& chosen = settings.listen_device;
    bool found = chosen.empty();
    if (device_watch_) {
        for (const auto& device : device_watch_->devices()) {
            const auto& name = device.name.empty() ? device.id : device.name;
            rows.append(row(QString::fromStdString(device.id), QString::fromStdString(name)));
            found = found || device.id == chosen;
        }
    }
    // Kept as chosen, and silent until it is back.
    if (!found) {
        const auto& name = settings.listen_device_name.empty() ? chosen : settings.listen_device_name;
        rows.append(row(QString::fromStdString(chosen),
                        tr("%1 (not connected)").arg(QString::fromStdString(name))));
    }
    auto off = row({}, tr("Off"));
    off.insert(QStringLiteral("off"), true);
    rows.append(off);
    return rows;
}

db::SongRepository* SessionFacade::song_repo() noexcept
{
    return library_->song_repo();
}

db::ServiceRepository* SessionFacade::service_repo() noexcept
{
    return library_->service_repo();
}

db::BibleRepository* SessionFacade::bible_repo() noexcept
{
    return bibles_->bible_repo();
}

db::FreeformRepository* SessionFacade::freeform_repo() noexcept
{
    return freeform_library_->repo();
}

db::MediaRepository* SessionFacade::media_repo() noexcept
{
    return media_->media_repo();
}

ShowConsole& SessionFacade::shown_show() noexcept
{
    return other_ ? other_->console : *library_console_;
}

ShowConsole* SessionFacade::other_show() noexcept
{
    return other_ ? &other_->console : nullptr;
}

ShowConsole* SessionFacade::find_show(const QString& id) noexcept
{
    for (auto* show : shows()) {
        if (show->id() == id) {
            return show;
        }
    }
    return nullptr;
}

std::vector<ShowConsole*> SessionFacade::shows()
{
    std::vector<ShowConsole*> out{library_console_.get()};
    if (other_) {
        out.push_back(&other_->console);
    }
    return out;
}

bool SessionFacade::anything_live_in_any_show() const
{
    return library_engine_->anything_live() || (other_ && other_->engine.anything_live());
}

std::vector<nlohmann::json> SessionFacade::live_freeform_documents() const
{
    auto documents = library_engine_->live_freeform_documents();
    if (other_) {
        auto more = other_->engine.live_freeform_documents();
        documents.insert(documents.end(), std::make_move_iterator(more.begin()),
                         std::make_move_iterator(more.end()));
    }
    return documents;
}

ShowConsole* SessionFacade::open_show(std::unique_ptr<IShowSetup> setup,
                                      const std::function<void(ShowConsole&)>& fit_out)
{
    if (!ready_ || setup == nullptr) {
        return nullptr;
    }
    close_show();
    // Built whole before it is the show open: one that fails part-way is
    // never anyone's. Each its own name, so nothing cached for one is taken
    // for the next.
    auto opening = std::make_unique<OtherShow>(
        QStringLiteral("show-%1").arg(++shows_opened_), std::move(setup), resources_, *audio_,
        LibraryTabs{*library_, *bibles_, *freeform_library_, *media_, *web_library_,
                    *live_library_},
        open_library_);
    auto& show = opening->console;
    wire_show(show);
    show.set_output_host(&opening->host);
    show.engine().set_clock_timers(timers_->snapshot());
    show.session().set_outputs(opening->setup->load_outputs());
    show.load_outputs_off();
    apply_library_settings(show);
    show.mixer()->open(opening->setup.get());
    if (fit_out) {
        fit_out(show);
    }
    other_ = std::move(opening);
    show.after_mutation(true);
    emit shownShowChanged();
    return &show;
}

void SessionFacade::close_show()
{
    if (!other_) {
        return;
    }
    // A theme of its open in the designer goes with it.
    slide_edit_->let_go_of(*other_->console.themes());
    other_->console.mixer()->close();
    other_->engine.clear();
    // What shows it lets go of it before it goes: the library show is shown
    // from here on.
    auto closing = std::move(other_);
    const bool was_program = std::exchange(open_program_id_, -1) >= 0;
    live_library_->set_signage(false);
    emit shownShowChanged();
    if (was_program) {
        emit openProgramChanged();
    }
    emit designedShowChanged();
    closing.reset();
    // A font may have waited only on what it had live.
    fonts_->retry_waiting();
}

ShowConsole* SessionFacade::designedShow() noexcept
{
    for (auto* show : shows()) {
        if (show->themes() == slide_edit_->themes()) {
            return show;
        }
    }
    return library_console_.get();
}

QString SessionFacade::openProgramName() const
{
    return open_program_id_ >= 0
               ? programs_->program(open_program_id_).value(QStringLiteral("name")).toString()
               : QString();
}

QString SessionFacade::openProgram(qint64 id)
try {
    if (!ready_) {
        return refusal::no_library();
    }
    if (other_ && open_program_id_ == id) {
        return {};
    }
    const auto program = db::SignageRepository(*open_library_.database()).program_settings(id);
    if (!program) {
        return refusal::program_gone();
    }
    const auto with_schedule = [this, id](ShowConsole& show) {
        show.open_schedule(id, schedule_sources()).open();
    };
    if (open_show(std::make_unique<SignageSetup>(open_library_, id, program->uid), with_schedule)
        == nullptr) {
        return tr("The program could not be opened.");
    }
    open_program_id_ = id;
    live_library_->set_signage(true);
    emit openProgramChanged();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

void SessionFacade::closeProgram()
{
    if (open_program_id_ >= 0) {
        close_show();
    }
}

void SessionFacade::reload_program()
{
    if (open_program_id_ < 0 || !other_) {
        return;
    }
    if (programs_->program(open_program_id_).isEmpty()) {
        // Deleted on another computer.
        close_show();
        return;
    }
    auto& show = other_->console;
    apply_library_settings(show);
    show.reload_outputs();
    show.mixer()->reload();
    if (auto* schedule = show.schedule()) {
        schedule->program_changed();
    }
    show.after_mutation(true);
    emit openProgramChanged();
}

void SessionFacade::apply_library_settings(ShowConsole& show)
{
    auto& session = show.session();
    session.set_ccli_licence_number(open_library_.settings().ccli_licence_number);
    session.set_theme_priority(show.engine().setup().theme_priority());
    session.set_audio_file_fades(media_->audio_file_fades());
    show.stacks()->apply_settings();
}

ScheduleController::Sources SessionFacade::schedule_sources()
{
    return {
        open_library_,
        *freeform_library_,
        [this] { return library_engine_->session().outputs(); },
        [this](const std::string& family) { return fonts_->files_not_here(family).empty(); },
    };
}

void SessionFacade::wire_show(ShowConsole& show)
{
    connect(&show, &ShowConsole::errorOccurred, this, &SessionFacade::errorOccurred);
    show.set_pointer_confinement(pointer_confinement_.get());
    // A theme sharing a background still on its way waits for it, rather
    // than share it for good.
    show.themes()->set_on_its_way([this](const std::string& path) { return media_->on_its_way(path); });
    // A font waiting for nothing to be live tries again whenever that may
    // have changed, in any show.
    connect(&show, &ShowConsole::sessionChanged, fonts_.get(), &FontController::retry_waiting);
    // This computer's Fade is every show's.
    connect(show.stacks(), &StackController::takeFadeEdited, this, [this, &show] {
        for (auto* other : shows()) {
            if (other != &show) {
                other->stacks()->take_fade_edited_elsewhere();
            }
        }
    });
    // The editor's slide backdrops are theme renders of the show it designs,
    // and any show's theme can be designed.
    connect(show.themes(), &ThemeController::libraryChanged, slide_edit_.get(),
            [this, themes = show.themes()] {
                if (slide_edit_->themes() == themes) {
                    slide_edit_->on_theme_library_changed();
                }
            });
    show.themes()->add_designer(slide_edit_.get());
    // The Freeform tiles are drawn for the library show's outputs.
    if (&show == library_console_.get()) {
        connect(show.themes(), &ThemeController::libraryChanged, freeform_library_.get(),
                &FreeformLibraryController::rebuild_browser);
        connect(show.outputSettings(), &OutputSettingsController::outputsEdited,
                freeform_library_.get(), &FreeformLibraryController::rebuild_browser);
        connect(show.stacks(), &StackController::appSettingsChanged, this,
                &SessionFacade::appSettingsChanged);
    }
}

// The controllers know nothing of each other or of this object: each says
// what changed, and a show's console decides what follows within the show.
// This is the one place that decides what follows across them.
void SessionFacade::wire_controllers()
{
    connect(profile_ctl_.get(), &ProfileController::profileSwitched, this,
            &SessionFacade::apply_profile_switch);

    // One place for the shell to hear about failures that have no return value.
    const auto report_errors = [this](auto& controller) {
        using Controller = std::remove_reference_t<decltype(controller)>;
        connect(&controller, &Controller::errorOccurred, this, &SessionFacade::errorOccurred);
    };
    report_errors(*library_);
    report_errors(*bibles_);
    report_errors(*media_);
    report_errors(*programs_);
    report_errors(*signage_machines_);
    report_errors(*timers_);
    connect(slide_edit_.get(), &SlideEditSession::documentChanged, this,
            &SessionFacade::designedShowChanged);
    // What a machine was sent is listed by its program.
    connect(programs_.get(), &ProgramsController::programsChanged, signage_machines_.get(),
            &SignageMachinesController::refresh);
    connect(programs_.get(), &ProgramsController::deleted, this, [this](const QString& uid, bool auto_send) {
        if (auto_send) {
            signage_machines_->stop_deleted(uid);
        }
    });
    // The program open goes before it is deleted.
    connect(programs_.get(), &ProgramsController::deleting, this, [this](qint64 id) {
        if (id == open_program_id_) {
            close_show();
        }
    });
    // The program open follows its name, the time zone its schedule's times
    // are read in, and its themes' own copies of their backgrounds.
    connect(programs_.get(), &ProgramsController::programEdited, this, [this](qint64 id) {
        if (id == open_program_id_) {
            reload_program();
        }
    });
    programs_->set_still_coming([this](const std::string& path) { return media_->on_its_way(path); });
    report_errors(*freeform_library_);
    report_errors(*web_library_);
    report_errors(*live_library_);
    report_errors(*slide_edit_);
    report_errors(*library_reg_);
    report_errors(*fonts_);
    wire_show(*library_console_);

    // Opening another library replaces its profiles, and the media caches
    // let go of the outgoing library's files.
    connect(library_reg_.get(), &LibraryRegistryController::profilesChanged, profile_ctl_.get(),
            &ProfileController::profilesChanged);
    connect(library_reg_.get(), &LibraryRegistryController::libraryRemoved, timers_.get(),
            &TimersController::library_removed);
    // Every show's clocks read the library's timers, and so does the editor.
    const auto show_timers = [this] {
        const auto timers = timers_->snapshot();
        for (auto* show : shows()) {
            show->engine().set_clock_timers(timers);
        }
        slide_edit_->objects()->set_timers(timers);
    };
    connect(timers_.get(), &TimersController::timersChanged, this, show_timers);
    connect(timers_.get(), &TimersController::runChanged, this, show_timers);
    // The library tabs touch no show. What changes in the library that a
    // show holds a copy of, or plays, reaches the shows from here.
    // A service made in the library opens in the library show.
    auto* rundown = library_console_->rundown();
    connect(library_.get(), &LibraryController::serviceCreated, this,
            [rundown](qint64 service_id) { (void)rundown->openService(service_id); });
    // Any show's rundown may have a service open: each follows its own.
    connect(library_.get(), &LibraryController::serviceChanged, this, [this](qint64 service_id) {
        for (auto* show : shows()) {
            show->rundown()->service_changed(service_id);
        }
    });
    connect(library_.get(), &LibraryController::serviceDateChanged, this, [this, rundown](qint64 service_id) {
        if (rundown->service_id() == service_id) {
            timers_->follow_service(service_id);
        }
    });
    connect(library_.get(), &LibraryController::timersChanged, timers_.get(), &TimersController::refresh);
    // A service imported may bring its own.
    connect(freeform_import_.get(), &FreeformImportController::importFinished, timers_.get(),
            &TimersController::refresh);
    connect(library_.get(), &LibraryController::serviceDeleted, this, [this](qint64 service_id) {
        for (auto* show : shows()) {
            show->rundown()->service_deleted(service_id);
        }
        // Its own timers went with it.
        timers_->refresh();
    });
    connect(rundown, &RundownController::serviceOpened, this, [this, rundown] {
        library_->set_open_service(rundown->service_id());
        timers_->follow_service(rundown->service_id());
    });
    connect(media_.get(), &MediaController::audioFileFadesChanged, this, [this] {
        for (auto* show : shows()) {
            show->session().set_audio_file_fades(media_->audio_file_fades());
        }
    });
    connect(media_.get(), &MediaController::filesReplaced, this, [this] {
        for (auto* show : shows()) {
            (void)show->rundown()->reload();
        }
    });
    connect(media_.get(), &MediaController::filesRemoved, this, &SessionFacade::files_changed);
    connect(freeform_library_.get(), &FreeformLibraryController::documentSaved, this,
            [this](qint64 freeform_id, const freeform::Document& stored) {
                // What shows the item live shows what was stored, in place.
                const auto content = FreeformLibraryController::live_content(freeform_id, stored);
                for (auto* show : shows()) {
                    if (show->session().refresh_freeform(content)) {
                        show->after_mutation(true);
                    }
                }
            });
    connect(library_reg_.get(), &LibraryRegistryController::librarySwitching, media_.get(),
            &MediaController::on_library_switched);
    // A font changing under text moves it, so that waits until nothing is
    // live in any show: fonts are the whole program's.
    fonts_->set_may_write([this] { return !open_library_.read_only(); });
    bibles_->set_may_write([this] { return !open_library_.read_only(); });
    fonts_->set_may_reload([this] { return !anything_live_in_any_show(); });
    // Removing a font still coming says so.
    fonts_->set_on_its_way([this](const std::string& path) { return media_->on_its_way(path); });
    // The themes' revision and the Freeform tiles follow library_changed.
    connect(fonts_.get(), &FontController::fontsReloaded, this, [this] {
        for (auto* show : shows()) {
            show->session().rebuild();
            show->themes()->library_changed();
            show->after_mutation(true);
        }
    });
}

void SessionFacade::set_audience_outputs_enabled(bool on)
{
    library_console_->set_audience_outputs_enabled(on);
}

void SessionFacade::set_web_renderer_factory(WebRendererFactory factory)
{
    web_library_->set_renderer_factory(factory);
    resources_.set_web_renderer_factory(std::move(factory));
    for (auto* show : shows()) {
        show->engine().follow_factories();
    }
}

void SessionFacade::set_live_receiver_factory(LiveReceiverFactory factory)
{
    live_library_->set_receiver_factory(factory);
    resources_.set_live_receiver_factory(std::move(factory));
    for (auto* show : shows()) {
        show->engine().follow_factories();
    }
}

void SessionFacade::set_pointer_confinement(std::unique_ptr<PointerConfinement> confinement)
{
    pointer_confinement_ = std::move(confinement);
    for (auto* show : shows()) {
        show->set_pointer_confinement(pointer_confinement_.get());
    }
}

void SessionFacade::set_output_host(render::OutputWindowHost* host)
{
    auto& show = *library_console_;
    auto* before = show.engine().output_host();
    if (before == host) {
        return;
    }
    if (before != nullptr) {
        before->set_device_watch(nullptr);
    }
    show.set_output_host(host);
    if (host == nullptr) {
        return;
    }
    host->set_device_watch(device_watch_.get());
    if (ready_) {
        show.load_output_destinations();
    }
    if (!ready_ || !show.restore_output_windows()) {
        show.sync_output_host_state();
    }
}

void SessionFacade::set_outputs(std::vector<model::OutputConfig> outputs)
{
    library_engine_->session().set_outputs(std::move(outputs));
    ready_ = true;
    library_console_->after_mutation(true);
    emit readyChanged();
}

bool SessionFacade::open_database(const std::filesystem::path& path, const std::string& library_id)
{
    try {
        auto db = db::Database::open_file(path);
        // The media root is live before the database is: finish_open_database
        // rebuilds the browsers, which resolve thumbnails against it. One
        // spelling of the library layout - see seventhslide::library.
        set_media_root(library::media_root(path.parent_path()));
        sweep_import_staging();
        return finish_open_database(std::move(db), library_id);
    } catch (const std::exception& ex) {
        return fail_open_database(ex);
    }
}

bool SessionFacade::open_memory_database()
{
    try {
        auto db = db::Database::open_memory();
        return finish_open_database(std::move(db), {});
    } catch (const std::exception& ex) {
        return fail_open_database(ex);
    }
}

bool SessionFacade::fail_open_database(const std::exception& ex)
{
    // The schema check may have passed, the repositories attached and the
    // lists filled before the failure; and the media folder is set before the
    // database opens.
    release_library();
    open_library_.set_last_error(report_entry_error("open library", ex));
    emit readyChanged();
    return false;
}

bool SessionFacade::finish_open_database(db::Database db, const std::string& library_id)
{
    bool made_now = false;
    try {
        made_now = db::ensure_schema(db);
    } catch (const std::exception& ex) {
        return fail_open_database(ex);
    }
    open_library_.set_last_error({});

    auto& database = open_library_.open(std::move(db));
    // What this computer keeps for it is kept under the library opening,
    // not the active one, which a switch may be changing. One opened without
    // its entry (tests) is taken as the active one.
    const auto* registry = open_library_.registry();
    library_setup_.set_store_key(
        !library_id.empty() || registry == nullptr ? library_id : registry->active_id());
    // Before anything is written to it: a library this computer only views
    // takes no write, the repairs below included.
    if (!library_id.empty() && read_only_check_ && read_only_check_(library_id)) {
        set_read_only(true);
    }
    fonts_->library_opened();
    library_->attach(database);
    bibles_->attach(database);
    media_->attach(database);
    freeform_library_->attach(database);
    web_library_->attach(database);
    // Files brought into a Freeform item and never saved in it, or left by
    // items and service rows since deleted.
    freeform_library_->prune_own_media();
    media_->prune_hidden_files();

    // Outputs first: the profile service keys its first snapshot by output id.
    auto& show = *library_console_;
    show.session().set_outputs(library_setup_.load_outputs(made_now));
    show.load_outputs_off();
    open_library_.start_profiles(*song_repo(), show.session().outputs());

    ready_ = true;
    load_app_settings();
    library_->refresh_services();
    refresh_library();
    programs_->refresh();
    signage_machines_->refresh();
    timers_->library_opened(library_setup_.store_key());
    // The stacks and outputs are the library's now. A database opened with no
    // registry (tests) has no key, and its mixer is not kept.
    show.mixer()->open(&library_setup_);
    show.after_mutation(true);
    show.load_output_destinations();
    show.restore_output_windows();
    emit readyChanged();
    return true;
}

namespace {

[[nodiscard]] render::NdiTransport render_transport(model::NdiTransport transport)
{
    switch (transport) {
    case model::NdiTransport::ReliableUdp:
        return render::NdiTransport::ReliableUdp;
    case model::NdiTransport::Udp:
        return render::NdiTransport::Udp;
    case model::NdiTransport::MultiTcp:
        return render::NdiTransport::MultiTcp;
    case model::NdiTransport::SingleTcp:
        return render::NdiTransport::SingleTcp;
    case model::NdiTransport::Automatic:
        break;
    }
    return render::NdiTransport::Automatic;
}

/// Hand the NDI runtime this computer's transport before anything loads it.
void apply_ndi_transport(const OpenLibrary& library)
{
    const auto* store = library.machine_store();
    if (store == nullptr) {
        return;
    }
    render::ndi_set_transport(
        render_transport(library.machine_settings().ndi_transport),
        QString::fromStdString((store->file().parent_path() / "ndi").string()));
}

}  // namespace

void SessionFacade::load_libraries(const std::filesystem::path& data_dir, const QString& beside_another)
{
    open_library_.load_registry(data_dir, beside_another.toStdString());
    apply_ndi_transport(open_library_);
    tell_store_problems();
}

void SessionFacade::tell_store_problems()
{
    const auto add = [&](const auto* store) {
        if (store == nullptr) {
            return;
        }
        if (auto problem = store_problem_to_tell(*store)) {
            tell_at_start(*problem);
        }
    };
    add(open_library_.destination_store());
    add(open_library_.console_store());
    add(open_library_.audio_mix_store());
    add(open_library_.timer_run_store());
    add(open_library_.machine_store());
}

void SessionFacade::tell_at_start(const QString& problem)
{
    start_problems_.append(problem);
    if (start_problems_.size() > 1) {
        return;
    }
    // In one message, as the window shows one at a time; and once the event
    // loop runs, as at the start nothing listens yet (main loads the window
    // after the libraries).
    QMetaObject::invokeMethod(
        this,
        [this]() { emit errorOccurred(std::exchange(start_problems_, {}).join(QStringLiteral("\n\n"))); },
        Qt::QueuedConnection);
}

void SessionFacade::set_sync_off(const QString& why)
{
    if (sync_off_ != why) {
        sync_off_ = why;
        emit syncOffChanged();
    }
}

bool SessionFacade::init_libraries(std::filesystem::path data_dir)
{
    load_libraries(data_dir);
    return open_active_library();
}

bool SessionFacade::open_active_library()
{
    const auto* registry = open_library_.registry();
    const auto* entry = registry->active();
    if (entry == nullptr) {
        // Only a refused list leaves none active: ensure_default makes one
        // otherwise.
        open_library_.set_last_error(QString::fromStdString(registry->load_error()));
        library_reg_->refresh();
        return false;
    }
    const bool ok = open_library(*entry);
    library_reg_->refresh();
    profile_ctl_->refresh();
    return ok;
}

bool SessionFacade::open_library(const library::LibraryEntry& entry)
{
    std::error_code ec;
    std::filesystem::create_directories(entry.media_root(), ec);
    return open_database(entry.database_file(), entry.id);
}

void SessionFacade::close_library()
{
    if (!open_library_.is_open()) {
        return;
    }
    // Its own writes, from here on, would wait for a shipped Bible's.
    bibles_->stop_taking_bibles();
    // A desktop window moved a moment ago is saved with this library's
    // destinations, before another's are loaded over them.
    if (auto* host = library_engine_->output_host(); host != nullptr) {
        host->flush_edits();
    }
    // Thumbnail warmers and background copies write into this library's
    // media folder. (Media imports stop when the library detaches.)
    media_->cancel_thumb_warmers();
    library_console_->themes()->cancel_asset_copies();
    // Conversions, downloads and PowerPoint imports write there too, and
    // exports read its pictures and media files.
    tools_->jobs().cancel_all();
    exporter_->cancel_exports();
    freeform_import_->library_closing();
    programs_->library_closing();
    library_console_->mixer()->close();

    slide_edit_->cancel();

    // A second show plays the library's files, and is the library's.
    close_show();
    // Drop live content first - mpv still holds files under the outgoing media root.
    library_console_->rundown()->clear();
    library_engine_->clear();

    release_library();
    emit readyChanged();
}

void SessionFacade::release_library()
{
    const bool was_read_only = open_library_.read_only();
    // Its rows are the closing database's.
    close_show();
    library_console_->rundown()->clear();
    timers_->library_closing();
    open_library_.stop_profiles();
    bibles_->detach();
    library_->detach();
    media_->detach();
    freeform_library_->detach();
    web_library_->detach();
    open_library_.close();
    set_media_root({});
    fonts_->library_closed();

    library_console_->themes()->clear_previews();
    previews_.clear_image_cache();

    // Repositories are null now, so the refreshes empty their models.
    library_->refresh_services();
    refresh_library();
    programs_->refresh();
    signage_machines_->refresh();
    emit bibles_->bibleBrowseChanged();
    // Not ready before readOnly changes: what follows it sees no library open.
    ready_ = false;
    if (was_read_only) {
        emit readOnlyChanged();
    }
}

void SessionFacade::set_read_only(bool read_only)
{
    if (read_only == open_library_.read_only() || !open_library_.is_open()) {
        return;
    }
    open_library_.set_read_only(read_only);
    // Query-only is this connection's; the shipped Bibles are written through
    // another.
    if (read_only) {
        bibles_->recheck_taking_bibles();
    }
    if (!read_only && ready_) {
        write_open_repairs();
    }
    programs_->refresh();
    signage_machines_->refresh();
    emit readOnlyChanged();
}

void SessionFacade::write_open_repairs()
{
    try {
        library_setup_.write_repairs(library_engine_->session().outputs());
        open_library_.seed_profiles();
        profile_ctl_->refresh();
    } catch (const std::exception& ex) {
        emit errorOccurred(report_entry_error(__func__, ex));
    }
}

bool SessionFacade::anything_live() const
{
    return library_engine_->anything_live();
}

void SessionFacade::reload_after_sync(const sync::Changed& changed)
{
    if (!ready_) {
        return;
    }
    const auto touched = [&](std::initializer_list<std::string_view> tables) {
        return std::ranges::any_of(tables, [&](std::string_view t) { return changed.touches(t); });
    };
    // The program open first: one deleted closes before anything reads it.
    if (touched({"signage_programs", "signage_outputs", "signage_entries"})) {
        programs_->refresh();
        reload_program();
    }
    if (changed.touches("font_files")) {
        fonts_->library_fonts_changed();
    }
    if (touched({"signage_machines", "signage_destinations", "signage_routes", "signage_sources"})) {
        signage_machines_->refresh();
    }
    // Whatever came may be in what a machine is sent: its program, a file,
    // a font, the CCLI number.
    signage_machines_->library_changed();
    const bool themes_changed = touched({"outputs", "app_settings", "style_profiles"});
    if (themes_changed) {
        load_app_settings();
        library_console_->reload_outputs();
        profile_ctl_->refresh();
    }
    // Each list by what it shows. A library holds thousands of songs, so
    // only those changed are read again.
    if (changed.whole("songs")) {
        library_->refresh_songs();
    } else if (changed.touches("songs")) {
        library_->refresh_songs(changed.keys("songs"));
    }
    if (touched({"bibles", "verses"})) {
        bibles_->refresh_bibles();
    }
    for (const auto kind : db::k_media_kinds) {
        const auto tables = db::media_tables(kind);
        if (touched({tables.files, tables.folders, tables.items})) {
            media_->refresh(kind);
        }
        if (changed.touches(tables.files)) {
            files_changed();
        }
    }
    // The Freeform tiles, drawn in the outputs' themes, were built again
    // with the themes above.
    if (!themes_changed && touched({"freeform_folders", "freeform_items"})) {
        freeform_library_->rebuild_browser();
    }
    if (touched({"web_folders", "web_pages"})) {
        web_library_->rebuild_browser();
    }
    if (touched({"services", "service_items"})) {
        library_->refresh_services();
        // The rundown open, as it is now (unless it went).
        auto* rundown = library_console_->rundown();
        if (const auto open = rundown->service_id()) {
            rundown->openService(*open);
        }
    }
    // A service deleted takes its own timers with it.
    if (touched({"services", "timers"})) {
        timers_->refresh();
        timers_->follow_service(library_console_->rundown()->service_id());
    }
    library_console_->after_mutation(true);
    if (auto* show = other_show(); show != nullptr && changed.touches("app_settings")) {
        // Its slides show the library's CCLI number.
        show->session().rebuild();
        show->after_mutation(true);
    }
}

void SessionFacade::files_changed()
{
    for (auto* show : shows()) {
        if (auto* schedule = show->schedule()) {
            schedule->files_changed();
        }
    }
}

void SessionFacade::media_arrived(const std::vector<std::string>& paths)
{
    if (!ready_) {
        return;
    }
    std::map<db::MediaKind, std::vector<std::string>> files;
    std::vector<std::string> pictures;
    bool theme_pictures = false;
    bool own_media = false;
    bool fonts = false;
    for (const auto& path : paths) {
        const auto slash = path.find('/');
        if (slash == std::string::npos) {
            continue;
        }
        const std::string_view folder(path.data(), slash);
        auto name = path.substr(slash + 1);
        if (folder == model::k_fonts_subdir) {
            fonts = true;
        } else if (folder == model::k_theme_backgrounds_subdir) {
            theme_pictures = true;
            pictures.push_back("/static/" + path);
        } else if (folder == model::k_freeform_media_subdir) {
            // A Freeform's own picture or video; neither is the library's.
            own_media = true;
            pictures.push_back("/static/" + path);
        }
        for (const auto kind : db::k_media_kinds) {
            if (folder == db::media_subdir(kind)) {
                if (kind == db::MediaKind::Image) {
                    pictures.push_back("/static/" + path);
                }
                files[kind].push_back(std::move(name));
                break;
            }
        }
    }
    if (fonts) {
        fonts_->files_may_have_arrived();
    }
    // An entry of a schedule waiting for its files may play now.
    files_changed();
    // A picture found missing is looked for again by everything drawing one:
    // the outputs, and the previews and thumbnails drawn without it, which
    // ask again. Only those: files often come hundreds at a time. A theme's
    // thumbnail on the disk names the pictures it was drawn with, and is
    // looked at again for any theme picture.
    bool redrawn = false;
    if (!pictures.empty()) {
        redrawn = previews_.forget_missing_pictures(pictures);
        for (auto* show : shows()) {
            if (auto* host = show->engine().output_host(); host != nullptr) {
                host->forget_missing_pictures(pictures);
            }
            if (redrawn || theme_pictures) {
                show->themes()->library_changed();
            }
        }
    }
    for (auto& [kind, names] : files) {
        media_->files_arrived(kind, names);
    }
    if (own_media) {
        media_->own_media_arrived();
    }
    // A video or sound waiting for its file plays once it is here, and the
    // previews drawn without a picture are drawn again.
    if (redrawn || own_media || files.contains(db::MediaKind::Video)
        || files.contains(db::MediaKind::Audio)) {
        for (auto* show : shows()) {
            show->after_mutation(false);
        }
    }
}

void SessionFacade::apply_profile_switch()
{
    // activate() already rewrote output category defaults in place plus the
    // per-item theme maps, verse orders, and theme priority in the database.
    load_app_settings();
    refresh_library();
    // A profile is the library show's.
    auto& show = *library_console_;
    show.session().rebuild();
    show.themes()->library_changed();
    show.after_mutation(true);
    profile_ctl_->refresh();
}

namespace {

/// The library settings the Settings dialog edits, by QML name. Stacks and
/// the stack each content type plays on are edited through StackController
/// only.
constexpr QmlField k_app_setting_fields[] = {
    {"organizationName", model::k_setting_organization_name},
    {"ccliLicenceNumber", model::k_setting_ccli_licence},
    {"themePriority", model::k_setting_theme_priority},
};

/// This computer's settings the dialog edits, by QML name.
constexpr QmlField k_machine_setting_fields[] = {
    {"remoteEnabled", model::k_setting_remote_enabled},
    {"remotePin", model::k_setting_remote_pin},
    {"remotePort", model::k_setting_remote_port},
    {"listenDevice", model::k_setting_listen_device},
    {"listenOff", model::k_setting_listen_off},
};

}  // namespace

QVariantMap SessionFacade::getAppSettings()
{
    auto fields = to_qml_fields(open_library_.settings().to_json(), k_app_setting_fields);
    fields.insert(
        to_qml_fields(open_library_.machine_settings().to_json(), k_machine_setting_fields));
    return fields;
}

QString SessionFacade::updateAppSettings(const QVariantMap& fields)
try {
    auto* config = open_library_.config();
    if (config == nullptr) {
        return refusal::no_library();
    }

    auto machine = open_library_.machine_settings().to_json();
    apply_qml_fields(machine, fields, k_machine_setting_fields);
    auto next_machine = model::MachineSettings::from_json(machine);
    const auto& was = open_library_.machine_settings();
    if (next_machine.remote_pin != was.remote_pin && !model::remote_pin_allowed(next_machine.remote_pin)) {
        return tr("The web remote's PIN needs six digits or more. Leave it blank for none.");
    }
    const bool listen_changed = next_machine.listen_device != was.listen_device
                                || next_machine.listen_off != was.listen_off;
    // The device's name kept with its id, to show while it is unplugged.
    if (next_machine.listen_device != was.listen_device) {
        const auto device = device_watch_ ? device_watch_->find(next_machine.listen_device) : std::nullopt;
        next_machine.listen_device_name = device ? device->name : std::string();
    }
    if (next_machine != was && !open_library_.save_machine_settings(std::move(next_machine))) {
        const auto* store = open_library_.machine_store();
        return tr("Could not save this computer's settings to %1")
            .arg(store ? QString::fromStdString(store->file().string()) : QString());
    }
    // Listen moves at once, once main() has asked for a device: until then
    // the mixer keeps to its timer (tests).
    if (listen_changed && listen_on_device_) {
        audio_->set_listen_device(listen_choice());
    }
    refresh_listen();
    if (listen_changed) {
        emit listenDevicesChanged();
    }

    auto& settings = open_library_.settings();
    auto merged = settings.to_json();
    apply_qml_fields(merged, fields, k_app_setting_fields);
    auto next = model::AppSettings::from_json(merged);

    config->save_settings(next.to_json());

    const bool ccli_changed = next.ccli_licence_number != settings.ccli_licence_number;
    const bool priority_changed = next.theme_priority != settings.theme_priority;
    settings = std::move(next);
    apply_app_settings_live(ccli_changed || priority_changed);
    emit appSettingsChanged();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString SessionFacade::ndiTransport() const
{
    return QString::fromUtf8(model::ndi_transport_key(open_library_.machine_settings().ndi_transport));
}

bool SessionFacade::ndiTransportPending() const
{
    return render::ndi_transport_in_effect()
           != render_transport(open_library_.machine_settings().ndi_transport);
}

QString SessionFacade::setNdiTransport(const QString& transport)
{
    auto next = open_library_.machine_settings();
    next.ndi_transport = model::ndi_transport_from_key(transport.toStdString());
    if (next == open_library_.machine_settings()) {
        return {};
    }
    if (!open_library_.save_machine_settings(std::move(next))) {
        const auto* store = open_library_.machine_store();
        return tr("Could not save this computer's settings to %1")
            .arg(store ? QString::fromStdString(store->file().string()) : QString());
    }
    apply_ndi_transport(open_library_);
    emit appSettingsChanged();
    return {};
}

QStringList SessionFacade::list_remote_candidate_urls(int port) const
{
    QStringList urls;
    port = model::normalize_remote_port(port);
    for (const QString& addr : remote_addresses()) {
        urls.push_back(QStringLiteral("http://%1:%2/").arg(addr).arg(port));
    }
    return urls;
}

void SessionFacade::load_app_settings()
{
    open_library_.load_settings();
    apply_app_settings_live(false);
    emit appSettingsChanged();
}

void SessionFacade::apply_app_settings_live(bool rebuild)
{
    for (auto* show : shows()) {
        apply_library_settings(*show);
        if (rebuild) {
            show->session().rebuild();
            show->after_mutation(true);
        }
    }
}

void SessionFacade::refresh_library()
{
    library_->refresh_songs();
    bibles_->refresh_bibles();
    media_->refresh();
    freeform_library_->rebuild_browser();
    web_library_->rebuild_browser();
}

void SessionFacade::sweep_import_staging() const
{
    // A copy cut short by a crash leaves its staging file where the file was
    // going (see FileImporter), and a thumbnail write its temp file.
    const auto& root = open_library_.media_root();
    if (root.empty() || open_library_.beside_another()) {
        return;
    }
    for (const auto kind : db::k_media_kinds) {
        FileImporter::sweep_staging(root / db::media_subdir(kind));
    }
    FileImporter::sweep_staging(theme::theme_assets_dir(root));
    // Freeform items' own files are staged in their owners' folders.
    const auto own = root / std::string(model::k_freeform_media_subdir);
    FileImporter::sweep_staging(own);
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(own, ec);
         !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::error_code dir_ec;
        if (it->is_directory(dir_ec)) {
            FileImporter::sweep_staging(it->path());
        }
    }
    util::remove_stale_cache_temps(media_thumbs_dir(root));
    QThreadPool::globalInstance()->start([root] { prune_theme_thumbs(root); });
}

void SessionFacade::set_media_root(std::filesystem::path root)
{
    open_library_.set_media_root(std::move(root));
    const auto& media_root = open_library_.media_root();
    for (auto* show : shows()) {
        show->engine().media_root_changed();
    }
    previews_.set_media_root(media_root);
}

} // namespace seventhslide::app
