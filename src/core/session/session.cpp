#include "seventhslide/session/session.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/stack.hpp"
#include "seventhslide/model/output_library.hpp"
#include "seventhslide/util/find.hpp"

#include <algorithm>
#include <utility>

namespace seventhslide::session {
namespace {

/// Do ``action`` to the video or audio live in ``live``, if any.
void work_media(StackRuntime& live, const model::MediaAction& action)
{
    const bool ended = live.media_ended();
    switch (action.work) {
    case model::MediaWork::Play:
        (void)live.media_play();
        break;
    case model::MediaWork::Pause:
        (void)live.media_pause();
        break;
    case model::MediaWork::Restart:
        (void)live.media_restart();
        break;
    case model::MediaWork::Seek:
        (void)live.media_seek(action.seconds);
        break;
    case model::MediaWork::Skip:
        (void)live.media_skip(action.seconds);
        break;
    }
    if (ended && model::takes_seconds(action.work)) {
        // Moved from its end, a video would play on.
        (void)live.media_pause();
    }
}

} // namespace

Session::Session(layout::ITextMeasurer& measurer)
    : measurer_(measurer)
{
    theme_priority_ = model::normalize_theme_priority({});
    set_stacks({}, {});
}

StackBuildContext Session::build_context() const
{
    return StackBuildContext{
        measurer_,
        outputs_on(),
        theme_priority_,
        ccli_licence_number_,
        organization_name_,
        service_themes_,
        message_,
        linked_words_,
    };
}

canvas::Links Session::links() const
{
    canvas::Links out;
    const auto note = [&out](const canvas::TextLink& link) {
        if (link.on()) {
            canvas::add_link(out, link.key(), link.seconds);
        }
    };
    const auto note_theme = [&note](const theme::ResolvedTheme& theme) {
        for (const auto ctx : theme::k_element_contexts) {
            for (const auto& element : theme.elements.at(ctx)) {
                note(element.object.text_link);
            }
        }
    };
    for (const auto& stack : stacks_) {
        for (const auto side : {StackSide::Program, StackSide::Preview}) {
            const auto* runtime = stack.side(side);
            if (runtime == nullptr) {
                continue;
            }
            for (const auto& output : runtime->last_build().outputs) {
                note_theme(output.theme);
                std::ranges::for_each(output.segment_themes, note_theme);
                for (const auto& slide : output.compiled_slides) {
                    for (const auto& object : slide.objects) {
                        if (object.text) {
                            note(object.text->text_link);
                        }
                    }
                }
            }
        }
    }
    return out;
}

const Stack* Session::find_stack(std::string_view id) const noexcept
{
    return util::find_by(stacks_, id, &Stack::id);
}

Stack* Session::find_stack(std::string_view id) noexcept
{
    return util::find_by(stacks_, id, &Stack::id);
}

const StackRuntime* Session::runtime(const Slot& slot) const noexcept
{
    const auto* stack = find_stack(slot.stack_id);
    return stack != nullptr ? stack->side(slot.side) : nullptr;
}

StackRuntime* Session::runtime(const Slot& slot) noexcept
{
    return const_cast<StackRuntime*>(std::as_const(*this).runtime(slot));
}

const Stack& Session::focused_stack() const
{
    if (const auto* stack = find_stack(focused_stack_id_)) {
        return *stack;
    }
    return stacks_.back();
}

Stack& Session::focused_stack()
{
    return const_cast<Stack&>(std::as_const(*this).focused_stack());
}

std::vector<const Stack*> Session::occupied_stacks() const
{
    std::vector<const Stack*> out;
    for (const auto& stack : stacks_) {
        if (stack.program.occupied()) {
            out.push_back(&stack);
        }
    }
    return out;
}

const Stack* Session::frontmost_holding() const noexcept
{
    const auto it = std::find_if(stacks_.rbegin(), stacks_.rend(),
                                 [](const Stack& s) { return s.holds_content(); });
    return it != stacks_.rend() ? &*it : nullptr;
}

std::string Session::focused_stack_id() const
{
    return focused_stack().id();
}

void Session::set_focused_stack_id(std::string id)
{
    if (find_stack(id)) {
        focused_stack_id_ = std::move(id);
    }
}

void Session::arm_send_to(std::string id)
{
    if (id.empty() || find_stack(id)) {
        armed_send_to_ = std::move(id);
    }
}

std::string Session::resolve_target_stack(std::string_view item_type) const
{
    return model::resolve_stack_id(stack_defs_, type_defaults_, armed_send_to_, item_type);
}

std::string Session::resolve_planned_stack(std::string_view item_type,
                                           std::string_view item_override) const
{
    return model::resolve_stack_id(stack_defs_, type_defaults_, item_override, item_type);
}

const model::ServiceItem* Session::find_service_item(std::int64_t item_id) const noexcept
{
    return util::find_by(service_items_, item_id, &model::ServiceItem::item_id);
}

int Session::service_row_of(std::int64_t item_id) const noexcept
{
    const auto* item = find_service_item(item_id);
    return item != nullptr ? static_cast<int>(item - service_items_.data()) : -1;
}

std::string Session::planned_stack_of(const model::ServiceItem& item) const
{
    return resolve_planned_stack(item.item_type, model::service_item_stack_id(item));
}

bool Session::takes_action(const model::ServiceItem& item, const model::Action& action) const
{
    if (const auto* timer = std::get_if<model::TimerAction>(&action)) {
        return timers_ != nullptr && timers_->takes_actions(timer->timer_uid);
    }
    if (std::holds_alternative<model::MessageAction>(action)) {
        return true;
    }
    // One that hides ``item`` is kept: other outputs may show it.
    if (const auto* shows = std::get_if<model::OutputAction>(&action)) {
        return find_output(shows->output_id) != nullptr
            && (!model::works_stack(shows->work) || find_stack(shows->id) != nullptr);
    }
    if (const auto* display = std::get_if<model::DisplayAction>(&action)) {
        if ((display->of == model::DisplayAction::Of::Output && find_output(display->id) == nullptr)
            || (display->of == model::DisplayAction::Of::Stack && find_stack(display->id) == nullptr)) {
            return false;
        }
    } else if (const auto* clear = std::get_if<model::ClearAction>(&action)) {
        if (find_stack(clear->stack_id) == nullptr) {
            return false;
        }
    } else if (const auto* media = std::get_if<model::MediaAction>(&action)) {
        if (find_stack(media->stack_id) == nullptr) {
            return false;
        }
    } else if (const auto* mixer = std::get_if<model::MixerAction>(&action)) {
        return mixer->of == model::MixerAction::Of::Output ? find_output(mixer->id) != nullptr
                                                           : find_stack(mixer->id) != nullptr;
    } else {
        const auto* played = find_service_item(std::get<model::PlayAction>(action).item_id);
        if (played == nullptr || played->item_id == item.item_id) {
            return false;
        }
    }
    return item.item_type == model::k_item_type_divider || !action_changes(action, planned_stack_of(item));
}

bool Session::action_changes(const model::Action& action, std::string_view stack_id) const
{
    if (std::holds_alternative<model::TimerAction>(action)
        || std::holds_alternative<model::MessageAction>(action)
        || model::changes_settings(action)) {
        return false;
    }
    if (const auto* display = std::get_if<model::DisplayAction>(&action)) {
        return display->what == model::Display::Freeze && display->on
            && display->of == model::DisplayAction::Of::Stack && display->id == stack_id;
    }
    if (const auto* clear = std::get_if<model::ClearAction>(&action)) {
        return clear->stack_id == stack_id;
    }
    if (const auto* media = std::get_if<model::MediaAction>(&action)) {
        return media->stack_id == stack_id;
    }
    const auto& played = *find_service_item(std::get<model::PlayAction>(action).item_id);
    if (played.item_type != model::k_item_type_divider) {
        return planned_stack_of(played) == stack_id;
    }
    const auto first = service_items_.begin() + (&played - service_items_.data()) + 1;
    const auto last = std::ranges::find(first, service_items_.end(), model::k_item_type_divider,
                                        &model::ServiceItem::item_type);
    return std::any_of(first, last, [&](const auto& row) { return planned_stack_of(row) == stack_id; });
}

bool Session::action_runs(const model::ServiceItem& item, const model::Action& action,
                          std::string_view own_stack) const
{
    const auto* display = std::get_if<model::DisplayAction>(&action);
    const auto* mixer = std::get_if<model::MixerAction>(&action);
    const bool off = (display != nullptr && display->on && display->of == model::DisplayAction::Of::Output
                      && !output_is_on(display->id))
                  || (mixer != nullptr && mixer->of == model::MixerAction::Of::Output && !output_is_on(mixer->id));
    return !off && takes_action(item, action) && !action_changes(action, own_stack);
}

bool Session::start_section(int index)
{
    if (index < 0 || index >= static_cast<int>(service_items_.size())) {
        return false;
    }
    const auto& divider = service_items_[static_cast<std::size_t>(index)];
    if (divider.item_type != model::k_item_type_divider || model::actions_of(divider).empty()) {
        return false;
    }
    section_ = divider.item_id.value_or(0);
    before_landing(nullptr, divider, {});
    (void)run_actions(divider, {}, Land::Live);
    return true;
}

int Session::divider_over(int row) const
{
    for (int r = row - 1; r >= 0; --r) {
        if (service_items_[static_cast<std::size_t>(r)].item_type == model::k_item_type_divider) {
            return r;
        }
    }
    return -1;
}

std::optional<model::ServiceItem> Session::section_started_by(const model::ServiceItem& item, const Stack& stack)
{
    const int row = divider_over(static_cast<int>(&item - service_items_.data()));
    const auto id = row < 0 ? 0 : service_items_[static_cast<std::size_t>(row)].item_id.value_or(0);
    const bool plays_on = item.kind() == model::ContentKind::Audio && stack.service_item
                       && divider_over(service_row_of(*stack.service_item)) == row;
    if (id == section_ || plays_on) {
        return std::nullopt;
    }
    section_ = id;
    if (row < 0) {
        return std::nullopt;
    }
    auto section = service_items_[static_cast<std::size_t>(row)];
    (void)model::edit_actions(section, [](const model::Action& action) { return !action.header_only; });
    return section;
}

void Session::set_settings_hook(SettingsHook hook)
{
    settings_hook_ = std::move(hook);
}

void Session::before_landing(const model::ServiceItem* section, const model::ServiceItem& item,
                             std::string_view own_stack)
{
    using Of = model::DisplayAction::Of;
    std::vector<model::Action> settings;
    for (const auto* row : {section, &item}) {
        if (row == nullptr) {
            continue;
        }
        for (auto& action : model::actions_of(*row)) {
            if (!action_runs(*row, action, own_stack)) {
                continue;
            }
            if (model::changes_settings(action)) {
                settings.push_back(std::move(action));
                continue;
            }
            const auto* display = std::get_if<model::DisplayAction>(&action);
            if (display == nullptr) {
                continue;
            }
            const auto& id = display->id;
            const bool on = display->on;
            if (display->what == model::Display::Freeze) {
                if (display->of == Of::All) {
                    set_global_freeze(on);
                } else if (display->of == Of::Output && output_is_frozen(id) != on) {
                    (void)toggle_output_freeze(id);
                } else if (display->of == Of::Stack && stack_is_frozen(id) != on) {
                    (void)toggle_stack_freeze(id);
                }
            } else if (display->of == Of::All) {
                settle_for_global_blank(on);
            } else if (display->of == Of::Output && output_is_blank(id) != on) {
                settle_for_blank(id);
            } else if (display->of == Of::Stack && stack_is_blank(id) != on) {
                find_stack(id)->program.player().settle();
            }
        }
    }
    // After every freeze: what is held is what showed before the settings changed.
    if (!settings.empty() && settings_hook_) {
        settings_hook_(settings);
    }
}

void Session::set_blank(const model::DisplayAction& action)
{
    using Of = model::DisplayAction::Of;
    if (action.of == Of::All) {
        set_global(&model::OutputConfig::exempt_from_global_blank, &OutputToggles::blank, action.on);
    } else if (action.of == Of::Output) {
        output_toggles_[action.id].blank = action.on;
    } else if (auto* stack = find_stack(action.id); stack != nullptr) {
        // An empty stack has nothing to hide (toggle_stack_blank).
        stack->display.blank = action.on && (stack->display.blank || stack->program.occupied());
    }
}

std::vector<std::int64_t> Session::run_actions(const model::ServiceItem& item, std::string_view own_stack,
                                               Land land)
{
    std::vector<std::int64_t> rows;
    for (const auto& action : model::actions_of(item)) {
        // One that changes a setting was done first (before_landing).
        if (model::changes_settings(action) || !action_runs(item, action, own_stack)) {
            continue;
        }
        if (const auto* clear = std::get_if<model::ClearAction>(&action)) {
            (void)clear_stack(clear->stack_id);
            continue;
        }
        if (const auto* timer = std::get_if<model::TimerAction>(&action)) {
            timers_asked_.push_back(*timer);
            continue;
        }
        if (const auto* display = std::get_if<model::DisplayAction>(&action)) {
            // Its freezes went first (before_landing).
            if (display->what == model::Display::Blank) {
                set_blank(*display);
            }
            continue;
        }
        if (const auto* message = std::get_if<model::MessageAction>(&action)) {
            set_message(message->text);
            continue;
        }
        if (const auto* media = std::get_if<model::MediaAction>(&action)) {
            work_media(find_stack(media->stack_id)->program, *media);
            continue;
        }
        const auto id = std::get<model::PlayAction>(action).item_id;
        const auto& played = *find_service_item(id);
        if (played.item_type == model::k_item_type_divider) {
            sections_asked_.push_back(id);
            continue;
        }
        auto& target = stack_or_focused(planned_stack_of(played));
        show_service_row(target, played, false);
        if (target.program.service_item_id() != id) {
            target.program.apply_live_from_service_item(played, build_context());
            arrive(target.program, StackSide::Program, land);
        } else if (starts_by_itself(target.program, land)) {
            (void)target.program.media_play();
        }
        rows.push_back(id);
    }
    return rows;
}

std::vector<std::int64_t> Session::take_sections_asked()
{
    return std::exchange(sections_asked_, {});
}

std::vector<model::TimerAction> Session::take_timers_asked()
{
    return std::exchange(timers_asked_, {});
}

Stack& Session::stack_or_focused(std::string_view stack_id)
{
    if (auto* stack = find_stack(stack_id)) {
        return *stack;
    }
    return focused_stack();
}

void Session::set_stacks(std::vector<model::StackDef> defs, model::StackTypeDefaults defaults)
{
    stack_defs_ = model::normalize_stacks(std::move(defs));
    type_defaults_ = model::normalize_type_defaults(std::move(defaults), stack_defs_);

    std::vector<Stack> next;
    next.reserve(stack_defs_.size());
    for (const auto& def : stack_defs_) {
        if (auto* existing = find_stack(def.id)) {
            next.push_back(std::move(*existing));
        } else {
            Stack stack;
            stack.program.id = def.id;
            next.push_back(std::move(stack));
        }
    }
    stacks_ = std::move(next);
    if (!find_stack(focused_stack_id_)) {
        focused_stack_id_ = stacks_.back().id();
    }
    if (!find_stack(service_stack_id_)) {
        service_stack_id_.clear();
    }
    if (!find_stack(armed_send_to_)) {
        armed_send_to_.clear();
    }
    rebuild();
    attach_players();
}

void Session::set_preview_stacks(const std::set<std::string, std::less<>>& stack_ids)
{
    for (auto& stack : stacks_) {
        const bool wanted = stack_ids.contains(stack.id());
        if (wanted == stack.preview.has_value()) {
            continue;
        }
        if (wanted) {
            stack.preview.emplace();
            stack.preview->id = stack.id();
        } else {
            stack.preview.reset();
            // What was cued is gone, and its blank with it.
            stack.display.preview_blank = false;
        }
    }
}

std::set<std::string, std::less<>> Session::preview_stack_ids() const
{
    std::set<std::string, std::less<>> out;
    for (const auto& stack : stacks_) {
        if (stack.preview) {
            out.insert(stack.id());
        }
    }
    return out;
}

void Session::set_outputs(std::vector<model::OutputConfig> outputs)
{
    outputs_ = std::move(outputs);
    // Blank, freeze and held frames follow the output id, so every output
    // needs one before anything plays.
    (void)model::ensure_output_ids(outputs_);
    rebuild();
}

void Session::set_outputs_shown(std::vector<model::OutputConfig> outputs)
{
    outputs_ = std::move(outputs);
    sync_outputs_on();
}

void Session::set_theme_priority(std::vector<std::string> priority)
{
    theme_priority_ = model::normalize_theme_priority(priority);
    rebuild();
}

void Session::set_ccli_licence_number(std::string number)
{
    if (number == ccli_licence_number_) {
        return;
    }
    ccli_licence_number_ = std::move(number);
    // Its values are read when a song is built (``StackRuntime::sync_values``).
    rebuild();
}

void Session::set_organization_name(std::string name)
{
    if (name == organization_name_) {
        return;
    }
    organization_name_ = std::move(name);
    rebuild();
}

void Session::rebuild()
{
    // Outputs may have come and gone.
    prune_display_state();
    sync_outputs_on();
    const auto ctx = build_context();
    // Settings, outputs or themes changed under content, live or cued: re-show
    // it where it is rather than jumping every stack back to its first line.
    for_every_side([&](StackRuntime& st, StackSide) {
        if (st.has_build() || st.occupied()) {
            st.refresh(ctx);
        }
    });
    sync_output_holds();
}

StackSide Session::landing_side(const Stack& stack, Land land) noexcept
{
    return land == Land::Cue && stack.preview ? StackSide::Preview : StackSide::Program;
}

bool Session::starts_by_itself(const StackRuntime& live, Land land) const noexcept
{
    return live.playback().autoplay_intent
        && (land == Land::Section || autoplay_videos_ || !live.video_mode_active());
}

void Session::arrive(StackRuntime& runtime, StackSide side, Land land) const
{
    if (side == StackSide::Preview || !starts_by_itself(runtime, land)) {
        runtime.hold_media();
    }
}

void Session::show_service_row(Stack& stack, const model::ServiceItem& item, bool selected)
{
    stack.service_item = item.item_id;
    if (selected) {
        service_stack_id_ = stack.id();
    }
}

void Session::drop_service_row(Stack& stack)
{
    stack.service_item.reset();
    if (service_stack_id_ == stack.id()) {
        service_stack_id_.clear();
    }
}

template <class Load>
Slot Session::send_library(std::string_view item_type, std::string stack_id, Land land, Load load)
{
    if (stack_id.empty()) {
        stack_id = resolve_target_stack(item_type);
    }
    auto& stack = stack_or_focused(stack_id);
    const auto side = landing_side(stack, land);
    auto& landed = *stack.side(side);
    load(landed);
    arrive(landed, side, land);
    focused_stack_id_ = stack.id();
    if (side == StackSide::Preview) {
        stack.display.preview_blank = false;
    } else {
        drop_service_row(stack);
    }
    return {stack.id(), side};
}

Slot Session::play_song(model::Song song, std::string stack_id, Land land)
{
    return send_library(model::k_item_type_song, std::move(stack_id), land, [&](StackRuntime& runtime) {
        runtime.play_song(std::move(song), build_context());
    });
}

Slot Session::play_bible(model::BiblePassage bible, std::string stack_id, Land land)
{
    return send_library(model::k_item_type_bible, std::move(stack_id), land, [&](StackRuntime& runtime) {
        runtime.play_bible(std::move(bible), build_context());
    });
}

Slot Session::play_freeform(LiveFreeformContent content, std::string stack_id, Land land)
{
    return send_library(model::k_item_type_freeform, std::move(stack_id), land, [&](StackRuntime& runtime) {
        runtime.play_freeform(std::move(content), build_context());
    });
}

Slot Session::play_media(LiveMediaContent media, std::string stack_id, Land land)
{
    return send_library(model::to_string(media.kind), std::move(stack_id), land, [&](StackRuntime& runtime) {
        runtime.play_media(std::move(media), build_context());
    });
}

void Session::open_service(std::optional<std::int64_t> service_id,
                           theme::OutputThemeMap service_themes,
                           std::vector<model::ServiceItem> items)
{
    if (service_id != service_id_ || items != service_items_) {
        ++service_items_revision_;
    }
    service_id_ = service_id;
    service_themes_ = std::move(service_themes);
    service_items_ = std::move(items);
    section_ = 0;
    sections_asked_.clear();
    timers_asked_.clear();
    clear_all_stacks();
    focused_stack_id_ = stacks_.back().id();
}

std::optional<Slot> Session::select_service_item(int index, bool focus_target, Land land, Actions actions)
{
    if (index < 0 || index >= static_cast<int>(service_items_.size())) {
        return std::nullopt;
    }
    const auto& item = service_items_[static_cast<std::size_t>(index)];
    return land_service_item(item, stack_or_focused(planned_stack_of(item)), focus_target, land, actions);
}

std::optional<Slot> Session::send_service_item_to(int index, std::string_view stack_id, Land land)
{
    auto* stack = find_stack(stack_id);
    if (stack == nullptr || index < 0 || index >= static_cast<int>(service_items_.size())) {
        return std::nullopt;
    }
    return land_service_item(service_items_[static_cast<std::size_t>(index)], *stack, true, land,
                             Actions::Run);
}

std::optional<Slot> Session::land_service_item(const model::ServiceItem& item, Stack& stack,
                                              bool focus_target, Land land, Actions actions)
{
    if (item.item_type == model::k_item_type_divider) {
        return std::nullopt;
    }
    const auto side = landing_side(stack, land);
    const bool runs = side == StackSide::Program && actions == Actions::Run && planned_stack_of(item) == stack.id();
    const auto section = runs ? section_started_by(item, stack) : std::nullopt;
    if (runs) {
        before_landing(section ? &*section : nullptr, item, stack.id());
    }
    auto& landed = *stack.side(side);
    landed.apply_live_from_service_item(item, build_context());
    arrive(landed, side, land);
    if (focus_target) {
        focused_stack_id_ = stack.id();
    }
    if (side == StackSide::Preview) {
        // Cued, not live: the selected row is what is live, and the item's
        // actions run at the take.
        stack.display.preview_blank = false;
        return Slot{stack.id(), side};
    }
    if (planned_stack_of(item) != stack.id()) {
        // Sent off its plan, once: the row alone, and the rundown keeps its
        // place, as it does for a library send. The stack keeps no row of
        // the service, so nothing steps on from it there.
        drop_service_row(stack);
        return Slot{stack.id(), side};
    }
    show_service_row(stack, item, true);
    // The section's go first, so the item's win.
    if (section) {
        (void)run_actions(*section, stack.id(), land);
    }
    if (runs) {
        (void)run_actions(item, stack.id(), land);
    }
    return Slot{stack.id(), side};
}

void Session::patch_service_item_data(std::int64_t item_id, nlohmann::json data)
{
    for (auto& item : service_items_) {
        if (item.item_id && *item.item_id == item_id) {
            auto patched = data.is_object() ? std::move(data) : nlohmann::json::object();
            if (patched != item.data) {
                item.data = std::move(patched);
                ++service_items_revision_;
            }
            return;
        }
    }
}

void Session::replace_service_items(std::vector<model::ServiceItem> items)
{
    if (items != service_items_) {
        ++service_items_revision_;
    }
    service_items_ = std::move(items);
    for (auto& stack : stacks_) {
        if (stack.service_item && find_service_item(*stack.service_item) == nullptr) {
            drop_service_row(stack);
        }
    }
}

void Session::refresh_service_item(std::int64_t item_id)
{
    const auto* item = find_service_item(item_id);
    if (item == nullptr) {
        return;
    }
    const auto ctx = build_context();
    for_every_side([&](StackRuntime& st, StackSide side) {
        if (st.service_item_id() != item_id) {
            return;
        }
        // A row made another kind of item loads anew, as it would be sent.
        if (st.refresh_from_service_item(*item, ctx)) {
            arrive(st, side, Land::Live);
        }
    });
}

bool Session::refresh_freeform(const LiveFreeformContent& content)
{
    const auto ctx = build_context();
    bool any = false;
    for_every_side([&](StackRuntime& st, StackSide) { any = st.refresh_freeform(content, ctx) || any; });
    return any;
}

void Session::set_service_themes(theme::OutputThemeMap service_themes)
{
    service_themes_ = std::move(service_themes);
    rebuild();
}

bool Session::clear(const Slot& slot)
{
    if (slot.side == StackSide::Program) {
        return clear_stack(slot.stack_id);
    }
    auto* stack = find_stack(slot.stack_id);
    auto* preview = stack != nullptr ? stack->side(StackSide::Preview) : nullptr;
    if (preview == nullptr) {
        return false;
    }
    preview->clear(build_context());
    stack->display.preview_blank = false;
    refocus_if_emptied(*stack);
    return true;
}

bool Session::transition(std::string_view stack_id, std::optional<model::Transition> how)
{
    auto* stack = find_stack(stack_id);
    // Either side may be empty: an empty Preview takes the stack off the air
    // and what was live goes back to be cued; both empty, nothing would move.
    if (stack == nullptr || !stack->preview
        || (!stack->preview->occupied() && !stack->program.occupied())) {
        return false;
    }
    // Where each side stands now: what is live, to go back to; what is cued,
    // to carry on from (played in Preview, it may have reached its end).
    stack->program.sync_playback();
    stack->preview->sync_playback();
    // Where what is cued plans to play is asked now, at the take: a row whose
    // stack is changed while it waits is taken by its plan as it then is.
    const auto item_id = stack->preview->service_item_id();
    const auto* item = item_id ? find_service_item(*item_id) : nullptr;
    const bool planned = item != nullptr && planned_stack_of(*item) == stack->id();
    const auto section = planned ? section_started_by(*item, *stack) : std::nullopt;
    if (planned) {
        before_landing(section ? &*section : nullptr, *item, stack->id());
    }
    std::swap(stack->program, *stack->preview);
    auto& live = stack->program;
    auto& cued = *stack->preview;
    // Each side's blank goes with it; a freeze holds the outputs, not a side.
    std::swap(stack->display.blank, stack->display.preview_blank);

    live.player().arrive(how);
    // Playing, it plays on; paused, it plays from where it stands, as Play
    // would have it (over again, played to its end in Preview), unless it
    // waits for Play.
    if (live.playback().is_playing || starts_by_itself(live, Land::Live)) {
        (void)live.media_play();
    } else {
        // Played to its end in Preview, it waits at its start.
        if (live.media_ended()) {
            (void)live.media_seek(0.0);
        }
        live.hold_media();
    }
    cued.hold_media();

    // The selected row is what is live, and its actions run.
    if (planned) {
        show_service_row(*stack, *item, true);
        if (section) {
            (void)run_actions(*section, stack->id(), Land::Live);
        }
        (void)run_actions(*item, stack->id(), Land::Live);
    } else {
        // Content, or a row sent here off its plan (send_service_item_to),
        // which goes alone and leaves the rundown where it was.
        drop_service_row(*stack);
    }
    return true;
}

bool Session::clear_stack(std::string_view id)
{
    auto* stack = find_stack(id);
    if (!stack) {
        return false;
    }
    stack->program.clear(build_context());
    // A cleared stack starts over: not blanked or frozen. What is cued keeps
    // its own blank.
    stack->display = {.preview_blank = stack->display.preview_blank};
    drop_service_row(*stack);
    refocus_if_emptied(*stack);
    return true;
}

void Session::refocus_if_emptied(const Stack& stack)
{
    if (focused_stack_id_ != stack.id() || stack.holds_content()) {
        return;
    }
    const auto* front = frontmost_holding();
    focused_stack_id_ = front != nullptr ? front->id() : stacks_.back().id();
}

void Session::clear_all_stacks()
{
    const auto ctx = build_context();
    for_every_side([&](StackRuntime& st, StackSide) { st.clear(ctx); });
    for (auto& stack : stacks_) {
        stack.display = {};
        drop_service_row(stack);
    }
}

int Session::service_item_index() const
{
    return service_item_index_on(service_stack_id_);
}

int Session::service_item_index_on(std::string_view stack_id) const
{
    const auto* stack = find_stack(stack_id);
    return stack != nullptr && stack->service_item ? service_row_of(*stack->service_item) : -1;
}

bool Session::has_build() const noexcept
{
    return std::any_of(stacks_.begin(), stacks_.end(),
                       [](const Stack& stack) { return stack.program.has_build(); });
}

void Session::set_players(PlayerFor player_for)
{
    player_for_ = std::move(player_for);
    attach_players();
}

void Session::attach_players()
{
    // Every side holding video or audio plays it: a Program's goes to the
    // outputs, a Preview's only to its well (the app routes each by the side
    // its item is on).
    for_every_side([this](StackRuntime& st, StackSide side) {
        const auto instance = st.media_instance();
        st.set_media_player(player_for_ && instance != 0 ? player_for_(instance, st.content_kind(), side)
                                                         : nullptr);
    });
}

std::vector<Session::ObjectVideo> Session::object_videos() const
{
    std::vector<ObjectVideo> out;
    for (auto it = stacks_.rbegin(); it != stacks_.rend(); ++it) {
        for (auto& video : it->program.object_videos()) {
            const auto listed = std::find_if(out.begin(), out.end(), [&](const ObjectVideo& v) {
                return v.video.key == video.key;
            });
            if (listed != out.end()) {
                listed->video.merge(video);
            } else {
                out.push_back({it->id(), std::move(video)});
            }
        }
    }
    std::reverse(out.begin(), out.end());
    return out;
}

void Session::sync_playback()
{
    for (auto& stack : stacks_) {
        stack.program.sync_playback();
    }
}

bool Session::program_media_ended(std::string_view stack_id) const
{
    const auto* stack = find_stack(stack_id);
    return stack != nullptr && stack->program.media_ended();
}

// --- on / off ---

bool Session::output_is_on(std::string_view output_id) const
{
    return find_output(output_id) != nullptr && !off_output_ids_.contains(output_id);
}

bool Session::set_output_on(std::string_view output_id, bool on)
{
    const auto* oc = find_output(output_id);
    if (oc == nullptr) {
        return false;
    }
    if (on == output_is_on(oc->id)) {
        return true;
    }
    if (on) {
        off_output_ids_.erase(off_output_ids_.find(oc->id));
    } else {
        if (outputs_on().size() <= 1) {
            return false;
        }
        off_output_ids_.insert(oc->id);
    }
    rebuild();
    return true;
}

void Session::set_outputs_off(std::set<std::string, std::less<>> output_ids)
{
    if (output_ids == off_output_ids_) {
        return;
    }
    off_output_ids_ = std::move(output_ids);
    rebuild();
}

void Session::sync_outputs_on()
{
    // Every output off would leave nothing to show: the first stays on.
    const bool any_on = std::any_of(outputs_.begin(), outputs_.end(), [this](const auto& oc) {
        return !off_output_ids_.contains(oc.id);
    });
    if (!any_on && !outputs_.empty()) {
        off_output_ids_.erase(off_output_ids_.find(outputs_.front().id));
    }
    outputs_on_.clear();
    if (off_output_ids_.empty()) {
        return;
    }
    for (const auto& oc : outputs_) {
        if (!off_output_ids_.contains(oc.id)) {
            outputs_on_.push_back(oc);
        }
    }
}

// --- blank / freeze ---

const model::OutputConfig* Session::find_output(std::string_view output_id) const
{
    return model::find_output_by_id(outputs_, output_id);
}

bool Session::output_is_blank(std::string_view output_id) const
{
    const auto it = output_toggles_.find(output_id);
    return it != output_toggles_.end() && it->second.blank;
}

bool Session::output_is_frozen(std::string_view output_id) const
{
    const auto it = output_toggles_.find(output_id);
    return it != output_toggles_.end() && it->second.frozen;
}

const model::OutputConfig* Session::primary_output() const noexcept
{
    for (const auto& oc : outputs_) {
        if (output_is_on(oc.id) && !oc.name.empty()) {
            return &oc;
        }
    }
    if (!outputs_.empty() && !outputs_.front().name.empty()) {
        return &outputs_.front();
    }
    return nullptr;
}

bool Session::global_on(bool model::OutputConfig::*exempt, bool OutputToggles::*flag) const
{
    bool any = false;
    for (const auto& oc : outputs_on()) {
        if (oc.*exempt) {
            continue;
        }
        const auto it = output_toggles_.find(oc.id);
        if (it == output_toggles_.end() || !(it->second.*flag)) {
            return false;
        }
        any = true;
    }
    return any;
}

void Session::set_global(bool model::OutputConfig::*exempt, bool OutputToggles::*flag, bool on)
{
    for (const auto& oc : outputs_on()) {
        if (!(oc.*exempt)) {
            output_toggles_[oc.id].*flag = on;
        }
    }
}

bool Session::global_blank() const
{
    return global_on(&model::OutputConfig::exempt_from_global_blank, &OutputToggles::blank);
}

bool Session::global_freeze() const
{
    return global_on(&model::OutputConfig::exempt_from_global_freeze, &OutputToggles::frozen);
}

void Session::set_global_blank(bool on)
{
    settle_for_global_blank(on);
    set_global(&model::OutputConfig::exempt_from_global_blank, &OutputToggles::blank, on);
}

void Session::set_global_freeze(bool on)
{
    set_global(&model::OutputConfig::exempt_from_global_freeze, &OutputToggles::frozen, on);
    sync_output_holds();
}

bool Session::toggle_output_blank(std::string_view output_id)
{
    const auto* oc = find_output(output_id);
    if (oc == nullptr) {
        return false;
    }
    auto& toggles = output_toggles_[oc->id];
    toggles.blank = !toggles.blank;
    settle_for_blank(oc->id);
    return true;
}

bool Session::toggle_output_freeze(std::string_view output_id)
{
    const auto* oc = find_output(output_id);
    if (oc == nullptr) {
        return false;
    }
    auto& toggles = output_toggles_[oc->id];
    toggles.frozen = !toggles.frozen;
    sync_output_holds();
    return true;
}

bool Session::toggle_stack_blank(std::string_view stack_id)
{
    auto* stack = find_stack(stack_id);
    if (stack == nullptr || (!stack->display.blank && !stack->program.occupied())) {
        return false;
    }
    stack->display.blank = !stack->display.blank;
    stack->program.player().settle();
    return true;
}

bool Session::toggle_preview_blank(std::string_view stack_id)
{
    auto* stack = find_stack(stack_id);
    if (stack == nullptr || !stack->preview
        || (!stack->display.preview_blank && !stack->preview->occupied())) {
        return false;
    }
    stack->display.preview_blank = !stack->display.preview_blank;
    stack->preview->player().settle();
    return true;
}

bool Session::toggle_stack_freeze(std::string_view stack_id)
{
    auto* stack = find_stack(stack_id);
    if (stack == nullptr || (!stack->display.frozen && !stack->program.occupied())) {
        return false;
    }
    auto& display = stack->display;
    display.frozen = !display.frozen;
    display.held.clear();
    if (display.frozen) {
        for (auto& frame : stack->program.scene_frames(build_context())) {
            // Copy the key first: moving the frame in the same call would
            // leave the key unsequenced against the move.
            const std::string output_id = frame.output_id;
            display.held.insert_or_assign(output_id, std::move(frame));
        }
    }
    return true;
}

void Session::clear_blank_freeze()
{
    for (const auto& [output_id, toggles] : output_toggles_) {
        if (toggles.blank) {
            settle_for_blank(output_id);
        }
    }
    for (auto& stack : stacks_) {
        if (stack.display.blank) {
            stack.program.player().settle();
        }
        if (stack.preview && stack.display.preview_blank) {
            stack.preview->player().settle();
        }
        stack.display = {};
    }
    output_toggles_.clear();
    sync_output_holds();
}

void Session::settle_for_global_blank(bool on)
{
    for (const auto& oc : outputs_on()) {
        if (!oc.exempt_from_global_blank && output_is_blank(oc.id) != on) {
            settle_for_blank(oc.id);
        }
    }
}

void Session::settle_for_blank(std::string_view output_id)
{
    for (auto& stack : stacks_) {
        stack.program.player().settle(output_id);
    }
}

bool Session::stack_is_blank(std::string_view stack_id) const
{
    const auto* stack = find_stack(stack_id);
    return stack != nullptr && stack->display.blank;
}

bool Session::preview_is_blank(std::string_view stack_id) const
{
    const auto* stack = find_stack(stack_id);
    return stack != nullptr && stack->display.preview_blank;
}

bool Session::stack_is_frozen(std::string_view stack_id) const
{
    const auto* stack = find_stack(stack_id);
    return stack != nullptr && stack->display.frozen;
}

void Session::sync_output_holds()
{
    // An output switched off shows nothing, so holds nothing.
    std::erase_if(output_holds_, [this](const auto& hold) {
        return !output_is_on(hold.first) || !output_is_frozen(hold.first);
    });
    const auto& on = outputs_on();
    const bool any_new = std::any_of(on.begin(), on.end(), [this](const auto& oc) {
        return output_is_frozen(oc.id) && !output_holds_.contains(oc.id);
    });
    if (!any_new) {
        return;
    }
    auto frames = stack_frames(build_context(), {});
    for (const auto& oc : on) {
        if (output_is_frozen(oc.id) && !output_holds_.contains(oc.id)) {
            output_holds_.emplace(oc.id, live_layers(oc, frames));
        }
    }
}

void Session::prune_display_state()
{
    std::erase_if(output_toggles_,
                  [this](const auto& entry) { return find_output(entry.first) == nullptr; });
    std::erase_if(off_output_ids_,
                  [this](const std::string& id) { return find_output(id) == nullptr; });
}

Session::StackFrames Session::stack_frames(const StackBuildContext& ctx,
                                           std::string_view only_output_id) const
{
    // Built once per stack for every output it reaches; a frozen stack shows
    // what it held instead. Audio builds no frame, so it neither covers the
    // stacks behind it nor becomes the frame an output reports.
    StackFrames frames(stacks_.size());
    for (std::size_t i = 0; i < stacks_.size(); ++i) {
        const auto& st = stacks_[i].program;
        if (st.occupied() && !st.audio_mode_active() && !stacks_[i].display.frozen) {
            frames[i] = st.scene_frames(ctx, only_output_id);
        }
    }
    return frames;
}

std::vector<scene::SceneFrame> Session::live_layers(const model::OutputConfig& oc,
                                                    StackFrames& frames) const
{
    std::vector<scene::SceneFrame> layers;
    for (std::size_t i = 0; i < stacks_.size(); ++i) {
        const auto& stack = stacks_[i];
        if (!model::output_enables(oc.disabled_stack_ids, stack.id())) {
            continue;
        }
        if (stack.display.frozen) {
            if (const auto held = stack.display.held.find(oc.id); held != stack.display.held.end()) {
                auto& frame = layers.emplace_back(held->second);
                frame.is_frozen = true;
                frame.stack_id = stack.id();
            }
            continue;
        }
        if (auto* frame = util::find_by(frames[i], oc.id, &scene::SceneFrame::output_id)) {
            frame->stack_id = stack.id();
            layers.push_back(std::move(*frame));
        }
    }
    return layers;
}

scene::SceneFrame Session::present(const model::OutputConfig& oc,
                                   std::vector<scene::SceneFrame> layers) const
{
    // Here, so it holds for what a freeze holds as it does for what is live,
    // as the mixer's leaving out their sound does.
    std::erase_if(layers, [&oc](const scene::SceneFrame& layer) {
        return !model::output_enables(oc.disabled_content_types, model::to_string(layer.mode));
    });
    const bool frozen = output_is_frozen(oc.id);
    const bool blank = output_is_blank(oc.id);
    const bool blank_backgrounds = blank_backgrounds_ || oc.blank_backgrounds;
    for (std::size_t i = layers.size(); i-- > 0;) {
        auto& layer = layers[i];
        // A held layer may predate a rename.
        layer.output_name = oc.name;
        layer.clock_timers = timers_;
        if (frozen) {
            layer.is_frozen = true;
        }
        // Blanked before the layers below are shared: they are not changed
        // after.
        if (!blank && !stack_is_blank(layer.stack_id)) {
            continue;
        }
        // One its own stack's blank already took covers nothing.
        const bool covers = !stack_is_blank(layer.stack_id)
            && layer.background.type != layout::BackgroundType::Transparent;
        scene::apply_scene_blank(layer, blank_backgrounds);
        // A background a blank output loses covered the layers below: they go
        // with it, rather than come up in its place.
        if (blank && covers && layer.background_blanks) {
            layers.erase(layers.begin(), layers.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    }

    scene::SceneFrame frame;
    if (layers.empty()) {
        frame.output_id = oc.id;
        frame.output_name = oc.name;
        const geom::CanvasSize canvas = model::output_canvas(oc);
        frame.canvas_width = canvas.width;
        frame.canvas_height = canvas.height;
        frame.is_frozen = frozen;
        if (blank) {
            scene::apply_scene_blank(frame);
        }
    } else {
        for (std::size_t i = 1; i < layers.size(); ++i) {
            // Media's black would hide the layers below.
            if (scene::owns_canvas(layers[i].mode)) {
                layers[i].background =
                    scene::SceneBackground{.type = layout::BackgroundType::Transparent, .color = {}};
            }
        }
        frame = std::move(layers.back());
        layers.pop_back();
        frame.stacked_below.reserve(layers.size());
        for (auto& layer : layers) {
            frame.stacked_below.push_back(scene::share_frame(std::move(layer)));
        }
    }
    return frame;
}

std::vector<scene::SceneFrame> Session::compose_frames(std::string_view only_output_id) const
{
    // Built or not, every output on has a frame: with nothing on its stacks
    // it is an empty one (or what it held when frozen), which is what clears
    // an output whose last stack was deleted. One switched off has none.
    auto frames = stack_frames(build_context(), only_output_id);
    const auto& on = outputs_on();
    std::vector<scene::SceneFrame> out;
    out.reserve(on.size());
    for (const auto& oc : on) {
        if (!only_output_id.empty() && oc.id != only_output_id) {
            continue;
        }
        const auto hold = output_holds_.find(oc.id);
        out.push_back(present(oc, hold != output_holds_.end() && output_is_frozen(oc.id)
                                      ? hold->second
                                      : live_layers(oc, frames)));
    }
    return out;
}

std::vector<scene::SceneFrame> Session::scene_frames() const
{
    return compose_frames({});
}

std::optional<scene::SceneFrame> Session::scene_frame(std::string_view output_id) const
{
    if (output_id.empty()) {
        return std::nullopt;
    }
    auto frames = compose_frames(output_id);
    if (frames.empty()) {
        return std::nullopt;
    }
    return std::move(frames.front());
}

std::optional<scene::SceneFrame> Session::scene_frame_at(const Slot& slot,
                                                         std::string_view output_id,
                                                         int slide_index) const
{
    const auto* st = runtime(slot);
    if (st == nullptr) {
        return std::nullopt;
    }
    auto frame = st->scene_frame_at(build_context(), output_id, slide_index);
    if (frame) {
        frame->clock_timers = timers_;
    }
    return frame;
}

AutoAdvanceState Session::auto_advance(std::string_view stack_id) const
{
    const auto* stack = find_stack(stack_id);
    return stack != nullptr ? stack->auto_advance : AutoAdvanceState{};
}

void Session::set_auto_advance(std::string_view stack_id, AutoAdvanceState state)
{
    if (auto* stack = find_stack(stack_id)) {
        stack->auto_advance = state;
    }
}

std::vector<std::string> Session::advancing_stack_ids() const
{
    std::vector<std::string> ids;
    for (const auto& stack : stacks_) {
        if (stack.auto_advance.enabled) {
            ids.push_back(stack.id());
        }
    }
    return ids;
}

std::optional<int> Session::next_service_row_on(std::string_view stack_id,
                                                int from,
                                                bool forward) const
{
    const int by = forward ? 1 : -1;
    for (int j = from + by; j >= 0 && j < static_cast<int>(service_items_.size()); j += by) {
        const auto& item = service_items_[static_cast<std::size_t>(j)];
        if (item.item_type != model::k_item_type_divider && planned_stack_of(item) == stack_id) {
            return j;
        }
    }
    return std::nullopt;
}

int Session::transition_ms_on(std::string_view stack_id) const
{
    const auto* stack = find_stack(stack_id);
    if (stack == nullptr) {
        return 0;
    }
    int longest = 0;
    for (const auto& [output_id, timing] : stack->program.change_timing(build_context())) {
        // A step's builds play to their end too.
        longest = std::max({longest, timing.content.length_ms(), timing.builds_end_ms,
                            timing.background.length_ms()});
    }
    return longest;
}

ByOutput<int> Session::content_change_ms_by_output(std::string_view stack_id) const
{
    ByOutput<int> out;
    const auto* stack = find_stack(stack_id);
    if (stack == nullptr) {
        return out;
    }
    for (const auto& [output_id, timing] : stack->program.change_timing(build_context())) {
        out[output_id] = timing.content.length_ms();
    }
    return out;
}

ByOutput<model::AudioFades> Session::audio_fades_on(std::string_view stack_id) const
{
    ByOutput<model::AudioFades> out;
    const auto* stack = find_stack(stack_id);
    static const nlohmann::json k_none = nlohmann::json::object();
    const nlohmann::json* file = &k_none;
    if (stack != nullptr && stack->program.service_item_id()) {
        // A row plays by its own fades, whatever the library's file says.
        if (const auto* own = json::member(stack->program.media().data, model::k_audio_fades_key)) {
            file = own;
        }
    } else if (stack != nullptr) {
        if (const auto it = audio_file_fades_.find(stack->program.playback().filename);
            it != audio_file_fades_.end()) {
            file = &it->second;
        }
    }
    for (const auto& oc : outputs_) {
        out[oc.id] = model::resolve_audio_fades(
            oc.audio_fades, model::service_audio_fades_on(service_audio_fades_, oc.id), *file,
            theme_priority_);
    }
    return out;
}

void Session::set_service_audio_fades(nlohmann::json fades)
{
    service_audio_fades_ = model::set_service_audio_fades(fades);
}

void Session::set_audio_file_fades(std::map<std::string, nlohmann::json, std::less<>> by_file)
{
    audio_file_fades_ = std::move(by_file);
}

AdvanceTick Session::tick_auto_advance(std::string_view stack_id)
{
    auto* stack = find_stack(stack_id);
    if (stack == nullptr || !stack->auto_advance.enabled) {
        return {};
    }
    // Taken off the air with what it showed cued: it waits for the take
    // rather than switching itself off.
    if (!stack->program.occupied() && stack->holds_content()) {
        return {};
    }
    // Auto-advance moves what is live, Preview or not.
    if (stack->program.next_slide()
        || (stack->auto_advance.loop && stack->program.jump_to_line(0))) {
        return {.did_advance = true};
    }
    stack->auto_advance.enabled = false;
    return {.exhausted = true};
}

} // namespace seventhslide::session
