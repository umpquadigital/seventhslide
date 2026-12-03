// ShowConsole: the show's outputs, and keeping its output host in step with
// them. The destinations each output paints to are destinations_controller.hpp;
// the operator previews output_preview_controller.hpp.

#include "show_console.hpp"

#include "destinations_controller.hpp"
#include "open_library.hpp"
#include "output_list_model.hpp"
#include "output_preview_controller.hpp"
#include "output_settings_controller.hpp"
#include "store_problems.hpp"
#include "theme_controller.hpp"

#include <seventhslide/render/output_window_host.hpp>

#include <initializer_list>
#include <optional>
#include <string>
#include <utility>

namespace seventhslide::app {

void ShowConsole::set_output_host(render::OutputWindowHost* host)
{
    if (host_ == host) {
        return;
    }
    if (host_ != nullptr) {
        QObject::disconnect(host_, nullptr, this, nullptr);
    }
    engine_.set_output_host(host);
    hand_out_output_host(host);
    if (host_ == nullptr) {
        return;
    }
    // A host may go first (tests make it after the session): nothing here,
    // in the engine or in the controllers reaches for it after.
    QObject::connect(host_, &QObject::destroyed, this, [this]() { hand_out_output_host(nullptr); });
    QObject::connect(host_, &render::OutputWindowHost::changed, this, [this]() {
        destinations_->notify_changed();
        sync_output_host_state();
    });
    QObject::connect(host_, &render::OutputWindowHost::destinationsEdited, this,
                     &ShowConsole::save_output_destinations);
    QObject::connect(host_, &render::OutputWindowHost::sinkStatusChanged, destinations_.get(),
                     &DestinationsController::statusChanged);
    destinations_->refreshDisplays();
}

void ShowConsole::hand_out_output_host(render::OutputWindowHost* host)
{
    host_ = host;
    destinations_->set_output_host(host);
    output_settings_->set_output_host(host);
    output_previews_->set_output_host(host);
    if (host_ == nullptr) {
        for (auto* model : {outputs_model_.get(), outputs_on_model_.get()}) {
            model->clear_host_state();
            model->notify_rows_changed();
        }
    }
}

void ShowConsole::set_audience_outputs_enabled(bool on)
{
    if (engine_.audience_outputs_enabled() == on) {
        return;
    }
    engine_.set_audience_outputs_enabled(on);
    if (on) {
        restore_output_windows();
    }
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
    const auto key = engine_.setup().store_key();
    if (store == nullptr || key.empty()) {
        // Nowhere to keep them: every output is on, whatever was off before.
        session.set_outputs_off({});
        return;
    }
    session.set_outputs_off(store->outputs_off(key));
}

void ShowConsole::reload_outputs()
{
    engine_.session().set_outputs(engine_.setup().load_outputs());
    load_outputs_off();
    themes()->library_changed();
    sync_output_host_state();
}

void ShowConsole::apply_outputs_on()
{
    engine_.push_outputs_off();
    after_mutation(true);
    // Opens what an output switched back on paints to.
    restore_output_windows();
}

void ShowConsole::sync_output_host_state()
{
    destinations_->refreshDisplays();
    engine_.push_output_names();
    const std::initializer_list<OutputListModel*> models{outputs_model_.get(),
                                                         outputs_on_model_.get()};
    for (const auto& oc : engine_.session().outputs()) {
        const QString id = QString::fromStdString(oc.id);
        const bool open = host_ != nullptr && host_->is_open(id);
        // The output strip names the target of the output's first destination.
        const render::Destination* first = nullptr;
        if (host_ != nullptr) {
            for (const auto& d : host_->registry().all()) {
                if (d.output_id == id) {
                    first = &d;
                    break;
                }
            }
        }
        for (auto* model : models) {
            model->set_open(id, open);
            if (first != nullptr) {
                model->set_screen(id, first->target_key, host_->devices().target_label(*first));
            }
        }
    }
    for (auto* model : models) {
        model->notify_rows_changed();
    }
}

void ShowConsole::load_output_destinations()
{
    auto* store = library_.destination_store();
    const auto key = engine_.setup().store_key();
    if (host_ == nullptr || store == nullptr || key.empty()) {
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
    host_->replace_destinations(records);
    engine_.push_outputs_off();
}

void ShowConsole::save_output_destinations()
{
    auto* store = library_.destination_store();
    const auto key = engine_.setup().store_key();
    // A preview-only host has none to keep, and none kept may be lost to it.
    if (host_ == nullptr || host_->preview_only() || store == nullptr || key.empty()) {
        return;
    }
    // Every current output gets an entry, so one whose last destination was
    // removed is cleared rather than left holding its old records.
    library::OutputDestinations by_output;
    for (const auto& oc : engine_.session().outputs()) {
        by_output[oc.id] = nlohmann::json::array();
    }
    for (auto record : host_->destination_records()) {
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

bool ShowConsole::restore_output_windows()
{
    if (!engine_.restore_destinations()) {
        return false;
    }
    destinations_->notify_changed();
    sync_output_host_state();
    return true;
}

}  // namespace seventhslide::app
