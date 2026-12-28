#include "seventhslide/library/machine_store.hpp"

#include "seventhslide/crypto/random.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/util/strings.hpp"

#include <string_view>
#include <utility>

namespace seventhslide::library {
namespace {

constexpr int k_store_version = 1;
constexpr std::string_view k_what = "The file that keeps this computer's settings and sync ids";

/// 32 lower-case hex digits: a machine id, or a library's uid.
[[nodiscard]] bool is_id(std::string_view id)
{
    return util::is_lower_hex(id, 32);
}

}  // namespace

std::string new_machine_id()
{
    return crypto::random_hex(16);
}

MachineStore::MachineStore(const std::filesystem::path& data_dir)
    : file_(data_dir / "machine.json")
{
}

void MachineStore::load()
{
    load_error_.clear();
    machine_id_.clear();
    settings_.reset();
    machine_ids_.clear();
    joined_.clear();

    auto got = file_.read();
    if (got.state == StoreFileRead::State::Missing) {
        try {
            machine_id_ = new_machine_id();
        } catch (const std::exception& ex) {
            load_error_ = ex.what();
            return;
        }
        if (write(settings_, machine_ids_, joined_)) {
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
        hold(store_file_refusal(k_what, file(), got,
                                "its settings start afresh, and this computer must be invited to its "
                                "libraries again",
                                found));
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
    joined_.clear();
    load_error_ = std::move(why);
}

std::string MachineStore::read_ids(const nlohmann::json& doc)
{
    // Every id or none: one dropped would be lost at the next save.
    const auto id_at = [](const nlohmann::json& in, const std::string& key) {
        auto id = json::str_or(in, key);
        return is_id(id) ? id : std::string();
    };
    machine_id_ = id_at(doc, "machine_id");
    if (machine_id_.empty()) {
        return "its machine id is not one";
    }
    if (const auto joined = doc.find("joined"); joined != doc.end()) {
        if (!joined->is_array()) {
            return "the ids it joined libraries under are not a list";
        }
        for (const auto& id : *joined) {
            if (!id.is_string() || !is_id(id.get_ref<const std::string&>())) {
                return "one of the ids it joined libraries under is not one";
            }
            joined_.insert(id.get<std::string>());
        }
    }
    const auto entries = doc.find("libraries");
    if (entries == doc.end()) {
        return {};
    }
    if (!entries->is_object()) {
        return "its libraries are not a list of ids";
    }
    for (const auto& [library, _] : entries->items()) {
        auto id = id_at(*entries, library);
        if (id.empty() || !is_id(library)) {
            return "the entry for library \"" + library + "\" in its libraries is not right";
        }
        machine_ids_.emplace(library, std::move(id));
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
    return keep(std::move(next), joined_);
}

bool MachineStore::join_as(std::string_view library, std::string machine)
{
    auto joined = joined_;
    joined.insert(machine);
    auto next = machine_ids_;
    next.insert_or_assign(std::string(library), std::move(machine));
    return keep(std::move(next), std::move(joined));
}

bool MachineStore::forget_machine_id_in(std::string_view library)
{
    auto next = machine_ids_;
    return next.erase(std::string(library)) == 0 || keep(std::move(next), joined_);
}

bool MachineStore::take_back_join(std::string_view library)
{
    const auto machine = machine_id_in(library);
    if (!machine) {
        return true;
    }
    auto next = machine_ids_;
    next.erase(std::string(library));
    auto joined = joined_;
    joined.erase(*machine);
    return keep(std::move(next), std::move(joined));
}

bool MachineStore::keep(Ids machine_ids, Joined joined)
{
    if (!write(settings_, machine_ids, joined)) {
        return false;
    }
    machine_ids_ = std::move(machine_ids);
    joined_ = std::move(joined);
    return true;
}

bool MachineStore::save_settings(nlohmann::json settings)
{
    std::optional<nlohmann::json> next = std::move(settings);
    if (!write(next, machine_ids_, joined_)) {
        return false;
    }
    settings_ = std::move(next);
    return true;
}

bool MachineStore::write(const std::optional<nlohmann::json>& settings, const Ids& machine_ids,
                         const Joined& joined) const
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
    if (!joined.empty()) {
        doc["joined"] = joined;
    }
    return file_.write(doc);
}

}  // namespace seventhslide::library
