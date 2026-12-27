#include "seventhslide/library/console_store.hpp"

#include "seventhslide/json/read.hpp"

#include <string>
#include <utility>

namespace seventhslide::library {
namespace {

constexpr const char* k_preview_stacks = "preview_stacks";

/// The Preview stacks in ``lib``, a library's entry.
[[nodiscard]] StackIds preview_stacks_in(const nlohmann::json& lib)
{
    StackIds out;
    for (auto& id : json::strings_or_empty(lib, k_preview_stacks)) {
        if (!id.empty()) {
            out.insert(std::move(id));
        }
    }
    return out;
}

[[nodiscard]] nlohmann::json with_preview_stacks(const nlohmann::json& lib, const StackIds& ids)
{
    auto out = json::as_object(lib);
    if (ids.empty()) {
        out.erase(k_preview_stacks);
    } else {
        out[k_preview_stacks] = ids;
    }
    return out;
}

}  // namespace

ConsoleStore::ConsoleStore(const std::filesystem::path& data_dir)
    : PerLibraryStore(data_dir / "console.json")
{
}

StackIds ConsoleStore::preview_stacks(std::string_view library_id) const
{
    return preview_stacks_in(entry(library_id).value_or(nullptr));
}

bool ConsoleStore::set_stack_preview(std::string_view library_id,
                                     std::string_view stack_id,
                                     bool on) const
{
    const auto lib = entry(library_id);
    if (!lib) {
        return false;
    }
    auto ids = preview_stacks_in(*lib);
    const auto it = ids.find(stack_id);
    if (on == (it != ids.end())) {
        return true;
    }
    if (on) {
        ids.emplace(stack_id);
    } else {
        ids.erase(it);
    }
    return set_entry(library_id, with_preview_stacks(*lib, ids));
}

bool ConsoleStore::keep_only_stacks(std::string_view library_id, const StackIds& stacks) const
{
    const auto lib = entry(library_id);
    if (!lib) {
        return false;
    }
    auto ids = preview_stacks_in(*lib);
    const auto gone = std::erase_if(ids, [&](const std::string& id) { return !stacks.contains(id); });
    return gone == 0 || set_entry(library_id, with_preview_stacks(*lib, ids));
}

}  // namespace seventhslide::library
