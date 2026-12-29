#include "seventhslide/model/action.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/model/stack.hpp"

#include <QString>

#include <limits>
#include <optional>

namespace seventhslide::model {

namespace {

/// ``entry`` without its ``header_only``.
std::optional<Action> read_action(const nlohmann::json& entry)
{
    if (const auto* played = json::find(entry, "play"); played != nullptr && played->is_number_integer()) {
        return PlayAction{played->get<std::int64_t>()};
    }
    if (auto stack = json::str_or(entry, "clear"); !stack.empty()) {
        return ClearAction{std::move(stack)};
    }
    for (const auto& [work, name] : k_timer_works) {
        if (auto timer = json::str_or(entry, name); !timer.empty()) {
            return TimerAction{work, std::move(timer)};
        }
    }
    for (const auto& [what, name] : k_displays) {
        const auto* on = json::find(entry, name);
        if (on == nullptr || !on->is_boolean()) {
            continue;
        }
        DisplayAction action{.what = what, .on = on->get<bool>()};
        // One that names something else too is for that alone, never for all.
        if (entry.size() == 1) {
            return action;
        }
        action.of = entry.contains("output") ? DisplayAction::Of::Output : DisplayAction::Of::Stack;
        action.id = json::str_or(entry, action.of == DisplayAction::Of::Output ? "output" : "stack");
        return entry.size() == 2 && !action.id.empty() ? std::optional<Action>(std::move(action)) : std::nullopt;
    }
    for (const auto& [work, name] : k_media_works) {
        auto stack = json::str_or(entry, name);
        if (stack.empty()) {
            continue;
        }
        const auto* seconds = json::find(entry, "seconds");
        const int length = seconds != nullptr ? json::int_value(*seconds, std::numeric_limits<int>::min()) : 0;
        if (takes_seconds(work) != (seconds != nullptr) || !seconds_fit(work, length)) {
            return std::nullopt;
        }
        return MediaAction{work, std::move(stack), length};
    }
    const auto* level = json::find(entry, "level");
    const auto* mute = json::find(entry, "mute");
    if (level != nullptr || mute != nullptr) {
        const auto of = entry.contains("output") ? MixerAction::Of::Output : MixerAction::Of::Stack;
        auto id = json::str_or(entry, of == MixerAction::Of::Output ? "output" : "stack");
        // One thing, on one strip.
        if (entry.size() != 2 || id.empty()) {
            return std::nullopt;
        }
        if (mute != nullptr && mute->is_boolean()) {
            return MixerAction{mute->get<bool>() ? MixerAction::Work::Mute : MixerAction::Work::Unmute, of,
                               std::move(id)};
        }
        if (level != nullptr && level->is_number() && level_fits(level->get<double>())) {
            return MixerAction{MixerAction::Work::Level, of, std::move(id), level->get<double>()};
        }
        return std::nullopt;
    }
    for (const auto& [work, name] : k_output_works) {
        auto id = json::str_or(entry, name);
        if (id.empty()) {
            continue;
        }
        auto output = json::str_or(entry, "output");
        if (output.empty() || (!works_stack(work) && !is_stack_type(id))) {
            return std::nullopt;
        }
        return OutputAction{work, std::move(id), std::move(output)};
    }
    if (const auto* text = json::find(entry, "message"); text != nullptr && text->is_string()) {
        if (auto message = text->get<std::string>(); message_fits(message)) {
            return MessageAction{std::move(message)};
        }
    }
    return std::nullopt;
}

}  // namespace

bool message_fits(std::string_view text)
{
    const auto line = QString::fromUtf8(text);
    return line.size() <= k_longest_message && line == line.simplified();
}

bool changes_settings(const Action& action)
{
    return std::holds_alternative<MixerAction>(action) || std::holds_alternative<OutputAction>(action);
}

std::vector<Action> actions_of(const ServiceItem& item)
{
    std::vector<Action> out;
    for (auto entry : json::array_or_empty(item.data, "actions")) {
        if (out.size() == k_max_actions) {
            break;
        }
        const bool header_only = json::bool_or(entry, "header_only", false);
        if (entry.is_object()) {
            entry.erase("header_only");
        }
        if (auto action = read_action(entry)) {
            action->header_only = header_only;
            out.push_back(*std::move(action));
        }
    }
    return out;
}

void set_actions(ServiceItem& item, const std::vector<Action>& actions)
{
    if (!item.data.is_object()) {
        item.data = nlohmann::json::object();
    }
    if (actions.empty()) {
        item.data.erase("actions");
        return;
    }
    auto list = nlohmann::json::array();
    for (const auto& action : actions) {
        if (const auto* play = std::get_if<PlayAction>(&action)) {
            list.push_back({{"play", play->item_id}});
        } else if (const auto* clear = std::get_if<ClearAction>(&action)) {
            list.push_back({{"clear", clear->stack_id}});
        } else if (const auto* timer = std::get_if<TimerAction>(&action)) {
            list.push_back({{util::name_of(k_timer_works, timer->work), timer->timer_uid}});
        } else if (const auto* display = std::get_if<DisplayAction>(&action)) {
            nlohmann::json entry{{util::name_of(k_displays, display->what), display->on}};
            if (display->of != DisplayAction::Of::All) {
                entry[display->of == DisplayAction::Of::Output ? "output" : "stack"] = display->id;
            }
            list.push_back(std::move(entry));
        } else if (const auto* message = std::get_if<MessageAction>(&action)) {
            list.push_back({{"message", message->text}});
        } else if (const auto* media = std::get_if<MediaAction>(&action)) {
            nlohmann::json entry{{util::name_of(k_media_works, media->work), media->stack_id}};
            if (takes_seconds(media->work)) {
                entry["seconds"] = media->seconds;
            }
            list.push_back(std::move(entry));
        } else if (const auto* mixer = std::get_if<MixerAction>(&action)) {
            nlohmann::json entry{{mixer->of == MixerAction::Of::Output ? "output" : "stack", mixer->id}};
            if (mixer->work == MixerAction::Work::Level) {
                entry["level"] = mixer->gain_db;
            } else {
                entry["mute"] = mixer->work == MixerAction::Work::Mute;
            }
            list.push_back(std::move(entry));
        } else if (const auto* output = std::get_if<OutputAction>(&action)) {
            list.push_back({{util::name_of(k_output_works, output->work), output->id},
                            {"output", output->output_id}});
        }
        if (action.header_only) {
            list.back()["header_only"] = true;
        }
    }
    item.data["actions"] = std::move(list);
}

bool edit_actions(ServiceItem& item, const std::function<bool(Action&)>& edit)
{
    const auto was = actions_of(item);
    std::vector<Action> now;
    for (auto action : was) {
        if (edit(action)) {
            now.push_back(std::move(action));
        }
    }
    if (now == was) {
        return false;
    }
    set_actions(item, now);
    return true;
}

}  // namespace seventhslide::model
