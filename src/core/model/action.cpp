#include "seventhslide/model/action.hpp"

#include "seventhslide/json/read.hpp"

namespace seventhslide::model {

std::vector<Action> actions_of(const ServiceItem& item)
{
    std::vector<Action> out;
    const auto* list = json::find(item.data, "actions");
    if (list == nullptr || !list->is_array()) {
        return out;
    }
    for (const auto& entry : *list) {
        if (out.size() == k_max_actions) {
            break;
        }
        if (const auto* played = json::find(entry, "play"); played != nullptr && played->is_number_integer()) {
            out.emplace_back(PlayAction{played->get<std::int64_t>()});
        } else if (auto stack = json::str_or(entry, "clear"); !stack.empty()) {
            out.emplace_back(ClearAction{std::move(stack)});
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
        }
    }
    item.data["actions"] = std::move(list);
}

bool repoint_plays(ServiceItem& item,
                   const std::function<std::optional<std::int64_t>(std::int64_t)>& row_for)
{
    const auto was = actions_of(item);
    std::vector<Action> now;
    for (const auto& action : was) {
        const auto* play = std::get_if<PlayAction>(&action);
        if (play == nullptr) {
            now.push_back(action);
        } else if (const auto row = row_for(play->item_id)) {
            now.emplace_back(PlayAction{*row});
        }
    }
    if (now == was) {
        return false;
    }
    set_actions(item, now);
    return true;
}

}  // namespace seventhslide::model
