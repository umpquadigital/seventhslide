#include "seventhslide/library/console_store.hpp"

#include "seventhslide/json/read.hpp"

#include <string>
#include <utility>

namespace seventhslide::library {
namespace {

constexpr const char* k_preview_stacks = "preview_stacks";

/// ``library_id``'s Preview stacks in the file's ``doc``.
[[nodiscard]] StackIds preview_stacks_in(const nlohmann::json& doc, std::string_view library_id)
{
    StackIds out;
    const auto* lib = json::member(doc.at("libraries"), library_id);
    if (lib == nullptr) {
        return out;
    }
    for (auto& id : json::strings_or_empty(*lib, k_preview_stacks)) {
        if (!id.empty()) {
            out.insert(std::move(id));
        }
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
    const auto doc = read();
    return doc ? preview_stacks_in(*doc, library_id) : StackIds{};
}

bool ConsoleStore::save_preview_stacks(nlohmann::json doc,
                                       std::string_view library_id,
                                       const StackIds& ids) const
{
    auto& libraries = doc.at("libraries");
    auto& lib = libraries[library_id];
    if (!lib.is_object()) {
        lib = nlohmann::json::object();
    }
    if (ids.empty()) {
        lib.erase(k_preview_stacks);
    } else {
        lib[k_preview_stacks] = ids;
    }
    if (lib.empty()) {
        libraries.erase(library_id);
    }
    return write(doc);
}

bool ConsoleStore::set_stack_preview(std::string_view library_id,
                                     std::string_view stack_id,
                                     bool on) const
{
    auto doc = read();
    if (!doc) {
        return false;
    }
    auto ids = preview_stacks_in(*doc, library_id);
    const auto it = ids.find(stack_id);
    if (on == (it != ids.end())) {
        return true;
    }
    if (on) {
        ids.emplace(stack_id);
    } else {
        ids.erase(it);
    }
    return save_preview_stacks(std::move(*doc), library_id, ids);
}

bool ConsoleStore::keep_only_stacks(std::string_view library_id, const StackIds& stacks) const
{
    auto doc = read();
    if (!doc) {
        return false;
    }
    auto ids = preview_stacks_in(*doc, library_id);
    const auto gone = std::erase_if(ids, [&](const std::string& id) { return !stacks.contains(id); });
    return gone == 0 || save_preview_stacks(std::move(*doc), library_id, ids);
}

}  // namespace seventhslide::library
