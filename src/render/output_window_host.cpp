#include <seventhslide/render/output_window_host.hpp>

#include <seventhslide/audio/device_sink.hpp>
#include <seventhslide/audio/device_watch.hpp>

#include <seventhslide/render/bmd_output.hpp>
#include <seventhslide/render/bmd_runtime.hpp>
#include <seventhslide/render/ndi_output.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/render/sound_device_sink.hpp>
#include <seventhslide/render/stream_output.hpp>
#include <seventhslide/render/syphon_output.hpp>
#include <seventhslide/render/virtual_camera.hpp>

#include "device_catalog_internal.hpp"

#include <QGuiApplication>
#include <QScreen>
#include <QSet>

#include <algorithm>
#include <utility>

namespace seventhslide::render {
namespace {

/// Put ``dest`` on a sound device ``watch`` last saw that is not in
/// ``claimed``. It stays where it is with none, or with no watch.
void move_to_unused_sound_device(Destination& dest, const audio::DeviceWatch* watch,
                                 const QSet<QString>& claimed)
{
    if (watch == nullptr) {
        return;
    }
    for (const auto& device : watch->devices()) {
        if (const QString key = QString::fromStdString(device.id); !claimed.contains(key)) {
            dest.target_key = key;
            dest.label = QString::fromStdString(device.name);
            return;
        }
    }
}

}  // namespace

OutputWindowHost::OutputWindowHost(Kind kind)
    : kind_(kind)
{
    // One with no windows has no screens to follow and none to close.
    auto* app = qobject_cast<QGuiApplication*>(QGuiApplication::instance());
    if (app != nullptr && !preview_only()) {
        connect(app, &QGuiApplication::screenAdded, this, &OutputWindowHost::on_screen_added);
        connect(app, &QGuiApplication::screenRemoved, this, &OutputWindowHost::on_screen_removed);
        for (QScreen* screen : QGuiApplication::screens()) {
            watch_screen(screen);
        }
        (void)follow_screen_keys();
        // For the application's Quit (see eventFilter).
        app->installEventFilter(this);
    }
    if (kind_ == Kind::Unattended) {
        surfaces_.hide_pointer();
    }
    connect(&surfaces_, &OutputSurfaces::closeRequested, this,
            &OutputWindowHost::on_window_close_requested);
    connect(&surfaces_, &OutputSurfaces::windowPlaceChanged, this,
            &OutputWindowHost::on_window_place_changed);
    connect(&surfaces_, &OutputSurfaces::sinkStatusChanged, this,
            &OutputWindowHost::sinkStatusChanged);
    connect(&surfaces_, &OutputSurfaces::sourcePeriodChanged, this,
            &OutputWindowHost::sourcePeriodChanged);
    // Dragging a window moves it many times a second; it is saved once.
    place_save_.setSingleShot(true);
    place_save_.setInterval(500);
    connect(&place_save_, &QTimer::timeout, this, &OutputWindowHost::destinationsEdited);
    screens_settling_.setSingleShot(true);
    screens_settling_.setInterval(2000);
    connect(&screens_settling_, &QTimer::timeout, this, &OutputWindowHost::on_screens_settled);
}

OutputWindowHost::~OutputWindowHost() = default;

OffscreenSink::Status OutputWindowHost::sink_status(const QString& dest_id) const
{
    const OffscreenSink* sink = surfaces_.sink(dest_id);
    if (sink == nullptr) {
        return {};
    }
    OffscreenSink::Status s = sink->status();
    s.solid_key = sink->solid_key();
    return s;
}

QHash<QString, QString> OutputWindowHost::live_targets(DestinationKind kind) const
{
    QHash<QString, QString> out;
    for (const auto& d : registry_.all()) {
        if (d.kind == kind && surfaces_.is_live(d)) {
            out.insert(d.target_key, d.output_id);
        }
    }
    return out;
}

void OutputWindowHost::destroy_destination(const QString& dest_id)
{
    surfaces_.close_window(dest_id);
    surfaces_.close_sink(dest_id);
    sync_display_sounds();
}

void OutputWindowHost::disable_others_on_target(DestinationKind kind,
                                                const QString& target_key,
                                                const QString& keep_id)
{
    for (const QString& id : registry_.others_on_target(kind, target_key, keep_id)) {
        registry_.find(id)->enabled = false;
        destroy_destination(id);
    }
    if (kind != DestinationKind::Audio || target_key.isEmpty()) {
        return;
    }
    // A sound device plays one destination's sound, whatever kind.
    bool taken = false;
    for (auto& d : registry_.all()) {
        if (d.id != keep_id && destination_kind_info(d.kind).windowed
            && d.audio_device == target_key) {
            d.audio_device.clear();
            taken = true;
        }
    }
    if (taken) {
        sync_display_sounds();
    }
}

QString OutputWindowHost::add_destination(const QString& output_id, const QString& type)
{
    last_error_.clear();
    if (preview_only()) {
        last_error_ = QStringLiteral("This show's outputs are previewed only");
        return {};
    }
    const auto kind = destination_kind_from_name(type);
    if (output_id.isEmpty() || !kind || !destination_kind_available(*kind)) {
        return {};
    }
    Destination& added = registry_.add(output_id, *kind);
    // A sound device none plays on, of those the watch last saw: listing
    // them here would ask the sound system on the window's thread.
    if (added.kind == DestinationKind::Audio) {
        move_to_unused_sound_device(added, devices_.device_watch(),
                                    registry_.claimed_targets(added.kind, true));
    }
    const QString id = added.id;
    announce();
    return id;
}

QString OutputWindowHost::duplicate_destination(const QString& dest_id)
{
    last_error_.clear();
    Destination* copy = registry_.duplicate(dest_id);
    if (copy == nullptr) {
        return {};
    }
    if (copy->kind == DestinationKind::Audio) {
        move_to_unused_sound_device(*copy, devices_.device_watch(),
                                    registry_.claimed_targets(copy->kind, false));
    } else {
        registry_.move_to_unused(*copy);
    }
    const QString id = copy->id;
    announce();
    return id;
}

bool OutputWindowHost::remove_destination(const QString& dest_id)
{
    if (find_to_edit(dest_id) == nullptr) {
        return false;
    }
    destroy_destination(dest_id);
    registry_.remove(dest_id);
    closed_.remove(dest_id);
    announce();
    return true;
}

bool OutputWindowHost::move_destination(const QString& dest_id, int step)
{
    last_error_.clear();
    if (!registry_.move(dest_id, step)) {
        return false;
    }
    announce();
    return true;
}

void OutputWindowHost::announce(bool edited)
{
    if (edited) {
        emit destinationsEdited();
    }
    emit changed();
}

bool OutputWindowHost::fail(QString why)
{
    last_error_ = std::move(why);
    return false;
}

Destination* OutputWindowHost::find_to_edit(const QString& dest_id)
{
    last_error_.clear();
    return registry_.find(dest_id);
}

bool OutputWindowHost::commit(Destination& dest, bool reopen)
{
    bool ok = true;
    // An output switched off, or Live off, opens nothing; the edit is kept
    // for when it is on. Held back, it still takes its screen or device
    // from any other, as starting would: both must not open there later.
    if (reopen && !may_open(dest)) {
        disable_others_on_target(dest.kind, dest.target_key, dest.id);
    } else if (reopen && !start_destination(dest)) {
        // A start can refuse before replacing what was running (no runtime,
        // no device); a disabled destination must not keep sending.
        dest.enabled = false;
        destroy_destination(dest.id);
        ok = false;
    }
    announce();
    return ok;
}

bool OutputWindowHost::set_destination_enabled(const QString& dest_id, bool enabled)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return fail(QStringLiteral("Invalid destination"));
    }
    dest->enabled = enabled;
    // Switched either way, a window closed opens again once it is on.
    closed_.remove(dest_id);
    if (!enabled) {
        destroy_destination(dest_id);
    }
    return commit(*dest, enabled);
}

bool OutputWindowHost::set_destination_ignore_live(const QString& dest_id, bool ignore)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (dest->ignore_live == ignore) {
        return true;
    }
    dest->ignore_live = ignore;
    // With Live on it sends either way.
    if (!live_ && !ignore) {
        destroy_destination(dest_id);
    }
    return commit(*dest, !live_ && ignore && dest->enabled);
}

void OutputWindowHost::set_live(bool on)
{
    if (live_ == on) {
        return;
    }
    live_ = on;
    for (const auto& d : registry_.all()) {
        if (d.ignore_live) {
            continue;
        }
        // It follows Live: a window closed opens again with it.
        closed_.remove(d.id);
        if (!on && is_live(d)) {
            destroy_destination(d.id);
        }
    }
    emit changed();
}

bool OutputWindowHost::live_off_stops_any() const
{
    return live_ && std::ranges::any_of(registry_.all(), [this](const Destination& d) {
               return !d.ignore_live && is_live(d);
           });
}

bool OutputWindowHost::may_open(const Destination& dest) const
{
    return !output_is_off(dest.output_id) && (live_ || dest.ignore_live);
}

bool OutputWindowHost::set_destination_target(const QString& dest_id, const QString& key)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return fail(QStringLiteral("Invalid destination"));
    }
    switch (dest->kind) {
    case DestinationKind::Display: {
        QScreen* screen = DeviceCatalog::screen_by_key(key);
        if (!screen) {
            return false;
        }
        DeviceCatalog::apply_screen(*dest, screen);
        break;
    }
    case DestinationKind::Vcam:
        if (!is_virtual_camera_device(key)) {
            return fail(virtual_camera_missing_message());
        }
        dest->target_key = key;
        dest->label = DeviceCatalog::camera_label(key);
        break;
    case DestinationKind::Bmd:
        if (dest->target_key == key) {
            return true;
        }
        dest->target_key = key;
        dest->label = DeviceCatalog::bmd_device_label(key);
        // A mode from the previous card may not exist on this one. Clearing it
        // lets the sink pick a mode the new device actually offers.
        dest->mode_key.clear();
        break;
    case DestinationKind::Audio:
        if (key.isEmpty()) {
            return fail(QStringLiteral("A sound device destination needs a device to play on."));
        }
        if (dest->target_key == key) {
            return true;
        }
        dest->target_key = key;
        // Its name as the watch last saw it; once it plays, its own.
        dest->label.clear();
        if (const auto* watch = devices_.device_watch()) {
            if (const auto device = watch->find(key.toStdString())) {
                dest->label = QString::fromStdString(device->name);
            }
        }
        break;
    case DestinationKind::Ndi:
    case DestinationKind::Srt:
    case DestinationKind::Rtmp:
    case DestinationKind::Record:
    case DestinationKind::Syphon:
    case DestinationKind::Window:
        return fail(QStringLiteral("Invalid destination"));
    }
    return commit(*dest, dest->enabled);
}

bool OutputWindowHost::set_destination_source_name(const QString& dest_id,
                                                   const QString& source_name)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr || !destination_kind_is_source(dest->kind)) {
        return fail(QStringLiteral("Invalid destination"));
    }
    const QString kind = QString::fromUtf8(destination_kind_info(dest->kind).title);
    const QString clean = clean_source_name(dest->kind, source_name);
    if (clean.isEmpty()) {
        return fail(QStringLiteral("This %1 destination needs a source name.").arg(kind));
    }
    if (registry_.source_name_taken(dest->kind, clean, dest_id)) {
        return fail(QStringLiteral("Another %1 destination is already called \"%2\".").arg(kind, clean));
    }
    if (dest->target_key == clean) {
        return true;
    }
    dest->target_key = clean;
    // An NDI sender has the name it was made with: it starts again.
    OffscreenSink* sink = surfaces_.sink(dest_id);
    const bool renamed = sink != nullptr && sink->rename(clean);
    return commit(*dest, dest->enabled && !renamed);
}

bool OutputWindowHost::set_destination_alpha(const QString& dest_id, bool alpha)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr || !destination_kind_is_source(dest->kind)) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (dest->alpha == alpha) {
        return true;
    }
    dest->alpha = alpha;
    // Taken live: the pixel format changes but not the sender, so receivers
    // do not drop.
    if (OffscreenSink* sink = surfaces_.sink(dest_id); sink != nullptr) {
        sink->set_alpha_enabled(alpha);
    }
    return commit(*dest, false);
}

bool OutputWindowHost::set_destination_keying(const QString& dest_id, bool alpha, bool external)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (dest->kind != DestinationKind::Bmd) {
        return fail(QStringLiteral("Only a Blackmagic destination has a keyer."));
    }
    if (dest->alpha == alpha && dest->external_key == external) {
        return true;
    }
    dest->alpha = alpha;
    dest->external_key = external;
    // Live, as alpha is: the keyer turns on, off or to the other kind between
    // frames.
    if (auto* sink = qobject_cast<BmdSink*>(surfaces_.sink(dest_id)); sink != nullptr) {
        sink->set_external_key(external);
        sink->set_alpha_enabled(alpha);
    }
    return commit(*dest, false);
}

bool OutputWindowHost::set_destination_premultiplied(const QString& dest_id, bool premultiplied)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (dest->kind != DestinationKind::Bmd) {
        return fail(QStringLiteral("Only a Blackmagic destination has a keyer."));
    }
    if (dest->premultiplied == premultiplied) {
        return true;
    }
    dest->premultiplied = premultiplied;
    if (auto* sink = qobject_cast<BmdSink*>(surfaces_.sink(dest_id)); sink != nullptr) {
        sink->set_premultiplied_fill(premultiplied);
    }
    return commit(*dest, false);
}

bool OutputWindowHost::set_destination_audio(const QString& dest_id, bool audio)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr || !destination_kind_carries_audio(dest->kind)) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (dest->audio == audio) {
        return true;
    }
    if (!audio && !dest->video) {
        return fail(QStringLiteral(
            "This destination sends sound alone. Give it a size to stop its sound."));
    }
    dest->audio = audio;
    // The sender stays up: receivers keep the picture while the sound starts
    // or stops.
    apply_audio(*dest);
    return commit(*dest, false);
}

bool OutputWindowHost::set_destination_format(const QString& dest_id, int max_height,
                                              bool video)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (!destination_kind_info(dest->kind).picture) {
        return fail(QStringLiteral("A sound device plays the sound alone, with no picture."));
    }
    if (max_height < 0 || (max_height > 0 && !destination_kind_info(dest->kind).sizable)) {
        return fail(QStringLiteral("This destination's size is not its own to choose."));
    }
    if (!video && !destination_kind_info(dest->kind).sound_alone) {
        return fail(QStringLiteral("This destination cannot send sound alone."));
    }
    if (dest->max_height == max_height && dest->video == video) {
        return true;
    }
    dest->max_height = max_height;
    dest->video = video;
    // Sound alone is the sound: never nothing at all.
    const bool audio_on = !video && !dest->audio;
    if (audio_on) {
        dest->audio = true;
    }
    // Live, as alpha is: an NDI sender keeps its receivers through a resize
    // or the picture stopping; a virtual camera renegotiates its format.
    surfaces_.apply_format(*dest);
    if (audio_on) {
        apply_audio(*dest);
    }
    return commit(*dest, false);
}

bool OutputWindowHost::set_destination_frame_rate(const QString& dest_id, double frame_rate)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (!destination_kind_info(dest->kind).sizable) {
        return fail(QStringLiteral("This destination's frame rate is its video mode's."));
    }
    if (!is_frame_rate(frame_rate)) {
        return fail(QStringLiteral("A frame rate is from %1 to %2.")
                        .arg(k_min_frame_rate)
                        .arg(k_max_frame_rate));
    }
    frame_rate = kept_frame_rate(frame_rate);
    if (dest->frame_rate == frame_rate) {
        return true;
    }
    dest->frame_rate = frame_rate;
    surfaces_.apply_format(*dest);
    return commit(*dest, false);
}

bool OutputWindowHost::set_destination_part(const QString& dest_id, const OutputPart& part)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (!destination_kind_info(dest->kind).picture) {
        return fail(QStringLiteral("A sound device plays the sound alone, with no picture."));
    }
    const OutputPart wanted = part.normalized();
    if (dest->part == wanted) {
        return true;
    }
    dest->part = wanted;
    surfaces_.apply_format(*dest);
    return commit(*dest, false);
}

bool OutputWindowHost::set_destination_rotation(const QString& dest_id, int degrees)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (!destination_kind_info(dest->kind).picture) {
        return fail(QStringLiteral("A sound device plays the sound alone, with no picture."));
    }
    if (!is_view_rotation(degrees)) {
        return fail(QStringLiteral("A destination is turned by quarters: 0, 90, 180 or 270 degrees."));
    }
    if (dest->rotation == degrees) {
        return true;
    }
    dest->rotation = degrees;
    surfaces_.apply_format(*dest);
    return commit(*dest, false);
}

bool OutputWindowHost::set_destination_keep_aspect(const QString& dest_id, bool keep)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (dest->kind != DestinationKind::Window) {
        return fail(QStringLiteral("Only a window on the desktop keeps its output's shape."));
    }
    if (dest->keep_aspect == keep) {
        return true;
    }
    dest->keep_aspect = keep;
    surfaces_.apply_format(*dest);
    return commit(*dest, false);
}

bool OutputWindowHost::set_destination_stream(const QString& dest_id,
                                              const stream::StreamSettings& settings)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr || destination_kind_info(dest->kind).stream != settings.kind) {
        return fail(QStringLiteral("Invalid destination"));
    }
    const std::string problem = stream::validate(settings);
    if (!problem.empty()) {
        return fail(QString::fromStdString(problem));
    }
    if (dest->stream == settings) {
        return true;
    }
    dest->stream = settings;
    dest->target_key = QString::fromStdString(stream::address_text(settings));
    // Fixed for the length of a connection: a running stream starts again.
    return commit(*dest, dest->enabled);
}

void OutputWindowHost::set_audio_mixer(audio::Mixer* mixer)
{
    if (mixer_ == mixer) {
        return;
    }
    // The displays' sounds belong to the old mixer: they leave it first.
    display_sounds_.clear();
    mixer_ = mixer;
    for (const Destination& dest : registry_.all()) {
        apply_audio(dest);
    }
    sync_display_sounds();
}

bool OutputWindowHost::set_destination_audio_device(const QString& dest_id,
                                                    const QString& device_id)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr || !destination_kind_info(dest->kind).windowed) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (dest->audio_device == device_id) {
        return true;
    }
    disable_others_on_target(DestinationKind::Audio, device_id, dest_id);
    dest->audio_device = device_id;
    sync_display_sounds();
    return commit(*dest, false);
}

bool OutputWindowHost::set_destination_sound_layout(const QString& dest_id,
                                                    const audio::SoundLayout& layout)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr || !destination_kind_has_sound_device(dest->kind)) {
        return fail(QStringLiteral("Invalid destination"));
    }
    const audio::SoundLayout wanted = layout.normalized();
    if (dest->sound == wanted) {
        return true;
    }
    dest->sound = wanted;
    if (dest->kind != DestinationKind::Audio) {
        // Its window's sound opens again with it.
        sync_display_sounds();
        return commit(*dest, false);
    }
    // Fixed while its device is open: playing, it starts again.
    return commit(*dest, dest->enabled);
}

void OutputWindowHost::set_sound_backend(audio::AudioEngine::Backend backend)
{
    sound_backend_ = backend;
}

void OutputWindowHost::stop_sound_devices_for_tests()
{
    for (const Destination& d : registry_.all()) {
        if (SoundDeviceSink* sink = sound_sink(d.id)) {
            sink->stop_device_for_tests();
        }
    }
    for (auto& [id, sound] : display_sounds_) {
        sound.sink->stop_device_for_tests();
    }
}

SoundDeviceSink* OutputWindowHost::sound_sink(const QString& dest_id) const
{
    return qobject_cast<SoundDeviceSink*>(surfaces_.sink(dest_id));
}

OutputWindowHost::SoundState OutputWindowHost::sound_state(const QString& dest_id) const
{
    if (const SoundDeviceSink* sink = sound_sink(dest_id)) {
        return {sink->sending_audio(), sink->device_channels(), sink->layout_fits()};
    }
    const auto it = display_sounds_.find(dest_id);
    if (it == display_sounds_.end()) {
        return {};
    }
    const audio::DeviceSink& sink = *it->second.sink;
    return {sink.running(), sink.device_channels(), sink.layout_fits()};
}

void OutputWindowHost::set_device_watch(const audio::DeviceWatch* watch)
{
    devices_.set_device_watch(watch);
    emit changed();
}

void OutputWindowHost::retry_sounds()
{
    for (const Destination& d : registry_.all()) {
        if (SoundDeviceSink* sink = sound_sink(d.id)) {
            sink->retry();
        }
    }
    sync_display_sounds(true);
    emit changed();
}

void OutputWindowHost::sync_display_sounds(bool retry)
{
    const auto wanted = [this](const Destination* d) {
        return d != nullptr && mixer_ != nullptr && destination_kind_info(d->kind).windowed
               && !d->audio_device.isEmpty() && surfaces_.has_window(d->id);
    };
    for (auto it = display_sounds_.begin(); it != display_sounds_.end();) {
        const Destination* d = registry_.find(it->first);
        const bool keep = wanted(d) && d->audio_device == it->second.device
                          && d->sound == it->second.layout
                          && !(retry && !it->second.sink->running());
        it = keep ? std::next(it) : display_sounds_.erase(it);
    }
    for (const Destination& d : registry_.all()) {
        if (!wanted(&d) || display_sounds_.contains(d.id)) {
            continue;
        }
        auto sink = std::make_unique<audio::DeviceSink>(sound_backend_);
        // One that will not open is kept, silent, so it is not tried again
        // on every change; a restore or another choice tries again.
        (void)sink->start(*mixer_, d.output_id.toStdString(), d.audio_device.toStdString(),
                          d.sound);
        display_sounds_.emplace(d.id, DisplaySound{d.audio_device, d.sound, std::move(sink)});
    }
}

QStringList OutputWindowHost::outputs_sending_audio() const
{
    QStringList out;
    for (const Destination& dest : registry_.all()) {
        const OffscreenSink* sink = surfaces_.sink(dest.id);
        const bool sending =
            (sink != nullptr && sink->sending_audio()) || sound_state(dest.id).playing;
        if (sending && !out.contains(dest.output_id)) {
            out.push_back(dest.output_id);
        }
    }
    return out;
}

void OutputWindowHost::apply_audio(const Destination& dest)
{
    if (OffscreenSink* sink = surfaces_.sink(dest.id)) {
        sink->set_audio(mixer_, dest.output_id.toStdString(), dest.audio);
    }
}

bool OutputWindowHost::set_destination_bmd_mode(const QString& dest_id, const QString& mode_key)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr || dest->kind != DestinationKind::Bmd) {
        return fail(QStringLiteral("Invalid destination"));
    }
    if (dest->mode_key == mode_key) {
        return true;
    }
    dest->mode_key = mode_key;
    // The mode is fixed while the output is open, so changing it means a
    // restart. That is a deliberate operator action, unlike a canvas resize.
    return commit(*dest, dest->enabled);
}

bool OutputWindowHost::set_destination_name(const QString& dest_id, const QString& name)
{
    Destination* dest = find_to_edit(dest_id);
    if (dest == nullptr) {
        return false;
    }
    const QString trimmed = name.trimmed();
    if (dest->name == trimmed) {
        return true;
    }
    dest->name = trimmed;
    return commit(*dest, false);
}

void OutputWindowHost::refresh_ndi_runtime()
{
    const bool before = ndi_runtime_available();
    ndi_runtime_refresh();
    if (ndi_runtime_available() != before) {
        emit changed();
    }
}

void OutputWindowHost::refresh_bmd_runtime()
{
    const bool before = bmd_runtime_available();
    bmd_runtime_refresh();
    if (bmd_runtime_available() != before) {
        emit changed();
    }
}

void OutputWindowHost::set_output_names(QHash<QString, QString> names_by_id)
{
    if (!registry_.set_output_names(std::move(names_by_id))) {
        return;
    }
    surfaces_.retitle([this](const QString& id) { return registry_.output_label(id); });
}

void OutputWindowHost::remove_output(const QString& output_id)
{
    if (output_id.isEmpty()) {
        return;
    }
    const QStringList removed = registry_.remove_output(output_id);
    for (const QString& id : removed) {
        destroy_destination(id);
        closed_.remove(id);
    }
    surfaces_.forget_output(output_id);
    if (!removed.isEmpty()) {
        announce();
    }
}

void OutputWindowHost::set_outputs_off(QSet<QString> output_ids)
{
    if (output_ids == outputs_off_) {
        return;
    }
    for (const auto& d : registry_.all()) {
        // Its output switched off or on: a window closed opens again with it.
        if (outputs_off_.contains(d.output_id) != output_ids.contains(d.output_id)) {
            closed_.remove(d.id);
        }
    }
    outputs_off_ = std::move(output_ids);
    bool closed = false;
    for (const auto& d : registry_.all()) {
        if (outputs_off_.contains(d.output_id) && is_live(d)) {
            destroy_destination(d.id);
            closed = true;
        }
    }
    if (closed) {
        emit changed();
    }
}

bool OutputWindowHost::start_sink(const Destination& dest, OffscreenSink* sink)
{
    surfaces_.close_sink(dest.id);
    // Before it starts, so the sound starts with the sender.
    sink->set_audio(mixer_, dest.output_id.toStdString(), dest.audio);
    return surfaces_.start_sink(dest, sink, surfaces_.canvas_size_for(dest.output_id),
                                last_error_);
}

bool OutputWindowHost::start_vcam_sink(Destination& dest)
{
    if (dest.target_key.isEmpty()) {
        registry_.choose_target(dest);
    }
    if (!is_virtual_camera_device(dest.target_key)) {
        return fail(virtual_camera_missing_message());
    }
    disable_others_on_target(DestinationKind::Vcam, dest.target_key, dest.id);

    auto* sink = new VirtualCameraSink;
    // Named as its NDI source would be; before it starts, so the microphone
    // comes with the camera.
    sink->set_microphone_name(ndi_default_source_name(registry_.output_label(dest.output_id)));
    return start_sink(dest, sink);
}

bool OutputWindowHost::start_ndi_sink(Destination& dest)
{
    if (!ndi_runtime_available()) {
        return fail(ndi_missing_message());
    }
    if (dest.target_key.trimmed().isEmpty()) {
        registry_.choose_target(dest);
    }

    auto* sink = new NdiSink;
    sink->set_alpha_enabled(dest.alpha);
    return start_sink(dest, sink);
}

bool OutputWindowHost::start_syphon_sink([[maybe_unused]] Destination& dest)
{
#if defined(Q_OS_MACOS)
    if (dest.target_key.isEmpty()) {
        registry_.choose_target(dest);
    }
    auto* sink = new SyphonSink;
    sink->set_alpha_enabled(dest.alpha);
    return start_sink(dest, sink);
#else
    return fail(QStringLiteral("Syphon is on macOS only."));
#endif
}

bool OutputWindowHost::start_bmd_sink(Destination& dest)
{
    if (!bmd_runtime_available()) {
        return fail(bmd_missing_message());
    }
    if (dest.target_key.isEmpty()) {
        registry_.choose_target(dest);
    }
    if (dest.target_key.isEmpty()) {
        return fail(bmd_no_device_message());
    }
    // Only one process may hold a DeckLink output sub-device at a time; taking
    // it from another of our own destinations beats an opaque driver error.
    disable_others_on_target(DestinationKind::Bmd, dest.target_key, dest.id);

    auto* sink = new BmdSink;
    sink->set_mode_key(dest.mode_key);
    sink->set_alpha_enabled(dest.alpha);
    sink->set_external_key(dest.external_key);
    sink->set_premultiplied_fill(dest.premultiplied);
    if (!start_sink(dest, sink)) {
        return false;
    }
    // Record the mode actually opened, so a destination created before any
    // card was attached stops saying "let the card pick" once it has one.
    if (dest.mode_key.isEmpty()) {
        dest.mode_key = sink->active_mode().key;
    }
    return true;
}

bool OutputWindowHost::start_destination(Destination& dest)
{
    // Started on purpose (an edit that reopens it): no longer closed.
    closed_.remove(dest.id);
    switch (dest.kind) {
    case DestinationKind::Display:
        return open_dest_window(dest);
    case DestinationKind::Window:
        open_desktop_window(dest);
        return true;
    case DestinationKind::Vcam:
        return start_vcam_sink(dest);
    case DestinationKind::Ndi:
        return start_ndi_sink(dest);
    case DestinationKind::Bmd:
        return start_bmd_sink(dest);
    case DestinationKind::Srt:
    case DestinationKind::Rtmp:
    case DestinationKind::Record:
        return start_stream_sink(dest);
    case DestinationKind::Syphon:
        return start_syphon_sink(dest);
    case DestinationKind::Audio:
        return start_sound_sink(dest);
    }
    return false;
}

bool OutputWindowHost::start_sound_sink(Destination& dest)
{
    if (dest.target_key.isEmpty()) {
        return fail(QStringLiteral("Choose the sound device it plays on first."));
    }
    // A device plays one destination's sound.
    disable_others_on_target(DestinationKind::Audio, dest.target_key, dest.id);

    auto* sink = new SoundDeviceSink(sound_backend_);
    sink->set_layout(dest.sound);
    // Started whether or not its device is there: unplugged, it stays on,
    // and plays once it is back (retry_sounds).
    if (!start_sink(dest, sink)) {
        return false;
    }
    if (const QString name = sink->device_name(); !name.isEmpty()) {
        dest.label = name;
    }
    return true;
}

bool OutputWindowHost::start_stream_sink(Destination& dest)
{
    if (!destination_kind_available(dest.kind)) {
        return fail(QStringLiteral("This build of FFmpeg cannot send %1.")
                        .arg(QLatin1String(destination_kind_info(dest.kind).title)));
    }
    // An SRT port waits for one receiver, and a receiver takes one stream.
    disable_others_on_target(dest.kind, dest.target_key, dest.id);

    auto* sink = new StreamSink;
    sink->set_settings(dest.stream);
    return start_sink(dest, sink);
}

bool OutputWindowHost::open_dest_window(Destination& dest)
{
    QScreen* screen = DeviceCatalog::match_screen(dest);
    if (!screen) {
        // Its screen is gone: one the operator is not on, if there is one.
        screen = DeviceCatalog::audience_screen();
    }
    if (!screen) {
        return false;
    }
    DeviceCatalog::apply_screen(dest, screen);
    disable_others_on_target(DestinationKind::Display, dest.target_key, dest.id);
    surfaces_.show_window(dest, registry_.output_label(dest.output_id), screen);
    sync_display_sounds();
    return true;
}

void OutputWindowHost::open_desktop_window(Destination& dest)
{
    QList<QRect> screens;
    for (QScreen* s : QGuiApplication::screens()) {
        screens.push_back(s->availableGeometry());
    }
    QScreen* home = DeviceCatalog::operator_screen();
    if (home == nullptr) {
        home = QGuiApplication::primaryScreen();
    }
    const QSize canvas = surfaces_.canvas_size_for(dest.output_id);
    const QRect place =
        desktop_window_geometry(dest.bounds, dest.view().on_side() ? canvas.transposed() : canvas,
                                screens, home != nullptr ? home->availableGeometry() : QRect());
    surfaces_.show_desktop_window(dest, registry_.output_label(dest.output_id), place);
    sync_display_sounds();
}

void OutputWindowHost::flush_edits()
{
    if (place_save_.isActive()) {
        place_save_.stop();
        emit destinationsEdited();
    }
}

void OutputWindowHost::shutdown()
{
    // A window moved a moment ago is kept where it was left.
    flush_edits();
    surfaces_.close_all();
    sync_display_sounds();
}

void OutputWindowHost::restore()
{
    restore_enabled_windows();
    sync_display_sounds(true);
    emit changed();
}

void OutputWindowHost::restore_enabled_windows()
{
    std::vector<std::pair<Destination*, QScreen*>> displays;
    for (auto& d : registry_.all()) {
        if (!d.enabled || !may_open(d) || closed_.contains(d.id) || is_live(d)) {
            continue;
        }
        if (d.kind != DestinationKind::Display) {
            // One that cannot open stays enabled; the next restore (a screen
            // added, the library reopened) tries again.
            (void)start_destination(d);
            continue;
        }
        if (QScreen* screen = DeviceCatalog::match_screen(d)) {
            displays.push_back({&d, screen});
        }
    }
    // One window to a screen: of two destinations that find one screen, the
    // one with its own key has it before one with a key out of date.
    std::stable_partition(displays.begin(), displays.end(), [](const auto& pick) {
        return DeviceCatalog::screen_key(pick.second) == pick.first->target_key;
    });
    for (const auto& [d, screen] : displays) {
        if (!surfaces_.has_window_on(screen)) {
            surfaces_.show_window(*d, registry_.output_label(d->output_id), screen);
        }
    }
}

void OutputWindowHost::replace_destinations(const nlohmann::json& records)
{
    surfaces_.close_all();
    // Too late to save: the owner has another library open by now (it calls
    // flush_edits before closing the last).
    place_save_.stop();
    registry_.replace(preview_only() ? nlohmann::json::array() : records);
    // Saved with the next edit.
    (void)adopt_identity_keys(registry_.all(), connected_screen_facts());
    closed_.clear();
    sync_display_sounds();
    emit changed();
}

bool OutputWindowHost::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Quit && watched == QCoreApplication::instance()) {
        shutdown();
    }
    return QObject::eventFilter(watched, event);
}

void OutputWindowHost::on_window_close_requested(const QString& destination_id)
{
    // Closed, not switched off: it stays enabled, and comes back with a
    // switch, Live or its output turned on again.
    if (kind_ == Kind::Unattended || registry_.find(destination_id) == nullptr
        || !surfaces_.has_window(destination_id)) {
        return;
    }
    closed_.insert(destination_id);
    destroy_destination(destination_id);
    emit changed();
}

void OutputWindowHost::on_window_place_changed(const QString& destination_id, QRect geometry)
{
    Destination* dest = registry_.find(destination_id);
    if (dest == nullptr || dest->kind != DestinationKind::Window || geometry.isEmpty()) {
        return;
    }
    // Moved by the system as screens came or went (a projector unplugged):
    // the operator's place is kept, for when its screen is back.
    if (screens_settling_.isActive()) {
        return;
    }
    const QString bounds = bounds_text(geometry);
    if (dest->bounds == bounds) {
        return;
    }
    dest->bounds = bounds;
    place_save_.start();
}

void OutputWindowHost::on_screen_removed(QScreen* screen)
{
    screens_settling_.start();
    surfaces_.close_windows_on(screen);
    const bool moved = follow_screen_keys();
    sync_display_sounds();
    announce(moved);
}

void OutputWindowHost::watch_screen(QScreen* screen)
{
    connect(screen, &QScreen::geometryChanged, this,
            [this, screen] { on_screen_geometry_changed(screen); });
}

void OutputWindowHost::on_screen_geometry_changed(QScreen* screen)
{
    screens_settling_.start();
    // A new resolution, or the displays rearranged: each window on it covers
    // it again, and its destination remembers the screen as it is now (its
    // key may hold the geometry), so it is not shown as missing; so does
    // every other destination on it. Not while two twins share a key.
    const bool distinct = screen_keys_distinct();
    bool edited = follow_screen_keys();
    for (const QString& id : surfaces_.refit_on(screen)) {
        Destination* dest = registry_.find(id);
        if (dest == nullptr || !distinct) {
            continue;
        }
        const QString key = dest->target_key;
        const QString bounds = dest->bounds;
        const QString label = dest->label;
        DeviceCatalog::apply_screen(*dest, screen);
        edited = edited || dest->target_key != key || dest->bounds != bounds || dest->label != label;
    }
    announce(edited);
}

void OutputWindowHost::restack()
{
    surfaces_.restack();
}

void OutputWindowHost::on_screen_added(QScreen* screen)
{
    screens_settling_.start();
    restore_when_settled_ = true;
    watch_screen(screen);
    bool edited = follow_screen_keys();
    // A twin of a monitor that was alone tells the two apart only now.
    edited = adopt_identity_keys(registry_.all(), connected_screen_facts()) || edited;
    restore_enabled_windows();
    // A display's sound comes back with its window.
    sync_display_sounds();
    surfaces_.refit();
    announce(edited);
}

void OutputWindowHost::on_screens_settled()
{
    const bool edited = follow_screen_keys();
    // A screen that came with a passing geometry (and so a twin's key that
    // was not yet its own) has its own by now.
    if (restore_when_settled_) {
        restore_when_settled_ = false;
        restore_enabled_windows();
        sync_display_sounds();
    }
    announce(edited);
}

bool OutputWindowHost::screen_keys_distinct()
{
    QSet<QString> keys;
    for (const QScreen* s : QGuiApplication::screens()) {
        const QString key = DeviceCatalog::screen_key(s);
        if (keys.contains(key)) {
            return false;
        }
        keys.insert(key);
    }
    return true;
}

bool OutputWindowHost::follow_screen_keys()
{
    const auto screens = QGuiApplication::screens();
    // A screen gone takes its key with it: its destinations keep theirs, to
    // find it when it is back.
    known_keys_.removeIf([&screens](auto it) {
        return std::find(screens.cbegin(), screens.cend(), it.key()) == screens.cend();
    });
    if (!screen_keys_distinct()) {
        return false;
    }
    QHash<QString, KeyMove> moves;
    for (const QScreen* s : screens) {
        const QString key = DeviceCatalog::screen_key(s);
        const QString was = known_keys_.value(s);
        if (!was.isEmpty() && was != key && same_monitor(was, key)) {
            moves.insert(was, {.key = key, .bounds = bounds_text(s->geometry())});
        }
        known_keys_.insert(s, key);
    }
    return follow_key_moves(registry_.all(), moves);
}

}  // namespace seventhslide::render
