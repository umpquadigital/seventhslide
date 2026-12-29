#include "seventhslide/exchange/adapt.hpp"

#include "seventhslide/db/sync_records.hpp"
#include "seventhslide/freeform/doc_edit.hpp"
#include "seventhslide/freeform/media_refs.hpp"
#include "seventhslide/model/output_library.hpp"
#include "seventhslide/util/find.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>

namespace seventhslide::exchange {

std::vector<BundleOutput> outputs_of(const std::vector<model::OutputConfig>& outputs)
{
    std::vector<BundleOutput> out;
    for (const auto& oc : outputs) {
        out.push_back({oc.id, oc.name, model::output_canvas(oc)});
    }
    return out;
}

bool keep_decks_of(freeform::Document& doc, const std::vector<BundleOutput>& outputs)
{
    std::erase_if(doc.decks, [&](const freeform::Deck& d) {
        return util::find_by(outputs, d.output_id, &BundleOutput::id) == nullptr;
    });
    return !doc.decks.empty();
}

std::vector<std::size_t> outputs_that_fit(const BundleOutput& output, const std::vector<LibraryOutput>& outputs)
{
    std::vector<std::size_t> fit;
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        if (geom::same_aspect(output.canvas, outputs[i].canvas)) {
            fit.push_back(i);
        }
    }
    return fit;
}

OutputMapping suggest_mapping(const std::vector<BundleOutput>& file, const std::vector<LibraryOutput>& outputs)
{
    OutputMapping mapping(file.size());
    std::vector<bool> given(outputs.size(), false);
    const auto rule = [&](auto&& matches) {
        for (std::size_t f = 0; f < file.size(); ++f) {
            if (!mapping[f].empty()) {
                continue;
            }
            for (const auto to : outputs_that_fit(file[f], outputs)) {
                if (!given[to] && matches(file[f], outputs[to])) {
                    mapping[f] = outputs[to].id;
                    given[to] = true;
                    break;
                }
            }
        }
    };
    rule([](const BundleOutput& a, const LibraryOutput& b) { return a.id == b.id; });
    rule([](const BundleOutput& a, const LibraryOutput& b) {
        return !a.name.empty() && util::iequals(a.name, b.name);
    });
    // The rest, in order: the first output of its shape not given. Shapes
    // match exactly, so outputs of one shape fit the same outputs here and
    // outputs of two shapes fit none in common: giving them in order gives
    // each shape as many as it can have.
    rule([](const BundleOutput&, const LibraryOutput&) { return true; });
    return mapping;
}

std::string mapping_refusal(const std::vector<BundleOutput>& file, const std::vector<LibraryOutput>& outputs,
                            const OutputMapping& mapping)
{
    if (mapping.size() != file.size()) {
        return "Choose where each of the file's outputs goes.";
    }
    std::set<std::string, std::less<>> given;
    for (std::size_t f = 0; f < file.size(); ++f) {
        if (mapping[f].empty()) {
            continue;
        }
        const auto* target = util::find_by(outputs, mapping[f], &LibraryOutput::id);
        if (target == nullptr) {
            return "An output chosen is not in this library.";
        }
        if (!geom::same_aspect(file[f].canvas, target->canvas)) {
            return "“" + target->name + "” is not the shape of “" + file[f].name + "”.";
        }
        if (!given.insert(mapping[f]).second) {
            return "“" + target->name + "” is chosen for two of the file's outputs.";
        }
    }
    if (given.empty()) {
        return "Choose an output for at least one of the file's outputs.";
    }
    return {};
}

std::set<std::string> entries_named(const freeform::Document& doc)
{
    std::set<std::string> named;
    freeform::visit_document_media(doc, [&named](const std::string& path, canvas::MediaRefKind) {
        if (!path.empty()) {
            named.insert(path);
        }
    });
    return named;
}

void point_at_entries(freeform::Document& doc, const std::map<std::string, std::string, std::less<>>& files)
{
    freeform::visit_document_media(doc, [&files](std::string& path, canvas::MediaRefKind) {
        if (path.empty()) {
            return;
        }
        const auto it = files.find(path);
        path = it == files.end() ? std::string() : it->second;
    });
}

void forget_linked_files(freeform::Document& doc)
{
    for (auto& deck : doc.decks) {
        for (auto& slide : deck.slides) {
            for (auto& object : slide.objects) {
                object.text_link.file.clear();
            }
        }
    }
}

bool too_large(const nlohmann::json& document)
{
    // A reference is written anew on its way (an entry ``media/<64 hex>.ext``
    // in the file, the item's own file in the library), and the record holds
    // a name, tags and a thumbnail's key too: room is left for those.
    std::size_t room = 16 * 1024;
    freeform::visit_document_media(document, [&room](const nlohmann::json& ref, canvas::MediaRefKind) {
        room += ref.get_ref<const std::string&>().empty() ? 0 : 96;
    });
    // A record holds the document as text, each of its quotes escaped.
    return nlohmann::json(document.dump()).dump().size() + room > db::k_largest_record;
}

Adapted adapt_document(freeform::Document doc, const std::vector<BundleOutput>& file,
                       const std::vector<LibraryOutput>& outputs, const OutputMapping& mapping,
                       const std::map<std::string, std::string, std::less<>>& files)
{
    std::vector<freeform::Deck> decks;
    // An output here takes one deck, whatever the file or the mapping says.
    std::set<std::string, std::less<>> given;
    for (auto& deck : doc.decks) {
        const auto it = std::ranges::find(file, deck.output_id, &BundleOutput::id);
        if (it == file.end()) {
            continue;
        }
        const auto place = static_cast<std::size_t>(it - file.begin());
        const auto* target = place < mapping.size() && !mapping[place].empty()
            ? util::find_by(outputs, mapping[place], &LibraryOutput::id)
            : nullptr;
        if (target == nullptr || !geom::same_aspect(file[place].canvas, target->canvas)
            || !given.insert(target->id).second) {
            continue;
        }
        deck.output_id = target->id;
        freeform::resize_deck(deck, target->canvas);
        decks.push_back(std::move(deck));
    }
    if (decks.empty()) {
        return {std::nullopt, "None of its outputs is imported."};
    }
    doc.decks = std::move(decks);
    point_at_entries(doc, files);
    freeform::normalize(doc);
    const auto stored = doc.to_json();
    if (const auto why = freeform::document_refusal(stored); !why.empty()) {
        return {std::nullopt, why};
    }
    if (too_large(stored)) {
        return {std::nullopt, "It is larger than a library item may be."};
    }
    return {std::move(doc), {}};
}

}  // namespace seventhslide::exchange
