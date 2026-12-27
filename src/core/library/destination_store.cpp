#include "seventhslide/library/destination_store.hpp"

#include "seventhslide/json/read.hpp"

#include <string>
#include <utility>

namespace seventhslide::library {
namespace {

/// The ids of outputs switched off in ``entry``, a library's.
[[nodiscard]] std::set<std::string, std::less<>> off_in(const nlohmann::json& entry)
{
    const auto ids = json::strings_in(entry);
    return {ids.begin(), ids.end()};
}

}  // namespace

DestinationStore::DestinationStore(const std::filesystem::path& data_dir)
    : PerLibraryStore(data_dir / "destinations.json", {"libraries", "outputs_off"})
{
}

OutputDestinations DestinationStore::load(std::string_view library_id) const
{
    OutputDestinations out;
    const auto lib = json::as_object(entry(library_id).value_or(nullptr));
    for (const auto& [output_id, records] : lib.items()) {
        if (records.is_array() && !records.empty()) {
            out.emplace(output_id, records);
        }
    }
    return out;
}

bool DestinationStore::save(std::string_view library_id, const OutputDestinations& outputs) const
{
    const auto kept = entry(library_id);
    if (!kept) {
        return false;
    }
    auto lib = json::as_object(*kept);
    for (const auto& [output_id, records] : outputs) {
        if (records.is_array() && !records.empty()) {
            lib[output_id] = records;
        } else {
            lib.erase(output_id);
        }
    }
    return set_entry(library_id, std::move(lib));
}

bool DestinationStore::remove_output(std::string_view library_id,
                                     std::string_view output_id) const
{
    return save(library_id, {{std::string(output_id), nlohmann::json::array()}})
        && set_output_on(library_id, output_id, true);
}

std::set<std::string, std::less<>> DestinationStore::outputs_off(std::string_view library_id) const
{
    return off_in(entry(library_id, "outputs_off").value_or(nullptr));
}

bool DestinationStore::set_output_on(std::string_view library_id,
                                     std::string_view output_id,
                                     bool on) const
{
    const auto kept = entry(library_id, "outputs_off");
    if (!kept) {
        return false;
    }
    auto ids = off_in(*kept);
    const bool changed = on ? ids.erase(std::string(output_id)) > 0
                            : ids.insert(std::string(output_id)).second;
    return !changed || set_entry(library_id, ids, "outputs_off");
}

}  // namespace seventhslide::library
