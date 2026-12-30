#include "machine_destinations.hpp"

#include "destination_rows.hpp"
#include "entry_error.hpp"
#include "open_library.hpp"
#include "refusals.hpp"
#include "utf8_text.hpp"

#include <seventhslide/audio/device_sink.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/render/destination.hpp>
#include <seventhslide/render/ndi_output.hpp>
#include <seventhslide/stream/stream_settings.hpp>

#include <algorithm>
#include <exception>
#include <functional>
#include <utility>

namespace seventhslide::app {
namespace {

using nlohmann::json;
using render::DestinationKind;

/// What the machine calls screen ``key``; empty when it has none of that key.
[[nodiscard]] QString screen_label(const model::MachineHardware& hardware, const QString& key)
{
    const auto it = std::ranges::find(hardware.displays, key.toStdString(), &model::MachineHardware::Display::key);
    return it != hardware.displays.end() ? q(it->label) : QString();
}

/// What the machine calls device ``id`` of ``list``; empty when it has none.
[[nodiscard]] QString device_label(const std::vector<model::MachineHardware::Device>& list, const QString& id)
{
    const auto it = std::ranges::find(list, id.toStdString(), &model::MachineHardware::Device::id);
    return it != list.end() ? q(it->label) : QString();
}

/// A setting asked of a destination of another kind.
[[nodiscard]] QString not_its_setting()
{
    return MachineDestinations::tr("That is not a setting this destination has.");
}

}  // namespace

MachineDestinations::MachineDestinations(OpenLibrary& library, Machines machines, QObject* parent)
    : DestinationEditor(parent), library_(library), machines_(std::move(machines))
{
}

void MachineDestinations::setMachine(const QString& machine)
{
    if (machine == machine_) {
        return;
    }
    machine_ = machine;
    told_ = nullptr;
    refreshDisplays();
    emit changed();
}

void MachineDestinations::refresh()
try {
    if (machine_.isEmpty()) {
        return;
    }
    auto now = as_is();
    if (now != told_) {
        told_ = std::move(now);
        refreshDisplays();
        emit changed();
    }
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

json MachineDestinations::as_is() const
{
    const auto id = machine_.toStdString();
    auto* db = library_.database();
    return {{"hardware", machines_.hardware(id).to_json()},
            {"destinations", db != nullptr ? json(db::SignageRepository(*db).load_machine_destinations(id))
                                           : json::array()}};
}

render::DestinationRegistry machine_destination_list(db::Database& db, const QString& machine_id)
{
    const auto id = machine_id.toStdString();
    json records = json::array();
    for (auto record : db::SignageRepository(db).load_machine_destinations(id)) {
        record["output"] = id;
        records.push_back(std::move(record));
    }
    render::DestinationRegistry list;
    list.replace(records);
    return list;
}

bool MachineDestinations::load()
{
    auto* db = library_.database();
    if (db == nullptr || machine_.isEmpty()) {
        registry_.replace(json::array());
        return false;
    }
    registry_ = machine_destination_list(*db, machine_);
    registry_.set_output_names({{machine_, machines_.name(machine_.toStdString())}});
    return true;
}

void MachineDestinations::save(db::Transaction& tx)
{
    db::SignageRepository repo(*library_.database());
    int order = 0;
    for (auto record : registry_.records()) {
        record.erase("output");
        record["order"] = order++;
        repo.save_machine_destination(machine_.toStdString(), record);
    }
    tx.commit();
    machines_.kept();
    told_ = as_is();
    emit changed();
}

QString MachineDestinations::change(const QString& dest_id,
                                    const std::function<QString(render::Destination&)>& apply)
try {
    if (const auto why = machines_.why_not_change(); !why.isEmpty()) {
        return why;
    }
    db::Transaction tx(*library_.database());
    auto* d = load() ? registry_.find(dest_id) : nullptr;
    if (d == nullptr) {
        return refusal::destination_gone();
    }
    if (auto why = apply(*d); !why.isEmpty()) {
        return why;
    }
    save(tx);
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

void MachineDestinations::take_target(const render::Destination& d)
{
    if (!d.enabled) {
        return;
    }
    for (const auto& other : registry_.others_on_target(d.kind, d.target_key, d.id)) {
        registry_.find(other)->enabled = false;
    }
    if (d.kind == DestinationKind::Audio) {
        take_sound_device(d.target_key, d.id);
    }
}

void MachineDestinations::take_sound_device(const QString& device_id, const QString& keep_id)
{
    if (device_id.isEmpty()) {
        return;
    }
    for (auto& other : registry_.all()) {
        if (other.id == keep_id) {
            continue;
        }
        if (other.kind == DestinationKind::Audio && other.target_key == device_id) {
            other.enabled = false;
        } else if (other.audio_device == device_id) {
            other.audio_device.clear();
        }
    }
}

bool MachineDestinations::target_taken(const render::Destination& d) const
{
    if (!registry_.others_on_target(d.kind, d.target_key, d.id).isEmpty()) {
        return true;
    }
    return d.kind == DestinationKind::Audio
           && std::ranges::any_of(registry_.all(), [&d](const render::Destination& other) {
                  return other.audio_device == d.target_key;
              });
}

QVariantList MachineDestinations::displays() const
{
    QVariantList out;
    for (const auto& screen : machines_.hardware(machine_.toStdString()).displays) {
        out.push_back(QVariantMap{{QStringLiteral("key"), q(screen.key)},
                                  {QStringLiteral("label"), q(screen.label)}});
    }
    return out;
}

QVariantList MachineDestinations::list(const QString& output_id)
try {
    if (output_id != machine_ || !load()) {
        return {};
    }
    const auto hardware = machines_.hardware(machine_.toStdString());
    const auto& all = registry_.all();
    const auto titles = registry_.titles();
    QVariantList out;
    for (int i = 0; i < all.size(); ++i) {
        const auto& d = all[i];
        auto row = destination_setting_row(registry_, d, titles[i]);
        QString there;
        switch (d.kind) {
        case DestinationKind::Display:
            there = screen_label(hardware, d.target_key);
            break;
        case DestinationKind::Bmd:
            there = device_label(hardware.decklink, d.target_key);
            break;
        case DestinationKind::Audio:
            there = device_label(hardware.sound, d.target_key);
            break;
        case DestinationKind::Ndi:
        case DestinationKind::Srt:
        case DestinationKind::Rtmp:
        case DestinationKind::Record:
            there = d.target_key;
            break;
        case DestinationKind::Syphon:
        case DestinationKind::Vcam:
        case DestinationKind::Window:
            break;
        }
        // An NDI source or a stream is a name or an address: nothing to be
        // plugged in.
        const bool named = d.kind == DestinationKind::Ndi || render::destination_kind_info(d.kind).stream;
        row.insert(QStringLiteral("screenLabel"), there.isEmpty() ? d.label : there);
        row.insert(QStringLiteral("missing"), !named && there.isEmpty());
        row.insert(QStringLiteral("live"), false);
        row.insert(QStringLiteral("closed"), false);
        // Not playing here; how many channels its device has is not said.
        if (render::destination_kind_has_sound_device(d.kind)) {
            row.insert(QStringLiteral("soundPlaying"), false);
            row.insert(QStringLiteral("deviceChannels"), 0);
            row.insert(QStringLiteral("soundFits"), true);
        }
        out.push_back(row);
    }
    return out;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return {};
}

QVariantMap MachineDestinations::add(const QString& output_id, const QString& type)
try {
    if (const auto why = machines_.why_not_change(); !why.isEmpty()) {
        return refusal_map(why);
    }
    const auto kind = render::destination_kind_from_name(type);
    const auto kinds = types();
    const bool available = std::ranges::any_of(kinds, [&](const QVariant& row) {
        const auto m = row.toMap();
        return m.value(QStringLiteral("type")).toString() == type && m.value(QStringLiteral("available")).toBool();
    });
    if (!kind || !available) {
        return refusal_map(tr("A signage machine shows a program on its screens and DeckLink devices, plays its "
                              "sound on its sound outputs, and sends it as NDI sources and SRT streams."));
    }
    db::Transaction tx(*library_.database());
    if (output_id != machine_ || !load()) {
        return refusal_map(tr("That machine is gone."));
    }
    const auto hardware = machines_.hardware(machine_.toStdString());
    auto& d = registry_.add(machine_, *kind);
    // On the first of ``targets`` that none of its others is on (a screen's
    // sound included, for a sound output); on the first where all are taken,
    // and on none where the machine has none.
    const auto put_on = [&](const auto& targets, const auto& key) {
        const auto open = std::ranges::find_if(targets, [&](const auto& target) {
            auto there = d;
            there.target_key = q(std::invoke(key, target));
            return !target_taken(there);
        });
        const auto it = open != targets.end() ? open : targets.begin();
        const bool any = it != targets.end();
        d.target_key = any ? q(std::invoke(key, *it)) : QString();
        d.label = any ? q(it->label) : QString();
    };
    if (d.kind == DestinationKind::Display) {
        // The registry gave it a screen of this computer's.
        put_on(hardware.displays, &model::MachineHardware::Display::key);
        d.bounds.clear();
    } else if (d.kind == DestinationKind::Bmd) {
        put_on(hardware.decklink, &model::MachineHardware::Device::id);
    } else if (d.kind == DestinationKind::Audio) {
        put_on(hardware.sound, &model::MachineHardware::Device::id);
    }
    // Nothing runs it until a program is sent: on, unless it would take
    // another's screen or device.
    d.enabled = d.target_key.isEmpty() || !target_taken(d);
    const auto id = d.id;
    save(tx);
    return {{QStringLiteral("id"), id}};
} catch (const std::exception& ex) {
    return refusal_map(report_entry_error(__func__, ex));
}

QVariantMap MachineDestinations::duplicate(const QString& dest_id)
{
    QString id;
    const auto why = change(dest_id, [&](render::Destination&) {
        auto& copy = *registry_.duplicate(dest_id);
        id = copy.id;
        const auto claimed = registry_.claimed_targets(copy.kind, false);
        const auto move_to_unused = [&](const auto& targets, const auto& key) {
            const auto it = std::ranges::find_if(targets, [&](const auto& target) {
                return !claimed.contains(q(std::invoke(key, target)));
            });
            if (it != targets.end()) {
                copy.target_key = q(std::invoke(key, *it));
                copy.label = q(it->label);
            }
        };
        const auto hardware = machines_.hardware(machine_.toStdString());
        if (copy.kind == DestinationKind::Display) {
            move_to_unused(hardware.displays, &model::MachineHardware::Display::key);
        } else if (copy.kind == DestinationKind::Bmd) {
            move_to_unused(hardware.decklink, &model::MachineHardware::Device::id);
        } else if (copy.kind == DestinationKind::Audio) {
            move_to_unused(hardware.sound, &model::MachineHardware::Device::id);
        }
        return QString();
    });
    return why.isEmpty() ? QVariantMap{{QStringLiteral("id"), id}} : refusal_map(why);
}

QString MachineDestinations::remove(const QString& dest_id)
try {
    if (const auto why = machines_.why_not_change(); !why.isEmpty()) {
        return why;
    }
    if (!load() || registry_.find(dest_id) == nullptr) {
        return refusal::destination_gone();
    }
    db::SignageRepository(*library_.database()).remove_machine_destination(machine_.toStdString(),
                                                                           dest_id.toStdString());
    machines_.kept();
    told_ = as_is();
    emit changed();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString MachineDestinations::move(const QString& dest_id, int step)
{
    return change(dest_id, [&](render::Destination& d) {
        return registry_.move(d.id, step) ? QString() : tr("The destination could not be moved.");
    });
}

QString MachineDestinations::setEnabled(const QString& dest_id, bool enabled)
{
    return change(dest_id, [&](render::Destination& d) {
        d.enabled = enabled;
        take_target(d);
        return QString();
    });
}

QString MachineDestinations::setIgnoreLive(const QString& /*dest_id*/, bool /*ignore*/)
{
    return tr("A signage machine has no Live: it shows what it plays on every destination switched on.");
}

QString MachineDestinations::setTarget(const QString& dest_id, const QString& key)
{
    return change(dest_id, [&](render::Destination& d) {
        const auto hardware = machines_.hardware(machine_.toStdString());
        QString label;
        if (d.kind == DestinationKind::Display) {
            label = screen_label(hardware, key);
            if (label.isEmpty()) {
                return tr("The machine has no such screen.");
            }
            d.bounds.clear();
        } else if (d.kind == DestinationKind::Bmd) {
            label = device_label(hardware.decklink, key);
            if (label.isEmpty()) {
                return tr("The machine has no such DeckLink device.");
            }
            d.mode_key.clear();
        } else {
            return not_its_setting();
        }
        d.target_key = key;
        d.label = label;
        take_target(d);
        return QString();
    });
}

QString MachineDestinations::setName(const QString& dest_id, const QString& name)
{
    return change(dest_id, [&](render::Destination& d) {
        d.name = name.trimmed();
        return QString();
    });
}

QVariantList MachineDestinations::types() const
{
    const auto hardware = machines_.hardware(machine_.toStdString());
    QVariantList out;
    for (const auto kind : k_destination_menu_kinds) {
        // Its settings reach it through the library, which keeps them as
        // text: no place for an RTMP stream's key. Nor is anyone there to
        // choose a folder or take a recording from it.
        const bool shown = kind != DestinationKind::Window && kind != DestinationKind::Vcam
                           && kind != DestinationKind::Syphon && kind != DestinationKind::Rtmp
                           && kind != DestinationKind::Record;
        // Why the machine cannot have one; empty when it can.
        QString lacks;
        if (kind == DestinationKind::Bmd && hardware.decklink.empty()) {
            lacks = tr("The machine has no DeckLink device.");
        } else if (kind == DestinationKind::Audio && hardware.sound.empty()) {
            lacks = tr("The machine has no sound output.");
        }
        QVariantMap row = destination_kind_row(kind);
        row.insert(QStringLiteral("built"), shown);
        row.insert(QStringLiteral("available"), shown && lacks.isEmpty());
        if (!lacks.isEmpty()) {
            row.insert(QStringLiteral("unavailable"), lacks);
        }
        out.push_back(row);
    }
    return out;
}

QVariantList MachineDestinations::virtualCameras() const
{
    return {};
}

QString MachineDestinations::setSourceName(const QString& dest_id, const QString& source_name)
{
    return change(dest_id, [&](render::Destination& d) {
        const auto clean = render::ndi_sanitize_source_name(source_name);
        if (d.kind != DestinationKind::Ndi) {
            return not_its_setting();
        }
        if (clean.isEmpty()) {
            return tr("An NDI destination needs a source name.");
        }
        if (registry_.source_name_taken(d.kind, clean, d.id)) {
            return tr("Another of the machine's NDI destinations is already called “%1”.").arg(clean);
        }
        d.target_key = clean;
        return QString();
    });
}

QString MachineDestinations::setAlpha(const QString& dest_id, bool alpha)
{
    return change(dest_id, [&](render::Destination& d) {
        if (d.kind != DestinationKind::Ndi) {
            return tr("Only an NDI source sends a transparent background.");
        }
        d.alpha = alpha;
        return QString();
    });
}

QString MachineDestinations::setBmdKeying(const QString& dest_id, const QString& keying)
{
    return change(dest_id, [&](render::Destination& d) {
        const auto to = bmd_keying_from_name(keying, d);
        if (d.kind != DestinationKind::Bmd || !to) {
            return not_its_setting();
        }
        d.alpha = to->alpha;
        d.external_key = to->external;
        return QString();
    });
}

QString MachineDestinations::setPremultiplied(const QString& dest_id, bool premultiplied)
{
    return change(dest_id, [&](render::Destination& d) {
        if (d.kind != DestinationKind::Bmd) {
            return not_its_setting();
        }
        d.premultiplied = premultiplied;
        return QString();
    });
}

QString MachineDestinations::setAudio(const QString& dest_id, bool audio)
{
    return change(dest_id, [&](render::Destination& d) {
        if (!render::destination_kind_carries_audio(d.kind)) {
            return tr("This destination sends no sound with its picture.");
        }
        // Sound alone is the sound.
        d.audio = audio || !d.video;
        return QString();
    });
}

QString MachineDestinations::setFormat(const QString& dest_id, int max_height, bool video)
{
    return change(dest_id, [&](render::Destination& d) {
        if (max_height < 0 || (max_height > 0 && !render::destination_kind_info(d.kind).sizable)) {
            return tr("This destination's size is not its own to choose.");
        }
        if (!video && !render::destination_kind_info(d.kind).sound_alone) {
            return tr("This destination cannot send sound alone.");
        }
        d.max_height = max_height;
        d.video = video;
        d.audio = d.audio || !video;
        return QString();
    });
}

QString MachineDestinations::setFrameRate(const QString& dest_id, double frame_rate)
{
    return change(dest_id, [&](render::Destination& d) {
        if (!render::destination_kind_info(d.kind).sizable) {
            return tr("This destination's frame rate is its video mode's.");
        }
        if (!render::is_frame_rate(frame_rate)) {
            return tr("A frame rate is from %1 to %2.")
                .arg(render::k_min_frame_rate)
                .arg(render::k_max_frame_rate);
        }
        d.frame_rate = render::kept_frame_rate(frame_rate);
        return QString();
    });
}

QString MachineDestinations::setPart(const QString& dest_id, const QVariantMap& changes)
{
    return change(dest_id, [&](render::Destination& d) {
        const auto part = output_part_from(changes, d.part);
        if (!render::destination_kind_info(d.kind).picture || !part) {
            return not_its_setting();
        }
        d.part = *part;
        return QString();
    });
}

QString MachineDestinations::setRotation(const QString& dest_id, int degrees)
{
    return change(dest_id, [&](render::Destination& d) {
        if (!render::destination_kind_info(d.kind).picture || !render::is_view_rotation(degrees)) {
            return not_its_setting();
        }
        d.rotation = degrees;
        return QString();
    });
}

QString MachineDestinations::setKeepAspect(const QString& /*dest_id*/, bool /*keep*/)
{
    return tr("A signage machine has no windows on a desktop.");
}

QString MachineDestinations::setStream(const QString& dest_id, const QVariantMap& changes)
{
    return change(dest_id, [&](render::Destination& d) {
        if (d.kind != DestinationKind::Srt) {
            return not_its_setting();
        }
        const auto settings = stream_settings_from(changes, d.stream);
        if (!settings) {
            return tr("That is not a setting a stream has.");
        }
        if (const auto problem = stream::validate(*settings); !problem.empty()) {
            return q(problem);
        }
        d.stream = *settings;
        d.target_key = q(stream::address_text(d.stream));
        // A port waits for one receiver, and a receiver takes one stream.
        take_target(d);
        return QString();
    });
}

QVariantList MachineDestinations::streamCodecs() const
{
    // A machine does not say which encoders it has, so both are offered.
    QVariantList out;
    for (const auto codec : {stream::VideoCodec::H265, stream::VideoCodec::H264}) {
        out.push_back(QVariantMap{{QStringLiteral("key"), QString::fromUtf8(stream::codec_name(codec))},
                                  {QStringLiteral("available"), true},
                                  {QStringLiteral("encoder"), QString()},
                                  {QStringLiteral("hardware"), false}});
    }
    return out;
}

int MachineDestinations::automaticBitrate(const QString& dest_id, int width, int height) const
{
    const auto* d = registry_.find(dest_id);
    if (d == nullptr) {
        return 0;
    }
    // Whichever output drives it decides its shape; most are 16:9.
    return stream::auto_bitrate_kbps(d->stream.codec, d->stream.preset, width > 0 ? width : height * 16 / 9,
                                     height, d->frame_rate);
}

QVariantList MachineDestinations::sizeOptions(const QString& /*dest_id*/, int /*width*/, int /*height*/) const
{
    QVariantList out;
    for (const int h : {2160, 1440, 1080, 720, 540, 480, 360}) {
        out.push_back(QVariantMap{{QStringLiteral("w"), 0}, {QStringLiteral("h"), h}});
    }
    return out;
}

QString MachineDestinations::setSoundDevice(const QString& dest_id, const QString& device_id)
{
    return change(dest_id, [&](render::Destination& d) {
        const bool sound_device = d.kind == DestinationKind::Audio;
        if (!sound_device && d.kind != DestinationKind::Display) {
            return not_its_setting();
        }
        const auto label = device_label(machines_.hardware(machine_.toStdString()).sound, device_id);
        // Only a screen can have none.
        if (label.isEmpty() && (sound_device || !device_id.isEmpty())) {
            return tr("The machine has no such sound output.");
        }
        if (sound_device) {
            d.target_key = device_id;
            d.label = label;
            take_target(d);
        } else {
            take_sound_device(device_id, d.id);
            d.audio_device = device_id;
        }
        return QString();
    });
}

QString MachineDestinations::setSoundLayout(const QString& dest_id, const QVariantMap& changes)
{
    return change(dest_id, [&](render::Destination& d) {
        if (!render::destination_kind_has_sound_device(d.kind)) {
            return not_its_setting();
        }
        const auto layout = sound_layout_from(changes, d.sound);
        if (!layout) {
            return tr("That is not a setting a sound has.");
        }
        d.sound = *layout;
        return QString();
    });
}

QVariantList MachineDestinations::soundDevices(const QString& dest_id) const
{
    if (machine_.isEmpty()) {
        return {};
    }
    const auto hardware = machines_.hardware(machine_.toStdString());
    std::vector<audio::DeviceInfo> devices;
    for (const auto& d : hardware.sound) {
        devices.push_back({d.id, d.label});
    }
    const auto* d = registry_.find(dest_id);
    if (d != nullptr && d->kind == DestinationKind::Audio) {
        return sound_device_rows({}, devices, false);
    }
    return sound_device_rows(d != nullptr ? screen_label(hardware, d->target_key) : QString(), devices);
}

QVariantMap MachineDestinations::refreshNdiRuntime()
{
    return {{QStringLiteral("available"), true},
            {QStringLiteral("version"), QString()},
            {QStringLiteral("message"), QString()}};
}

QString MachineDestinations::setBmdMode(const QString& dest_id, const QString& mode_key)
{
    return change(dest_id, [&](render::Destination& d) {
        if (d.kind != DestinationKind::Bmd || !mode_key.isEmpty()) {
            return tr("A DeckLink device of a signage machine sends in the mode it picks.");
        }
        d.mode_key.clear();
        return QString();
    });
}

QVariantList MachineDestinations::blackmagicDevices() const
{
    QVariantList out;
    for (const auto& deck : machines_.hardware(machine_.toStdString()).decklink) {
        out.push_back(QVariantMap{{QStringLiteral("key"), q(deck.id)},
                                  {QStringLiteral("label"), q(deck.label)},
                                  {QStringLiteral("supportsInternalKeying"), false},
                                  {QStringLiteral("supportsExternalKeying"), false}});
    }
    return out;
}

QVariantList MachineDestinations::blackmagicModes(const QString& /*device_id*/) const
{
    return {QVariantMap{{QStringLiteral("key"), QString()}, {QStringLiteral("name"), tr("Automatic")}}};
}

QVariantMap MachineDestinations::refreshBmdRuntime()
{
    const auto decks = machines_.hardware(machine_.toStdString()).decklink.size();
    return {{QStringLiteral("available"), decks > 0},
            {QStringLiteral("installed"), decks > 0},
            {QStringLiteral("message"), decks > 0 ? QString() : tr("The machine has no DeckLink device.")}};
}

}  // namespace seventhslide::app
