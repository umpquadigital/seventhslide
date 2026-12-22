#include "already_running.hpp"
#include "app_updater.hpp"
#include "bible_library_controller.hpp"
#include "gui_thread.hpp"
#include "image_providers.hpp"
#include "interface_setup.hpp"
#include "library_registry_controller.hpp"
#include "plurals.hpp"
#include "pointer_confinement.hpp"
#include "profile_controller.hpp"
#include "qml_memory.hpp"
#include "remote_controller.hpp"
#include "sync_controller.hpp"
#include "sync_off.hpp"
#include "session_facade.hpp"
#include "start_failure.hpp"
#include "startup_check.hpp"
#include "tools_controller.hpp"
#ifdef SEVENTHSLIDE_HAS_WEBENGINE
#include "webengine_renderer.hpp"
#endif
#if defined(__APPLE__)
#include "mac_quit.hpp"
#endif

#include <seventhslide/audio/device_watch.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/link/tls.hpp>
#include <seventhslide/machine/run.hpp>
#ifdef __linux__
#include <seventhslide/machine/unattended_install.hpp>
#endif
#include <seventhslide/platform/library_search.hpp>
#include <seventhslide/platform/paths.hpp>
#include <seventhslide/render/device_catalog.hpp>
#include <seventhslide/render/mpv_media_player.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/server/command_line.hpp>
#include <seventhslide/server/run.hpp>
#include <seventhslide/util/atomic_file.hpp>
#include <seventhslide/util/file_lock.hpp>
#include <seventhslide/util/open_files.hpp>
#include <seventhslide/version.hpp>

#include <QFont>
#include <QFontInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QTimer>
#include <QVariant>
#include <QVariantMap>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QSettings>
#include <QStringList>
#include <QtQml/QQmlExtensionPlugin>

#include <chrono>
#include <clocale>
#include <filesystem>
#include <iostream>
#include <memory>

// Static QML module plugin (src/ui SeventhSlide).
Q_IMPORT_QML_PLUGIN(SeventhSlidePlugin)
Q_IMPORT_QML_PLUGIN(SeventhSlide_NativePlugin)
Q_IMPORT_QML_PLUGIN(SeventhSlide_SignagePlugin)

int main(int argc, char* argv[])
{
    // Before anything loads a library by name, the server included.
    seventhslide::platform::keep_current_folder_out_of_library_search();
#if defined(__APPLE__)
    // First, so it goes last: a log out or restart that asked the app to quit
    // hears it has once everything here is closed.
    const seventhslide::app::MacQuitAnswer answer_quit;
#endif
    // Before any library or socket opens, the server's included: macOS starts
    // an app from Finder with room for only 256 open files.
    seventhslide::util::raise_open_file_limit();

    // The server first, before anything of the interface is set up: no
    // QGuiApplication, no window, no video (docs/SERVER.md).
    if (seventhslide::server::asks_for_server(argc, argv)) {
        return seventhslide::server::run(argc, argv);
    }

#ifdef __linux__
    // A signage machine's own update, as root, with no interface either.
    if (seventhslide::machine::asks_for_install_update(argc, argv)) {
        return seventhslide::machine::run_install_update(argc, argv);
    }
#endif

    // The data folder's, taken below. Here, so it is held until all that
    // writes there has ended, what the application object still waits for as
    // it goes included.
    seventhslide::util::FileLock data_lock;

    // libmpv requires the C numeric locale (decimal point = '.'). Fedora/GNOME
    // defaults (en_US.UTF-8) make mpv refuse to initialize and video load fails.
    std::setlocale(LC_NUMERIC, "C");

    // --startup-check (startup_check.hpp): this start, the operator's, said
    // to have worked or not once the window has drawn.
    const bool checking = seventhslide::app::asks_for_startup_check(argc, argv);
    if (checking) {
        seventhslide::app::keep_critical_messages();
    }

#ifdef SEVENTHSLIDE_HAS_WEBENGINE
    // Web pages on the outputs: Qt WebEngine sets up before the application.
    seventhslide::app::initialize_web_engine();
#endif
    // SEVENTHSLIDE_SETTINGS_DIR: this computer's settings (the panel layout,
    // the media views) as INI files there, as SEVENTHSLIDE_DATA_DIR moves
    // the libraries; the browser tests give each app its own. The native
    // format would be the registry on Windows and macOS's preferences,
    // which no folder redirects.
    if (const QString dir = qEnvironmentVariable("SEVENTHSLIDE_SETTINGS_DIR"); !dir.isEmpty()) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir);
    }
    seventhslide::app::collect_qml_garbage_whole();
    // A signage machine, once what every renderer needs is set up, and before
    // anything of the operator's.
    if (seventhslide::machine::asks_for_signage(argc, argv)) {
        return seventhslide::machine::run(argc, argv);
    }
    QGuiApplication app(argc, argv);
    const seventhslide::app::EnglishPlurals plurals;
    const QFont ui_font = seventhslide::app::set_up_interface();
    std::unique_ptr<seventhslide::app::StartupCheck> check;
    if (checking) {
        check = std::make_unique<seventhslide::app::StartupCheck>(std::chrono::seconds(60));
    }

    // Before anything uses TLS, a yt-dlp update's HTTPS included: sync takes
    // only Qt's OpenSSL backend, and Qt keeps to the first one used.
    if (!seventhslide::link::use_openssl_tls()) {
        qWarning("Qt has no OpenSSL TLS backend: sync cannot connect to other computers");
        if (check) {
            check->add_problem(QStringLiteral("Qt has no OpenSSL TLS backend"));
        }
    }

    QGuiApplication::setApplicationName(QStringLiteral("SeventhSlide"));
    QGuiApplication::setOrganizationName(QStringLiteral("SeventhSlide"));
    QGuiApplication::setApplicationVersion(
        QString::fromUtf8(seventhslide::version_string()));
    // Match packaging/seventhslide.desktop so Wayland/X11 pick up the launcher icon.
    QGuiApplication::setDesktopFileName(QStringLiteral("seventhslide"));
#ifndef Q_OS_MACOS
    // On macOS this would replace the bundle's icon (seventhslide.icns, the
    // logo on a rounded tile) in the Dock while the app runs; windows there
    // show no icon of their own, so the bundle's icon is left alone.
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/seventhslide-icon.png")));
#endif

    std::cout << "SeventhSlide " << seventhslide::version_string()
              << " (ui font=" << QFontInfo(ui_font).family().toStdString() << ")\n"
              << std::flush;

    const seventhslide::platform::Paths paths;
    if (!paths.ensure_data_dir()) {
        std::cerr << "Warning: could not create data directory\n";
    }
    // One running copy has the data folder: two would write over each other's
    // library list and ids, and sync as one computer twice.
    using seventhslide::app::OtherCopy;
    using seventhslide::util::FileLock;
    const auto take_lock = [&data_lock, file = paths.data_dir() / "app.lock"] { return data_lock.take(file); };
    auto other_copy = OtherCopy::Gone;
    switch (take_lock()) {
    case FileLock::Got::Taken:
        break;
    case FileLock::Got::Failed:
        // No reason to keep the app from starting.
        std::cerr << "Warning: whether another SeventhSlide uses this data folder cannot be told: "
                  << data_lock.error() << '\n';
        break;
    case FileLock::Got::Held:
        if (check) {
            check->add_problem(QStringLiteral("SeventhSlide is already running with this data folder"));
            check->finish();
            return 1;
        }
#if defined(__APPLE__)
        // A log out while this one waits, too.
        QTimer::singleShot(0, &app, [] { seventhslide::app::handle_mac_quit_events(); });
#endif
        other_copy = seventhslide::app::wait_for_other_copy(take_lock);
        if (other_copy == OtherCopy::Leave) {
            return 0;
        }
        break;
    }
    const bool beside_another = other_copy == OtherCopy::OpenAnyway;
    if (beside_another) {
        seventhslide::app::keep_taking(take_lock, &app);
    }

    // mpv readies its libraries on the thread that makes its cores, so the
    // first video starts as soon as later ones do. Not before this copy is to
    // run: the program's end waits for that thread, and one that quits at once
    // would wait for it for nothing.
    seventhslide::render::MpvMediaPlayer::warm_up();

    // The app's long-lived objects live on this stack, after ``app`` and before
    // ``engine``, so they are destroyed in reverse: the engine (and the QML
    // holding them) first, then the remote, the session and the output host,
    // all while the application object still exists. They must not be
    // parented to ``app``: the database connection needs the application
    // object to close, and the remote must go before the session it refers to.

    // Audience output windows. SessionFacade presents SceneFrames here.
    seventhslide::render::OutputWindowHost output_host;
    // The destinations wait for the operator to turn Live on, all but those
    // that ignore it.
    output_host.set_live(false);
    // The files this computer keeps (the library list, destinations, keys)
    // are at the top of the data folder: the temps a crash left there go.
    // The folders under it, which hold the libraries and their media, are
    // not looked through.
    seventhslide::util::remove_old_temps(paths.data_dir(), std::chrono::hours(1),
                                         seventhslide::util::Sweep::Folder);
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &output_host, [&output_host]() {
        output_host.shutdown();
    });

    // Operator session facade.
    // The library registry owns the database + media roots (see seventhslide::library);
    // the facade re-points both whenever the operator switches library.
    seventhslide::app::SessionFacade session;
    session.set_output_host(&output_host);
#ifdef SEVENTHSLIDE_HAS_WEBENGINE
    // What pages store (sign-ins, cookies) is kept with the app's data; not
    // beside another copy, which has it.
    session.set_web_renderer_factory(seventhslide::app::webengine_renderer_factory(
        beside_another ? QString() : QString::fromStdString((paths.data_dir() / "web").string())));
#endif
    // A web page worked from the Controller keeps the pointer as the
    // windowing system holds it.
    session.set_pointer_confinement(seventhslide::app::make_native_pointer_confinement());
    session.load_libraries(paths.data_dir(),
                           beside_another ? seventhslide::app::opened_beside_another() : QString());

    // Sync: every synced library kept in step with the other computers,
    // open or not. A computer whose key, ids or sync settings cannot be read
    // still runs, unsynced.
    // It starts before the first library opens, so a library this computer
    // only views opens read-only, before anything is written to it.
    std::unique_ptr<seventhslide::app::SyncController> sync_controller;
    try {
        sync_controller = std::make_unique<seventhslide::app::SyncController>(
            session, seventhslide::app::SyncController::Options{paths.data_dir()});
    } catch (const std::exception& ex) {
        const auto why = seventhslide::app::sync_is_off(session, ex);
        std::cerr << "Sync is off: " << ex.what() << '\n';
        if (check) {
            check->add_problem(QStringLiteral("Sync is off: ") + why);
        }
    }

    // A library that will not open is reported, never papered over: the shell
    // shows databaseError and the session stays not ready, with no library to
    // read or write. An in-memory stand-in would look normal and silently lose
    // everything entered that session.
    if (!session.open_active_library()) {
        const auto root = session.libraries()->active_library_path().toStdString();
        if (root.empty()) {
            // No library to open: the library list was refused.
            std::cerr << "No library opened: " << session.databaseError().toStdString() << '\n';
        } else {
            std::cerr << "Failed to open library database at "
                      << seventhslide::library::database_file(std::filesystem::path{root}) << ": "
                      << session.databaseError().toStdString() << '\n';
        }
        if (check) {
            check->add_problem(QStringLiteral("No library opened: ") + session.databaseError());
        }
    }
    // A shipped Bible still being written is let go of, so the quit does not
    // wait for it.
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &session, [&session]() {
        session.bibles()->stop_taking_bibles();
    });
    // Release image-provider workers blocked on the GUI thread before the
    // engine joins them on teardown.
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app,
                     [] { seventhslide::app::g_gui_calls_closed = true; });

    // The API, and the web remote it serves. Owns its own lifecycle from app
    // settings; when the API is off this binds nothing and listens on no
    // port.
    seventhslide::app::RemoteController remote_controller(session);
    // When each token was last used is kept in memory as it is used, and
    // written once, here.
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &remote_controller,
                     [&remote_controller] { remote_controller.save_last_used(); });

    QQmlApplicationEngine engine;
    seventhslide::app::add_image_providers(engine, session);
    // Main.qml's required properties: the operator window gets its inputs
    // typed, not as names looked up at run time.
    engine.setInitialProperties({
        {QStringLiteral("session"), QVariant::fromValue(&session)},
        {QStringLiteral("remote"), QVariant::fromValue(&remote_controller)},
        {QStringLiteral("sync"), QVariant::fromValue(sync_controller.get())},
    });

    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        []() { QCoreApplication::exit(-1); },
        Qt::QueuedConnection);

    // Surface the actual QML errors. Without this a bad property assignment
    // fails the whole load while printing nothing but "Failed to load module",
    // which is close to undebuggable.
    QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app,
                     [](const QList<QQmlError>& errors) {
                         for (const QQmlError& e : errors) {
                             std::cerr << "QML: " << e.toString().toStdString() << '\n';
                         }
                     });

    if (check) {
        check->watch_engine(engine);
    }
    // What the engine says while the window loads, for the person, should it
    // not.
    QStringList load_errors;
    const auto collect = QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app,
                                          [&load_errors](const QList<QQmlError>& errors) {
                                              for (const QQmlError& e : errors) {
                                                  load_errors.append(e.toString());
                                              }
                                          });
    engine.loadFromModule("SeventhSlide", "Main");
    QObject::disconnect(collect);

    if (engine.rootObjects().isEmpty()) {
        std::cerr << "Failed to load QML module SeventhSlide/Main\n";
        if (check) {
            check->add_problem(QStringLiteral("The window did not load"));
            check->finish();
        } else {
            seventhslide::app::show_start_failure(load_errors);
        }
        return 1;
    }

    // Audience windows share the process with the operator QML window. They
    // open only once the engine exists and the event loop runs (exec() has
    // started), or their surfaces stay black while in-app previews, which
    // paint inside the QML window, look fine.
    QTimer::singleShot(0, &session, [&session]() { session.set_audience_outputs_enabled(true); });
#if defined(__APPLE__)
    QTimer::singleShot(0, &app, [] { seventhslide::app::handle_mac_quit_events(); });
#endif
    // Sound to this computer's speakers, watching its sound devices so one
    // plugged back in plays again, and, a minute after starting and then
    // once a day, a look for a newer SeventhSlide on GitHub, and for a newer
    // build of the app's own yt-dlp (which only asks: it installs nothing).
    // Tests never make these calls, so they run the mixer silently on its
    // timer and never go online. Nor does the startup check: it is about the
    // window, on a computer that may have no sound device. Beside another
    // copy, the updates are left to it: starting them clears the folder its
    // downloads go to.
    if (!check) {
        session.watch_sound_devices(std::make_unique<seventhslide::audio::DeviceWatch>());
        session.start_listen_device();
        if (!beside_another) {
            session.updates()->start();
            session.tools()->ytdlp()->start();
        }
    }

    // Audience windows are independent QQuickWindows. Closing the operator UI
    // would otherwise leave them open and keep the process alive
    // (quitOnLastWindowClosed waits for every top-level window).
    for (QObject* obj : engine.rootObjects()) {
        auto* win = qobject_cast<QQuickWindow*>(obj);
        if (!win) {
            continue;
        }
        // Outputs go to a screen it is not on first, and one on its screen
        // stays an ordinary window (macOS), so the operator is never shut out.
        seventhslide::render::DeviceCatalog::set_operator_window(win);
        QObject::connect(win, &QWindow::screenChanged, &output_host,
                         [&output_host] { output_host.restack(); });
        QObject::connect(win, &QQuickWindow::closing, &output_host, [&output_host]() {
            output_host.shutdown();
            QMetaObject::invokeMethod(QCoreApplication::instance(), &QCoreApplication::quit,
                                      Qt::QueuedConnection);
        });
        if (check) {
            check->watch_window(*win);
        }
    }
    if (check) {
        QObject::connect(check.get(), &seventhslide::app::StartupCheck::finished, &app,
                         [](int code) { QCoreApplication::exit(code); }, Qt::QueuedConnection);
    }

    return app.exec();
}
