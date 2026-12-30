#include "output_settings_controller.hpp"

#include "entry_error.hpp"
#include "refusals.hpp"
#include "qml_ids.hpp"
#include "store_problems.hpp"
#include "qvariant_json.hpp"

#include <seventhslide/geom/canvas.hpp>
#include <seventhslide/geom/canvas_presets.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/theme/theme_elements.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <exception>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace seventhslide::app {

OutputSettingsController::OutputSettingsController(session::Session& session,
                                                   IShowSetup& setup,
                                                   OpenLibrary& library,
                                                   QObject* parent)
    : QObject(parent)
    , session_(session)
    , setup_(setup)
    , library_(library)
{
}

QVariantMap OutputSettingsController::getOutputSettings(const QString& output_id)
{
    const auto* oc = model::find_output_by_id(session_.outputs(), output_id.toStdString());
    if (oc == nullptr) {
        return {};
    }
    QVariantMap m;
    m.insert(QStringLiteral("id"), QString::fromStdString(oc->id));
    m.insert(QStringLiteral("name"), QString::fromStdString(oc->name));
    const auto canvas = model::output_canvas(*oc);
    m.insert(QStringLiteral("canvasWidth"), canvas.width);
    m.insert(QStringLiteral("canvasHeight"), canvas.height);
    m.insert(QStringLiteral("disabledStackIds"), to_qt_list(oc->disabled_stack_ids));
    m.insert(QStringLiteral("disabledContentTypes"), to_qt_list(oc->disabled_content_types));
    m.insert(QStringLiteral("exemptFromGlobalBlank"), oc->exempt_from_global_blank);
    m.insert(QStringLiteral("exemptFromGlobalFreeze"), oc->exempt_from_global_freeze);
    m.insert(QStringLiteral("blankBackgrounds"), oc->blank_backgrounds);
    m.insert(QStringLiteral("icon"), QString::fromStdString(oc->icon));
    m.insert(QStringLiteral("audioFades"),
             QVariantMap{{QStringLiteral("fade_in_ms"), oc->audio_fades.fade_in_ms},
                         {QStringLiteral("fade_out_ms"), oc->audio_fades.fade_out_ms},
                         {QStringLiteral("overlap_ms"), oc->audio_fades.overlap_ms},
                         {QStringLiteral("on_play_pause"), oc->audio_fades.on_play_pause}});
    return m;
}

QVariantMap OutputSettingsController::updateOutputSettings(const QString& output_id,
                                                           const QVariantMap& fields)
try {
    auto change = library_.begin_change();
    auto outputs = setup_.load_outputs();
    const auto found = model::find_output_index(outputs, output_id.toStdString());
    if (!found) {
        return {{QStringLiteral("error"), refusal::output_gone()}};
    }
    const std::size_t index = *found;
    const auto canvas_before = model::output_canvas(outputs[index]);
    auto edited = outputs[index];
    const auto set = [&fields](const char* key, const auto& to) {
        if (const auto it = fields.constFind(QLatin1String(key)); it != fields.constEnd()) {
            to(*it);
        }
    };
    set("name", [&](const QVariant& v) { edited.name = v.toString().toStdString(); });
    set("canvasWidth", [&](const QVariant& v) { edited.canvas_width = v.toInt(); });
    set("canvasHeight", [&](const QVariant& v) { edited.canvas_height = v.toInt(); });
    set("disabledStackIds",
        [&](const QVariant& v) { edited.disabled_stack_ids = ids_from_list(v.toStringList()); });
    set("disabledContentTypes",
        [&](const QVariant& v) { edited.disabled_content_types = ids_from_list(v.toStringList()); });
    set("exemptFromGlobalBlank",
        [&](const QVariant& v) { edited.exempt_from_global_blank = v.toBool(); });
    set("exemptFromGlobalFreeze",
        [&](const QVariant& v) { edited.exempt_from_global_freeze = v.toBool(); });
    set("blankBackgrounds", [&](const QVariant& v) { edited.blank_backgrounds = v.toBool(); });
    set("icon", [&](const QVariant& v) { edited.icon = v.toString().toStdString(); });
    // Each field it sets over the output's own; each clamped.
    set("audioFades", [&](const QVariant& v) {
        edited.audio_fades = model::override_audio_fades(edited.audio_fades, to_json(v));
    });
    if (const auto why = model::update_output_settings(outputs, index, std::move(edited)); !why.empty()) {
        return {{QStringLiteral("error"), QString::fromStdString(why)}};
    }
    // Saved once: an output whose canvas changed goes with what is laid out on
    // it, or neither does.
    QString fitted;
    if (model::output_canvas(outputs[index]) != canvas_before) {
        fitted = fit_to_canvas(outputs, index);
    } else {
        setup_.save_outputs(outputs);
    }
    QVariantMap out{{QStringLiteral("name"), QString::fromStdString(outputs[index].name)}};
    finish(change, std::move(outputs));
    emit outputsEdited();
    if (!fitted.isEmpty()) {
        emit canvasFitted(fitted);
    }
    return out;
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), report_entry_error(__func__, ex)}};
}

void OutputSettingsController::finish(std::optional<db::Transaction>& change,
                                      std::vector<model::OutputConfig> outputs)
{
    if (change) {
        change->commit();
    }
    session_.outputs() = std::move(outputs);
}

void OutputSettingsController::work(const std::vector<model::OutputAction>& actions)
{
    using Work = model::OutputWork;
    // The last to name a thing wins: a section's that its item undoes changes
    // nothing.
    std::map<std::tuple<std::string, bool, std::string>, bool> wanted;
    for (const auto& [work, id, output_id] : actions) {
        wanted[{output_id, model::works_stack(work), id}] = work == Work::ShowStack || work == Work::ShowContent;
    }
    // Turned on and off in ``outputs``: whether anything changed.
    const auto turn = [&wanted](std::vector<model::OutputConfig>& outputs) {
        bool changed = false;
        for (const auto& [what, on] : wanted) {
            const auto& [output_id, stack, id] = what;
            auto* output = model::find_output_by_id(outputs, output_id);
            if (output == nullptr) {
                continue;
            }
            auto& disabled = stack ? output->disabled_stack_ids : output->disabled_content_types;
            if (model::output_enables(disabled, id) == on) {
                continue;
            }
            changed = true;
            if (on) {
                std::erase(disabled, id);
            } else {
                disabled.push_back(id);
            }
        }
        return changed;
    };
    auto shown = session_.outputs();
    if (!turn(shown)) {
        return;
    }
    auto change = library_.begin_change();
    auto kept = setup_.load_outputs();
    if (turn(kept)) {
        setup_.save_outputs(kept);
    }
    if (change) {
        change->commit();
    }
    // The show takes this change alone: anything else a sync wrote to its
    // outputs needs a rebuild, which comes with the sync's own reload.
    session_.set_outputs_shown(std::move(shown));
}

QString OutputSettingsController::fit_to_canvas(std::vector<model::OutputConfig>& outputs,
                                                std::size_t index)
{
    auto& oc = outputs[index];
    const geom::CanvasSize canvas = model::output_canvas(oc);
    int themes = 0;
    for (const auto kind : theme::k_theme_kinds) {
        if (kind == theme::ThemeKind::Bg) {
            continue;
        }
        for (auto& entry : theme::theme_list(oc, kind)) {
            if (theme::resize_elements(entry.style, canvas)) {
                ++themes;
            }
        }
    }
    // What the show keeps laid out for the output goes with the outputs, or
    // neither does.
    const int items = setup_.save_outputs_fitted(outputs, oc.id, canvas);
    if (themes == 0 && items == 0) {
        return {};
    }
    QStringList what;
    if (themes > 0) {
        what << tr("%n theme(s)", nullptr, themes);
    }
    if (items > 0) {
        what << tr("%n Freeform item(s)", nullptr, items);
    }
    const QString size = QStringLiteral("%1 × %2").arg(canvas.width).arg(canvas.height);
    return (themes + items == 1 ? tr("%1 was fitted to %2") : tr("%1 were fitted to %2"))
        .arg(what.join(tr(" and ")), size);
}

QStringList OutputSettingsController::iconIds() const
{
    return to_qt_list(model::k_output_icons);
}

QVariantList OutputSettingsController::canvasPresets(int width, int height) const
{
    const geom::CanvasSize current{width, height};
    QVariantList presets;
    for (const auto& preset : geom::k_canvas_presets) {
        if (!preset.common && preset.size != current) {
            continue;
        }
        presets.push_back(QVariantMap{
            {QStringLiteral("name"), QString::fromUtf8(preset.name)},
            {QStringLiteral("shape"), QString::fromUtf8(preset.shape)},
            {QStringLiteral("current"), preset.size == current},
            {QStringLiteral("width"), preset.size.width},
            {QStringLiteral("height"), preset.size.height}});
    }
    return presets;
}

QVariantMap OutputSettingsController::describeCanvas(int width, int height) const
{
    const geom::CanvasSize size{width, height};
    const auto* preset = geom::find_canvas_preset(size);
    return {{QStringLiteral("preset"),
             preset != nullptr ? QString::fromUtf8(geom::canvas_preset_title(*preset))
                               : QString()},
            {QStringLiteral("aspect"), QString::fromUtf8(geom::canvas_aspect_label(size))},
            {QStringLiteral("problem"), QString::fromUtf8(geom::canvas_size_problem(size))}};
}

QVariantMap OutputSettingsController::createOutput(const QString& name)
try {
    auto change = library_.begin_change();
    auto outputs = setup_.load_outputs();
    if (outputs.size() >= model::k_max_outputs) {
        return {{QStringLiteral("error"),
                 tr("There may be at most %n outputs.", nullptr, static_cast<int>(model::k_max_outputs))}};
    }
    outputs.push_back(theme::new_output(name.toStdString(), outputs, setup_.new_output_id()));
    const QVariantMap created{{QStringLiteral("id"), QString::fromStdString(outputs.back().id)},
                              {QStringLiteral("name"), QString::fromStdString(outputs.back().name)}};
    setup_.save_outputs(outputs);
    finish(change, std::move(outputs));
    emit outputsEdited();
    return created;
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), report_entry_error(__func__, ex)}};
}

QString OutputSettingsController::deleteOutput(const QString& output_id)
try {
    auto change = library_.begin_change();
    auto outputs = setup_.load_outputs();
    const auto found = model::find_output_index(outputs, output_id.toStdString());
    if (!found) {
        return refusal::output_gone();
    }
    const std::size_t index = *found;
    // Its background themes' files go only once the outputs without it are
    // saved: a failure before then would leave stored themes naming files
    // that are gone.
    const std::string id = outputs[index].id;
    // The only output on going leaves the rest off; the rebuild switches the
    // first of them on.
    const bool last_on = session_.output_is_on(id) && session_.outputs_on().size() == 1;
    std::vector<std::string> bg_theme_ids;
    bg_theme_ids.reserve(outputs[index].bg_themes.size());
    for (const auto& theme : outputs[index].bg_themes) {
        bg_theme_ids.push_back(theme.id);
    }
    outputs.erase(outputs.begin() + static_cast<std::ptrdiff_t>(index));
    setup_.save_outputs(outputs);
    finish(change, std::move(outputs));
    if (windows_ != nullptr) {
        windows_->remove_output(output_id);
    }
    auto* destinations = library_.destination_store();
    const auto library_id = setup_.store_key();
    if (destinations != nullptr && !library_id.empty()
        && !destinations->remove_output(library_id, id)) {
        if (const auto why = store_write_failure(
                *destinations,
                tr("Could not update %1").arg(QString::fromStdString(destinations->file().string())))) {
            emit errorOccurred(*why);
        }
    }
    emit outputsEdited();
    if (last_on) {
        const auto& on = session_.outputs_on();
        if (destinations != nullptr && !library_id.empty() && !on.empty()) {
            (void)destinations->set_output_on(library_id, on.front().id, true);
        }
        emit outputsSwitched();
    }
    const auto kept = library_.background_themes();
    for (const auto& theme_id : bg_theme_ids) {
        theme::prune_unused_theme_assets(kept, theme_id, library_.media_root());
    }
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString OutputSettingsController::reorderOutputs(const QStringList& ordered_ids)
try {
    auto change = library_.begin_change();
    auto outputs = setup_.load_outputs();
    if (const auto why = model::reorder_outputs(outputs, ids_from_list(ordered_ids)); !why.empty()) {
        return QString::fromStdString(why);
    }
    setup_.save_outputs(outputs);
    finish(change, std::move(outputs));
    emit outputsEdited();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString OutputSettingsController::setOutputOn(const QString& output_id, bool on)
try {
    const std::string id = output_id.toStdString();
    if (model::find_output_by_id(session_.outputs(), id) == nullptr) {
        return refusal::output_gone();
    }
    if (session_.output_is_on(id) == on) {
        return {};
    }
    if (!session_.set_output_on(id, on)) {
        return tr("One output is always on");
    }
    auto* store = library_.destination_store();
    const auto library_id = setup_.store_key();
    if (store != nullptr && !library_id.empty()
        && !store->set_output_on(library_id, id, on)) {
        if (const auto why = store_write_failure(
                *store, tr("Could not update %1").arg(QString::fromStdString(store->file().string())))) {
            emit errorOccurred(*why);
        }
    }
    emit outputsSwitched();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

} // namespace seventhslide::app
