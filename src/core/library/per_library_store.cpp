#include "seventhslide/library/per_library_store.hpp"

#include "seventhslide/json/read.hpp"

#include <cstddef>
#include <utility>

namespace seventhslide::library {
namespace {

constexpr int k_store_version = 1;

}  // namespace

PerLibraryStore::PerLibraryStore(std::filesystem::path file, std::vector<std::string_view> maps)
    : file_(std::move(file))
    , maps_(std::move(maps))
{
}

std::optional<nlohmann::json> PerLibraryStore::read() const
{
    const auto got = file_.read();
    if (!got.usable()) {
        return std::nullopt;
    }
    auto out = nlohmann::json::object();
    for (const auto map : maps_) {
        out[map] = json::object_or_empty(got.doc, map);
    }
    return out;
}

bool PerLibraryStore::write(const nlohmann::json& doc) const
{
    nlohmann::json out{{"version", k_store_version}};
    for (const auto map : maps_) {
        if (!doc.at(map).empty()) {
            out[map] = doc.at(map);
        }
    }
    return file_.write(out);
}

bool PerLibraryStore::remove_library(std::string_view library_id) const
{
    auto doc = read();
    if (!doc) {
        return false;
    }
    std::size_t removed = 0;
    for (const auto map : maps_) {
        removed += doc->at(map).erase(library_id);
    }
    return removed == 0 || write(*doc);
}

}  // namespace seventhslide::library
