#include "seventhslide/signage/copy.hpp"

#include "seventhslide/exchange/adapt.hpp"
#include "seventhslide/freeform/doc_edit.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/model/audio_fades.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/output_library.hpp"
#include "seventhslide/theme/song_theme_pack.hpp"
#include "seventhslide/theme/theme_kind.hpp"
#include "seventhslide/theme/theme_library.hpp"
#include "seventhslide/theme/theme_picks.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <utility>

namespace seventhslide::signage {
namespace {

/// What a copy leaves behind: the library's own, and how it played.
constexpr std::array<const char*, 9> k_dropped = {
    "song_id",  "page_id",  "bible_id", "folder_id",     "also_play",
    "stack_id", "autoplay", "loop",     "user_modified",
};

/// For each of ``program``'s outputs, by place, the library output whose
/// theme picks it takes, each given at most once: the one of the same id;
/// else of the same name (case and surrounding spaces aside); else the first
/// not given; else none.
[[nodiscard]] std::vector<const model::OutputConfig*> pick_sources(
    const std::vector<model::OutputConfig>& library,
    const std::vector<model::OutputConfig>& program)
{
    std::vector<const model::OutputConfig*> out(program.size(), nullptr);
    std::vector<bool> given(library.size(), false);
    const auto rule = [&](auto&& matches) {
        for (std::size_t to = 0; to < program.size(); ++to) {
            if (out[to] != nullptr) {
                continue;
            }
            for (std::size_t from = 0; from < library.size(); ++from) {
                if (!given[from] && matches(library[from], program[to])) {
                    out[to] = &library[from];
                    given[from] = true;
                    break;
                }
            }
        }
    };
    rule([](const model::OutputConfig& a, const model::OutputConfig& b) { return a.id == b.id; });
    rule([](const model::OutputConfig& a, const model::OutputConfig& b) {
        return !util::trim_view(a.name).empty()
               && util::iequals(util::trim_view(a.name), util::trim_view(b.name));
    });
    rule([](const model::OutputConfig&, const model::OutputConfig&) { return true; });
    return out;
}

/// The theme of ``kind`` on program output ``to`` that stands for ``from``'s
/// theme ``id``: the one of the same id, else the first of the same name
/// in its list (case and surrounding spaces aside); else ``k_inherit_above``, which leaves it to
/// the program's default. ``k_inherit_above`` stays itself.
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

/// ``chip`` (``{<library output id>: picks}``) on the program's outputs:
/// each program output takes the picks of its library output
/// (``pick_sources``), each theme its own (``program_theme``). An id a pick
/// leaves unset stays unset.
[[nodiscard]] nlohmann::json program_chip(const nlohmann::json& chip,
                                          const std::vector<const model::OutputConfig*>& sources,
                                          const std::vector<model::OutputConfig>& program)
{
    auto out = nlohmann::json::object();
    const auto allowed = theme::categories_for(model::ContentKind::Song);
    for (std::size_t to = 0; to < program.size(); ++to) {
        const auto* from = sources[to];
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
            const auto kind = slot.field == theme::ThemeField::Bg ? theme::ThemeKind::Bg
                                                                  : theme::text_kind_of(slot.category);
            (void)mapped.set(slot.category, slot.field, program_theme(*from, program[to], kind, id));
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
    const auto sources = pick_sources(library_outputs, program_outputs);
    for (auto& arrangement : *arrangements) {
        auto* chips = json::member(arrangement, "chips");
        if (chips == nullptr) {
            continue;
        }
        for (auto& chip : *chips) {
            chip = program_chip(chip, sources, program_outputs);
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
    if (kind == model::ContentKind::Song) {
        const auto* theme_map = json::member(data, "theme_map");
        data["theme_map"] = program_theme_map(theme_map != nullptr ? *theme_map : nlohmann::json::object(),
                                              library_outputs, program_outputs);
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
    if (kind == model::ContentKind::Audio) {
        if (auto fades = model::set_audio_fades(file_fades); !fades.empty()) {
            data[std::string(model::k_audio_fades_key)] = std::move(fades);
        }
    }
    out.data = std::move(data);
    return out;
}

}  // namespace seventhslide::signage
