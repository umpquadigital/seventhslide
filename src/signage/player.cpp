#include "seventhslide/machine/player.hpp"

#include "font_store.hpp"
#include "mixer_controller.hpp"
#include "preview_resources.hpp"
#include "schedule_player.hpp"
#include "show_engine.hpp"
#include "show_resources.hpp"
#include "signage_entry_rows.hpp"

#include "seventhslide/canvas/box.hpp"
#include "seventhslide/freeform/own_media.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/live_source.hpp"
#include "seventhslide/model/static_media.hpp"
#include "seventhslide/render/output_window_host.hpp"
#include "seventhslide/session/timer_board.hpp"
#include "seventhslide/signage/needs.hpp"

#include <QTimeZone>

#include <system_error>
#include <utility>

namespace seventhslide::machine {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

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
        return freeform::media_file(media_, resolved_, subdir, filename);
    }
    [[nodiscard]] app::WebRendererFactory web_renderer_factory() const override { return factories_.web; }
    [[nodiscard]] app::LiveReceiverFactory live_receiver_factory() const override { return factories_.live; }

private:
    app::PreviewResources& previews_;
    fs::path media_;
    fs::path resolved_;
    Player::Factories factories_;
};

}  // namespace

std::optional<model::SignageEntry> as_played_here(model::SignageEntry entry,
                                                  const std::map<std::string, nlohmann::json>& sources)
{
    if (entry.item_type != model::k_item_type_live) {
        return entry;
    }
    const auto source = model::live_source_from_item_data(entry.data);
    if (const auto set = sources.find(model::live_source_key(source)); set != sources.end()) {
        entry.data.update(set->second);
        return entry;
    }
    if (source.kind == model::k_live_kind_ndi || source.kind == model::k_live_kind_stream) {
        return entry;
    }
    return std::nullopt;
}

struct Player::Show {
    EditionResources resources;
    app::ShowEngine engine;
    app::SchedulePlayer schedule;

    Show(app::PreviewResources& previews,
         const fs::path& media,
         Factories factories,
         audio::AudioEngine& audio)
        : resources(previews, media, std::move(factories))
        , engine(resources, audio, app::ShowEngine::Sound::Outputs)
        , schedule(engine)
    {
        // An edition carries no timers: a clock that follows one shows nothing
        // here, not the sample a design has.
        engine.set_clock_timers(std::make_shared<const session::TimerBoard>());
    }
};

Player::Player(app::PreviewResources& previews,
               audio::AudioEngine& audio,
               render::OutputWindowHost& host,
               Factories factories)
    : previews_(previews), audio_(audio), host_(host), factories_(std::move(factories))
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
    previews_.fonts().set_library_fonts(
        app::FontStore::index_of(content.fonts, media / model::k_fonts_subdir));
    previews_.measurer().clear_cache();

    show_ = std::make_unique<Show>(previews_, media, factories_, audio_);
    auto& engine = show_->engine;
    auto& session = engine.session();
    session.set_outputs(program.outputs);
    session.set_stacks(program.stacks, program.stack_type_defaults);
    session.set_theme_priority(program.theme_priority);
    session.set_ccli_licence_number(content.ccli_licence);
    session.set_organization_name(content.organization_name);
    engine.mixer().open(program.mix);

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
    engine.push_output_names();
    engine.push_outputs_off();
    engine.enable_audience_outputs();
    (void)engine.restore_destinations();

    auto& schedule = show_->schedule;
    QObject::connect(&schedule, &app::SchedulePlayer::liveChanged, &engine, [&engine] {
        engine.follow_live();
        engine.queue_present();
    });
    schedule.set_schedule(program, zone, entries, std::move(ready));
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
