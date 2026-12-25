#include "seventhslide/library/destination_store.hpp"

#include "seventhslide/json/read.hpp"

#include <string>

namespace seventhslide::library {
namespace {

/// ``library_id``'s ids of outputs switched off, in ``doc``.
[[nodiscard]] std::set<std::string, std::less<>> off_in(const nlohmann::json& doc,
                                                        std::string_view library_id)
{
    std::set<std::string, std::less<>> out;
    const auto& off = doc.at("outputs_off");
    const auto lib = off.find(library_id);
    if (lib == off.end() || !lib->is_array()) {
        return out;
    }
    for (const auto& id : *lib) {
        if (id.is_string()) {
            out.insert(id.get<std::string>());
        }
    }
    return out;
}

}  // namespace

DestinationStore::DestinationStore(const std::filesystem::path& data_dir)
    : PerLibraryStore(data_dir / "destinations.json", {"libraries", "outputs_off"})
{
}

OutputDestinations DestinationStore::load(std::string_view library_id) const
{
    OutputDestinations out;
    const auto doc = read();
    if (!doc) {
        return out;
    }
    const auto& libraries = doc->at("libraries");
    const auto lib = libraries.find(library_id);
    if (lib == libraries.end() || !lib->is_object()) {
        return out;
    }
    for (const auto& [output_id, records] : lib->items()) {
        if (records.is_array() && !records.empty()) {
            out.emplace(output_id, records);
        }
    }
    return out;
}

bool DestinationStore::save(std::string_view library_id, const OutputDestinations& outputs) const
{
    auto doc = read();
    if (!doc) {
        return false;
    }
    auto& libraries = doc->at("libraries");
    auto& lib = libraries[library_id];
    if (!lib.is_object()) {
        lib = nlohmann::json::object();
    }
    for (const auto& [output_id, records] : outputs) {
        if (records.is_array() && !records.empty()) {
            lib[output_id] = records;
        } else {
            lib.erase(output_id);
        }
    }
    if (lib.empty()) {
        libraries.erase(library_id);
    }
    return write(*doc);
}

bool DestinationStore::remove_output(std::string_view library_id,
                                     std::string_view output_id) const
{
    return save(library_id, {{std::string(output_id), nlohmann::json::array()}})
        && set_output_on(library_id, output_id, true);
}

std::set<std::string, std::less<>> DestinationStore::outputs_off(std::string_view library_id) const
{
    const auto doc = read();
    return doc ? off_in(*doc, library_id) : std::set<std::string, std::less<>>{};
}

bool DestinationStore::set_output_on(std::string_view library_id,
                                     std::string_view output_id,
                                     bool on) const
{
    auto doc = read();
    if (!doc) {
        return false;
    }
    auto ids = off_in(*doc, library_id);
    const bool changed = on ? ids.erase(std::string(output_id)) > 0
                            : ids.insert(std::string(output_id)).second;
    if (!changed) {
        return true;
    }
    auto& off = doc->at("outputs_off");
    if (ids.empty()) {
        off.erase(library_id);
    } else {
        off[library_id] = ids;
    }
    return write(*doc);
}

}  // namespace seventhslide::library
