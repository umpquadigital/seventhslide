#include "seventhslide/library/machine_store.hpp"

#include "seventhslide/util/atomic_file.hpp"
#include "seventhslide/util/random_id.hpp"

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <string_view>
#include <system_error>
#include <utility>

namespace seventhslide::library {
namespace {

constexpr int k_store_version = 1;

/// 32 lower-case hex digits: a machine id, or a library's uid.
[[nodiscard]] bool is_id(std::string_view id)
{
    return id.size() == 32 && std::ranges::all_of(id, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

}  // namespace

std::string new_machine_id()
{
    return util::random_hex_id(2);
}

MachineStore::MachineStore(std::filesystem::path data_dir)
    : data_dir_(std::move(data_dir))
{
}

std::filesystem::path MachineStore::file() const
{
    return data_dir_ / std::string{k_machine_filename};
}

void MachineStore::load()
{
    machine_id_.clear();
    settings_.reset();
    machine_ids_.clear();

    if (std::ifstream in(file()); in) {
        const auto doc = nlohmann::json::parse(in, nullptr, /*allow_exceptions=*/false);
        if (doc.is_object()) {
            if (const auto it = doc.find("machine_id"); it != doc.end() && it->is_string()) {
                machine_id_ = it->get<std::string>();
            }
            if (const auto it = doc.find("settings"); it != doc.end() && it->is_object()) {
                settings_ = *it;
            }
            if (const auto it = doc.find("libraries"); it != doc.end() && it->is_object()) {
                for (const auto& [library, machine] : it->items()) {
                    if (is_id(library) && machine.is_string() && is_id(machine.get<std::string>())) {
                        machine_ids_.emplace(library, machine.get<std::string>());
                    }
                }
            }
        }
    }

    if (!is_id(machine_id_)) {
        machine_id_ = new_machine_id();
        // Unwritten, the id lasts this run and the next run makes another;
        // nothing has been told this one yet, so that loses nothing.
        (void)write(settings_, machine_ids_);
    }
}

std::optional<std::string> MachineStore::machine_id_in(std::string_view library) const
{
    const auto it = machine_ids_.find(library);
    return it != machine_ids_.end() ? std::optional(it->second) : std::nullopt;
}

bool MachineStore::set_machine_id_in(std::string_view library, std::string machine)
{
    auto next = machine_ids_;
    next.insert_or_assign(std::string(library), std::move(machine));
    if (!write(settings_, next)) {
        return false;
    }
    machine_ids_ = std::move(next);
    return true;
}

bool MachineStore::forget_machine_id_in(std::string_view library)
{
    auto next = machine_ids_;
    if (const auto it = next.find(library); it != next.end()) {
        next.erase(it);
    } else {
        return true;
    }
    if (!write(settings_, next)) {
        return false;
    }
    machine_ids_ = std::move(next);
    return true;
}

bool MachineStore::save_settings(nlohmann::json settings)
{
    std::optional<nlohmann::json> next = std::move(settings);
    if (!write(next, machine_ids_)) {
        return false;
    }
    settings_ = std::move(next);
    return true;
}

bool MachineStore::write(const std::optional<nlohmann::json>& settings,
                         const std::map<std::string, std::string, std::less<>>& machine_ids) const
{
    nlohmann::json doc{{"version", k_store_version}, {"machine_id", machine_id_}};
    if (settings) {
        doc["settings"] = *settings;
    }
    if (!machine_ids.empty()) {
        doc["libraries"] = machine_ids;
    }
    std::error_code ec;
    std::filesystem::create_directories(data_dir_, ec);
    return util::write_file_atomically(file(), doc.dump(2) + '\n');
}

}  // namespace seventhslide::library
