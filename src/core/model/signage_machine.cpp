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

[[nodiscard]] std::string label_in(const json& j, const std::string& key)
{
    const auto label = text_in(j, "label");
    return label.empty() ? key : label;
}

/// The size ``j`` holds at ``name``; 0 for none.
[[nodiscard]] int number_in(const json& j, const char* name)
{
    return std::max(0, seventhslide::json::int_or(j, name, 0));
}

[[nodiscard]] std::vector<MachineHardware::Device> devices_in(const json& j, const char* name)
{
    std::vector<MachineHardware::Device> out;
    for (const auto& d : seventhslide::json::array_or_empty(j, name)) {
        if (out.size() == k_most_listed) {
            break;
        }
        if (const auto id = text_in(d, "id"); !id.empty()) {
            out.push_back({id, label_in(d, id)});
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
    for (const auto& d : seventhslide::json::array_or_empty(j, "displays")) {
        if (out.displays.size() == k_most_listed) {
            break;
        }
        if (const auto key = text_in(d, "key"); !key.empty()) {
            out.displays.push_back({key, label_in(d, key), number_in(d, "width"), number_in(d, "height")});
        }
    }
    out.sound = devices_in(j, "sound");
    out.capture = devices_in(j, "capture");
    out.decklink = devices_in(j, "decklink");
    for (const auto& name : seventhslide::json::strings_or_empty(j, "ndi")) {
        if (out.ndi.size() == k_most_listed) {
            break;
        }
        if (!name.empty() && name.size() <= k_longest_text) {
            out.ndi.push_back(name);
        }
    }
    return out;
}

SignageMachine SignageMachine::from_status(std::string machine_id, const json& status, std::string reported_at)
{
    SignageMachine out;
    out.machine_id = std::move(machine_id);
    out.reported_at = std::move(reported_at);
    out.name = text_in(status, "name");
    out.hardware = MachineHardware::from_json(seventhslide::json::object_or_empty(status, "hardware"));
    return out;
}

}  // namespace seventhslide::model
