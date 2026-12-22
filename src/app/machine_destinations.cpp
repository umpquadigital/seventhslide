#include "machine_destinations.hpp"

#include "destination_rows.hpp"
#include "entry_error.hpp"
#include "open_library.hpp"
#include "refusals.hpp"

#include <seventhslide/audio/device_sink.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/render/destination.hpp>
#include <seventhslide/render/ndi_output.hpp>

#include <algorithm>
#include <exception>
#include <utility>

namespace seventhslide::app {
namespace {

using nlohmann::json;
using render::DestinationKind;

[[nodiscard]] QString q(const std::string& s)
{
    return QString::fromStdString(s);
}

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
    : DestinationEditor(parent), library_(library), machines_(std::move(machines)), displays_(this)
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
    emit machineChanged();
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

void MachineDestinations::save()
{
    auto& db = *library_.database();
    db::SignageRepository repo(db);
    db::Transaction tx(db);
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
    auto* d = load() ? registry_.find(dest_id) : nullptr;
    if (d == nullptr) {
        return refusal::destination_gone();
    }
    if (auto why = apply(*d); !why.isEmpty()) {
        return why;
    }
    save();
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
}

void MachineDestinations::refreshDisplays()
{
    QVariantList rows;
    if (!machine_.isEmpty()) {
        for (const auto& screen : machines_.hardware(machine_.toStdString()).displays) {
            rows.push_back(QVariantMap{{QStringLiteral("key"), q(screen.key)},
                                       {QStringLiteral("name"), q(screen.label)},
                                       {QStringLiteral("label"), q(screen.label)}});
        }
    }
    displays_.set_displays(rows);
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
        case DestinationKind::Ndi:
            there = d.target_key;
            break;
        case DestinationKind::Vcam:
        case DestinationKind::Srt:
        case DestinationKind::Window:
            break;
        }
        const bool named = d.kind == DestinationKind::Ndi;
        row.insert(QStringLiteral("screenLabel"), there.isEmpty() ? d.label : there);
        row.insert(QStringLiteral("missing"), !named && there.isEmpty());
        row.insert(QStringLiteral("live"), false);
        row.insert(QStringLiteral("closed"), false);
        out.push_back(row);
    }
    return out;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return {};
}

QVariantMap MachineDestinations::add(const QString& output_id, const QString& type)
try {
    const auto refuse = [](const QString& why) { return QVariantMap{{QStringLiteral("error"), why}}; };
    if (const auto why = machines_.why_not_change(); !why.isEmpty()) {
        return refuse(why);
    }
    const auto kind = render::destination_kind_from_name(type);
    const auto kinds = types();
    const bool available = std::ranges::any_of(kinds, [&](const QVariant& row) {
        const auto m = row.toMap();
        return m.value(QStringLiteral("type")).toString() == type && m.value(QStringLiteral("available")).toBool();
    });
    if (!kind || !available) {
        return refuse(tr("A signage machine shows a program on its screens, as NDI sources and on DeckLink "
                         "devices."));
    }
    if (output_id != machine_ || !load()) {
        return refuse(tr("That machine is gone."));
    }
    const auto hardware = machines_.hardware(machine_.toStdString());
    auto& d = registry_.add(machine_, *kind);
    // On what the machine has, that none of its others is on.
    const auto free = [&](const std::string& key) {
        return registry_.others_on_target(d.kind, q(key), d.id).isEmpty();
    };
    if (d.kind == DestinationKind::Display) {
        const auto& screens = hardware.displays;
        const auto it = std::ranges::find_if(screens, [&](const auto& s) { return free(s.key); });
        const auto* screen = it != screens.end() ? &*it : (screens.empty() ? nullptr : &screens.front());
        d.target_key = screen != nullptr ? q(screen->key) : QString();
        d.label = screen != nullptr ? q(screen->label) : QString();
        d.bounds.clear();
    } else if (d.kind == DestinationKind::Bmd) {
        const auto& decks = hardware.decklink;
        const auto it = std::ranges::find_if(decks, [&](const auto& deck) { return free(deck.id); });
        const auto* deck = it != decks.end() ? &*it : &decks.front();
        d.target_key = q(deck->id);
        d.label = q(deck->label);
    }
    // Nothing runs it until a program is sent: on, unless it would take
    // another's screen or device.
    d.enabled = d.target_key.isEmpty() || registry_.others_on_target(d.kind, d.target_key, d.id).isEmpty();
    const auto id = d.id;
    save();
    return {{QStringLiteral("id"), id}};
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), report_entry_error(__func__, ex)}};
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

QString MachineDestinations::setScreen(const QString& dest_id, const QString& screen_key)
{
    return change(dest_id, [&](render::Destination& d) {
        const auto label = screen_label(machines_.hardware(machine_.toStdString()), screen_key);
        if (d.kind != DestinationKind::Display || label.isEmpty()) {
            return tr("The machine has no such screen.");
        }
        d.target_key = screen_key;
        d.label = label;
        d.bounds.clear();
        take_target(d);
        return QString();
    });
}

QString MachineDestinations::setCamera(const QString& /*dest_id*/, const QString& /*device_path*/)
{
    return tr("A signage machine has no virtual camera.");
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
    const bool decks = !machine_.isEmpty() && !machines_.hardware(machine_.toStdString()).decklink.empty();
    QVariantList out;
    for (const auto kind : k_destination_menu_kinds) {
        const bool shown =
            kind == DestinationKind::Display || kind == DestinationKind::Ndi || kind == DestinationKind::Bmd;
        QVariantMap row = destination_kind_row(kind);
        row.insert(QStringLiteral("built"), shown);
        row.insert(QStringLiteral("available"), shown && (kind != DestinationKind::Bmd || decks));
        if (kind == DestinationKind::Bmd && !decks) {
            row.insert(QStringLiteral("unavailable"), tr("The machine has no DeckLink device."));
        }
        out.push_back(row);
    }
    return out;
}

QVariantList MachineDestinations::virtualCameras() const
{
    return {};
}

QString MachineDestinations::setNdiName(const QString& dest_id, const QString& source_name)
{
    return change(dest_id, [&](render::Destination& d) {
        const auto clean = render::ndi_sanitize_source_name(source_name);
        if (d.kind != DestinationKind::Ndi) {
            return not_its_setting();
        }
        if (clean.isEmpty()) {
            return tr("An NDI destination needs a source name.");
        }
        if (registry_.ndi_name_taken(clean, d.id)) {
            return tr("Another of the machine's NDI destinations is already called “%1”.").arg(clean);
        }
        d.target_key = clean;
        d.label = clean;
        return QString();
    });
}

QString MachineDestinations::setAlpha(const QString& dest_id, bool alpha)
{
    return change(dest_id, [&](render::Destination& d) {
        if (d.kind != DestinationKind::Ndi && d.kind != DestinationKind::Bmd) {
            return tr("Only an NDI source or a DeckLink device sends a transparent background.");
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
        if (max_height < 0 || (max_height > 0 && !render::destination_kind_sizable(d.kind))) {
            return tr("This destination's size is not its own to choose.");
        }
        if (!video && !render::destination_kind_sends_sound_alone(d.kind)) {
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
        if (!render::destination_kind_sizable(d.kind)) {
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

QString MachineDestinations::setKeepAspect(const QString& /*dest_id*/, bool /*keep*/)
{
    return tr("A signage machine has no windows on a desktop.");
}

QString MachineDestinations::setStream(const QString& /*dest_id*/, const QVariantMap& /*changes*/)
{
    return tr("A signage machine streams nothing.");
}

QVariantList MachineDestinations::streamCodecs() const
{
    return {};
}

QVariantMap MachineDestinations::streamRates(const QString& /*dest_id*/, int /*width*/, int /*height*/) const
{
    return {};
}

QVariantList MachineDestinations::sizeOptions(int /*width*/, int /*height*/) const
{
    QVariantList out;
    for (const int h : {2160, 1440, 1080, 720, 540, 480, 360}) {
        out.push_back(QVariantMap{{QStringLiteral("w"), 0}, {QStringLiteral("h"), h}});
    }
    return out;
}

QString MachineDestinations::setAudioDevice(const QString& dest_id, const QString& device_id)
{
    return change(dest_id, [&](render::Destination& d) {
        if (d.kind != DestinationKind::Display) {
            return not_its_setting();
        }
        if (!device_id.isEmpty()
            && device_label(machines_.hardware(machine_.toStdString()).sound, device_id).isEmpty()) {
            return tr("The machine has no such sound output.");
        }
        d.audio_device = device_id;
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
    return sound_device_rows(d != nullptr ? screen_label(hardware, d->target_key) : QString(), devices);
}

QVariantMap MachineDestinations::ndiRuntimeInfo() const
{
    return {{QStringLiteral("available"), true},
            {QStringLiteral("version"), QString()},
            {QStringLiteral("path"), QString()},
            {QStringLiteral("message"), QString()}};
}

QVariantMap MachineDestinations::refreshNdiRuntime()
{
    return ndiRuntimeInfo();
}

QString MachineDestinations::setBmdDevice(const QString& dest_id, const QString& device_id)
{
    return change(dest_id, [&](render::Destination& d) {
        const auto label = device_label(machines_.hardware(machine_.toStdString()).decklink, device_id);
        if (d.kind != DestinationKind::Bmd || label.isEmpty()) {
            return tr("The machine has no such DeckLink device.");
        }
        d.target_key = device_id;
        d.label = label;
        d.mode_key.clear();
        take_target(d);
        return QString();
    });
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
    if (machine_.isEmpty()) {
        return out;
    }
    for (const auto& deck : machines_.hardware(machine_.toStdString()).decklink) {
        out.push_back(QVariantMap{{QStringLiteral("key"), q(deck.id)},
                                  {QStringLiteral("name"), q(deck.label)},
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
    const auto decks = machine_.isEmpty() ? 0 : machines_.hardware(machine_.toStdString()).decklink.size();
    return {{QStringLiteral("available"), decks > 0},
            {QStringLiteral("installed"), decks > 0},
            {QStringLiteral("version"), QString()},
            {QStringLiteral("path"), QString()},
            {QStringLiteral("deviceCount"), static_cast<int>(decks)},
            {QStringLiteral("message"), decks > 0 ? QString() : tr("The machine has no DeckLink device.")}};
}

}  // namespace seventhslide::app
