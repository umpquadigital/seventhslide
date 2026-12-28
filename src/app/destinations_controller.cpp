// The destinations each output paints to - displays, NDI, virtual cameras,
// Blackmagic cards, SRT streams and sound devices - and the runtimes behind
// them. A QML adapter over render::OutputWindowHost, which owns the sinks
// themselves.

#include "destinations_controller.hpp"

#include "destination_rows.hpp"
#include "off_gui.hpp"
#include "refusals.hpp"

#include <seventhslide/audio/device_sink.hpp>
#include <seventhslide/audio/device_watch.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/render/bmd_runtime.hpp>
#include <seventhslide/render/device_catalog.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/stream/encoder_catalog.hpp>
#include <seventhslide/stream/stream_settings.hpp>

#include <QThreadPool>

namespace seventhslide::app {

namespace {

/// No output host: the outputs are being set up again, or are going.
QString outputs_not_running()
{
    return DestinationsController::tr("The outputs are not running.");
}

QString not_changed()
{
    return DestinationsController::tr("The destination could not be changed.");
}

} // namespace

DestinationsController::DestinationsController(const session::Session& session, QObject* parent)
    : DestinationEditor(parent)
    , session_(session)
{
}

const model::OutputConfig* DestinationsController::find_output(const QString& output_id) const
{
    return model::find_output_by_id(session_.outputs(), output_id.toStdString());
}

void DestinationsController::set_output_host(render::OutputWindowHost* host)
{
    // By its handle: the host may be one going (its destroyed handler calls
    // here).
    disconnect(live_connection_);
    host_ = host;
    if (host_ != nullptr) {
        live_connection_ = connect(host_, &render::OutputWindowHost::liveChanged, this,
                                   &DestinationsController::liveOnChanged);
    }
    refreshDisplays();
    emit liveOnChanged();
}

bool DestinationsController::liveOn() const
{
    return host_ != nullptr && host_->live();
}

bool DestinationsController::previewOnly() const
{
    return host_ != nullptr && host_->preview_only();
}

void DestinationsController::setLiveOn(bool on)
{
    if (host_ == nullptr || host_->live() == on) {
        return;
    }
    host_->set_live(on);
    if (on) {
        // Opened, synced and painted as a restore is.
        emit restoreRequested();
    }
    emit liveStateChanged();
}

bool DestinationsController::liveOffStops() const
{
    return host_ != nullptr && host_->live_off_stops_any();
}

template <class Method, class... Values>
QString DestinationsController::change(const QString& dest_id, const QString& failure, Refresh refresh,
                                       Method method, const Values&... values)
{
    if (host_ == nullptr) {
        return outputs_not_running();
    }
    if (dest_id.isEmpty()) {
        return refusal::destination_gone();
    }
    if (!(host_->*method)(dest_id, values...)) {
        const QString err = host_->last_error();
        return err.isEmpty() ? failure : err;
    }
    if (refresh == Refresh::LiveStateAndRepaint) {
        emit repaintRequested();
    }
    if (refresh != Refresh::None) {
        emit liveStateChanged();
    }
    return {};
}

QString DestinationsController::setIgnoreLive(const QString& dest_id, bool ignore)
{
    return change(dest_id, not_changed(), Refresh::LiveStateAndRepaint,
                  &render::OutputWindowHost::set_destination_ignore_live, ignore);
}

QVariantList DestinationsController::displays() const
{
    return host_ != nullptr ? display_rows(*host_) : QVariantList{};
}

QVariantList DestinationsController::list(const QString& output_id)
{
    const auto* oc = find_output(output_id);
    if (host_ == nullptr || oc == nullptr) {
        return {};
    }
    return destination_rows(*host_, QString::fromStdString(oc->id));
}

std::vector<DestinationState> DestinationsController::states() const
{
    return host_ != nullptr ? destination_states(*host_) : std::vector<DestinationState>{};
}

QVariantMap DestinationsController::add(const QString& output_id, const QString& type)
{
    QVariantMap out;
    if (host_ == nullptr) {
        out.insert(QStringLiteral("error"), outputs_not_running());
        return out;
    }
    if (host_->preview_only()) {
        out.insert(QStringLiteral("error"),
                   tr("This show's outputs are previewed here only: they paint to no screen "
                      "or device."));
        return out;
    }
    const auto* oc = find_output(output_id);
    if (oc == nullptr) {
        out.insert(QStringLiteral("error"), refusal::output_gone());
        return out;
    }
    const QString id = host_->add_destination(QString::fromStdString(oc->id), type);
    if (id.isEmpty()) {
        out.insert(QStringLiteral("error"), tr("The destination could not be added."));
        return out;
    }
    out.insert(QStringLiteral("id"), id);
    return out;
}

QString DestinationsController::remove(const QString& dest_id)
{
    if (host_ == nullptr) {
        return outputs_not_running();
    }
    if (dest_id.isEmpty() || !host_->remove_destination(dest_id)) {
        return refusal::destination_gone();
    }
    return {};
}

QString DestinationsController::move(const QString& dest_id, int step)
{
    // Only the list's order changes: nothing to repaint.
    return change(dest_id, tr("The destination could not be moved."), Refresh::None,
                  &render::OutputWindowHost::move_destination, step);
}

QString DestinationsController::setEnabled(const QString& dest_id, bool enabled)
{
    // Nothing to paint to a destination that was just switched off.
    return change(dest_id, not_changed(), enabled ? Refresh::LiveStateAndRepaint : Refresh::LiveState,
                  &render::OutputWindowHost::set_destination_enabled, enabled);
}

QString DestinationsController::setScreen(const QString& dest_id, const QString& screen_key)
{
    return change(dest_id, tr("The destination could not be put on that display."),
                  Refresh::LiveStateAndRepaint,
                  &render::OutputWindowHost::set_destination_screen, screen_key);
}

QString DestinationsController::setCamera(const QString& dest_id, const QString& device_path)
{
    return change(dest_id, tr("The destination could not be sent to that camera."),
                  Refresh::LiveStateAndRepaint,
                  &render::OutputWindowHost::set_destination_camera, device_path);
}

QString DestinationsController::setName(const QString& dest_id, const QString& name)
{
    return change(dest_id, not_changed(), Refresh::None,
                  &render::OutputWindowHost::set_destination_name, name);
}

QVariantList DestinationsController::types() const
{
    // The output editor asks first: an SRT stream added or shown later finds
    // the encoders tried already.
    probe_encoders_soon();
    return destination_type_rows();
}

void DestinationsController::probe_encoders_soon() const
{
    if (probing_encoders_ || (stream::known_encoders(stream::VideoCodec::H265)
                              && stream::known_encoders(stream::VideoCodec::H264))) {
        return;
    }
    probing_encoders_ = true;
    auto* self = const_cast<DestinationsController*>(this);
    run_off_gui(
        self, *QThreadPool::globalInstance(),
        [] {
            stream::probe_encoders();
            return true;
        },
        [self](const OffGui<bool>& tried) {
            self->probing_encoders_ = false;
            if (tried.error) {
                // Only logged: they are tried again the next time they are asked for.
                (void)tried.error_text("probe_encoders");
                return;
            }
            emit self->streamCodecsReady();
        });
}

QString DestinationsController::setNdiName(const QString& dest_id,
                                           const QString& source_name)
{
    return change(dest_id, tr("The NDI source name could not be set."), Refresh::LiveStateAndRepaint,
                  &render::OutputWindowHost::set_destination_ndi_name, source_name);
}

QString DestinationsController::setAlpha(const QString& dest_id, bool alpha)
{
    return change(dest_id, not_changed(), Refresh::LiveStateAndRepaint,
                  &render::OutputWindowHost::set_destination_alpha, alpha);
}

QString DestinationsController::setBmdKeying(const QString& dest_id, const QString& keying)
{
    if (host_ == nullptr) {
        return outputs_not_running();
    }
    const auto* d = host_->registry().find(dest_id);
    if (d == nullptr) {
        return refusal::destination_gone();
    }
    const auto to = bmd_keying_from_name(keying, *d);
    if (!to) {
        return not_changed();
    }
    return change(dest_id, not_changed(), Refresh::LiveStateAndRepaint,
                  &render::OutputWindowHost::set_destination_keying, to->alpha, to->external);
}

QString DestinationsController::setPremultiplied(const QString& dest_id, bool premultiplied)
{
    return change(dest_id, not_changed(), Refresh::LiveStateAndRepaint,
                  &render::OutputWindowHost::set_destination_premultiplied, premultiplied);
}

QString DestinationsController::setAudio(const QString& dest_id, bool audio)
{
    // The pictures are unchanged; the mixer's Outputs tab shows which
    // outputs send sound.
    return change(dest_id, not_changed(), Refresh::LiveState,
                  &render::OutputWindowHost::set_destination_audio, audio);
}

QString DestinationsController::setFormat(const QString& dest_id, int max_height, bool video)
{
    // The sinks resize (or stop drawing) themselves; the output state behind
    // them is unchanged, but sound alone may have turned the sound on.
    return change(dest_id, not_changed(), Refresh::LiveState,
                  &render::OutputWindowHost::set_destination_format, max_height, video);
}

QString DestinationsController::setFrameRate(const QString& dest_id, double frame_rate)
{
    // What draws it follows by itself; the output is as it was.
    return change(dest_id, not_changed(), Refresh::None,
                  &render::OutputWindowHost::set_destination_frame_rate, frame_rate);
}

QString DestinationsController::setPart(const QString& dest_id, const QVariantMap& changes)
{
    const auto* d = host_ != nullptr ? host_->registry().find(dest_id) : nullptr;
    if (d == nullptr) {
        return host_ == nullptr ? outputs_not_running() : refusal::destination_gone();
    }
    const auto part = output_part_from(changes, d->part);
    if (!part) {
        return not_changed();
    }
    // What draws it follows by itself; the output is as it was.
    return change(dest_id, not_changed(), Refresh::None,
                  &render::OutputWindowHost::set_destination_part, *part);
}

QVariantMap DestinationsController::partFit(const QString& dest_id, int width, int height) const
{
    const auto* d = host_ != nullptr ? host_->registry().find(dest_id) : nullptr;
    if (d == nullptr || d->kind != render::DestinationKind::Display) {
        return {};
    }
    using render::DeviceCatalog;
    return part_fit_row(d->part, QSize(width, height),
                        DeviceCatalog::native_size(DeviceCatalog::match_screen(*d)));
}

QString DestinationsController::setKeepAspect(const QString& dest_id, bool keep)
{
    // The window resizes itself; the output is as it was.
    return change(dest_id, not_changed(), Refresh::None,
                  &render::OutputWindowHost::set_destination_keep_aspect, keep);
}

QString DestinationsController::setStream(const QString& dest_id, const QVariantMap& changes)
{
    const auto* d = host_ != nullptr ? host_->registry().find(dest_id) : nullptr;
    if (d == nullptr) {
        return host_ == nullptr ? outputs_not_running() : refusal::destination_gone();
    }
    // Resolved first: a name the editor should not send is its own mistake,
    // not the host's last.
    const auto settings = stream_settings_from(changes, d->stream);
    if (!settings) {
        return tr("That is not a setting a stream has.");
    }
    return change(dest_id, tr("The stream could not be changed."), Refresh::LiveStateAndRepaint,
                  &render::OutputWindowHost::set_destination_stream, *settings);
}

QVariantList DestinationsController::streamCodecs() const
{
    probe_encoders_soon();
    return stream_codec_rows();
}

int DestinationsController::automaticBitrate(const QString& dest_id, int width, int height) const
{
    const auto* d = host_ != nullptr ? host_->registry().find(dest_id) : nullptr;
    return d != nullptr ? stream::auto_bitrate_kbps(d->stream.codec, d->stream.preset, width, height,
                                                    d->frame_rate)
                        : 0;
}

QVariantList DestinationsController::sizeOptions(const QString& dest_id, int width, int height) const
{
    const auto* d = host_ != nullptr ? host_->registry().find(dest_id) : nullptr;
    const bool sent_part = d != nullptr && !render::destination_kind_info(d->kind).windowed;
    return destination_size_rows(QSize(width, height),
                                 sent_part ? d->part.view().region : render::CanvasRegion{});
}

QString DestinationsController::setSoundDevice(const QString& dest_id, const QString& device_id)
{
    const auto* d = host_ != nullptr ? host_->registry().find(dest_id) : nullptr;
    const bool sound_device = d != nullptr && d->kind == render::DestinationKind::Audio;
    return change(dest_id, tr("The sound device could not be set."), Refresh::LiveState,
                  sound_device ? &render::OutputWindowHost::set_destination_sound_device
                               : &render::OutputWindowHost::set_destination_audio_device,
                  device_id);
}

QString DestinationsController::setSoundLayout(const QString& dest_id, const QVariantMap& changes)
{
    const auto* d = host_ != nullptr ? host_->registry().find(dest_id) : nullptr;
    if (d == nullptr) {
        return host_ == nullptr ? outputs_not_running() : refusal::destination_gone();
    }
    const auto layout = sound_layout_from(changes, d->sound);
    if (!layout) {
        return tr("That is not a setting a sound has.");
    }
    return change(dest_id, tr("The sound could not be changed."), Refresh::LiveState,
                  &render::OutputWindowHost::set_destination_sound_layout, *layout);
}

QVariantList DestinationsController::soundDevices(const QString& dest_id) const
{
    QString screen;
    bool sound_device = false;
    if (host_ != nullptr) {
        if (const auto* d = host_->registry().find(dest_id)) {
            sound_device = d->kind == render::DestinationKind::Audio;
            // A sound device destination has no screen to match a device to.
            if (!sound_device) {
                screen = host_->devices().target_label(*d);
            }
        }
    }
    // What the watch last found: none before it has looked.
    const auto* watch = host_ != nullptr ? host_->devices().device_watch() : nullptr;
    return sound_device_rows(screen, watch != nullptr ? watch->devices() : std::vector<audio::DeviceInfo>{},
                             !sound_device);
}

QVariantMap DestinationsController::ndiRuntimeInfo() const
{
    return ndi_runtime_row();
}

QVariantMap DestinationsController::refreshNdiRuntime()
{
    if (host_ != nullptr) {
        host_->refresh_ndi_runtime();
    } else {
        seventhslide::render::ndi_runtime_refresh();
    }
    return ndiRuntimeInfo();
}

QString DestinationsController::setBmdDevice(const QString& dest_id,
                                             const QString& device_id)
{
    return change(dest_id, tr("The Blackmagic device could not be set."), Refresh::LiveStateAndRepaint,
                  &render::OutputWindowHost::set_destination_bmd_device, device_id);
}

QString DestinationsController::setBmdMode(const QString& dest_id,
                                           const QString& mode_key)
{
    return change(dest_id, tr("The video mode could not be set."), Refresh::LiveStateAndRepaint,
                  &render::OutputWindowHost::set_destination_bmd_mode, mode_key);
}

QVariantList DestinationsController::blackmagicDevices() const
{
    return blackmagic_device_rows(host_);
}

QVariantList DestinationsController::blackmagicModes(const QString& device_id) const
{
    return blackmagic_mode_rows(device_id);
}

QVariantMap DestinationsController::refreshBmdRuntime()
{
    if (host_ != nullptr) {
        host_->refresh_bmd_runtime();
    } else {
        seventhslide::render::bmd_runtime_refresh();
    }
    return bmd_runtime_row();
}

QVariantList DestinationsController::virtualCameras() const
{
    return virtual_camera_rows(host_);
}

} // namespace seventhslide::app
