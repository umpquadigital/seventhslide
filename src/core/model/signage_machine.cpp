#include "seventhslide/model/signage_machine.hpp"

#include "seventhslide/json/read.hpp"

#include <algorithm>
#include <utility>

namespace seventhslide::model {
namespace {

using nlohmann::json;

/// The most of anything one report lists: what a machine says is kept, not
/// what it could make up.
constexpr std::size_t k_most_listed = 64;
/// The longest name or id kept of anything listed.
constexpr std::size_t k_longest_text = 256;

/// The text ``j`` holds at ``name``; none for one too long to be one.
[[nodiscard]] std::string text_in(const json& j, const char* name)
{
    auto text = seventhslide::json::str_or(j, name);
    return text.size() <= k_longest_text ? text : std::string();
}

/// The size ``j`` holds at ``name``; 0 for none.
[[nodiscard]] int number_in(const json& j, const char* name)
{
    return std::max(0, seventhslide::json::int_or(j, name, 0));
}

/// The list ``j`` holds at ``name``; null for anything else.
[[nodiscard]] const json* list_in(const json& j, const char* name)
{
    const auto it = j.find(name);
    return it != j.end() && it->is_array() ? &*it : nullptr;
}

[[nodiscard]] std::vector<MachineHardware::Device> devices_in(const json& j, const char* name)
{
    std::vector<MachineHardware::Device> out;
    if (const auto* list = list_in(j, name)) {
        for (const auto& d : *list) {
            if (out.size() == k_most_listed) {
                break;
            }
            if (d.is_object() && !text_in(d, "id").empty()) {
                out.push_back({text_in(d, "id"), text_in(d, "label")});
            }
        }
    }
    return out;
}

[[nodiscard]] json devices_json(const std::vector<MachineHardware::Device>& devices)
{
    json out = json::array();
    for (const auto& d : devices) {
        out.push_back({{"id", d.id}, {"label", d.label}});
    }
    return out;
}

}  // namespace

json MachineHardware::to_json() const
{
    json screens = json::array();
    for (const auto& d : displays) {
        screens.push_back({{"key", d.key}, {"label", d.label}, {"width", d.width}, {"height", d.height}});
    }
    return {{"displays", std::move(screens)},
            {"sound", devices_json(sound)},
            {"capture", devices_json(capture)},
            {"decklink", devices_json(decklink)},
            {"ndi", ndi}};
}

MachineHardware MachineHardware::from_json(const json& j)
{
    MachineHardware out;
    if (!j.is_object()) {
        return out;
    }
    if (const auto* list = list_in(j, "displays")) {
        for (const auto& d : *list) {
            if (out.displays.size() == k_most_listed) {
                break;
            }
            if (d.is_object() && !text_in(d, "key").empty()) {
                out.displays.push_back({text_in(d, "key"), text_in(d, "label"), number_in(d, "width"),
                                        number_in(d, "height")});
            }
        }
    }
    out.sound = devices_in(j, "sound");
    out.capture = devices_in(j, "capture");
    out.decklink = devices_in(j, "decklink");
    if (const auto* list = list_in(j, "ndi")) {
        for (const auto& name : *list) {
            if (out.ndi.size() == k_most_listed) {
                break;
            }
            if (name.is_string() && !name.get_ref<const std::string&>().empty()
                && name.get_ref<const std::string&>().size() <= k_longest_text) {
                out.ndi.push_back(name.get<std::string>());
            }
        }
    }
    return out;
}

SignageMachine SignageMachine::from_status(std::string machine_id, const json& status, std::string reported_at)
{
    SignageMachine out;
    out.machine_id = std::move(machine_id);
    out.reported_at = std::move(reported_at);
    if (!status.is_object()) {
        return out;
    }
    out.name = text_in(status, "name");
    if (const auto it = status.find("hardware"); it != status.end()) {
        out.hardware = MachineHardware::from_json(*it);
    }
    return out;
}

}  // namespace seventhslide::model
