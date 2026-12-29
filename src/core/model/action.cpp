#include "seventhslide/model/action.hpp"

#include "seventhslide/json/read.hpp"

namespace seventhslide::model {

std::vector<Action> actions_of(const ServiceItem& item)
{
    std::vector<Action> out;
    for (const auto& entry : json::array_or_empty(item.data, "actions")) {
        if (out.size() == k_max_actions) {
            break;
        }
        if (const auto* played = json::find(entry, "play"); played != nullptr && played->is_number_integer()) {
            out.emplace_back(PlayAction{played->get<std::int64_t>()});
        } else if (auto stack = json::str_or(entry, "clear"); !stack.empty()) {
            out.emplace_back(ClearAction{std::move(stack)});
        } else {
            for (const auto& [work, name] : k_timer_works) {
                if (auto timer = json::str_or(entry, name); !timer.empty()) {
                    out.emplace_back(TimerAction{work, std::move(timer)});
                    break;
                }
            }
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
