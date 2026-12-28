#pragma once

// What the destinations table edits (OutputDestinationsState's ``editor``):
// a list of destinations, each showing one output, by the rules of
// render::DestinationRegistry. Two make one: this computer's own, running
// (DestinationsController, ``show.destinations``), and a signage machine's,
// kept in the library for it to run (MachineDestinations). The table is the
// same for both; what one cannot do (a machine has no Live, no virtual
// camera) it refuses, and ``types`` leaves out.
//
// Rows are destination_rows.hpp's. Each set* call returns why not, or empty
// when it was kept; every change of a destination bumps ``changed``.

#include <seventhslide/audio/sound_layout.hpp>
#include <seventhslide/render/frame_rate.hpp>
#include <seventhslide/render/output_part.hpp>

#include <QtQml/qqmlregistration.h>

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace seventhslide::app {

class DestinationEditor : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("A show's destinations, or a signage machine's, are edited")

    /// Screens a display destination can be put on ({key, label,
    /// assignedOutput}).
    Q_PROPERTY(QVariantList displays READ displays NOTIFY displaysChanged)
    /// The destinations are this computer's, and run here: they follow Live
    /// (``setIgnoreLive``), their NDI sources go by this computer's
    /// transport, and a window of one can be closed.
    Q_PROPERTY(bool local READ local CONSTANT)
    /// The frame rates picked from a list (``setFrameRate``), slowest first,
    /// and the slowest and fastest that can be typed.
    Q_PROPERTY(QList<int> frameRates READ frameRates CONSTANT)
    Q_PROPERTY(double minFrameRate READ minFrameRate CONSTANT)
    Q_PROPERTY(double maxFrameRate READ maxFrameRate CONSTANT)
    /// The longest delay ``setSoundLayout`` takes, in ms.
    Q_PROPERTY(int maxSoundDelayMs READ maxSoundDelayMs CONSTANT)
    /// The most squares across, or down, of a grid ``setPart`` takes.
    Q_PROPERTY(int maxGridSide READ maxGridSide CONSTANT)

public:
    using QObject::QObject;

    [[nodiscard]] virtual QVariantList displays() const = 0;
    [[nodiscard]] virtual bool local() const = 0;
    [[nodiscard]] static QList<int> frameRates()
    {
        return {render::k_frame_rates.begin(), render::k_frame_rates.end()};
    }
    [[nodiscard]] static double minFrameRate() { return render::k_min_frame_rate; }
    [[nodiscard]] static double maxFrameRate() { return render::k_max_frame_rate; }
    [[nodiscard]] static int maxSoundDelayMs() { return audio::SoundLayout::k_max_delay_ms; }
    [[nodiscard]] static int maxGridSide() { return render::GridPart::k_max_side; }

    /// Read the displays again.
    Q_INVOKABLE void refreshDisplays() { emit displaysChanged(); }
    /// The destinations of output ``output_id``.
    Q_INVOKABLE virtual QVariantList list(const QString& output_id) = 0;
    /// Add a destination of ``type`` (one ``types`` has available) to
    /// output ``output_id``. Returns {id} or {error}.
    Q_INVOKABLE virtual QVariantMap add(const QString& output_id, const QString& type) = 0;
    Q_INVOKABLE virtual QString remove(const QString& dest_id) = 0;
    /// Move a destination up (``step`` < 0) or down its output's list.
    Q_INVOKABLE virtual QString move(const QString& dest_id, int step) = 0;
    /// Send to it, or stop: its setup is kept either way. One switched on
    /// takes its screen or device from any other.
    Q_INVOKABLE virtual QString setEnabled(const QString& dest_id, bool enabled) = 0;
    /// Send while enabled whether Live is on or off.
    Q_INVOKABLE virtual QString setIgnoreLive(const QString& dest_id, bool ignore) = 0;
    /// Put a display destination on screen ``screen_key`` (a ``displays`` key).
    Q_INVOKABLE virtual QString setScreen(const QString& dest_id, const QString& screen_key) = 0;
    /// Put a virtual-camera destination on a v4l2loopback device.
    Q_INVOKABLE virtual QString setCamera(const QString& dest_id, const QString& device_path) = 0;
    /// What the list calls it; empty for a name of its kind.
    Q_INVOKABLE virtual QString setName(const QString& dest_id, const QString& name) = 0;
    /// The kinds the New menu offers: {type, available, built}, built false
    /// for one this can never have; ``unavailable`` says why one is not
    /// available, where this knows better than the kind.
    Q_INVOKABLE [[nodiscard]] virtual QVariantList types() const = 0;
    /// v4l2loopback devices ({key, label, assignedOutput}).
    Q_INVOKABLE [[nodiscard]] virtual QVariantList virtualCameras() const = 0;
    /// The NDI source name receivers see.
    Q_INVOKABLE virtual QString setNdiName(const QString& dest_id, const QString& source_name) = 0;
    /// NDI: a transparent background, to key downstream.
    Q_INVOKABLE virtual QString setAlpha(const QString& dest_id, bool alpha) = 0;
    /// Blackmagic: how its keyer keys: "off", "external" (fill and key on
    /// two connectors) or "internal" (over the card's input).
    Q_INVOKABLE virtual QString setBmdKeying(const QString& dest_id, const QString& keying) = 0;
    /// Blackmagic fill and key: send the fill premultiplied ("shaped").
    Q_INVOKABLE virtual QString setPremultiplied(const QString& dest_id, bool premultiplied) = 0;
    /// A row's ``audioCapable``: send the output's sound with its pictures.
    Q_INVOKABLE virtual QString setAudio(const QString& dest_id, bool audio) = 0;
    /// Drawn no taller than ``max_height`` (0: as its output is; a row's
    /// ``sizable``), and with ``video`` false as sound alone (a row's
    /// ``soundAloneCapable``).
    Q_INVOKABLE virtual QString setFormat(const QString& dest_id, int max_height, bool video) = 0;
    /// Drawn ``frame_rate`` times a second (``minFrameRate`` to
    /// ``maxFrameRate``, to three places; a row's ``sizable``).
    Q_INVOKABLE virtual QString setFrameRate(const QString& dest_id, double frame_rate) = 0;
    /// The part of its output it shows: what changed of it, by a row's
    /// ``part`` names.
    Q_INVOKABLE virtual QString setPart(const QString& dest_id, const QVariantMap& changes) = 0;
    /// How the part ``dest_id`` shows of an output ``width`` x ``height`` fits
    /// its screen (``part_fit_row``); empty when it fills it, or the screen is
    /// not known.
    Q_INVOKABLE [[nodiscard]] virtual QVariantMap partFit(const QString& dest_id, int width,
                                                          int height) const = 0;
    /// A window on the desktop: keep its output's shape as it is resized.
    Q_INVOKABLE virtual QString setKeepAspect(const QString& dest_id, bool keep) = 0;
    /// SRT: what changed of how it streams, by a row's ``stream`` names and
    /// "passphrase".
    Q_INVOKABLE virtual QString setStream(const QString& dest_id, const QVariantMap& changes) = 0;
    /// The video codecs an SRT stream can use ({key, available, encoder,
    /// hardware}); empty until known, then ``streamCodecsReady``.
    Q_INVOKABLE [[nodiscard]] virtual QVariantList streamCodecs() const = 0;
    /// The bitrate Automatic picks for SRT destination ``dest_id`` and a
    /// picture ``width`` x ``height``, in kb/s; 0 for no such destination.
    Q_INVOKABLE [[nodiscard]] virtual int automaticBitrate(const QString& dest_id, int width,
                                                           int height) const = 0;
    /// The sizes ``dest_id`` can be drawn at, of an output ``width`` x
    /// ``height``, largest first ({w, h}). ``w`` 0: in its output's shape,
    /// whatever output that is.
    Q_INVOKABLE [[nodiscard]] virtual QVariantList sizeOptions(const QString& dest_id, int width,
                                                               int height) const = 0;
    /// The device ``dest_id``'s sound plays on, one of ``soundDevices``: a
    /// display's or window's ("" for none), or the one a sound device
    /// destination is. It takes the device from whatever plays on it; a sound
    /// device destination that is off, once it is switched on.
    Q_INVOKABLE virtual QString setSoundDevice(const QString& dest_id, const QString& device_id) = 0;
    /// A sound device's, display's or window's sound: what changed of where
    /// it lands on its device and how late, by a row's ``sound`` names.
    Q_INVOKABLE virtual QString setSoundLayout(const QString& dest_id, const QVariantMap& changes) = 0;
    /// What ``dest_id``'s sound can play on ({key, label}): a
    /// display's or window's none first; a sound device destination's only
    /// devices.
    Q_INVOKABLE [[nodiscard]] virtual QVariantList soundDevices(const QString& dest_id) const = 0;
    /// What sends NDI: {available, version, message}.
    Q_INVOKABLE [[nodiscard]] virtual QVariantMap ndiRuntimeInfo() const = 0;
    /// Look for it again (installed since).
    Q_INVOKABLE virtual QVariantMap refreshNdiRuntime() = 0;
    /// Put a Blackmagic destination on DeckLink device ``device_id``.
    Q_INVOKABLE virtual QString setBmdDevice(const QString& dest_id, const QString& device_id) = 0;
    /// The video mode it sends; "" lets the device pick.
    Q_INVOKABLE virtual QString setBmdMode(const QString& dest_id, const QString& mode_key) = 0;
    /// DeckLink devices ({key, label, assignedOutput,
    /// supportsInternalKeying, supportsExternalKeying}).
    Q_INVOKABLE [[nodiscard]] virtual QVariantList blackmagicDevices() const = 0;
    /// The video modes ``device_id`` sends ({key, name, canKey}).
    Q_INVOKABLE [[nodiscard]] virtual QVariantList blackmagicModes(const QString& device_id) const = 0;
    /// What sends to DeckLink devices: {available, installed, message},
    /// looked for again.
    Q_INVOKABLE virtual QVariantMap refreshBmdRuntime() = 0;

signals:
    /// ``displays`` may list others, or say other outputs use them.
    void displaysChanged();
    /// A destination was added, removed or changed: the table reloads.
    void changed();
    /// What a running destination reports changed (receivers, a stream's
    /// connection): its row says it; the list is otherwise as it was.
    void statusChanged();
    /// ``streamCodecs`` lists them now.
    void streamCodecsReady();
};

}  // namespace seventhslide::app
