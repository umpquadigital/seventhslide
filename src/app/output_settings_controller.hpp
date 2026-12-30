#pragma once

// The outputs are edited in a copy, kept through the show's setup (IShowSetup)
// and only then given to the session: an edit that cannot be kept leaves the
// session's as they are. Whether an output is on is this computer's alone
// (library::DestinationStore, under the setup's key).

#include "open_library.hpp"
#include "show_setup.hpp"

#include <seventhslide/model/action.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/session/session.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <cstddef>
#include <optional>
#include <vector>

namespace seventhslide::render {
class OutputWindowHost;
}

namespace seventhslide::app {

class OutputSettingsController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

public:
    /// The outputs of ``session``, kept through ``setup``. ``library`` holds
    /// this computer's stores and the media folder.
    OutputSettingsController(session::Session& session,
                             IShowSetup& setup,
                             OpenLibrary& library,
                             QObject* parent = nullptr);

    /// The windows and sinks outputs paint to; null detaches (tests, headless).
    void set_output_host(render::OutputWindowHost* host) { windows_ = host; }

    /// The General page's fields: {id, name, canvasWidth, canvasHeight,
    /// disabledStackIds, disabledContentTypes, exemptFromGlobalBlank, exemptFromGlobalFreeze,
    /// blankBackgrounds, icon, audioFades}.
    Q_INVOKABLE [[nodiscard]] QVariantMap getOutputSettings(const QString& output_id);
    /// Save the General fields given in ``fields`` (named as getOutputSettings
    /// names them; any left out keep their values). Returns {name} or {error};
    /// a new name may be made unique. A changed canvas carries every text
    /// theme of the output and every Freeform deck keyed to it onto the new
    /// canvas, once, saved with the outputs in one transaction; canvasFitted
    /// then says so.
    Q_INVOKABLE [[nodiscard]] QVariantMap updateOutputSettings(const QString& output_id,
                                                               const QVariantMap& fields);
    /// Do ``actions``, in order, as the General page would, saving once, and
    /// only if they change something. Throws when they cannot be saved, with
    /// nothing changed.
    void work(const std::vector<model::OutputAction>& actions);
    /// The icons an output may have, in picker order.
    Q_INVOKABLE [[nodiscard]] QStringList iconIds() const;
    /// The canvas sizes offered by name to a canvas of ``width`` by ``height``,
    /// in menu order: the common ones, and its own if that has a name
    /// (geom::k_canvas_presets). Each is {name, shape ("16:9", "Vertical"),
    /// current (it is this canvas's size), width, height}.
    Q_INVOKABLE [[nodiscard]] QVariantList canvasPresets(int width, int height) const;
    /// What the General page says of a canvas size: {preset (the title of
    /// the preset it is, or empty), aspect (its shape: "16:9", "2.37:1"; empty
    /// for no size), problem (why it cannot be saved, or empty)}.
    Q_INVOKABLE [[nodiscard]] QVariantMap describeCanvas(int width, int height) const;
    /// Create a seeded output; returns {id, name} or {error}.
    Q_INVOKABLE [[nodiscard]] QVariantMap createOutput(const QString& name = QString());
    /// Delete an output, the last one too. Empty = ok.
    Q_INVOKABLE [[nodiscard]] QString deleteOutput(const QString& output_id);
    /// Absolute reorder by ids (must list every output once). Empty = ok.
    Q_INVOKABLE [[nodiscard]] QString reorderOutputs(const QStringList& ordered_ids);
    /// Switch an output on or off on this computer. Off, it keeps its
    /// settings, themes and destinations, and is left out of the show: nothing
    /// is built or painted for it. Not the last one on. Empty = ok.
    Q_INVOKABLE [[nodiscard]] QString setOutputOn(const QString& output_id, bool on);

signals:
    void errorOccurred(const QString& message);
    /// The output list was edited and saved: the application rebuilds what
    /// is live.
    void outputsEdited();
    /// An output was switched on or off (the session has rebuilt): the
    /// application opens or closes what it paints to.
    void outputsSwitched();
    /// An output changed canvas and its themes and Freeform decks were carried
    /// over: ``message`` says how many ("3 themes and 12 Freeform items were
    /// fitted to 1080 × 1920").
    void canvasFitted(const QString& message);

private:
    /// Carry what is laid out on ``outputs[index]`` onto its new canvas and
    /// keep it with the outputs. The message for the operator, or empty when
    /// nothing moved. Throws when they cannot be kept.
    [[nodiscard]] QString fit_to_canvas(std::vector<model::OutputConfig>& outputs,
                                        std::size_t index);

    /// Commit ``change``, in which ``outputs`` were saved, then give them to the
    /// session.
    void finish(std::optional<db::Transaction>& change, std::vector<model::OutputConfig> outputs);

    session::Session& session_;
    IShowSetup& setup_;
    OpenLibrary& library_;
    render::OutputWindowHost* windows_ = nullptr;
};

} // namespace seventhslide::app
