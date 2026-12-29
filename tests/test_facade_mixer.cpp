#include <catch2/catch_test_macros.hpp>

#include "facade_helpers.hpp"
#include "row_signals.hpp"
#include "row_values.hpp"
#include "rundown_adds.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/device_watch.hpp>
#include <seventhslide/library/audio_mix_store.hpp>
#include <seventhslide/media/audio_levels.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/render/output_window_host.hpp>

#include <QSignalSpy>
#include <QTest>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using seventhslide::app::MixerChannelModel;
using seventhslide::app::SessionFacade;
using seventhslide::library::AudioMixStore;
using seventhslide::library::ChannelMix;
using seventhslide::test::insert_song;
using seventhslide::test::LibrariesFacade;
using seventhslide::test::MemoryFacade;
using seventhslide::test::new_stack;
using seventhslide::test::output_id;
using seventhslide::test::row_with;
using seventhslide::test::rundown_adds::add_song;
using seventhslide::test::values_of;
namespace audio = seventhslide::audio;

namespace {

std::string first_output(SessionFacade& facade)
{
    return facade.library_show().session().outputs().front().id;
}

ChannelMix engine_strip(SessionFacade& facade, audio::StripKind kind, const std::string& id)
{
    return facade.library_show().mixer()->mixer().strip(kind, id);
}

/// What the tab shows for ``id``, its level in dB as its row holds it.
ChannelMix model_strip(const MixerChannelModel& model, const std::string& id)
{
    const auto strip = row_with(model, MixerChannelModel::ChannelIdRole, QString::fromStdString(id));
    if (!strip.isValid()) {
        FAIL("no strip " << id);
    }
    return {model.rows()[static_cast<std::size_t>(strip.row())].mix.gain_db,
            strip.data(MixerChannelModel::MutedRole).toBool(), strip.data(MixerChannelModel::ListenRole).toBool()};
}

/// Listen's choices as ``"key: label"``, Off's as ``"off: label"``.
QStringList listen_rows(const SessionFacade& facade)
{
    QStringList rows;
    for (const QVariant& row : facade.listenDevices()) {
        const auto map = row.toMap();
        const QString key = map.value(QStringLiteral("off")).toBool()
                                ? QStringLiteral("off")
                                : map.value(QStringLiteral("key")).toString();
        rows.append(key + QStringLiteral(": ") + map.value(QStringLiteral("label")).toString());
    }
    return rows;
}

}  // namespace

TEST_CASE("A new library's first output Listens, and what is left is kept",
          "[app][audio][libraries]")
{
    const seventhslide::test::TempDir tmp;
    std::string main_output;
    {
        LibrariesFacade facade(tmp.path);
        auto& mixer = *facade.library_show().mixer();
        main_output = first_output(facade);

        // Main's output plays on this computer; nothing else does.
        REQUIRE(model_strip(*mixer.outputs(), main_output) == ChannelMix{0.0, false, true});
        REQUIRE(engine_strip(facade, audio::StripKind::Output, main_output).listen);
        REQUIRE(model_strip(*mixer.stacks(), "main") == ChannelMix{});
        REQUIRE_FALSE(engine_strip(facade, audio::StripKind::Stack, "main").listen);
        // Kept at once, so the rule is not applied to this library again.
        REQUIRE(AudioMixStore(tmp.path).load("default").has_value());

        REQUIRE(mixer.setListen(QStringLiteral("output"), QString::fromStdString(main_output), false)
                    .isEmpty());
        REQUIRE(mixer.setGainDb(QStringLiteral("stack"), QStringLiteral("main"), -12.0).isEmpty());
        REQUIRE(mixer.setMuted(QStringLiteral("stack"), QStringLiteral("main"), true).isEmpty());
        REQUIRE(engine_strip(facade, audio::StripKind::Stack, "main")
                == ChannelMix{-12.0, true, false});
        REQUIRE(model_strip(*mixer.stacks(), "main") == ChannelMix{-12.0, true, false});

        // Written half a second after the last change, not at once.
        REQUIRE(AudioMixStore(tmp.path).load("default")->stack("main") == ChannelMix{});
        REQUIRE(QTest::qWaitFor(
            [&] {
                return AudioMixStore(tmp.path).load("default")->stack("main").gain_db == -12.0;
            },
            3000));

        // The last change before quitting is written on the way out.
        REQUIRE(mixer.setGainDb(QStringLiteral("stack"), QStringLiteral("main"), -9.0).isEmpty());
    }

    LibrariesFacade restarted(tmp.path);
    REQUIRE(first_output(restarted) == main_output);
    // Listen stays off where it was turned off: first use is over.
    REQUIRE(engine_strip(restarted, audio::StripKind::Output, main_output) == ChannelMix{});
    REQUIRE(engine_strip(restarted, audio::StripKind::Stack, "main")
            == ChannelMix{-9.0, true, false});
    REQUIRE(model_strip(*restarted.library_show().mixer()->stacks(), "main") == ChannelMix{-9.0, true, false});
}

TEST_CASE("An item's actions work the Audio Mixer, and one that fails stops nothing", "[app][audio][actions]")
{
    using seventhslide::model::MixerAction;
    using Of = MixerAction::Of;
    using Work = MixerAction::Work;
    MemoryFacade facade;
    auto& show = facade.library_show();
    REQUIRE(facade.library()->createService(QStringLiteral("Sunday")) > 0);
    REQUIRE(add_song(*show.rundown(), insert_song(facade, "Opening", "v1\nLine", "")));
    const auto id = *show.session().service_items().front().item_id;
    const auto output = first_output(facade);
    const bool listens = engine_strip(facade, audio::StripKind::Output, output).listen;
    const QSignalSpy errors(&show, &seventhslide::app::ShowConsole::errorOccurred);

    REQUIRE(show.rundown()
                ->set_item_actions(id, {MixerAction{Work::Level, Of::Stack, "main", -12.0},
                                        MixerAction{Work::Level, Of::Output, output, -96.0},
                                        MixerAction{Work::Mute, Of::Output, output}})
                .isEmpty());
    REQUIRE(show.live()->selectServiceItem(0));
    const double silence = seventhslide::media::normalize_gain_db(-96.0);
    CHECK(engine_strip(facade, audio::StripKind::Stack, "main") == ChannelMix{-12.0, false, false});
    CHECK(engine_strip(facade, audio::StripKind::Output, output) == ChannelMix{silence, true, listens});
    CHECK(model_strip(*show.mixer()->outputs(), output) == ChannelMix{silence, true, listens});
    CHECK(errors.isEmpty());

    // The mixer refuses an output it has not been told of.
    const auto before = show.session().outputs();
    auto outputs = before;
    outputs.push_back({.id = "new", .name = "New"});
    show.session().set_outputs(outputs);
    REQUIRE(show.rundown()
                ->set_item_actions(id, {MixerAction{Work::Mute, Of::Output, "new"},
                                        MixerAction{Work::Unmute, Of::Output, output}})
                .isEmpty());
    show.session().set_outputs(before);
    show.stacks()->clearAllStacks();
    REQUIRE_FALSE(show.session().find_stack("main")->program.service_item_id());
    REQUIRE_FALSE(show.mixer()->outputs()->contains("new"));
    show.session().set_outputs(outputs);
    REQUIRE(show.live()->selectServiceItem(0));
    CHECK(errors.size() == 1);
    CHECK_FALSE(engine_strip(facade, audio::StripKind::Output, output).muted);
    CHECK(show.session().find_stack("main")->program.service_item_id() == id);
}

TEST_CASE("Each library keeps its own Audio Mixer", "[app][audio][libraries]")
{
    const seventhslide::test::TempDir tmp;
    LibrariesFacade facade(tmp.path);
    auto& mixer = *facade.library_show().mixer();
    const auto sunday_output = first_output(facade);
    REQUIRE(mixer.setGainDb(QStringLiteral("stack"), QStringLiteral("main"), -20.0).isEmpty());
    REQUIRE(mixer.setMuted(QStringLiteral("output"), QString::fromStdString(sunday_output), true)
                .isEmpty());

    // Every library has a stack "main". A switch must not carry Sunday's
    // level over to it, nor the engine's strip keep it: the new library
    // starts as new, its own first output on Listen.
    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Kids")).isEmpty());
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("kids")).isEmpty());
    const auto kids_output = first_output(facade);
    REQUIRE(kids_output != sunday_output);
    REQUIRE(engine_strip(facade, audio::StripKind::Stack, "main") == ChannelMix{});
    REQUIRE(model_strip(*mixer.stacks(), "main") == ChannelMix{});
    REQUIRE(engine_strip(facade, audio::StripKind::Output, kids_output)
            == ChannelMix{0.0, false, true});
    REQUIRE(mixer.setGainDb(QStringLiteral("stack"), QStringLiteral("main"), -6.0).isEmpty());

    // Back to Sunday, at once (the switch writes what is pending).
    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("default")).isEmpty());
    REQUIRE(engine_strip(facade, audio::StripKind::Stack, "main") == ChannelMix{-20.0, false, false});
    REQUIRE(engine_strip(facade, audio::StripKind::Output, sunday_output)
            == ChannelMix{0.0, true, true});
    const AudioMixStore store(tmp.path);
    REQUIRE(store.load("kids")->stack("main").gain_db == -6.0);
    REQUIRE(store.load("default")->stack("main").gain_db == -20.0);

    // A library forgotten by the registry loses its mixer, so one made later
    // with the same id starts as new.
    REQUIRE(facade.libraries()->removeLibrary(QStringLiteral("kids")).isEmpty());
    REQUIRE_FALSE(store.load("kids").has_value());
    REQUIRE(store.load("default").has_value());
}

TEST_CASE("What is live keeps its level while a library with a message up closes", "[app][audio][libraries]")
{
    const seventhslide::test::TempDir tmp;
    LibrariesFacade facade(tmp.path);
    auto& show = facade.library_show();
    const ChannelMix quiet{-20.0, true, false};
    REQUIRE(show.mixer()->setGainDb(QStringLiteral("stack"), QStringLiteral("main"), quiet.gain_db).isEmpty());
    REQUIRE(show.mixer()->setMuted(QStringLiteral("stack"), QStringLiteral("main"), true).isEmpty());
    show.live()->sendMessage(QStringLiteral("Please stand"));

    int told = 0;
    QObject::connect(&show, &seventhslide::app::ShowConsole::sessionChanged, [&] {
        ++told;
        CHECK(engine_strip(facade, audio::StripKind::Stack, "main") == quiet);
    });
    facade.close_library();
    CHECK(told > 0);
    CHECK(AudioMixStore(tmp.path).load("default")->stack("main") == quiet);
}

TEST_CASE("A deleted stack or output loses its Audio Mixer strip", "[app][audio]")
{
    const seventhslide::test::TempDir tmp;
    LibrariesFacade facade(tmp.path);
    auto& mixer = *facade.library_show().mixer();

    // A stack added gets a strip at the defaults, in the stacks' order.
    const auto lobby = new_stack(facade, "Lobby", "info");
    REQUIRE(mixer.stacks()->rows().back().id == lobby.toStdString());
    REQUIRE(mixer.stacks()->rows().back().name == QStringLiteral("Lobby"));
    REQUIRE(model_strip(*mixer.stacks(), lobby.toStdString()) == ChannelMix{});
    REQUIRE(mixer.setGainDb(QStringLiteral("stack"), lobby, -30.0).isEmpty());
    // A rename shows in the tab and keeps the level.
    REQUIRE(facade.library_show().stacks()->renameStack(lobby, QStringLiteral("Foyer")).isEmpty());
    REQUIRE(mixer.stacks()->rows().back().name == QStringLiteral("Foyer"));
    REQUIRE(model_strip(*mixer.stacks(), lobby.toStdString()).gain_db == -30.0);

    const auto created = facade.library_show().outputSettings()->createOutput(QStringLiteral("Stream"));
    REQUIRE(created.value(QStringLiteral("error")).toString().isEmpty());
    const auto stream = facade.library_show().session().outputs().back().id;
    REQUIRE(mixer.outputs()->contains(stream));
    REQUIRE(mixer.setGainDb(QStringLiteral("output"), QString::fromStdString(stream), -3.0)
                .isEmpty());
    mixer.flush();
    const AudioMixStore store(tmp.path);
    REQUIRE(store.load("default")->stacks.contains(lobby.toStdString()));
    REQUIRE(store.load("default")->outputs.contains(stream));

    REQUIRE(facade.library_show().stacks()->removeStack(lobby).isEmpty());
    REQUIRE(facade.library_show().outputSettings()->deleteOutput(QString::fromStdString(stream)).isEmpty());
    REQUIRE_FALSE(mixer.stacks()->contains(lobby.toStdString()));
    REQUIRE_FALSE(mixer.outputs()->contains(stream));
    REQUIRE_FALSE(mixer.library_mix().stacks.contains(lobby.toStdString()));
    REQUIRE_FALSE(mixer.library_mix().outputs.contains(stream));
    mixer.flush();
    REQUIRE_FALSE(store.load("default")->stacks.contains(lobby.toStdString()));
    REQUIRE_FALSE(store.load("default")->outputs.contains(stream));
    // The first output keeps its Listen.
    REQUIRE(store.load("default")->output(first_output(facade)).listen);
}

TEST_CASE("An output switched off has no Audio Mixer strip, and keeps its level",
          "[app][audio][outputs]")
{
    const seventhslide::test::TempDir tmp;
    std::string stage;
    {
        LibrariesFacade facade(tmp.path);
        auto& mixer = *facade.library_show().mixer();
        REQUIRE(facade.library_show().outputSettings()->createOutput(QStringLiteral("Stage")).contains(QStringLiteral("name")));
        stage = facade.library_show().session().outputs().back().id;
        REQUIRE(mixer.setGainDb(QStringLiteral("output"), QString::fromStdString(stage), -12.0)
                    .isEmpty());

        // Off: no strip, and no sound routed to it.
        REQUIRE(facade.library_show().outputSettings()
                    ->setOutputOn(output_id(facade, QStringLiteral("Stage")), false)
                    .isEmpty());
        CHECK_FALSE(mixer.outputs()->contains(stage));
        CHECK(mixer.outputs()->contains(first_output(facade)));
        CHECK(mixer.library_mix().outputs.contains(stage));
        mixer.flush();
        CHECK(AudioMixStore(tmp.path).load("default")->output(stage).gain_db == -12.0);
    }
    // Still off after a restart; on again, its strip has its level.
    LibrariesFacade restarted(tmp.path);
    auto& mixer = *restarted.library_show().mixer();
    CHECK_FALSE(mixer.outputs()->contains(stage));
    REQUIRE(restarted.library_show().outputSettings()
                ->setOutputOn(output_id(restarted, QStringLiteral("Stage")), true)
                .isEmpty());
    REQUIRE(mixer.outputs()->contains(stage));
    CHECK(model_strip(*mixer.outputs(), stage).gain_db == -12.0);
    CHECK(engine_strip(restarted, audio::StripKind::Output, stage).gain_db == -12.0);
}

TEST_CASE("The Audio Mixer's entry points say what they refuse", "[app][audio]")
{
    MemoryFacade facade;
    auto& mixer = *facade.library_show().mixer();

    REQUIRE_FALSE(mixer.setGainDb(QStringLiteral("bus"), QStringLiteral("main"), -6.0).isEmpty());
    REQUIRE_FALSE(mixer.setMuted(QStringLiteral("stack"), QStringLiteral("nope"), true).isEmpty());
    REQUIRE_FALSE(mixer.setListen(QStringLiteral("output"), QStringLiteral("nope"), true).isEmpty());

    // Not a number is refused, not read as full level.
    REQUIRE(mixer.setGainDb(QStringLiteral("stack"), QStringLiteral("main"), -6.0).isEmpty());
    REQUIRE_FALSE(
        mixer.setGainDb(QStringLiteral("stack"), QStringLiteral("main"), std::nan("")).isEmpty());
    REQUIRE(model_strip(*mixer.stacks(), "main").gain_db == -6.0);

    // No boost: above 0 dB is 0 dB.
    REQUIRE(mixer.setGainDb(QStringLiteral("stack"), QStringLiteral("main"), 6.0).isEmpty());
    REQUIRE(model_strip(*mixer.stacks(), "main").gain_db == 0.0);

    // The fader's taper for the view, back from the position a row gives.
    REQUIRE(mixer.faderDb(1.0) == 0.0);
    REQUIRE(std::abs(mixer.faderDb(seventhslide::media::fader_position(-12.0)) + 12.0) < 1e-9);

    // An in-memory library keeps nothing, but still starts its first output
    // on Listen.
    REQUIRE(engine_strip(facade, audio::StripKind::Output, first_output(facade)).listen);
}

TEST_CASE("The facade's destinations send their output's mix", "[app][audio][ndi]")
{
    if (!seventhslide::render::ndi_runtime_available()) {
        SKIP("no NDI runtime installed");
    }
    const seventhslide::test::TempDir tmp;
    seventhslide::render::OutputWindowHost host;
    SessionFacade facade;
    facade.set_output_host(&host);
    REQUIRE(facade.init_libraries(tmp.path));
    const QString main_output = QString::fromStdString(first_output(facade));
    const QString ndi = host.add_destination(main_output, QStringLiteral("ndi"));
    REQUIRE_FALSE(ndi.isEmpty());
    REQUIRE(host.set_destination_source_name(ndi, QStringLiteral("SeventhSlide FacadeAudioTest")));
    REQUIRE(facade.library_show().destinations()->setEnabled(ndi, true).isEmpty());
    CHECK(host.outputs_sending_audio() == QStringList{main_output});
    REQUIRE(facade.library_show().destinations()->setAudio(ndi, false).isEmpty());
    CHECK(host.outputs_sending_audio().isEmpty());
    REQUIRE(facade.library_show().destinations()->setAudio(ndi, true).isEmpty());
    CHECK(host.outputs_sending_audio() == QStringList{main_output});
    host.shutdown();
}

TEST_CASE("A stack with Preview on has a cue strip under it, kept with the others",
          "[app][audio][preview]")
{
    const seventhslide::test::TempDir tmp;
    LibrariesFacade facade(tmp.path);
    auto& mixer = *facade.library_show().mixer();
    const auto lobby = new_stack(facade, "Lobby", "info");
    const auto cue = audio::cue_strip_id(lobby.toStdString());
    const auto cue_row = [&]() -> const MixerChannelModel::Row* {
        const auto& rows = mixer.stacks()->rows();
        const auto it = std::ranges::find(rows, cue, &MixerChannelModel::Row::id);
        return it != rows.end() ? &*it : nullptr;
    };
    REQUIRE(cue_row() == nullptr);

    // On: a strip of its own, under its stack's, named for it.
    REQUIRE(facade.library_show().stacks()->setStackPreview(lobby, true).isEmpty());
    const auto& rows = mixer.stacks()->rows();
    REQUIRE(rows.size() >= 2);
    CHECK(rows[rows.size() - 2].id == lobby.toStdString());
    REQUIRE(cue_row() == &rows.back());
    CHECK(rows.back().cue);
    CHECK_FALSE(rows[rows.size() - 2].cue);
    CHECK(rows.back().name == QStringLiteral("Lobby: Preview"));

    // Its level and Listen are set as a stack's, and kept.
    REQUIRE(mixer.setGainDb(QStringLiteral("stack"), QString::fromStdString(cue), -12.0).isEmpty());
    REQUIRE(mixer.setListen(QStringLiteral("stack"), QString::fromStdString(cue), true).isEmpty());
    CHECK(engine_strip(facade, audio::StripKind::Stack, cue) == ChannelMix{-12.0, false, true});
    mixer.flush();
    const AudioMixStore store(tmp.path);
    CHECK(store.load("default")->stack(cue) == ChannelMix{-12.0, false, true});

    // Off, the strip goes and its settings stay for when it is on again.
    REQUIRE(facade.library_show().stacks()->setStackPreview(lobby, false).isEmpty());
    CHECK(cue_row() == nullptr);
    CHECK(mixer.library_mix().stacks.contains(cue));
    REQUIRE(facade.library_show().stacks()->setStackPreview(lobby, true).isEmpty());
    REQUIRE(cue_row() != nullptr);
    CHECK(model_strip(*mixer.stacks(), cue) == ChannelMix{-12.0, false, true});

    // The stack deleted, they go with it, and as much with its Preview off.
    REQUIRE(facade.library_show().stacks()->removeStack(lobby).isEmpty());
    CHECK(cue_row() == nullptr);
    CHECK_FALSE(mixer.library_mix().stacks.contains(cue));

    const auto hall = new_stack(facade, "Hall", "info");
    const auto hall_cue = QString::fromStdString(audio::cue_strip_id(hall.toStdString()));
    REQUIRE(facade.library_show().stacks()->setStackPreview(hall, true).isEmpty());
    REQUIRE(mixer.setGainDb(QStringLiteral("stack"), hall_cue, -6.0).isEmpty());
    REQUIRE(facade.library_show().stacks()->setStackPreview(hall, false).isEmpty());
    REQUIRE(mixer.library_mix().stacks.contains(hall_cue.toStdString()));
    REQUIRE(facade.library_show().stacks()->removeStack(hall).isEmpty());
    CHECK_FALSE(mixer.library_mix().stacks.contains(hall_cue.toStdString()));
}

TEST_CASE("Listen's choices are the sound devices last found, the one picked kept while it is gone",
          "[app][audio]")
{
    // What the watch finds, changed by the test as a device is unplugged.
    std::mutex mu;
    std::vector<audio::DeviceInfo> plugged{{.id = "usb-headset", .name = "USB Headset"},
                                           {.id = "hdmi-1", .name = ""}};
    MemoryFacade facade;

    // No watch yet: the system's default device, and Off.
    CHECK(listen_rows(facade)
          == QStringList{QStringLiteral(": System default"), QStringLiteral("off: Off")});

    QSignalSpy changed(&facade, &SessionFacade::listenDevicesChanged);
    facade.watch_sound_devices(std::make_unique<audio::DeviceWatch>(
        [&] {
            const std::scoped_lock lock(mu);
            return plugged;
        },
        std::chrono::milliseconds(10)));
    // Each device by its name, or its id when it has none; and the page
    // told to read them again.
    const QStringList found{QStringLiteral(": System default"),
                            QStringLiteral("usb-headset: USB Headset"),
                            QStringLiteral("hdmi-1: hdmi-1"), QStringLiteral("off: Off")};
    CHECK(seventhslide::test::wait_until([&] { return listen_rows(facade) == found; }));
    CHECK(seventhslide::test::wait_until([&] { return !changed.isEmpty(); }));

    // Picked, then unplugged: still the choice, by the name it had, said to
    // be away.
    REQUIRE(facade.updateAppSettings({{QStringLiteral("listenDevice"), QStringLiteral("usb-headset")}})
                .isEmpty());
    {
        const std::scoped_lock lock(mu);
        plugged.erase(plugged.begin());
    }
    const QStringList gone{QStringLiteral(": System default"), QStringLiteral("hdmi-1: hdmi-1"),
                           QStringLiteral("usb-headset: USB Headset (not connected)"),
                           QStringLiteral("off: Off")};
    CHECK(seventhslide::test::wait_until([&] { return listen_rows(facade) == gone; }));
}

TEST_CASE("A sound device without a name goes by its id where a destination picks and shows it",
          "[app][audio][destinations]")
{
    seventhslide::render::OutputWindowHost host;
    MemoryFacade facade;
    facade.set_output_host(&host);
    auto watch = std::make_unique<audio::DeviceWatch>(
        [] { return std::vector<audio::DeviceInfo>{{.id = "hdmi-1", .name = ""}}; }, std::chrono::milliseconds(10));
    REQUIRE(seventhslide::test::wait_until([&] { return watch->generation() > 0; }));
    facade.watch_sound_devices(std::move(watch));

    auto& destinations = *facade.library_show().destinations();
    const auto output = QString::fromStdString(first_output(facade));
    const auto added = destinations.add(output, QStringLiteral("audio")).value(QStringLiteral("id")).toString();
    const QStringList name{QStringLiteral("hdmi-1")};
    CHECK(values_of(destinations.soundDevices(added), "label") == name);
    CHECK(values_of(destinations.list(output), "screenLabel") == name);
}
