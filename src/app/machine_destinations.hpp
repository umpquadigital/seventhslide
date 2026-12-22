#pragma once

// A signage machine's destinations, in the table an output's are in
// (DestinationEditor): its screens, its sound devices, the NDI® sources and
// SRT streams it sends and its DeckLink devices, set up once whatever it
// plays, from any computer of the library, against what the machine last
// said it has. They are kept in the
// library (``signage_destinations``), in the record shape the output host
// reads, and sync. Nothing of them runs here: a row says what it is set to
// do, and one on a screen or device the machine has not got is Not
// connected. Which of a program's outputs drives each is picked as the
// program is sent (SignageMachinesController::send).
//
// The list keeps render::DestinationRegistry's rules, as an output's does,
// with the machine as its one output: a title for each, the order they are
// put in, one destination on a screen or device at a time (a sound device's
// whatever kind plays on it), an NDI name once. A machine has no windows or
// virtual cameras, and no Live. Its DeckLink devices send in the mode they
// pick; what it can encode a stream with is not known here, so every codec is
// offered.
//
// Seam: Qt Core + Qt Sql through db/.

#include "destination_editor.hpp"
#include "display_list_model.hpp"

#include <seventhslide/model/signage_machine.hpp>
#include <seventhslide/render/destination_registry.hpp>

#include <QtQml/qqmlregistration.h>

#include <QString>

#include <nlohmann/json.hpp>

#include <functional>
#include <string>

namespace seventhslide::db {
class Database;
}

namespace seventhslide::app {

class OpenLibrary;

/// Machine ``machine_id``'s destinations as kept in ``db``, as the table
/// lists them: in order, each titled, with the machine as their output. One
/// of a kind this build does not know is left out, as the machine leaves it.
[[nodiscard]] render::DestinationRegistry machine_destination_list(db::Database& db, const QString& machine_id);

class MachineDestinations final : public DestinationEditor {
    Q_OBJECT
    QML_ANONYMOUS

    /// The machine whose destinations these are, by id; "" for none.
    Q_PROPERTY(QString machine READ machine WRITE setMachine NOTIFY machineChanged)

public:
    /// What the library's machines are, as SignageMachinesController lists
    /// them.
    struct Machines {
        /// What machine ``id`` last said it has.
        std::function<model::MachineHardware(const std::string& id)> hardware;
        /// What it is called.
        std::function<QString(const std::string& id)> name;
        /// Why nothing can be changed here now; empty when it can.
        std::function<QString()> why_not_change;
        /// A destination was kept: the library changed.
        std::function<void()> kept;
    };

    MachineDestinations(OpenLibrary& library, Machines machines, QObject* parent = nullptr);

    [[nodiscard]] QString machine() const { return machine_; }
    void setMachine(const QString& machine);

    /// The library or what a machine has may have changed: read again, and
    /// told (``changed``) when this machine's did.
    void refresh();

    [[nodiscard]] DisplayListModel* displays() noexcept override { return &displays_; }
    [[nodiscard]] bool local() const override { return false; }

    /// The machine's screens.
    void refreshDisplays() override;
    /// ``output_id`` is the machine.
    QVariantList list(const QString& output_id) override;
    /// On a screen, a sound output or a DeckLink device of the machine's
    /// that none uses, and on.
    QVariantMap add(const QString& output_id, const QString& type) override;
    /// Every program's route to it goes too.
    QString remove(const QString& dest_id) override;
    QString move(const QString& dest_id, int step) override;
    QString setEnabled(const QString& dest_id, bool enabled) override;
    /// Refused: a machine has no Live.
    QString setIgnoreLive(const QString& dest_id, bool ignore) override;
    QString setScreen(const QString& dest_id, const QString& screen_key) override;
    /// Refused: a machine has no virtual camera.
    QString setCamera(const QString& dest_id, const QString& device_path) override;
    QString setName(const QString& dest_id, const QString& name) override;
    /// Display, NDI and SRT; a sound device while it has a sound output,
    /// and Blackmagic while it has a DeckLink device.
    [[nodiscard]] QVariantList types() const override;
    /// None.
    [[nodiscard]] QVariantList virtualCameras() const override;
    QString setNdiName(const QString& dest_id, const QString& source_name) override;
    QString setAlpha(const QString& dest_id, bool alpha) override;
    QString setBmdKeying(const QString& dest_id, const QString& keying) override;
    QString setPremultiplied(const QString& dest_id, bool premultiplied) override;
    QString setAudio(const QString& dest_id, bool audio) override;
    QString setFormat(const QString& dest_id, int max_height, bool video) override;
    QString setFrameRate(const QString& dest_id, double frame_rate) override;
    /// Refused: a machine has no window on a desktop.
    QString setKeepAspect(const QString& dest_id, bool keep) override;
    QString setStream(const QString& dest_id, const QVariantMap& changes) override;
    /// Every codec, with no encoder named: the machine's are not known here.
    [[nodiscard]] QVariantList streamCodecs() const override;
    /// A picture with no width (``sizeOptions``) in a usual output's shape.
    [[nodiscard]] QVariantMap streamRates(const QString& dest_id, int width, int height) const override;
    /// Each usual height, in the shape of whichever output drives it.
    [[nodiscard]] QVariantList sizeOptions(int width, int height) const override;
    /// One of the machine's sound outputs, or "".
    QString setAudioDevice(const QString& dest_id, const QString& device_id) override;
    /// One of the machine's sound outputs.
    QString setSoundDevice(const QString& dest_id, const QString& device_id) override;
    QString setSoundLayout(const QString& dest_id, const QVariantMap& changes) override;
    /// The machine's sound outputs, those named like its screen first.
    [[nodiscard]] QVariantList soundDevices(const QString& dest_id) const override;
    /// The machine's own: not known here, so taken to be there.
    [[nodiscard]] QVariantMap ndiRuntimeInfo() const override;
    QVariantMap refreshNdiRuntime() override;
    QString setBmdDevice(const QString& dest_id, const QString& device_id) override;
    /// Only "": the device picks.
    QString setBmdMode(const QString& dest_id, const QString& mode_key) override;
    /// The machine's DeckLink devices.
    [[nodiscard]] QVariantList blackmagicDevices() const override;
    /// Automatic alone.
    [[nodiscard]] QVariantList blackmagicModes(const QString& device_id) const override;
    /// Whether the machine has a DeckLink device.
    QVariantMap refreshBmdRuntime() override;

signals:
    void machineChanged();
    void errorOccurred(const QString& message);

private:
    /// The machine's destinations as kept, into ``registry_``; false with
    /// no library open or no machine.
    bool load();
    /// ``registry_`` kept, in its order.
    void save();
    /// What the table shows of the machine: its destinations as kept, and
    /// what it has.
    [[nodiscard]] nlohmann::json as_is() const;
    /// The body of a change to destination ``dest_id``: why not when the
    /// library cannot be changed or it is gone; else ``apply`` (why not, or
    /// empty) and what it changed kept.
    QString change(const QString& dest_id, const std::function<QString(render::Destination&)>& apply);
    /// Switched on, ``d`` takes its screen or device from any other.
    void take_target(const render::Destination& d);
    /// Sound output ``device_id`` is ``keep_id``'s alone: a sound device
    /// destination on it is switched off, and a screen's sound on it set to
    /// none.
    void take_sound_device(const QString& device_id, const QString& keep_id);
    /// Another destination plays on ``d``'s target: switched on there, or,
    /// for a sound device, a screen's sound.
    [[nodiscard]] bool target_taken(const render::Destination& d) const;

    OpenLibrary& library_;
    Machines machines_;
    QString machine_;
    render::DestinationRegistry registry_;
    /// ``as_is`` as last told.
    nlohmann::json told_;
    DisplayListModel displays_;
};

}  // namespace seventhslide::app
