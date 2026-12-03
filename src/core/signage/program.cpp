#include "seventhslide/signage/program.hpp"

#include "seventhslide/model/signage_program.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <iterator>
#include <map>
#include <utility>

namespace seventhslide::signage {
namespace {

using Renames = std::map<std::string, std::string, std::less<>>;

/// ``j`` with every member name and every string that ``renames`` has put
/// for its new one. Ids are 32 random hex digits, so nothing else is one.
void rename_ids(nlohmann::json& j, const Renames& renames)
{
    if (j.is_string()) {
        if (const auto it = renames.find(j.get_ref<const std::string&>()); it != renames.end()) {
            j = it->second;
        }
        return;
    }
    if (j.is_array()) {
        for (auto& each : j) {
            rename_ids(each, renames);
        }
        return;
    }
    if (!j.is_object()) {
        return;
    }
    auto out = nlohmann::json::object();
    for (auto member = j.begin(); member != j.end(); ++member) {
        rename_ids(member.value(), renames);
        const auto it = renames.find(member.key());
        out[it != renames.end() ? it->second : member.key()] = std::move(member.value());
    }
    j = std::move(out);
}

}  // namespace

model::SignageProgram new_program(std::string name, std::string time_zone)
{
    model::SignageProgram program;
    program.name = std::move(name);
    program.time_zone = std::move(time_zone);
    program.outputs.push_back(theme::new_output("Main", {}, model::new_program_output_id()));
    program.stacks = model::normalize_stacks({});
    program.stack_type_defaults = model::normalize_type_defaults({}, program.stacks);
    for (const auto& stack : program.stacks) {
        program.stack_loops.emplace(stack.id, true);
    }
    return program;
}

DuplicatedProgram duplicate_program(const model::SignageProgram& from,
                                    std::string name,
                                    const std::filesystem::path& media_dir,
                                    const StillComing& still_coming)
{
    Renames renames;
    for (const auto& output : from.outputs) {
        renames.emplace(output.id, model::new_program_output_id());
        for (const auto kind : theme::k_theme_kinds) {
            for (const auto& each : theme::theme_list(output, kind)) {
                renames.emplace(each.id, theme::new_theme_id());
            }
        }
    }

    DuplicatedProgram out;
    auto program = from;
    program.id = 0;
    program.uid.clear();
    program.created_at.clear();
    program.name = std::move(name);
    for (auto& output : program.outputs) {
        auto dict = output.to_persist_dict();
        rename_ids(dict, renames);
        output = model::OutputConfig::from_dict(dict);
    }
    // Every background is here, or will never be, before any file is made.
    for (const auto& output : program.outputs) {
        for (const auto kind : theme::k_theme_kinds) {
            for (const auto& each : theme::theme_list(output, kind)) {
                const auto missing = theme::shared_assets_not_here(each, media_dir);
                if (std::ranges::any_of(missing, still_coming)) {
                    out.refusal = "A background of its themes is still on its way from another "
                                  "computer. Try again once it has come, so the copy gets one of "
                                  "its own.";
                    return out;
                }
            }
        }
    }
    for (auto& output : program.outputs) {
        for (const auto kind : theme::k_theme_kinds) {
            for (auto& each : theme::theme_list(output, kind)) {
                for (auto& copy : theme::sync_theme_owned_assets(each, media_dir).copies) {
                    out.copies.push_back({output.id, each.id, std::move(copy)});
                }
            }
        }
    }
    for (auto& entry : program.entries) {
        entry.id = 0;
        entry.uid.clear();
        rename_ids(entry.data, renames);
    }
    auto mix = program.mix.to_json();
    rename_ids(mix, renames);
    program.mix = library::LibraryMix::from_json(mix);
    out.program = std::move(program);
    return out;
}

void delete_theme_files(const model::SignageProgram& program, const std::filesystem::path& media_dir)
{
    for (const auto& output : program.outputs) {
        for (const auto kind : theme::k_theme_kinds) {
            for (const auto& each : theme::theme_list(output, kind)) {
                theme::delete_theme_owned_files(each.id, media_dir);
            }
        }
    }
}

}  // namespace seventhslide::signage
