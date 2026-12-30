#include "library_setup.hpp"

#include "store_problems.hpp"

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/model/app_settings.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <nlohmann/json.hpp>

#include <QtLogging>

#include <exception>

namespace seventhslide::app {

namespace {

/// Give ``outputs`` what the app relies on: no more than a library has, a
/// stable unique id on each, and Base themes and category defaults. Whether
/// anything was missing.
bool repair(std::vector<model::OutputConfig>& outputs)
{
    bool changed = model::trim_outputs(outputs);
    changed = model::ensure_output_ids(outputs) || changed;
    for (auto& oc : outputs) {
        changed = theme::seed_default_themes(oc) || changed;
    }
    return changed;
}

}  // namespace

std::vector<model::OutputConfig> LibrarySetup::load_outputs()
{
    return load_outputs(false);
}

std::vector<model::OutputConfig> LibrarySetup::load_outputs(bool made_now)
{
    auto* config = library_.config();
    if (config == nullptr) {
        outputs_unwritten_ = false;
        return {};
    }
    auto outputs = config->load_outputs();
    bool changed = false;
    if (made_now && outputs.empty()) {
        if (store_key_ == library::k_default_library_id && !library_.read_only()) {
            outputs = take_shipped_outputs();
        }
        if (outputs.empty()) {
            outputs.push_back(theme::new_output("Main", {}));
        }
        changed = true;
    }
    const bool first = changed;
    changed = repair(outputs) || changed;
    outputs_unwritten_ = changed;
    if (changed && !library_.read_only() && !library_.held()) {
        db::Transaction tx(*library_.database());
        if (!first) {
            // What a sync wrote since is repaired, not written over.
            outputs = config->load_outputs();
            changed = repair(outputs);
        }
        if (changed) {
            config->save_outputs(outputs);
        }
        tx.commit();
        outputs_unwritten_ = false;
    }
    return outputs;
}

std::vector<model::OutputConfig> LibrarySetup::take_shipped_outputs()
try {
    auto outputs = take_default_outputs(default_outputs_dir_, library_.media_root());
    if (!outputs.empty()) {
        auto shown = stacks();
        const auto audio = model::add_stack(shown.defs, "Audio", "audio");
        shown.type_defaults.for_type("audio") = audio.id;
        save_stacks(shown);
    }
    return outputs;
} catch (const std::exception& ex) {
    qWarning("SeventhSlide: could not set up the outputs a first library starts with: %s",
             ex.what());
    return {};
}

void LibrarySetup::save_outputs(const std::vector<model::OutputConfig>& outputs)
{
    if (auto* config = library_.config()) {
        config->save_outputs(outputs);
    }
}

int LibrarySetup::save_outputs_fitted(const std::vector<model::OutputConfig>& outputs,
                                      const std::string& output_id,
                                      geom::CanvasSize canvas)
{
    auto* db = library_.database();
    if (db == nullptr) {
        return 0;
    }
    // Every deck keyed to the output, in one transaction with the outputs:
    // a failure part-way leaves the library as it was.
    int items = 0;
    db::Transaction tx(*db);
    db::FreeformRepository repo(*db);
    for (auto& item : repo.list_items()) {
        if (!freeform::document_has_deck(item.document, output_id)) {
            continue;
        }
        auto doc = freeform::load_document(item.document, item.name);
        if (!doc || !freeform::resize_output_deck(*doc, output_id, canvas)) {
            continue;
        }
        item.document = doc->to_json();
        repo.update_item(item);
        ++items;
    }
    save_outputs(outputs);
    tx.commit();
    return items;
}

ShowStacks LibrarySetup::stacks() const
{
    // As the library has them now: a sync may have written them since its
    // settings were read.
    auto* config = library_.config();
    const auto settings = config != nullptr ? model::AppSettings::from_json(config->load_settings())
                                            : library_.settings();
    return {settings.stacks, settings.stack_type_defaults};
}

void LibrarySetup::save_stacks(const ShowStacks& stacks)
{
    if (auto* config = library_.config()) {
        // Both settings or neither.
        db::Transaction tx(*library_.database());
        config->set_setting(std::string(model::k_setting_stacks), nlohmann::json(stacks.defs));
        config->set_setting(std::string(model::k_setting_stack_type_defaults),
                            stacks.type_defaults.to_json());
        tx.commit();
    }
    auto& settings = library_.settings();
    settings.stacks = stacks.defs;
    settings.stack_type_defaults = stacks.type_defaults;
}

std::vector<std::string> LibrarySetup::theme_priority() const
{
    return library_.settings().theme_priority;
}

std::string LibrarySetup::new_output_id() const
{
    return model::new_output_id();
}

bool LibrarySetup::keeps_mix() const
{
    return library_.audio_mix_store() != nullptr && !store_key_.empty();
}

std::optional<library::LibraryMix> LibrarySetup::mix()
{
    return keeps_mix() ? library_.audio_mix_store()->load(store_key_) : std::nullopt;
}

bool LibrarySetup::listen_kept() const
{
    return keeps_mix() && library_.audio_mix_store()->load(store_key_).has_value();
}

std::optional<QString> LibrarySetup::save_mix(const library::LibraryMix& mix)
{
    if (!keeps_mix()) {
        return std::nullopt;
    }
    return save_mix_in(*library_.audio_mix_store(), store_key_, mix);
}

}  // namespace seventhslide::app
