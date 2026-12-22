#pragma once

// The destinations each output paints to (display, NDI, virtual camera,
// Blackmagic, SRT, sound device) and the runtimes behind them, for the output
// dialog.
//
// render::OutputWindowHost owns the sinks; this is its QML adapter. Every
// change bumps ``changed`` so an open dialog reloads, and asks the application
// (outputStateChanged, repaintRequested, liveStateChanged) to re-sync and
// repaint as far as that change needs.

#include "destination_editor.hpp"
#include "display_list_model.hpp"

#include <seventhslide/session/session.hpp>

#include <QtQml/qqmlregistration.h>

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <vector>

namespace seventhslide::render {
class OutputWindowHost;
}

namespace seventhslide::app {

struct DestinationState;

/// This computer's destinations (DestinationEditor, each call's contract).
class DestinationsController final : public DestinationEditor {
    Q_OBJECT
    QML_ANONYMOUS

    /// Live: the enabled destinations send. Off, only those that ignore
    /// Live do (OutputWindowHost::set_live). False with no host.
    Q_PROPERTY(bool liveOn READ liveOn NOTIFY liveOnChanged)
    /// The show's outputs are previewed here only, and have no destinations
    /// (OutputWindowHost::preview_only).
    Q_PROPERTY(bool previewOnly READ previewOnly NOTIFY liveOnChanged)

public:
    /// ``session`` holds the outputs the destinations belong to.
    explicit DestinationsController(const session::Session& session, QObject* parent = nullptr);

    /// The host whose sinks these are; null detaches (tests, headless).
    void set_output_host(render::OutputWindowHost* host);

    /// There are outputs to work: false while they are set up again.
    [[nodiscard]] bool has_output_host() const noexcept { return host_ != nullptr; }
    /// Every output's destinations and how they are doing; none with no host.
    [[nodiscard]] std::vector<DestinationState> states() const;

    [[nodiscard]] DisplayListModel* displays() noexcept override { return &displays_; }
    [[nodiscard]] bool local() const override { return true; }
    [[nodiscard]] bool liveOn() const;
    [[nodiscard]] bool previewOnly() const;

    /// Turn Live on (the enabled destinations open) or off (all but those
    /// that ignore it stop).
    Q_INVOKABLE void setLiveOn(bool on);
    /// Turning Live off now would stop something sending.
    Q_INVOKABLE bool liveOffStops() const;

    void refreshDisplays() override;
    /// Of an output of the session's; none with no host.
    QVariantList list(const QString& output_id) override;
    QVariantMap add(const QString& output_id, const QString& type) override;
    QString remove(const QString& dest_id) override;
    QString move(const QString& dest_id, int step) override;
    QString setEnabled(const QString& dest_id, bool enabled) override;
    QString setIgnoreLive(const QString& dest_id, bool ignore) override;
    QString setScreen(const QString& dest_id, const QString& screen_key) override;
    QString setCamera(const QString& dest_id, const QString& device_path) override;
    QString setName(const QString& dest_id, const QString& name) override;
    [[nodiscard]] QVariantList types() const override;
    [[nodiscard]] QVariantList virtualCameras() const override;
    QString setNdiName(const QString& dest_id, const QString& source_name) override;
    QString setAlpha(const QString& dest_id, bool alpha) override;
    QString setBmdKeying(const QString& dest_id, const QString& keying) override;
    QString setPremultiplied(const QString& dest_id, bool premultiplied) override;
    QString setAudio(const QString& dest_id, bool audio) override;
    QString setFormat(const QString& dest_id, int max_height, bool video) override;
    QString setFrameRate(const QString& dest_id, double frame_rate) override;
    QString setKeepAspect(const QString& dest_id, bool keep) override;
    QString setStream(const QString& dest_id, const QVariantMap& changes) override;
    /// Empty while this computer's encoders are being tried, on a worker
    /// (opening one can take a second).
    [[nodiscard]] QVariantList streamCodecs() const override;
    [[nodiscard]] QVariantMap streamRates(const QString& dest_id, int width, int height) const override;
    /// The output's size, then each usual height under it in the output's
    /// shape.
    [[nodiscard]] QVariantList sizeOptions(int width, int height) const override;
    QString setAudioDevice(const QString& dest_id, const QString& device_id) override;
    QString setSoundDevice(const QString& dest_id, const QString& device_id) override;
    QString setSoundLayout(const QString& dest_id, const QVariantMap& changes) override;
    /// The likeliest devices for its screen after None; a sound device
    /// destination's in the system's order.
    [[nodiscard]] QVariantList soundDevices(const QString& dest_id) const override;
    /// The separately-installed NDI runtime.
    [[nodiscard]] QVariantMap ndiRuntimeInfo() const override;
    QVariantMap refreshNdiRuntime() override;
    QString setBmdDevice(const QString& dest_id, const QString& device_id) override;
    QString setBmdMode(const QString& dest_id, const QString& mode_key) override;
    [[nodiscard]] QVariantList blackmagicDevices() const override;
    [[nodiscard]] QVariantList blackmagicModes(const QString& device_id) const override;
    /// The DeckLink driver, probed again.
    QVariantMap refreshBmdRuntime() override;

    /// A destination changed outside these calls (the host itself, a restore).
    void notify_changed();

signals:
    /// Which outputs are open, and on which screen, may have moved: the
    /// application pushes that into its output list.
    void outputStateChanged();
    /// Repaint every output now (a sink was just enabled).
    void repaintRequested();
    /// Live came on: the application opens the enabled destinations.
    void restoreRequested();
    void liveOnChanged();
    /// Live state QML reads from the session changed.
    void liveStateChanged();

private:
    /// Try this computer's encoders on a worker, once, unless they are known.
    void probe_encoders_soon() const;

    /// What a change has to republish afterwards. A rename changes only a
    /// label; enabling one has to push output state to the sink before
    /// anything can be painted to it; turning one off pushes state but paints
    /// nothing.
    enum class Refresh { None, Present, Sync, SyncAndPresent };
    /// The shared body of every set* call: refuse without a host, run
    /// ``apply``, and on failure report the host's own message where it has
    /// one, else ``failure``.
    [[nodiscard]] QString apply_change(const QString& dest_id,
                                       const std::function<bool()>& apply,
                                       const QString& failure,
                                       Refresh refresh);

    /// The output ``output_id``, or null.
    [[nodiscard]] const model::OutputConfig* find_output(const QString& output_id) const;

    const session::Session& session_;
    render::OutputWindowHost* host_ = nullptr;
    /// The host's liveChanged, to ``liveOnChanged``.
    QMetaObject::Connection live_connection_;
    DisplayListModel displays_;
    /// Encoders are being tried (``probe_encoders_soon``).
    mutable bool probing_encoders_ = false;
};

}  // namespace seventhslide::app
