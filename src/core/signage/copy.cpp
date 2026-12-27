#include "seventhslide/signage/copy.hpp"

#include "seventhslide/exchange/adapt.hpp"
#include "seventhslide/freeform/doc_edit.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/model/content_kind.hpp"
#include "seventhslide/model/output_library.hpp"
#include "seventhslide/signage/schedule.hpp"
#include "seventhslide/theme/song_theme_pack.hpp"
#include "seventhslide/theme/theme_kind.hpp"
#include "seventhslide/theme/theme_library.hpp"
#include "seventhslide/theme/theme_picks.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <map>
#include <utility>

namespace seventhslide::signage {
namespace {

/// ``outputs`` for ``exchange::suggest_mapping``, surrounding spaces and shape aside.
[[nodiscard]] std::vector<exchange::BundleOutput> one_shape(const std::vector<model::OutputConfig>& outputs)
{
    auto out = exchange::outputs_of(outputs);
    for (auto& each : out) {
        each.name = util::trim(each.name);
        each.canvas = geom::k_reference_canvas;
    }
    return out;
}

/// The id of the theme of ``kind`` on program output ``to`` that stands for
/// ``from``'s theme ``id``, by the header's rules; ``k_inherit_above`` for
/// none, and for itself.
[[nodiscard]] std::string program_theme(const model::OutputConfig& from,
                                        const model::OutputConfig& to,
                                        theme::ThemeKind kind,
                                        const std::string& id)
{
    if (id == theme::k_inherit_above || theme::find_theme(to, kind, id) != nullptr) {
        return id;
    }
    if (const auto* theirs = theme::find_theme(from, kind, id)) {
        const auto name = util::trim_view(theirs->name);
        const auto& list = theme::theme_list(to, kind);
        const auto same = std::ranges::find_if(list, [&](const model::ThemeEntry& each) {
            return !name.empty() && util::iequals(util::trim_view(each.name), name);
        });
        if (same != list.end()) {
            return same->id;
        }
    }
    return std::string(theme::k_inherit_above);
}

/// ``chip`` (``{<library output id>: picks}``) on the program's outputs,
/// each taking those of its library output in ``sources``
/// (``exchange::suggest_mapping``).
[[nodiscard]] nlohmann::json program_chip(const nlohmann::json& chip,
                                          const exchange::OutputMapping& sources,
                                          const std::vector<model::OutputConfig>& library,
                                          const std::vector<model::OutputConfig>& program)
{
    auto out = nlohmann::json::object();
    const auto allowed = theme::categories_for(model::ContentKind::Song);
    for (std::size_t to = 0; to < program.size(); ++to) {
        const auto* from = model::find_output_by_id(library, sources[to]);
        const auto* picked = from != nullptr ? json::member(chip, from->id) : nullptr;
        if (picked == nullptr) {
            continue;
        }
        const auto picks = theme::ThemePicks::from_json(*picked, allowed, theme::AboveMarks::Keep);
        theme::ThemePicks mapped;
        for (const auto slot : theme::pick_slots(allowed)) {
            const auto& id = picks.of(slot.category).id(slot.field);
            if (id.empty()) {
                continue;
            }
            (void)mapped.set(slot.category, slot.field,
                             program_theme(*from, program[to], theme::kind_of(slot), id));
        }
        if (!mapped.empty()) {
            out[program[to].id] = mapped.to_json();
        }
    }
    return out;
}

/// A song's ``theme_map`` (``theme::SongThemeMap``) on the program's outputs
/// and themes: every arrangement's chips (``program_chip``), its play orders
/// and chip ids as they are.
[[nodiscard]] nlohmann::json program_theme_map(const nlohmann::json& theme_map,
                                               const std::vector<model::OutputConfig>& library_outputs,
                                               const std::vector<model::OutputConfig>& program_outputs)
{
    auto out = theme::SongThemeMap::from_json(theme_map).to_json();
    auto* arrangements = json::member(out, "arrangements");
    if (arrangements == nullptr) {
        return out;
    }
    const auto sources = exchange::suggest_mapping(one_shape(program_outputs), one_shape(library_outputs));
    for (auto& arrangement : *arrangements) {
        for (auto& chip : arrangement["chips"]) {
            chip = program_chip(chip, sources, library_outputs, program_outputs);
        }
    }
    return out;
}

/// ``document``'s decks on ``program_outputs`` in place of
/// ``library_outputs``; why not, when none goes.
[[nodiscard]] std::string map_decks(nlohmann::json& document,
                                    const std::vector<model::OutputConfig>& library_outputs,
                                    const std::vector<model::OutputConfig>& program_outputs,
                                    std::string_view name)
{
    auto loaded = freeform::load_document(document, name);
    if (!loaded) {
        return "This Freeform item cannot be read.";
    }
    if (loaded->decks.empty()) {
        return {};
    }
    const auto from = exchange::outputs_of(library_outputs);
    const auto to = exchange::outputs_of(program_outputs);
    // Every file it names stays the one it names: it is the library's, or
    // the item's own (freeform/own_media.hpp), which its copies share.
    std::map<std::string, std::string, std::less<>> files;
    for (const auto& named : exchange::entries_named(*loaded)) {
        files.emplace(named, named);
    }
    const auto mapping = exchange::suggest_mapping(from, to);
    const bool any_goes = std::ranges::any_of(loaded->decks, [&](const freeform::Deck& deck) {
        const auto it = std::ranges::find(from, deck.output_id, &exchange::BundleOutput::id);
        return it != from.end() && !mapping[static_cast<std::size_t>(it - from.begin())].empty();
    });
    if (!any_goes) {
        return "None of this Freeform item's slides are for an output of this program's shape.";
    }
    auto adapted = exchange::adapt_document(std::move(*loaded), from, to, mapping, files);
    if (!adapted.document) {
        return adapted.refusal;
    }
    document = adapted.document->to_json();
    return {};
}

}  // namespace

ProgramCopy copy_for_program(std::string_view item_type,
                             nlohmann::json data,
                             const std::vector<model::OutputConfig>& library_outputs,
                             const std::vector<model::OutputConfig>& program_outputs)
{
    ProgramCopy out;
    const auto kind = model::content_kind_from_string(item_type);
    if (kind == model::ContentKind::Divider) {
        out.refusal = "A divider is not an entry of a schedule.";
        return out;
    }
    if (kind == model::ContentKind::Empty) {
        out.refusal = "There is nothing to play.";
        return out;
    }
    data = content_data(std::move(data));
    data.erase("actions");
    data.erase("stack_id");
    if (kind == model::ContentKind::Song) {
        data["theme_map"] = program_theme_map(json::object_or_empty(data, "theme_map"), library_outputs,
                                              program_outputs);
    } else {
        data.erase("theme_map");
    }
    if (kind == model::ContentKind::Freeform) {
        if (auto* document = json::member(data, "document")) {
            const auto name = json::str_or(data, "name");
            if (auto why = map_decks(*document, library_outputs, program_outputs, name);
                !why.empty()) {
                out.refusal = std::move(why);
                return out;
            }
        }
    }
    out.data = std::move(data);
    return out;
}

}  // namespace seventhslide::signage
