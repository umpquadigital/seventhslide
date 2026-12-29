// ShowConsole: its controllers, following what is live, and the remote's
// views of the show. Its outputs and the host they paint to are
// show_console_outputs.cpp.

#include "show_console.hpp"

#include "advance_timer.hpp"
#include "destinations_controller.hpp"
#include "entry_error.hpp"
#include "live_controller.hpp"
#include "mixer_controller.hpp"
#include "open_library.hpp"
#include "output_list_model.hpp"
#include "output_preview_controller.hpp"
#include "output_settings_controller.hpp"
#include "playback_controller.hpp"
#include "rundown_controller.hpp"
#include "schedule_controller.hpp"
#include "section_controller.hpp"
#include "service_item_model.hpp"
#include "side_view.hpp"
#include "stack_controller.hpp"
#include "theme_controller.hpp"

#include <seventhslide/model/static_media.hpp>
#include <seventhslide/render/output_window_host.hpp>

#include <exception>
#include <optional>
#include <utility>
#include <variant>

namespace seventhslide::app {

namespace {

/// How long an item going live waits for a save its actions make while another
/// connection is writing. Sync writes a file at a time, so more is rarely needed.
constexpr int k_landing_save_wait_ms = 500;

}  // namespace

ShowConsole::ShowConsole(QString id,
                         ShowEngine& engine,
                         IShowSetup& setup,
                         LibraryTabs tabs,
                         OpenLibrary& library,
                         QObject* parent)
    : QObject(parent)
    , id_(std::move(id))
    , engine_(engine)
    , setup_(setup)
    , library_(library)
    , outputs_model_(std::make_unique<OutputListModel>(engine.session(), false, this))
    , outputs_on_model_(std::make_unique<OutputListModel>(engine.session(), true, this))
    , program_(std::make_unique<SideView>(engine.session(), session::StackSide::Program,
                                          engine.web_sources(), engine.live_sources(), this))
    , preview_(std::make_unique<SideView>(engine.session(), session::StackSide::Preview,
                                          engine.web_sources(), engine.live_sources(), this))
    , themes_(std::make_unique<ThemeController>(engine.session(), setup, library,
                                                engine.resources().previews(),
                                                id_, this))
    , destinations_(std::make_unique<DestinationsController>(engine.session(), this))
    , stack_ctl_(std::make_unique<StackController>(engine.session(), setup,
                                                    engine.advance(), library, this))
    , output_settings_(std::make_unique<OutputSettingsController>(engine.session(), setup,
                                                                  library, this))
    , live_(std::make_unique<LiveController>(engine.session(), tabs, this))
    , output_previews_(std::make_unique<OutputPreviewController>(engine.session(), engine.playback(),
                                                                 engine.web_sources(),
                                                                 engine.live_sources(),
                                                                 engine.resources().previews(),
                                                                 id_, this))
    , rundown_(std::make_unique<RundownController>(engine.session(), tabs, this))
    , sections_(std::make_unique<SectionController>(engine.session(), engine.advance(), this))
{
    wire_controllers();
    engine_.session().set_settings_hook(
        [this](const std::vector<model::Action>& actions) { work_settings(actions); });
}

ShowConsole::~ShowConsole()
{
    // The engine outlives the console.
    engine_.session().set_settings_hook({});
    if (auto* host = engine_.output_host(); host != nullptr) {
        QObject::disconnect(host, nullptr, this, nullptr);
    }
}

void ShowConsole::wire_side(SideView& side)
{
    connect(&side, &SideView::liveChanged, this, &ShowConsole::after_mutation);
    connect(&side, &SideView::errorOccurred, this, &ShowConsole::errorOccurred);
    // A scrub draws the picture held there again; nothing went live.
    connect(&side, &SideView::sought, &engine_.playback(), &PlaybackController::follow_seek);
    connect(this, &ShowConsole::focusedStackChanged, &side, &SideView::focusedStackChanged);
    connect(this, &ShowConsole::mediaStateChanged, &side, &SideView::mediaStateChanged);
    connect(&engine_.playback(), &PlaybackController::mediaPositionChanged, &side,
            &SideView::mediaPositionChanged);
    connect(this, &ShowConsole::focusedStackChanged, &side, &SideView::liveSourceStateChanged);
    connect(this, &ShowConsole::focusedStackChanged, &side, &SideView::webStateChanged);
}

// The controllers know nothing of each other: each says what changed, and
// this decides what follows within the show. What follows elsewhere (the
// library, the other show) is the facade's.
void ShowConsole::wire_controllers()
{
    // Live content (or the rundown) moved: reload what follows it and repaint.
    connect(rundown_.get(), &RundownController::liveChanged, this, &ShowConsole::after_mutation);
    connect(stack_ctl_.get(), &StackController::liveChanged, this, &ShowConsole::after_mutation);
    connect(live_.get(), &LiveController::liveChanged, this, &ShowConsole::after_mutation);
    connect(this, &ShowConsole::sessionChanged, live_.get(), &LiveController::announce_message);
    // A section played goes on, or stops, once each change is done: a step,
    // media that ended, a new service, anything that went live.
    connect(sections_.get(), &SectionController::liveChanged, this, &ShowConsole::played_on);
    connect(&engine_.advance(), &AdvanceTimer::stepped, sections_.get(), &SectionController::stepped);
    connect(&engine_.playback(), &PlaybackController::programMediaEnded, sections_.get(),
            &SectionController::follow);
    connect(rundown_.get(), &RundownController::serviceOpened, sections_.get(), &SectionController::follow);
    connect(this, &ShowConsole::sessionChanged, sections_.get(), &SectionController::follow);
    connect(stack_ctl_.get(), &StackController::autoAdvanceChanged, sections_.get(),
            &SectionController::follow);
    connect(stack_ctl_.get(), &StackController::sidesSwapped, this,
            [this](const QString& stack_id) { swapped_stack_ = stack_id.toStdString(); });
    connect(&engine_, &ShowEngine::outputHostChanged, this, &ShowConsole::hand_out_output_host);
    auto& playback = engine_.playback();
    connect(&playback, &PlaybackController::previewChanged, this,
            &ShowConsole::previewRevisionChanged);

    // The outputs were edited (a theme, a name, the order): the
    // controllers keep them through the show's setup, and once kept, what is
    // live is rebuilt. Switching one on or off is this computer's alone, and
    // the session has rebuilt for it. Destinations change only how they are
    // shown.
    connect(themes_.get(), &ThemeController::outputsEdited, this,
            &ShowConsole::rebuild_after_outputs_edited);
    connect(output_settings_.get(), &OutputSettingsController::outputsEdited, this, [this] {
        rebuild_after_outputs_edited();
        // An output new, renamed or of another shape has other theme libraries,
        // and its themes are fitted to the shape.
        themes_->library_changed();
    });
    connect(output_settings_.get(), &OutputSettingsController::outputsSwitched, this,
            &ShowConsole::apply_outputs_on);
    connect(destinations_.get(), &DestinationsController::restoreRequested, &engine_,
            &ShowEngine::restore_destinations);

    connect(rundown_.get(), &RundownController::errorOccurred, this, &ShowConsole::errorOccurred);
    connect(themes_.get(), &ThemeController::errorOccurred, this, &ShowConsole::errorOccurred);
    connect(stack_ctl_.get(), &StackController::errorOccurred, this, &ShowConsole::errorOccurred);
    connect(output_settings_.get(), &OutputSettingsController::errorOccurred, this,
            &ShowConsole::errorOccurred);
    connect(live_.get(), &LiveController::errorOccurred, this, &ShowConsole::errorOccurred);
    connect(&engine_.mixer(), &MixerController::errorOccurred, this, &ShowConsole::errorOccurred);

    connect(this, &ShowConsole::sessionChanged, this, &ShowConsole::mediaStateChanged);
    // Before anything reads the media state on a side, so the playback's
    // ticks compare with no later a reading than the seek bar's.
    connect(this, &ShowConsole::mediaStateChanged, &playback,
            [&playback] { playback.media_state_announced(); });
    connect(&playback, &PlaybackController::mediaStateChanged, this,
            &ShowConsole::mediaStateChanged);
    // What is live says what of it is still on its way, as that changes.
    connect(&engine_, &ShowEngine::composed, this, &ShowConsole::follow_live_arrivals);
    connect(&library_.arrivals(), &MediaArrivals::changed, this, &ShowConsole::follow_live_arrivals);
    for (auto* side : sides()) {
        wire_side(*side);
    }
    // Focus moved without anything going live: the line map and the live
    // rundown row show the focused stack, so they follow before anything
    // reads them.
    connect(stack_ctl_.get(), &StackController::focusedStackChanged, this, [this]() {
        for (auto* side : sides()) {
            side->lines()->reload();
        }
        rundown_->items()->notify_selection_changed();
        emit focusedStackChanged();
        // The sides show another stack's media with it.
        emit mediaStateChanged();
    });
}

void ShowConsole::run_in_view(std::string& view_stack, const std::function<void()>& fn)
{
    if (view_scope_) {
        fn();
        return;
    }
    auto& session = engine_.session();
    ViewScope scope;
    scope.view_stack = &view_stack;
    scope.console = session.focused_stack_id();
    scope.console_held = session.focused_stack().holds_content();
    if (!view_stack.empty()) {
        session.set_focused_stack_id(view_stack);
    }
    scope.entered = session.focused_stack_id();
    view_scope_ = std::move(scope);
    try {
        fn();
    } catch (...) {
        leave_view();
        throw;
    }
    leave_view();
}

void ShowConsole::leave_view()
{
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): only run_in_view calls it, in the scope it set.
    ViewScope scope = std::move(*view_scope_);
    view_scope_.reset();
    auto& session = engine_.session();
    const auto landed = session.focused_stack_id();
    // Content the command sent live elsewhere takes the view's tab with it.
    if (landed != scope.entered) {
        *scope.view_stack = landed;
    }
    // The console keeps its tab, unless the command left it with nothing
    // live or cued: then it moves as it would after clearing it itself.
    std::string console = scope.console;
    const auto* was = session.find_stack(console);
    if (scope.console_held && was != nullptr && !was->holds_content()) {
        if (const auto* front = session.frontmost_holding()) {
            console = front->id();
        }
    }
    session.set_focused_stack_id(console);
    const bool swapped = scope.entered != scope.console || landed != scope.console
                         || console != scope.console;
    if (scope.pending) {
        after_mutation(scope.rebuild);
    } else if (swapped) {
        for (auto* side : sides()) {
            side->lines()->reload();
        }
        rundown_->items()->notify_selection_changed();
        stack_ctl_->refresh_state();
        emit focusedStackChanged();
        emit sessionChanged();
    }
}

ScheduleController& ShowConsole::open_schedule(std::string program,
                                               ScheduleController::Sources sources)
{
    schedule_ = std::make_unique<ScheduleController>(
        ScheduleController::Show{engine_, *rundown(), *themes()}, std::move(program), std::move(sources));
    auto* schedule = schedule_.get();
    // What it plays is live: the show follows it, and the stacks' own
    // auto-advance it sets.
    connect(schedule, &ScheduleController::liveChanged, this, &ShowConsole::played_on);
    connect(schedule, &ScheduleController::errorOccurred, this, &ShowConsole::errorOccurred);
    // An entry added, moved, removed or edited; the program's stacks set.
    connect(rundown(), &RundownController::liveChanged, schedule, &ScheduleController::edited);
    connect(stacks(), &StackController::stacksChanged, schedule, &ScheduleController::edited);
    return *schedule;
}

void ShowConsole::work_settings(const std::vector<model::Action>& actions)
{
    const auto attempt = [this](const auto& change) {
        QString why;
        try {
            why = change();
        } catch (const std::exception& ex) {
            why = report_entry_error("work_settings", ex);
        }
        if (!why.isEmpty()) {
            emit errorOccurred(why);
        }
    };
    // One that the library keeps, which another connection may be writing to.
    const auto save = [&](const auto& change) {
        attempt([&] {
            std::optional<db::BusyWait> wait;
            if (auto* db = library_.database(); db != nullptr) {
                wait.emplace(*db, k_landing_save_wait_ms);
            }
            return change();
        });
    };
    std::vector<model::OutputAction> outputs;
    for (const auto& action : actions) {
        if (const auto* mixer = std::get_if<model::MixerAction>(&action)) {
            attempt([&] { return engine_.mixer().work(*mixer); });
        } else if (const auto* output = std::get_if<model::OutputAction>(&action)) {
            outputs.push_back(*output);
        }
    }
    if (!outputs.empty()) {
        save([&] {
            output_settings_->work(outputs);
            // What an output has just been given is heard on it from the start.
            engine_.mixer().sync();
            return QString();
        });
    }
}

void ShowConsole::played_on()
{
    stack_ctl_->auto_advance_changed_elsewhere();
    after_mutation(true);
}

void ShowConsole::after_mutation(bool rebuild_models)
{
    if (view_scope_) {
        // A command for another view is still running against its own tab.
        // Announce once the console has its focus back, so nothing showing
        // the console reads the other view's stack.
        view_scope_->pending = true;
        view_scope_->rebuild = view_scope_->rebuild || rebuild_models;
        return;
    }
    // Before anything reloads: the views on the focused stack's sides still
    // stand as they did.
    if (std::exchange(swapped_stack_, std::nullopt) == engine_.session().focused_stack_id()) {
        emit focusedSidesSwapping();
    }
    engine_.follow_live();
    emit previewRevisionChanged();
    if (rebuild_models) {
        rundown_->items()->reload();
        for (auto* side : sides()) {
            side->lines()->reload();
        }
        // An output added, removed, renamed or switched on or off: refresh
        // the host's names and which output each screen's row names.
        const bool outputs_changed = outputs_model_->reload();
        if (outputs_on_model_->reload() || outputs_changed) {
            sync_output_host_state();
        }
    } else {
        outputs_model_->notify_rows_changed();
        outputs_on_model_->notify_rows_changed();
        for (auto* side : sides()) {
            side->lines()->notify_rows_changed();
        }
    }
    // An output's canvas can change without the rows doing so.
    output_previews_->refresh_slide_aspect();
    stack_ctl_->refresh_state();
    // Before the signals: what follows from them is presented with it.
    engine_.queue_present();
    emit focusedStackChanged();
    emit sessionChanged();
}

void ShowConsole::follow_live_arrivals()
{
    // Most of the time every file is here: nothing to look through.
    QVariantList arrivals;
    if (!library_.arrivals().empty()) {
        for (const auto& path : engine_.live_media()) {
            auto arrival = library_.arrivals().at(path);
            if (!arrival.isEmpty()) {
                arrival.insert(QStringLiteral("file"),
                               QString::fromStdString(std::string(model::media_basename(path))));
                arrivals.push_back(arrival);
            }
        }
    }
    if (arrivals != live_arrivals_) {
        live_arrivals_ = std::move(arrivals);
        emit liveArrivalsChanged();
    }
}

}  // namespace seventhslide::app
