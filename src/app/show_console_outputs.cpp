// ShowConsole: the show's outputs, and keeping its output host in step with
// them. The destinations each output paints to are destinations_controller.hpp;
// the operator previews output_preview_controller.hpp.

#include "show_console.hpp"

#include "destination_rows.hpp"
#include "destinations_controller.hpp"
#include "open_library.hpp"
#include "output_list_model.hpp"
#include "output_settings_controller.hpp"
#include "store_problems.hpp"
#include "theme_controller.hpp"

#include <seventhslide/render/output_window_host.hpp>

#include <string>
#include <utility>

namespace seventhslide::app {

void ShowConsole::set_output_host(render::OutputWindowHost* host)
{
    auto* before = engine_.output_host();
    if (before == host) {
        return;
    }
    if (before != nullptr) {
        QObject::disconnect(before, nullptr, this, nullptr);
    }
    engine_.set_output_host(host);
    if (host == nullptr) {
        return;
    }
    QObject::connect(host, &render::OutputWindowHost::changed, this, [this, host]() {
        emit destinations_->changed();
        tell_failed_recordings(*host);
        sync_output_host_state();
    });
    QObject::connect(host, &render::OutputWindowHost::destinationsEdited, this,
                     &ShowConsole::save_output_destinations);
    QObject::connect(host, &render::OutputWindowHost::sinkStatusChanged, this,
                     [this, host]() {
                         emit destinations_->statusChanged();
                         tell_failed_recordings(*host);
                     });
}

void ShowConsole::tell_failed_recordings(const render::OutputWindowHost& host)
{
    QStringList failed;
    for (const DestinationState& d : destination_states(host)) {
        if (d.type != render::destination_kind_name(render::DestinationKind::Record)
            || d.state != QLatin1String("failed")) {
            continue;
        }
        failed.push_back(d.id);
        if (!failed_recordings_.contains(d.id)) {
            emit errorOccurred(tr("“%1” is not recording. %2").arg(d.name, d.problem));
        }
    }
    failed_recordings_ = std::move(failed);
}

void ShowConsole::hand_out_output_host()
{
    auto* host = engine_.output_host();
    outputs_model_->set_output_host(host);
    outputs_on_model_->set_output_host(host);
    destinations_->set_output_host(host);
    output_settings_->set_output_host(host);
}

void ShowConsole::rebuild_after_outputs_edited()
{
    // Rebuild slides so live outputs pick up theme edits.
    engine_.session().rebuild();
    // One deleted is forgotten as off.
    engine_.push_outputs_off();
    after_mutation(true);
}

void ShowConsole::load_outputs_off()
{
    auto& session = engine_.session();
    auto* store = library_.destination_store();
    const auto key = setup_.store_key();
    if (store == nullptr || key.empty()) {
        // Nowhere to keep them: every output is on, whatever was off before.
        session.set_outputs_off({});
        return;
    }
    session.set_outputs_off(store->outputs_off(key));
}

void ShowConsole::reload_outputs()
{
    engine_.session().set_outputs(setup_.load_outputs());
    load_outputs_off();
    themes()->library_changed();
    sync_output_host_state();
}

void ShowConsole::apply_outputs_on()
{
    engine_.push_outputs_off();
    after_mutation(true);
    // Opens what an output switched back on paints to.
    engine_.restore_destinations();
}

void ShowConsole::sync_output_host_state()
{
    engine_.push_output_names();
    // Each screen's row says which output uses it.
    destinations_->refreshDisplays();
    outputs_model_->notify_rows_changed();
    outputs_on_model_->notify_rows_changed();
}

void ShowConsole::load_output_destinations()
{
    auto* host = engine_.output_host();
    auto* store = library_.destination_store();
    const auto key = setup_.store_key();
    if (host == nullptr || store == nullptr || key.empty()) {
        return;
    }
    const auto stored = store->load(key);
    auto records = nlohmann::json::array();
    // Records of an output the show no longer has stay stored, unused.
    for (const auto& oc : engine_.session().outputs()) {
        const auto it = stored.find(oc.id);
        if (it == stored.end()) {
            continue;
        }
        for (auto record : it->second) {
            record["output"] = oc.id;
            records.push_back(std::move(record));
        }
    }
    // Names first, so windows the destinations open are titled from the start.
    engine_.push_output_names();
    host->replace_destinations(records);
    engine_.push_outputs_off();
}

void ShowConsole::save_output_destinations()
{
    const auto* host = engine_.output_host();
    auto* store = library_.destination_store();
    const auto key = setup_.store_key();
    // A preview-only host has none to keep, and none kept may be lost to it.
    if (host == nullptr || host->preview_only() || store == nullptr || key.empty()) {
        return;
    }
    // Every current output gets an entry, so one whose last destination was
    // removed is cleared rather than left holding its old records.
    library::OutputDestinations by_output;
    for (const auto& oc : engine_.session().outputs()) {
        by_output[oc.id] = nlohmann::json::array();
    }
    for (auto record : host->destination_records()) {
        const auto it = by_output.find(record.value("output", std::string{}));
        if (it == by_output.end()) {
            continue;
        }
        record.erase("output");
        it->second.push_back(std::move(record));
    }
    if (store->save(key, by_output)) {
        return;
    }
    if (const auto why = store_write_failure(
            *store, tr("Could not save output destinations to %1")
                        .arg(QString::fromStdString(store->file().string())))) {
        emit errorOccurred(*why);
    }
}

}  // namespace seventhslide::app
