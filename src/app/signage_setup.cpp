#include "signage_setup.hpp"

#include "store_problems.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <nlohmann/json.hpp>

#include <QCoreApplication>

#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace seventhslide::app {
namespace {

/// The library's database; throws when none is open.
[[nodiscard]] db::Database& database_of(OpenLibrary& library)
{
    auto* db = library.database();
    if (db == nullptr) {
        throw std::runtime_error("No library is open");
    }
    return *db;
}

/// ``mix`` with no strip on Listen: what of it is the program's.
[[nodiscard]] library::LibraryMix levels_of(library::LibraryMix mix)
{
    for (auto* strips : {&mix.stacks, &mix.outputs}) {
        for (auto& [id, strip] : *strips) {
            strip.listen = false;
        }
    }
    // Strips left at the defaults are not kept.
    return library::LibraryMix::from_json(mix.to_json());
}

using Strips = std::map<std::string, library::ChannelMix, std::less<>>;

/// Into ``into``, each strip ``mine`` has other than ``read`` had it.
void take_changes(const Strips& mine, const Strips& read, Strips& into)
{
    for (const auto& [id, strip] : mine) {
        if (const auto was = read.find(id); was == read.end() || was->second != strip) {
            into[id] = strip;
        }
    }
    // One no longer in ``mine`` is at the defaults now.
    for (const auto& [id, strip] : read) {
        if (!mine.contains(id)) {
            into.erase(id);
        }
    }
}

/// The strips of ``strips`` on Listen, and nothing else of them.
[[nodiscard]] Strips listening(const Strips& strips)
{
    Strips out;
    for (const auto& [id, strip] : strips) {
        if (strip.listen) {
            out[id].listen = true;
        }
    }
    return out;
}

}  // namespace

SignageSetup::SignageSetup(OpenLibrary& library, std::string uid)
    : library_(library)
    , uid_(std::move(uid))
{
}

std::int64_t SignageSetup::program_id() const
{
    return db::SignageRepository(database_of(library_)).program_id(uid_);
}

model::SignageProgram SignageSetup::settings() const
{
    auto program = db::SignageRepository(database_of(library_)).program_settings(program_id());
    if (!program) {
        throw std::runtime_error("The library has no such signage program");
    }
    return std::move(*program);
}

std::vector<model::OutputConfig> SignageSetup::load_outputs()
{
    auto outputs = db::SignageRepository(database_of(library_)).load_outputs(program_id());
    // Written with the next save, as anything else changed in them is.
    (void)model::trim_outputs(outputs);
    for (auto& oc : outputs) {
        (void)theme::seed_default_themes(oc);
    }
    return outputs;
}

std::string SignageSetup::new_output_id() const
{
    return model::new_program_output_id();
}

void SignageSetup::save_outputs(const std::vector<model::OutputConfig>& outputs)
{
    db::SignageRepository(database_of(library_)).save_outputs(program_id(), outputs);
}

int SignageSetup::save_outputs_fitted(const std::vector<model::OutputConfig>& outputs,
                                      const std::string& output_id,
                                      geom::CanvasSize canvas)
{
    auto& db = database_of(library_);
    db::SignageRepository repo(db);
    // Every entry's deck keyed to the output, in one transaction with the
    // outputs: a failure part-way leaves the program as it was.
    int entries = 0;
    db::Transaction tx(db);
    for (const auto& entry : repo.list_entries(program_id())) {
        if (entry.item_type != model::k_item_type_freeform) {
            continue;
        }
        const auto* stored = json::member(entry.data, "document");
        if (stored == nullptr || !freeform::document_has_deck(*stored, output_id)) {
            continue;
        }
        auto doc = freeform::load_document(*stored, json::str_or(entry.data, "name"));
        if (!doc || !freeform::resize_output_deck(*doc, output_id, canvas)) {
            continue;
        }
        auto data = entry.data;
        data["document"] = doc->to_json();
        repo.replace_entry_data(entry.id, data);
        ++entries;
    }
    repo.save_outputs(program_id(), outputs);
    tx.commit();
    return entries;
}

ShowStacks SignageSetup::stacks() const
{
    auto program = settings();
    return {std::move(program.stacks), std::move(program.stack_type_defaults),
            std::move(program.stack_loops)};
}

void SignageSetup::save_stacks(const ShowStacks& stacks)
{
    auto& db = database_of(library_);
    db::SignageRepository repo(db);
    db::Transaction tx(db);
    const auto now = settings();
    if (stacks.defs != now.stacks || stacks.type_defaults != now.stack_type_defaults) {
        repo.set_stacks(program_id(), stacks.defs, stacks.type_defaults);
    }
    if (stacks.loops != now.stack_loops) {
        repo.set_stack_loops(program_id(), stacks.loops);
    }
    tx.commit();
}

std::vector<std::string> SignageSetup::theme_priority() const
{
    return settings().theme_priority;
}

std::optional<library::LibraryMix> SignageSetup::mix()
{
    const auto levels = settings().mix;
    levels_read_ = levels;
    auto* store = library_.audio_mix_store();
    const auto here = store != nullptr ? store->load(store_key()) : std::nullopt;
    if (!here && levels == library::LibraryMix{}) {
        return std::nullopt;
    }
    auto out = levels;
    if (here) {
        for (const auto& [id, strip] : here->stacks) {
            out.stacks[id].listen = strip.listen;
        }
        for (const auto& [id, strip] : here->outputs) {
            out.outputs[id].listen = strip.listen;
        }
    }
    return out;
}

bool SignageSetup::listen_kept() const
{
    auto* store = library_.audio_mix_store();
    return store != nullptr && store->load(store_key()).has_value();
}

bool SignageSetup::mix_waits() const
{
    return library_.held();
}

std::optional<QString> SignageSetup::save_mix(const library::LibraryMix& mix)
{
    std::optional<QString> not_kept;
    try {
        const auto mine = levels_of(mix);
        // The levels to keep over ``now``'s; none when it has them.
        const auto to_keep = [&](const library::LibraryMix& now) -> std::optional<library::LibraryMix> {
            auto next = now;
            take_changes(mine.stacks, levels_read_.stacks, next.stacks);
            take_changes(mine.outputs, levels_read_.outputs, next.outputs);
            next = levels_of(next);
            return next != now ? std::optional(std::move(next)) : std::nullopt;
        };
        // Locked only when a level changed, not for Listen alone.
        if (to_keep(settings().mix)) {
            const auto waits = library_.wait_in_full();
            auto& db = database_of(library_);
            db::Transaction tx(db);
            if (const auto next = to_keep(settings().mix)) {
                db::SignageRepository(db).set_mix(program_id(), *next);
            }
            tx.commit();
        }
        levels_read_ = mine;
    } catch (const std::exception& ex) {
        qWarning("SeventhSlide: a program's Audio Mixer could not be kept in the library: %s", ex.what());
        not_kept = mix_not_saved_to(QCoreApplication::translate("StoreProblem", "the library"));
    }
    library::LibraryMix listen;
    listen.stacks = listening(mix.stacks);
    listen.outputs = listening(mix.outputs);
    if (auto* store = library_.audio_mix_store()) {
        const auto why = save_mix_in(*store, store_key(), listen);
        if (why && !not_kept) {
            not_kept = why;
        }
    }
    return not_kept;
}

std::string SignageSetup::store_key() const
{
    return "signage-program:" + uid_;
}

}  // namespace seventhslide::app
