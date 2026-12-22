#include "seventhslide/machine/run.hpp"

#include "app_updater.hpp"
#include "icon_image_provider.hpp"
#include "interface_setup.hpp"
#include "machine_controller.hpp"
#include "plurals.hpp"
#include "preview_resources.hpp"
#include "seventhslide/machine/hardware.hpp"
#include "seventhslide/machine/machine.hpp"
#include "seventhslide/machine/player.hpp"
#include "seventhslide/machine/updater.hpp"
#ifdef Q_OS_LINUX
#include "seventhslide/machine/unattended_install.hpp"
#endif
#ifdef SEVENTHSLIDE_HAS_WEBENGINE
#include "webengine_renderer.hpp"
#endif

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/device_watch.hpp>
#include <seventhslide/render/mpv_media_player.hpp>
#include <seventhslide/render/output_window.hpp>
#include <seventhslide/render/output_window_host.hpp>

#include <seventhslide/json/read.hpp>
#include <seventhslide/link/local_control.hpp>
#include <seventhslide/link/tls.hpp>
#include <seventhslide/platform/paths.hpp>
#include <seventhslide/platform/quit_on_signals.hpp>
#include <seventhslide/update/releases.hpp>
#include <seventhslide/update/signed_release.hpp>
#include <seventhslide/version.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QProcess>
#include <QScopeGuard>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QThread>
#include <QVariant>
#include <QWindow>

#include <cerrno>
#include <charconv>
#include <iostream>
#include <memory>
#include <stdexcept>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <csignal>
#endif

namespace seventhslide::machine {
namespace {

using nlohmann::json;

/// How long ``quit`` waits for the machine to have ended.
constexpr int k_quit_wait_ms = 120 * 1000;

constexpr const char* k_help = R"(SeventhSlide as a signage machine: it plays the signage programs editors send it.

  seventhslide --signage [--data DIR] [--port N] [--name NAME]
                                    run the machine, over the whole screen; --name
                                    names it the first time it runs
  seventhslide --signage join CODE  join a library by the invite made for this machine
  seventhslide --signage status     what it is, and the library it is linked to
  seventhslide --signage leave      leave its library, to be linked to another
  seventhslide --signage quit       end the machine, and wait until it has; a
                                    service that keeps it running starts it again

On the machine, Ctrl+Alt+S opens its status screen.
)";

/// Whether process ``pid`` is gone, waiting up to ``timeout_ms`` for it. One
/// ended that its parent has yet to reap (labwc, launchd and a shell do at
/// once) still counts as there.
bool wait_gone(qint64 pid, int timeout_ms)
{
    if (pid <= 0) {
        return true;
    }
#ifdef Q_OS_WIN
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) {
        return true;
    }
    const bool gone = WaitForSingleObject(process, static_cast<DWORD>(timeout_ms)) == WAIT_OBJECT_0;
    CloseHandle(process);
    return gone;
#else
    QElapsedTimer waited;
    waited.start();
    while (::kill(static_cast<pid_t>(pid), 0) == 0 || errno != ESRCH) {
        if (waited.elapsed() >= timeout_ms) {
            return false;
        }
        QThread::msleep(50);
    }
    return true;
#endif
}

/// Ask the machine running, and say what it answered; the exit status.
int ask(const SignageCommandLine& cl, const json& request)
{
    using namespace seventhslide::json;
    try {
        const auto reply = ask_machine(signage_data_folder(cl), request);
        if (!bool_or(reply, "ok", false)) {
            std::cerr << str_or(reply, "error", "It could not.") << '\n';
            return 1;
        }
        if (cl.command == "status") {
            std::cout << str_or(reply, "name") << " (SeventhSlide " << str_or(reply, "app") << "), reached at";
            for (const auto& a : strings_or_empty(reply, "addresses")) {
                std::cout << ' ' << a;
            }
            const auto* lib = find(reply, "library");
            if (lib != nullptr && lib->is_object()) {
                std::cout << "\nLibrary: " << str_or(*lib, "name") << " (" << str_or(*lib, "uid").substr(0, 8) << ", "
                          << array_or_empty(*lib, "connected").size() << " connected)\n";
            } else {
                std::cout << "\nLinked to no library.\n";
            }
            std::cout << update_said(object_or_empty(reply, "update")) << '\n';
        } else if (cl.command == "join") {
            std::cout << "Joining library " << str_or(reply, "library") << ".\n";
        } else if (cl.command == "quit") {
            const auto* pid = find(reply, "pid");
            if (!wait_gone(pid != nullptr && pid->is_number_integer() ? pid->get<qint64>() : 0, k_quit_wait_ms)) {
                std::cerr << "The signage machine was asked to end, and has not after "
                          << k_quit_wait_ms / 60000 << " minutes.\n";
                return 1;
            }
            std::cout << "The signage machine ended.\n";
        } else if (cl.command == "leave") {
            std::cout << "Left library " << str_or(reply, "library") << "."
                      << (bool_or(reply, "still_listed", false)
                              ? " The library still lists this machine until an editor removes it on its Sync "
                                "page.\n"
                              : "\n");
        }
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}

/// Run the machine started by ``cl`` until it ends; ``restart``: it is to
/// start again once it has, and let go of its data folder.
int play(QGuiApplication& app, const SignageCommandLine& cl, bool& restart);

}  // namespace

bool kept_running()
{
    return qEnvironmentVariableIsSet(k_kept_running_variable);
}

bool asks_for_signage(int argc, char** argv)
{
    return argc > 1 && std::string(argv[1]) == "--signage";
}

SignageCommandLine read_signage_command_line(const std::vector<std::string>& args)
{
    SignageCommandLine out;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& a = args[i];
        const auto value = [&]() -> const std::string& {
            if (i + 1 >= args.size()) {
                throw std::invalid_argument(a + " needs a value after it.");
            }
            return args[++i];
        };
        if (a == "--data") {
            out.data = value();
        } else if (a == "--port") {
            const auto& text = value();
            unsigned port = 0;
            const auto [at, ec] = std::from_chars(text.data(), text.data() + text.size(), port);
            if (ec != std::errc{} || at != text.data() + text.size() || port > 65535) {
                throw std::invalid_argument("--port takes a port number, 0 to 65535.");
            }
            out.port = static_cast<std::uint16_t>(port);
        } else if (a == "--name") {
            out.name = value();
        } else if (a == "--help" || a == "-h") {
            out.command = "help";
        } else if (a.starts_with("--")) {
            throw std::invalid_argument("There is no option " + a + ".");
        } else if (out.command.empty()) {
            out.command = a;
        } else {
            out.args.push_back(a);
        }
    }
    const auto takes = [&](std::size_t n, const char* form) {
        if (out.args.size() != n) {
            throw std::invalid_argument(std::string("Give it as: seventhslide --signage ") + form);
        }
    };
    // What it is started with, given to a command, would be silently let by.
    if (!out.command.empty() && out.command != "help" && (out.port || !out.name.empty())) {
        throw std::invalid_argument("--port and --name are for starting the machine, not for its commands.");
    }
    if (out.command == "join") {
        takes(1, "join CODE");
    } else if (out.command == "status" || out.command == "leave" || out.command == "quit" || out.command.empty()
               || out.command == "help") {
        takes(0, out.command.empty() ? "" : out.command.c_str());
    } else {
        throw std::invalid_argument("There is no signage command \"" + out.command + "\".");
    }
    return out;
}

std::filesystem::path signage_data_folder(const SignageCommandLine& cl)
{
    return cl.data ? *cl.data : platform::Paths().data_dir() / "signage-machine";
}

int run(int argc, char** argv)
{
    SignageCommandLine cl;
    try {
        cl = read_signage_command_line(std::vector<std::string>(argv + 2, argv + argc));
    } catch (const std::invalid_argument& ex) {
        std::cerr << ex.what() << "\n\n" << k_help;
        return 2;
    }
    if (cl.command == "help") {
        std::cout << k_help;
        return 0;
    }
    if (!cl.command.empty()) {
        const QCoreApplication app(argc, argv);
        json request{{"command", cl.command}};
        if (cl.command == "join") {
            request["code"] = cl.args.front();
        }
        return ask(cl, request);
    }

    QGuiApplication app(argc, argv);
    const app::EnglishPlurals plurals;
    app::set_up_interface();
    QGuiApplication::setApplicationName(QStringLiteral("SeventhSlide"));
    QGuiApplication::setOrganizationName(QStringLiteral("SeventhSlide"));
    QGuiApplication::setApplicationVersion(QString::fromUtf8(version_string()));
    if (!link::use_openssl_tls()) {
        std::cerr << "Qt has no OpenSSL TLS backend: this machine cannot reach any other computer.\n";
        return 1;
    }
    bool restart = false;
    const int status = play(app, cl, restart);
    // Started again once all of this one is gone, its data folder let go of.
    // Where a service keeps it running, that starts it again: one started
    // here would lose its compositor along with this one.
    if (restart && !kept_running()
        && !QProcess::startDetached(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1))) {
        std::cerr << "SeventhSlide could not be started again.\n";
        return 1;
    }
    return status;
}

namespace {

int play(QGuiApplication& app, const SignageCommandLine& cl, bool& restart)
{
    const HardwareWatch hardware;
    // What plays its programs on its screens and sound outputs.
    app::PreviewResources previews;
    audio::AudioEngine audio;
    // The sound devices plugged in, watched for the run. Before the host and
    // the player, so it outlives what plays on them.
    audio::DeviceWatch sound_devices;
    render::OutputWindowHost host(render::OutputWindowHost::Kind::Unattended);
    // Its sound-device destinations are found by what the watch lists, and
    // play again when a device comes back. Told on the watch's thread, so
    // passed to this one; the watch stops telling before the host goes.
    host.set_device_watch(&sound_devices);
    sound_devices.set_on_change([&host] {
        QMetaObject::invokeMethod(&host, [&host] { host.retry_sounds(); }, Qt::QueuedConnection);
    });
    const auto unwatch = qScopeGuard([&sound_devices] { sound_devices.set_on_change({}); });
    Player::Factories factories;
    factories.live = app::live_receiver_factory();
#ifdef SEVENTHSLIDE_HAS_WEBENGINE
    // What pages store (sign-ins, cookies) is kept with the machine's data.
    factories.web = app::webengine_renderer_factory(QString::fromStdString((signage_data_folder(cl) / "web").string()));
#endif
    Player player(previews, audio, host, std::move(factories));
    // The mixer's clock, on its timer: no one listens at a signage machine,
    // so Listen is off, and the outputs' sound and the videos with sound
    // keep time by it. It stops before the player it reads goes.
    audio.start_timer();
    const auto clock = qScopeGuard([&audio] { audio.stop(); });
    MachineOptions options;
    options.player = &player;
    options.data = signage_data_folder(cl);
    options.port = cl.port;
    options.name = cl.name;
    options.hardware = [&hardware] { return hardware.screens(); };
    options.devices = [] { return HardwareWatch::devices(); };
#ifndef SEVENTHSLIDE_HAS_WEBENGINE
    options.cannot.emplace_back("web");
#endif
    const auto parsed = update::parse_version(version_string());
    const auto running = parsed.value_or(update::Version{});
    options.updates.running = running;
    // A build of no release's version cannot tell what is newer.
    if (parsed && update_check_enabled()) {
        options.updates.package_file = package_file();
    }
    options.updates.key = update::release_key();
    options.updates.releases_url = QUrl(QString::fromLatin1(app::AppUpdater::k_releases_url));
    options.updates.repository = app::AppUpdater::repository();
    options.updates.file_url = [](const update::Version& version, std::string_view name) {
        return QUrl(QString::fromStdString(
            update::release_file_url(app::AppUpdater::repository(), version, name)));
    };
#ifdef Q_OS_LINUX
    ServiceInstaller installer(running);
    options.updates.installer = &installer;
#endif
    std::unique_ptr<Machine> machine;
    try {
        machine = std::make_unique<Machine>(std::move(options));
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }
    // mpv readies its libraries on the thread that makes its cores, so the
    // first video starts as soon as later ones do. Not before this one has the
    // data folder and is to run: nothing waits for that thread.
    render::MpvMediaPlayer::warm_up();
    // Asked by its command, it ends as when the system asks.
    QObject::connect(machine.get(), &Machine::quit_asked, &app, &QCoreApplication::quit, Qt::QueuedConnection);
    // Updated, it ends, and the service that keeps it running starts the new
    // version.
    QObject::connect(machine.get(), &Machine::updated, &app, &QCoreApplication::quit, Qt::QueuedConnection);
    // A screen plugged in or taken away is said at once.
    QObject::connect(&app, &QGuiApplication::screenAdded, machine.get(), &Machine::refresh_hardware);
    QObject::connect(&app, &QGuiApplication::screenRemoved, machine.get(), &Machine::refresh_hardware);
    MachineController controller(*machine);

    QQmlApplicationEngine engine;
    // The controls' glyphs: the one provider of the operator's its screens use.
    engine.addImageProvider(QStringLiteral("ssicon"), new app::IconImageProvider());
    QObject::connect(&engine, &QQmlApplicationEngine::warnings, &app, [](const QList<QQmlError>& errors) {
        for (const auto& e : errors) {
            std::cerr << "QML: " << e.toString().toStdString() << '\n';
        }
    });
    engine.setInitialProperties({{QStringLiteral("machine"), QVariant::fromValue(&controller)}});
    engine.loadFromModule("SeventhSlide.Signage", "SignageWindow");
    if (engine.rootObjects().isEmpty()) {
        std::cerr << "The signage machine's screen could not be shown.\n";
        return 1;
    }
    // The status screen over the outputs on its screen, each time it opens.
    if (auto* status_window = engine.rootObjects().front()->property("statusScreenWindow").value<QWindow*>()) {
        QObject::connect(status_window, &QWindow::visibleChanged, status_window, [status_window](bool shown) {
            if (shown) {
                render::keep_above_outputs(*status_window);
            }
        });
    }
    // A service stopping it, or Ctrl+C: it puts everything away, as when it
    // restarts.
    platform::quit_on_signals();
    const int status = QGuiApplication::exec();
    restart = controller.restart_asked();
    return status;
}

}  // namespace

}  // namespace seventhslide::machine
