#include "seventhslide/library/machine_store.hpp"

#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/crypto/random.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <string_view>
#include <utility>

namespace seventhslide::library {
namespace {

constexpr int k_store_version = 1;
constexpr std::string_view k_what = "The file that keeps this computer's settings and sync ids";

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
    return crypto::to_hex(crypto::random_bytes(16));
}

MachineStore::MachineStore(const std::filesystem::path& data_dir)
    : file_(data_dir / std::string{k_machine_filename})
{
}

std::filesystem::path MachineStore::file() const
{
    return file_.path();
}

void MachineStore::load()
{
    load_error_.clear();
    machine_id_.clear();
    settings_.reset();
    machine_ids_.clear();
    moving_.clear();

    auto got = file_.read();
    if (got.state == StoreFileRead::State::Missing) {
        try {
            machine_id_ = new_machine_id();
        } catch (const std::exception& ex) {
            load_error_ = ex.what();
            return;
        }
        if (write(settings_, machine_ids_, moving_)) {
            return;
        }
        got = file_.read();
        if (got.state == StoreFileRead::State::Missing) {
            // Unwritten, the id lasts this run and the next run makes another;
            // nothing has been told this one yet, so that loses nothing.
            return;
        }
        // Made by another start meanwhile: that one is this computer's.
        machine_id_.clear();
    }
    const auto refuse = [&](std::string_view found) {
        machine_id_.clear();
        machine_ids_.clear();
        moving_.clear();
        load_error_ = store_file_refusal(k_what, file(), got,
                                         "its settings start afresh, and this computer must be invited to its "
                                         "libraries again",
                                         found);
    };
    if (got.state != StoreFileRead::State::Read) {
        refuse({});
        return;
    }
    const auto& doc = got.doc;
    // Whatever is wrong with the rest, this computer works as it was set up
    // (the web remote among it).
    const auto settings = doc.find("settings");
    if (settings != doc.end() && settings->is_object()) {
        settings_ = *settings;
    }
    const auto version = doc.find("version");
    if (version != doc.end() && version->is_number_integer() && *version > k_store_version) {
        file_.found_damaged("version " + version->dump());
        load_error_ = store_file_refusal(k_what, file(), *version);
        return;
    }
    std::string wrong;
    if (version == doc.end() || *version != k_store_version) {
        wrong = "its version is not one";
    } else if (settings != doc.end() && !settings->is_object()) {
        wrong = "its settings are not settings";
    } else {
        wrong = read_ids(doc);
    }
    if (!wrong.empty()) {
        file_.found_damaged(wrong);
        refuse(wrong);
    }
}

void MachineStore::hold(std::string why)
{
    machine_id_.clear();
    machine_ids_.clear();
    moving_.clear();
    load_error_ = std::move(why);
}

std::string MachineStore::read_ids(const nlohmann::json& doc)
{
    // Every id or none: one dropped would be lost at the next save.
    const auto id_at = [](const nlohmann::json& in, const std::string& key) {
        const auto it = in.find(key);
        auto id = it != in.end() && it->is_string() ? it->get<std::string>() : std::string();
        return is_id(id) ? id : std::string();
    };
    machine_id_ = id_at(doc, "machine_id");
    if (machine_id_.empty()) {
        return "its machine id is not one";
    }
    for (const auto& [name, ids] : {std::pair{"libraries", &machine_ids_}, std::pair{"moving", &moving_}}) {
        const auto entries = doc.find(name);
        if (entries == doc.end()) {
            continue;
        }
        if (!entries->is_object()) {
            return std::string("its ") + name + " are not a list of ids";
        }
        for (const auto& [library, _] : entries->items()) {
            auto id = id_at(*entries, library);
            if (id.empty() || !is_id(library) || (ids == &moving_ && !machine_ids_.contains(library))) {
                return "the entry for library \"" + library + "\" in its " + name + " is not right";
            }
            ids->emplace(library, std::move(id));
        }
    }
    return {};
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
    auto moving = moving_;
    moving.erase(std::string(library));
    return keep(std::move(next), std::move(moving));
}

bool MachineStore::forget_machine_id_in(std::string_view library)
{
    auto next = machine_ids_;
    auto moving = moving_;
    moving.erase(std::string(library));
    if (const auto it = next.find(library); it != next.end()) {
        next.erase(it);
    } else if (moving.size() == moving_.size()) {
        return true;
    }
    return keep(std::move(next), std::move(moving));
}

std::optional<std::string> MachineStore::moving_from(std::string_view library) const
{
    const auto it = moving_.find(library);
    return it != moving_.end() ? std::optional(it->second) : std::nullopt;
}

bool MachineStore::start_move_in(std::string_view library, std::string from, std::string to)
{
    auto next = machine_ids_;
    next.insert_or_assign(std::string(library), std::move(to));
    auto moving = moving_;
    moving.insert_or_assign(std::string(library), std::move(from));
    return keep(std::move(next), std::move(moving));
}

bool MachineStore::end_move_in(std::string_view library, bool moved)
{
    const auto it = moving_.find(library);
    if (it == moving_.end()) {
        return true;
    }
    auto next = machine_ids_;
    if (!moved) {
        next.insert_or_assign(std::string(library), it->second);
    }
    auto moving = moving_;
    moving.erase(std::string(library));
    return keep(std::move(next), std::move(moving));
}

bool MachineStore::keep(std::map<std::string, std::string, std::less<>> machine_ids,
                        std::map<std::string, std::string, std::less<>> moving)
{
    if (!write(settings_, machine_ids, moving)) {
        return false;
    }
    machine_ids_ = std::move(machine_ids);
    moving_ = std::move(moving);
    return true;
}

bool MachineStore::save_settings(nlohmann::json settings)
{
    std::optional<nlohmann::json> next = std::move(settings);
    if (!write(next, machine_ids_, moving_)) {
        return false;
    }
    settings_ = std::move(next);
    return true;
}

bool MachineStore::write(const std::optional<nlohmann::json>& settings,
                         const std::map<std::string, std::string, std::less<>>& machine_ids,
                         const std::map<std::string, std::string, std::less<>>& moving) const
{
    if (machine_id_.empty()) {
        return false;
    }
    nlohmann::json doc{{"version", k_store_version}, {"machine_id", machine_id_}};
    if (settings) {
        doc["settings"] = *settings;
    }
    if (!machine_ids.empty()) {
        doc["libraries"] = machine_ids;
    }
    if (!moving.empty()) {
        doc["moving"] = moving;
    }
    return file_.write(doc);
}

}  // namespace seventhslide::library
