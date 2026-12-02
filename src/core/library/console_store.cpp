#include "seventhslide/library/console_store.hpp"

#include <string>
#include <utility>

namespace seventhslide::library {
namespace {

constexpr int k_store_version = 1;
constexpr const char* k_preview_stacks = "preview_stacks";

/// ``library_id``'s Preview stacks in ``libraries``.
[[nodiscard]] StackIds preview_stacks_in(const nlohmann::json& libraries, std::string_view library_id)
{
    StackIds out;
    const auto lib = libraries.find(std::string(library_id));
    if (lib == libraries.end() || !lib->is_object()) {
        return out;
    }
    const auto ids = lib->find(k_preview_stacks);
    if (ids == lib->end() || !ids->is_array()) {
        return out;
    }
    for (const auto& id : *ids) {
        if (id.is_string() && !id.get_ref<const std::string&>().empty()) {
            out.insert(id.get<std::string>());
        }
    }
    return out;
}

}  // namespace

ConsoleStore::ConsoleStore(const std::filesystem::path& data_dir)
    : file_(data_dir / std::string{k_console_filename})
{
}

std::filesystem::path ConsoleStore::file() const
{
    return file_.path();
}

std::optional<nlohmann::json> ConsoleStore::read() const
{
    const auto got = file_.read();
    if (!got.usable()) {
        return std::nullopt;
    }
    const auto it = got.doc.find("libraries");
    return it != got.doc.end() && it->is_object() ? *it : nlohmann::json::object();
}

bool ConsoleStore::write(nlohmann::json libraries) const
{
    nlohmann::json out{{"version", k_store_version}};
    if (!libraries.empty()) {
        out["libraries"] = std::move(libraries);
    }
    return file_.write(out);
}

StackIds ConsoleStore::preview_stacks(std::string_view library_id) const
{
    return preview_stacks_in(read().value_or(nlohmann::json::object()), library_id);
}

bool ConsoleStore::save_preview_stacks(nlohmann::json libraries,
                                       std::string_view library_id,
                                       const StackIds& ids) const
{
    const std::string key(library_id);
    auto& lib = libraries[key];
    if (!lib.is_object()) {
        lib = nlohmann::json::object();
    }
    if (ids.empty()) {
        lib.erase(k_preview_stacks);
    } else {
        lib[k_preview_stacks] = ids;
    }
    if (lib.empty()) {
        libraries.erase(key);
    }
    return write(std::move(libraries));
}

bool ConsoleStore::set_stack_preview(std::string_view library_id,
                                     std::string_view stack_id,
                                     bool on) const
{
    auto libraries = read();
    if (!libraries) {
        return false;
    }
    auto ids = preview_stacks_in(*libraries, library_id);
    const auto it = ids.find(stack_id);
    if (on == (it != ids.end())) {
        return true;
    }
    if (on) {
        ids.emplace(stack_id);
    } else {
        ids.erase(it);
    }
    return save_preview_stacks(std::move(*libraries), library_id, ids);
}

bool ConsoleStore::keep_only_stacks(std::string_view library_id, const StackIds& stacks) const
{
    auto libraries = read();
    if (!libraries) {
        return false;
    }
    auto ids = preview_stacks_in(*libraries, library_id);
    const auto gone = std::erase_if(ids, [&](const std::string& id) { return !stacks.contains(id); });
    return gone == 0 || save_preview_stacks(std::move(*libraries), library_id, ids);
}

bool ConsoleStore::remove_library(std::string_view library_id) const
{
    auto libraries = read();
    if (!libraries) {
        return false;
    }
    if (libraries->erase(std::string(library_id)) == 0) {
        return true;
    }
    return write(std::move(*libraries));
}

}  // namespace seventhslide::library
