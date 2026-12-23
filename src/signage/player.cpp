// What plays a signage machine's program on its screens (see the header).

#include "seventhslide/machine/player.hpp"

#include "advance_timer.hpp"
#include "font_store.hpp"
#include "live_sources.hpp"
#include "mixer_controller.hpp"
#include "playback_controller.hpp"
#include "preview_resources.hpp"
#include "schedule_player.hpp"
#include "show_engine.hpp"
#include "show_resources.hpp"
#include "show_setup.hpp"
#include "signage_entry_rows.hpp"
#include "web_sources.hpp"

#include "seventhslide/canvas/box.hpp"
#include "seventhslide/freeform/own_media.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/live_source.hpp"
#include "seventhslide/model/static_media.hpp"
#include "seventhslide/platform/paths.hpp"
#include "seventhslide/render/output_window_host.hpp"
#include "seventhslide/session/timer_board.hpp"
#include "seventhslide/signage/needs.hpp"
#include "seventhslide/util/leaf_filename.hpp"
#include "seventhslide/util/strings.hpp"

#include <QTimeZone>

#include <stdexcept>
#include <system_error>
#include <utility>

namespace seventhslide::machine {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

/// A program's setup as its edition has it: read-only, as nothing on a
/// signage machine changes it.
class EditionSetup final : public app::IShowSetup {
public:
    explicit EditionSetup(const model::SignageProgram& program) : program_(program) {}

    [[nodiscard]] std::vector<model::OutputConfig> load_outputs() override { return program_.outputs; }
    [[nodiscard]] std::string new_output_id() const override { return model::new_program_output_id(); }
    void save_outputs(const std::vector<model::OutputConfig>& /*outputs*/) override { refuse(); }
    [[nodiscard]] int save_outputs_fitted(const std::vector<model::OutputConfig>& /*outputs*/,
                                          const std::string& /*output_id*/,
                                          geom::CanvasSize /*canvas*/) override
    {
        refuse();
    }
    [[nodiscard]] app::ShowStacks stacks() const override
    {
        return {program_.stacks, program_.stack_type_defaults, program_.stack_loops};
    }
    void save_stacks(const app::ShowStacks& /*stacks*/) override { refuse(); }
    [[nodiscard]] bool keeps_loops() const override { return true; }
    [[nodiscard]] std::vector<std::string> theme_priority() const override { return program_.theme_priority; }
    /// Its levels and mutes are the program's.
    [[nodiscard]] bool keeps_mix() const override { return true; }
    [[nodiscard]] std::optional<library::LibraryMix> mix() override { return program_.mix; }
    /// No one listens on a machine: none is set as new.
    [[nodiscard]] bool listen_kept() const override { return true; }
    [[nodiscard]] std::optional<QString> save_mix(const library::LibraryMix& /*mix*/) override
    {
        return std::nullopt;
    }
    [[nodiscard]] std::string store_key() const override { return {}; }

private:
    [[noreturn]] static void refuse()
    {
        throw std::logic_error("A signage machine changes nothing of the program it plays");
    }

    model::SignageProgram program_;
};

/// The files of an edition, laid out under ``media`` by their names in the
/// library.
class EditionResources final : public app::IShowResources {
public:
    EditionResources(app::PreviewResources& previews, fs::path media, Player::Factories factories)
        : previews_(previews), media_(std::move(media)), factories_(std::move(factories))
    {
        std::error_code ec;
        resolved_ = fs::weakly_canonical(media_, ec);
    }

    [[nodiscard]] app::PreviewResources& previews() noexcept override { return previews_; }
    [[nodiscard]] fs::path media_root() const override { return media_; }
    [[nodiscard]] fs::path resolve_media_path(std::string_view subdir, std::string_view filename) const override
    {
        if (subdir.empty() || resolved_.empty()) {
            return {};
        }
        fs::path candidate;
        if (const auto own = freeform::own_media_of(filename)) {
            candidate = freeform::own_media_path(media_, *own);
        } else {
            const auto leaf = util::leaf_filename(filename);
            if (leaf.empty()) {
                return {};
            }
            candidate = media_ / std::string(subdir) / leaf;
        }
        std::error_code ec;
        if (!fs::is_regular_file(candidate, ec) || !platform::Paths::path_is_within_resolved(candidate, resolved_)) {
            return {};
        }
        return candidate;
    }
    [[nodiscard]] app::WebRendererFactory web_renderer_factory() const override { return factories_.web; }
    [[nodiscard]] app::LiveReceiverFactory live_receiver_factory() const override { return factories_.live; }

private:
    app::PreviewResources& previews_;
    fs::path media_;
    fs::path resolved_;
    Player::Factories factories_;
};

/// The library fonts ``content`` carries, as the registry finds them, their
/// files under ``media``.
[[nodiscard]] fonts::FontIndex font_index(const signage::EditionContent& content, const fs::path& media)
{
    fonts::FontIndex index;
    for (const auto& face : content.fonts) {
        const auto* style = face.bold ? (face.italic ? "Bold Italic" : "Bold") : (face.italic ? "Italic" : "Regular");
        index[util::to_lower(face.family)].push_back(
            fonts::FontFaceEntry{style, media / std::string(model::k_fonts_subdir) / face.filename, face.variable});
    }
    return index;
}

}  // namespace

std::optional<model::SignageEntry> as_played_here(model::SignageEntry entry,
                                                  const std::map<std::string, nlohmann::json>& sources)
{
    if (entry.item_type != model::k_item_type_live) {
        return entry;
    }
    const auto source = model::live_source_from_item_data(entry.data);
    if (const auto set = sources.find(model::live_source_key(source)); set != sources.end()) {
        for (const auto& [key, value] : set->second.items()) {
            entry.data[key] = value;
        }
        return entry;
    }
    if (source.kind == model::k_live_kind_ndi || source.kind == model::k_live_kind_stream) {
        return entry;
    }
    return std::nullopt;
}

struct Player::Show {
    EditionSetup setup;
    EditionResources resources;
    app::ShowEngine engine;
    app::SchedulePlayer schedule;

    Show(const model::SignageProgram& program,
         app::PreviewResources& previews,
         const fs::path& media,
         Factories factories,
         audio::AudioEngine& audio)
        : setup(program)
        , resources(previews, media, std::move(factories))
        , engine(resources, setup, audio, app::ShowEngine::Sound::Outputs)
        , schedule({engine.session(), engine.advance(),
                    [this](std::string_view stack_id) { return engine.program_in_trouble(stack_id); }})
    {
        // An edition carries no timers: a clock that follows one shows nothing
        // here, not the sample a design has.
        engine.set_clock_timers(std::make_shared<const session::TimerBoard>());
    }
};

Player::Player(app::PreviewResources& previews,
               audio::AudioEngine& audio,
               render::OutputWindowHost& host,
               Factories factories,
               QObject* parent)
    : QObject(parent), previews_(previews), audio_(audio), host_(host), factories_(std::move(factories))
{
    auto& registry = previews_.fonts();
    registry.set_shipped_fonts(app::FontStore::shipped_index());
    registry.set_stand_in_family(std::string(canvas::k_default_font_family));
}

Player::~Player()
{
    stop();
}

app::ShowEngine* Player::engine() noexcept
{
    return show_ ? &show_->engine : nullptr;
}

std::string Player::play(const signage::EditionContent& content, const fs::path& media)
{
    const auto& program = content.program;
    const QTimeZone zone(QByteArray::fromStdString(program.time_zone));
    if (!zone.isValid()) {
        return "This machine does not know the time zone \"" + program.time_zone
               + "\", so it cannot read the program's times.";
    }
    // The one playing goes first: one show at a time on the screens.
    stop();
    previews_.fonts().set_library_fonts(font_index(content, media));
    previews_.measurer().clear_cache();

    show_ = std::make_unique<Show>(program, previews_, media, factories_, audio_);
    auto& engine = show_->engine;
    auto& session = engine.session();
    session.set_outputs(show_->setup.load_outputs());
    const auto stacks = show_->setup.stacks();
    session.set_stacks(stacks.defs, stacks.type_defaults);
    session.set_theme_priority(program.theme_priority);
    session.set_ccli_licence_number(content.ccli_licence);
    engine.mixer().open(&show_->setup);
    engine.follow_factories();

    // Each entry as this machine plays it: a live source as the one set for
    // it here, or as itself where it names itself on any network.
    std::vector<model::SignageEntry> entries;
    std::set<std::int64_t> ready;
    std::vector<model::ServiceItem> rows;
    for (const auto& kept : program.entries) {
        auto here = as_played_here(kept, content.sources);
        bool has = here.has_value();
        auto entry = here ? std::move(*here) : kept;
        const auto needs = signage::needs_of(entry.item_type, entry.data);
        for (const auto& file : needs.files) {
            std::error_code ec;
            has = has && fs::is_regular_file(media / file, ec);
        }
        // A family shown in a stand-in is one this machine lacks.
        for (const auto& family : needs.families) {
            const auto found = previews_.fonts().find(family, false, false);
            has = has && found && found->source != fonts::FontSource::StandIn;
        }
        if (has) {
            ready.insert(entry.id);
        }
        rows.push_back(app::entry_row(entry));
        entries.push_back(std::move(entry));
    }
    session.open_service(1, {}, std::move(rows));

    // Where this machine shows each output.
    json records = json::array();
    for (const auto& [output, list] : content.destinations) {
        for (const auto& record : list) {
            records.push_back(record);
        }
    }
    engine.set_output_host(&host_);
    host_.replace_destinations(records);
    engine.media_root_changed();
    engine.push_output_names();
    engine.push_outputs_off();
    engine.set_audience_outputs_enabled(true);
    (void)engine.restore_destinations();

    auto& schedule = show_->schedule;
    connect(&engine.advance(), &app::AdvanceTimer::stepped, &schedule, &app::SchedulePlayer::stepped);
    const auto playing = &app::SchedulePlayer::playing_changed;
    connect(&engine.playback(), &app::PlaybackController::programMediaEnded, &schedule, playing);
    connect(&engine.web_sources(), &app::WebSources::stateChanged, &schedule, playing);
    connect(&engine.live_sources(), &app::LiveSources::stateChanged, &schedule, playing);
    connect(&schedule, &app::SchedulePlayer::liveChanged, &engine, [&engine] {
        engine.follow_live();
        engine.queue_present();
    });

    std::set<std::string, std::less<>> looping;
    for (const auto& stack : session.stack_defs()) {
        if (model::stack_loops(program, stack.id)) {
            looping.insert(stack.id);
        }
    }
    schedule.set_schedule(zone, entries, std::move(looping), std::move(ready));
    schedule.start();
    engine.queue_present();
    return {};
}

void Player::stop()
{
    if (!show_) {
        return;
    }
    show_->schedule.stop();
    show_->engine.clear();
    // Its screens and devices close: what shows is the machine's own black.
    host_.replace_destinations(json::array());
    show_.reset();
}

}  // namespace seventhslide::machine
