// Two shows over one library: the library show plays on this computer's
// outputs, and a second show runs beside it, set up in memory, previewed only
// and heard on Listen only. Nothing done to the second reaches the first.

#include "session_facade_fixture.hpp"

#include "memory_rundown_rows.hpp"
#include "memory_show_setup.hpp"
#include "test_wait.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <QCoreApplication>
#include <QSignalSpy>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>
#include <string>
#include <vector>

using namespace seventhslide::test::facade;
using seventhslide::session::Land;
using seventhslide::test::MemoryShowSetup;

namespace {

/// A second show's setup with one output, ``name``.
std::unique_ptr<MemoryShowSetup> setup_with(const std::string& name)
{
    auto setup = std::make_unique<MemoryShowSetup>();
    setup->outputs = {seventhslide::theme::new_output(name, {})};
    return setup;
}

/// The names of ``show``'s outputs, in order.
std::vector<std::string> output_names(const ShowConsole& show)
{
    std::vector<std::string> names;
    for (const auto& output : show.session().outputs()) {
        names.push_back(output.name);
    }
    return names;
}

/// The title of the song ``show`` has live on its focused stack; empty for none.
std::string live_title(const ShowConsole& show)
{
    const auto& program = show.session().focused_stack().program;
    return program.occupied() ? program.song().title : std::string();
}

/// A steady sound, counting how often a block reads it.
class Tone final : public seventhslide::audio::AudioSource {
public:
    void read(float* out, std::size_t frames) override
    {
        ++reads;
        std::fill_n(out, frames * seventhslide::audio::k_channels, 0.25f);
    }
    std::atomic<int> reads{0};
};

class Audible final : public seventhslide::audio::OutputAudioSink {
public:
    void push(const float* /*frames*/, std::size_t /*count*/) override { ++pushes; }
    int pushes = 0;
};

}  // namespace

TEST_CASE("A second show plays beside the library show, and nothing done to it reaches the library's",
          "[app][shows]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    auto& library = facade.library_show();
    library.live()->play_song(demo_song(), Land::Live);
    QCoreApplication::processEvents();
    const auto library_outputs = output_names(library);
    const auto library_stacks = library.session().stack_defs().size();
    const auto main_id = QString::fromStdString(library.session().outputs().front().id);
    auto* presenter = host.hold_presenter(main_id);
    REQUIRE(presenter != nullptr);
    REQUIRE(presenter->has_content());
    const auto shown_before = presenter->current_frame();
    REQUIRE(&facade.shown_show() == &library);

    auto* other = facade.open_show(setup_with("Lobby"));
    REQUIRE(other != nullptr);
    CHECK(&facade.shown_show() == other);
    CHECK(facade.other_show() == other);
    CHECK(other->id() != library.id());
    CHECK(facade.find_show(other->id()) == other);
    CHECK(facade.find_show(library.id()) == &library);
    CHECK(output_names(*other) == std::vector<std::string>{"Lobby"});

    // Work the second show as an operator would: play, edit its outputs,
    // stacks and themes, take, clear it, and its rundown.
    auto lobby = demo_song();
    lobby.title = "Lobby Loop";
    other->live()->play_song(lobby, Land::Live);
    CHECK(live_title(*other) == "Lobby Loop");
    REQUIRE_FALSE(other->outputSettings()->createOutput(QStringLiteral("Foyer")).contains(
        QStringLiteral("error")));
    REQUIRE(other->stacks()->addStack(QStringLiteral("Ticker")).isEmpty());
    REQUIRE_FALSE(other->themes()
                      ->create(QStringLiteral("Lobby"), QStringLiteral("song"),
                               QStringLiteral("Evening"))
                      .contains(QStringLiteral("error")));
    other->rundown()->open_rundown(1, seventhslide::test::memory_rows({}));
    REQUIRE(other->rundown()->addDivider(QStringLiteral("Welcome")));
    other->stacks()->clearAllStacks();
    QCoreApplication::processEvents();

    // The library show plays what it did, on its outputs as they were, and
    // its outputs show it still.
    CHECK(live_title(library) == "Test Song");
    CHECK(output_names(library) == library_outputs);
    CHECK(library.session().stack_defs().size() == library_stacks);
    CHECK(library.session().service_items().empty());
    CHECK(presenter->has_content());
    CHECK(presenter->current_frame() == shown_before);
    CHECK(output_names(*other) == std::vector<std::string>{"Lobby", "Foyer"});

    SECTION("closing it shows the library show again, as it plays")
    {
        facade.close_show();
        CHECK(facade.other_show() == nullptr);
        CHECK(&facade.shown_show() == &library);
        CHECK(facade.find_show(QStringLiteral("show-1")) == nullptr);
        CHECK(live_title(library) == "Test Song");
        CHECK(presenter->has_content());
    }
    SECTION("another opens under a name of its own")
    {
        const auto first_id = other->id();
        auto* next = facade.open_show(setup_with("Stage"));
        REQUIRE(next != nullptr);
        CHECK(next->id() != first_id);
        CHECK(output_names(*next) == std::vector<std::string>{"Stage"});
        CHECK(live_title(library) == "Test Song");
    }
    host.release_presenter(main_id);
}

TEST_CASE("A second show's outputs are previewed only, and its sound reaches no device",
          "[app][shows][audio]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    seventhslide::render::OutputWindowHost host;
    facade.set_output_host(&host);
    auto* other = facade.open_show(setup_with("Lobby"));
    REQUIRE(other != nullptr);
    const auto lobby = QString::fromStdString(other->session().outputs().front().id);

    // Its host is preview-only: no destination is taken, so no screen or
    // device is the second show's.
    auto* other_host = other->engine().output_host();
    REQUIRE(other_host != nullptr);
    CHECK(other_host->preview_only());
    CHECK(other_host != &host);
    CHECK_FALSE(host.preview_only());
    const auto added = other->destinations()->add(lobby, QStringLiteral("display"));
    CHECK(added.value(QStringLiteral("error")).toString().contains(QStringLiteral("previewed")));
    CHECK(other_host->registry().all().empty());

    // Its mixer is its own and Listen only: an output sink is not kept. The
    // library show's feeds its destinations.
    auto& mixer = other->engine().audio_mixer();
    CHECK(mixer.listen_only());
    CHECK(&mixer != &facade.audio().mixer());
    CHECK(&facade.library_show().engine().audio_mixer() == &facade.audio().mixer());
    CHECK_FALSE(facade.audio().mixer().listen_only());
    Audible sink;
    CHECK_FALSE(mixer.add_sink(lobby.toStdString(), &sink));
    std::vector<float> listen(seventhslide::audio::k_block_frames * seventhslide::audio::k_channels);
    mixer.process(listen.data(), seventhslide::audio::k_block_frames);
    CHECK(sink.pushes == 0);
    mixer.remove_sink(&sink);

    // Its previews are drawn from it: the show is named in every address.
    other->live()->play_song(demo_song(), Land::Live);
    const auto url = other->outputPreviews()->slideThumbUrl(other->program(), 0, 0);
    CHECK(url.contains(QStringLiteral("show=") + other->id()));
    const auto library_url = facade.library_show().outputPreviews()->slideThumbUrl(
        facade.library_show().program(), 0, 0);
    CHECK(library_url.contains(QStringLiteral("show=library")));
}

TEST_CASE("A second show opens only over an open library", "[app][shows]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    CHECK(facade.open_show(setup_with("Lobby")) == nullptr);
    CHECK(facade.other_show() == nullptr);
    CHECK(&facade.shown_show() == &facade.library_show());

    REQUIRE(facade.open_memory_database());
    REQUIRE(facade.open_show(setup_with("Lobby")) != nullptr);
    // Sync waits on the library show alone, which plays the services.
    facade.other_show()->live()->play_song(demo_song(), Land::Live);
    CHECK_FALSE(facade.anything_live());
    facade.library_show().live()->play_song(demo_song(), Land::Live);
    CHECK(facade.anything_live());
}

TEST_CASE("A second show that fails to open part-way is never the open one", "[app][shows]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    QSignalSpy shown(&facade, &SessionFacade::shownShowChanged);
    CHECK_THROWS(facade.open_show(setup_with("Lobby"), [](ShowConsole&) {
        throw std::runtime_error("the show's setup could not be read");
    }));
    CHECK(facade.other_show() == nullptr);
    CHECK(&facade.shown_show() == &facade.library_show());
    CHECK(shown.count() == 0);
    // And the next opens as any does.
    REQUIRE(facade.open_show(setup_with("Lobby")) != nullptr);
    CHECK(&facade.shown_show() == facade.other_show());
}

TEST_CASE("A second show is heard on the one clock while it is open, and not after",
          "[app][shows][audio]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    auto* other = facade.open_show(setup_with("Lobby"));
    REQUIRE(other != nullptr);
    const auto stack = other->session().stack_defs().front().id;
    Tone tone;
    other->engine().audio_mixer().add_source(stack, &tone);

    // The facade's engine runs on its timer: the second show's mixer is on it.
    REQUIRE(seventhslide::test::wait_until([&] { return tone.reads >= 5; }));
    CHECK(other->mixer()->meter(seventhslide::audio::StripKind::Stack, stack).level_db[0] > -60.0f);

    // Closed, no block reads its mixer again.
    facade.close_show();
    const int reads = tone.reads;
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(tone.reads == reads);
}
