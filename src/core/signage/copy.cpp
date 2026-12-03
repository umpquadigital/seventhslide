#include "seventhslide/signage/copy.hpp"

#include "seventhslide/exchange/adapt.hpp"
#include "seventhslide/freeform/doc_edit.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/model/audio_fades.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/output_library.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <utility>

namespace seventhslide::signage {
namespace {

/// What a copy leaves behind: the library's own, and how it played.
constexpr std::array<const char*, 10> k_dropped = {
    "song_id", "page_id",  "bible_id", "folder_id",     "also_play",
    "stack_id", "theme_map", "autoplay", "loop", "user_modified",
};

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
    std::vector<exchange::BundleOutput> from;
    for (const auto& oc : library_outputs) {
        from.push_back({oc.id, oc.name, model::output_canvas(oc)});
    }
    std::vector<exchange::LibraryOutput> to;
    for (const auto& oc : program_outputs) {
        to.push_back({oc.id, oc.name, model::output_canvas(oc)});
    }
    // Every file it names stays the one it names: it is the library's, or
    // the item's own (freeform/own_media.hpp), which its copies share.
    std::map<std::string, std::string, std::less<>> files;
    for (const auto& named : exchange::entries_named(*loaded)) {
        files.emplace(named, named);
    }
    const auto mapping = exchange::suggest_mapping(from, to);
    const bool any_goes = std::ranges::any_of(loaded->decks, [&](const freeform::Deck& deck) {
        const auto it = std::ranges::find(from, deck.output_id, &exchange::BundleOutput::id);
        const auto place = static_cast<std::size_t>(it - from.begin());
        return it != from.end() && place < mapping.size() && !mapping[place].empty();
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
                             const std::vector<model::OutputConfig>& program_outputs,
                             const nlohmann::json& file_fades)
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
    if (!data.is_object()) {
        data = nlohmann::json::object();
    }
    for (const char* key : k_dropped) {
        data.erase(key);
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
    if (kind == model::ContentKind::Audio) {
        if (auto fades = model::set_audio_fades(file_fades); !fades.empty()) {
            data[std::string(model::k_audio_fades_key)] = std::move(fades);
        }
    }
    out.data = std::move(data);
    return out;
}

}  // namespace seventhslide::signage
