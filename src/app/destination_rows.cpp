#include "destination_rows.hpp"

#include "lan_addresses.hpp"
#include "local_file_path.hpp"

#include <seventhslide/audio/device_sink.hpp>
#include <seventhslide/geom/canvas.hpp>
#include <seventhslide/render/bmd_runtime.hpp>
#include <seventhslide/render/destination.hpp>
#include <seventhslide/render/destination_registry.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/virtual_camera.hpp>
#include <seventhslide/stream/encoder_catalog.hpp>
#include <seventhslide/util/numbers.hpp>

#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <functional>

namespace seventhslide::app {
namespace {

/// Each "srt://address:port" a receiver on the local network can open.
[[nodiscard]] QStringList reach_addresses(int port)
{
    QStringList out;
    for (const QString& addr : lan_addresses()) {
        out.push_back(QStringLiteral("srt://%1:%2").arg(addr).arg(port));
    }
    return out;
}

}  // namespace

QVariantMap stream_row(const stream::StreamSettings& s)
{
    QVariantMap m{{QStringLiteral("codec"), QString::fromUtf8(stream::codec_name(s.codec))},
                  {QStringLiteral("bitrateKbps"), s.bitrate_kbps},
                  {QStringLiteral("address"), QString::fromStdString(stream::address_text(s))}};
    // A passphrase or a stream key itself stays in C++: the editor needs only
    // to know there is one.
    switch (s.kind) {
    case stream::StreamKind::Srt:
        m.insert(QStringLiteral("mode"), QString::fromUtf8(stream::mode_name(s.mode)));
        m.insert(QStringLiteral("host"), QString::fromStdString(s.host));
        m.insert(QStringLiteral("port"), s.port);
        m.insert(QStringLiteral("preset"), QString::fromUtf8(stream::preset_name(s.preset)));
        m.insert(QStringLiteral("encrypted"), !s.passphrase.empty());
        m.insert(QStringLiteral("reachAt"), s.mode == stream::SrtMode::Listener
                                                ? reach_addresses(s.port)
                                                : QStringList{});
        break;
    case stream::StreamKind::Rtmp:
        m.insert(QStringLiteral("server"), QString::fromStdString(s.server));
        m.insert(QStringLiteral("hasKey"), !s.stream_key.empty());
        break;
    case stream::StreamKind::Recording: {
        const QString folder = QString::fromStdString(s.folder);
        m.insert(QStringLiteral("folder"), QDir::toNativeSeparators(folder));
        m.insert(QStringLiteral("folderUrl"),
                 folder.isEmpty() ? QUrl() : QUrl::fromLocalFile(folder));
        m.insert(QStringLiteral("fileName"), QString::fromStdString(s.file_name));
        m.insert(QStringLiteral("format"), QString::fromUtf8(stream::format_name(s.format)));
        break;
    }
    }
    return m;
}

std::optional<stream::StreamSettings> stream_settings_from(const QVariantMap& changes,
                                                           stream::StreamSettings base)
{
    const auto text = [&changes](const char* key) {
        return changes.value(QLatin1String(key)).toString().toStdString();
    };
    // Copied from elsewhere, often with a space or a line end.
    const auto pasted = [&changes](const char* key) {
        return changes.value(QLatin1String(key)).toString().trimmed().toStdString();
    };
    if (changes.contains(QStringLiteral("mode"))) {
        const auto mode = stream::mode_from_name(text("mode"));
        if (!mode) {
            return std::nullopt;
        }
        base.mode = *mode;
    }
    if (changes.contains(QStringLiteral("preset"))) {
        const auto preset = stream::preset_from_name(text("preset"));
        if (!preset) {
            return std::nullopt;
        }
        base.preset = *preset;
    }
    if (changes.contains(QStringLiteral("codec"))) {
        const auto codec = stream::codec_from_name(text("codec"));
        if (!codec) {
            return std::nullopt;
        }
        base.codec = *codec;
    }
    if (changes.contains(QStringLiteral("format"))) {
        const auto format = stream::format_from_name(text("format"));
        if (!format) {
            return std::nullopt;
        }
        base.format = *format;
    }
    if (changes.contains(QStringLiteral("folder"))) {
        base.folder = local_path_from_qml(changes.value(QStringLiteral("folder")).toString()).string();
    }
    if (changes.contains(QStringLiteral("fileName"))) {
        base.file_name = pasted("fileName");
    }
    if (changes.contains(QStringLiteral("host"))) {
        base.host = pasted("host");
    }
    if (changes.contains(QStringLiteral("port"))) {
        bool ok = false;
        base.port = changes.value(QStringLiteral("port")).toInt(&ok);
        if (!ok) {
            base.port = 0;  // refused by stream::validate
        }
    }
    if (changes.contains(QStringLiteral("bitrateKbps"))) {
        base.bitrate_kbps = changes.value(QStringLiteral("bitrateKbps")).toInt();
    }
    if (changes.contains(QStringLiteral("passphrase"))) {
        base.passphrase = text("passphrase");
    }
    if (changes.contains(QStringLiteral("server"))) {
        base.server = pasted("server");
    }
    if (changes.contains(QStringLiteral("streamKey"))) {
        base.stream_key = pasted("streamKey");
    }
    return base;
}

QVariantList stream_codec_rows()
{
    QVariantList out;
    for (const auto codec : {stream::VideoCodec::H265, stream::VideoCodec::H264}) {
        const auto known = stream::known_encoders(codec);
        if (!known) {
            return {};  // still being tried
        }
        const auto& encoders = *known;
        out.push_back(QVariantMap{
            {QStringLiteral("key"), QString::fromUtf8(stream::codec_name(codec))},
            {QStringLiteral("available"), !encoders.empty()},
            {QStringLiteral("encoder"),
             encoders.empty() ? QString() : QString::fromStdString(encoders.front().name)},
            {QStringLiteral("hardware"), !encoders.empty() && encoders.front().hardware},
        });
    }
    return out;
}

QVariantMap destination_kind_row(render::DestinationKind kind)
{
    const auto row = [kind](const QString& label, const char* icon) {
        return QVariantMap{{QStringLiteral("type"), render::destination_kind_name(kind)},
                           {QStringLiteral("label"), label},
                           {QStringLiteral("icon"), QString::fromLatin1(icon)}};
    };
    switch (kind) {
    case render::DestinationKind::Display:
        return row(QCoreApplication::translate("DestinationRows", "Display"), "display");
    case render::DestinationKind::Window:
        return row(QCoreApplication::translate("DestinationRows", "Window"), "window");
    case render::DestinationKind::Audio:
        return row(QCoreApplication::translate("DestinationRows", "Sound device"), "audio");
    case render::DestinationKind::Ndi:
        return row(QCoreApplication::translate("DestinationRows", "NDI"), "ndi");
    case render::DestinationKind::Syphon:
        return row(QCoreApplication::translate("DestinationRows", "Syphon"), "export");
    case render::DestinationKind::Srt:
        return row(QCoreApplication::translate("DestinationRows", "SRT"), "cast");
    case render::DestinationKind::Rtmp:
        return row(QCoreApplication::translate("DestinationRows", "RTMP"), "globe");
    case render::DestinationKind::Record:
        return row(QCoreApplication::translate("DestinationRows", "Recording"), "record");
    case render::DestinationKind::Bmd:
        return row(QCoreApplication::translate("DestinationRows", "Blackmagic"), "bmd");
    case render::DestinationKind::Vcam:
        return row(QCoreApplication::translate("DestinationRows", "Virtual camera"), "video");
    }
    return {};
}

QString stream_encoder_text(const QString& encoder)
{
    if (encoder.startsWith(QLatin1String("lib"))) {
        return QCoreApplication::translate("DestinationRows", "software (%1)").arg(encoder.mid(3));
    }
    // A hardware encoder is named for its codec and then its API: hevc_vaapi.
    const QString api = encoder.mid(encoder.lastIndexOf(QLatin1Char('_')) + 1);
    static const QHash<QString, QString> k_api_names{
        {QStringLiteral("vaapi"), QStringLiteral("VAAPI")},
        {QStringLiteral("nvenc"), QStringLiteral("NVENC")},
        {QStringLiteral("qsv"), QStringLiteral("Quick Sync")},
        {QStringLiteral("videotoolbox"), QStringLiteral("VideoToolbox")},
    };
    return QCoreApplication::translate("DestinationRows", "hardware (%1)")
        .arg(k_api_names.value(api, api));
}

QVariantList destination_type_rows()
{
    QVariantList out;
    for (const auto kind : k_destination_menu_kinds) {
        QVariantMap row = destination_kind_row(kind);
        const bool available = render::destination_kind_available(kind);
        row.insert(QStringLiteral("available"), available);
        row.insert(QStringLiteral("built"), render::destination_kind_built(kind));
        // What to do when there is no device, in this system's own terms.
        if (kind == render::DestinationKind::Vcam) {
            const QString message = render::virtual_camera_missing_message();
            row.insert(QStringLiteral("message"), message);
            if (!available) {
                row.insert(QStringLiteral("unavailable"), message);
            }
        }
        out.push_back(row);
    }
    return out;
}

QString bmd_keying_name(const render::Destination& d)
{
    if (!d.alpha) {
        return QStringLiteral("off");
    }
    return d.external_key ? QStringLiteral("external") : QStringLiteral("internal");
}

std::optional<BmdKeying> bmd_keying_from_name(const QString& name, const render::Destination& d)
{
    if (name == QLatin1String("off")) {
        return BmdKeying{false, d.external_key};
    }
    if (name == QLatin1String("external") || name == QLatin1String("internal")) {
        return BmdKeying{true, name == QLatin1String("external")};
    }
    return std::nullopt;
}

QVariantMap destination_setting_row(const render::DestinationRegistry& registry, const render::Destination& d,
                                    const QString& title)
{
    QVariantMap m = destination_kind_row(d.kind);
    m.insert(QStringLiteral("id"), d.id);
    m.insert(QStringLiteral("enabled"), d.enabled);
    m.insert(QStringLiteral("ignoreLive"), d.ignore_live);
    m.insert(QStringLiteral("targetKey"), d.target_key);
    m.insert(QStringLiteral("name"), title);
    m.insert(QStringLiteral("alpha"), d.alpha);
    m.insert(QStringLiteral("audio"), d.audio);
    m.insert(QStringLiteral("audioCapable"), render::destination_kind_carries_audio(d.kind));
    m.insert(QStringLiteral("sizable"), render::destination_kind_info(d.kind).sizable);
    m.insert(QStringLiteral("soundAloneCapable"), render::destination_kind_info(d.kind).sound_alone);
    m.insert(QStringLiteral("maxHeight"), d.max_height);
    m.insert(QStringLiteral("frameRate"), d.frame_rate);
    m.insert(QStringLiteral("rotation"), d.rotation);
    m.insert(QStringLiteral("video"), d.video);
    if (render::destination_kind_info(d.kind).picture) {
        m.insert(QStringLiteral("part"), output_part_row(d.part));
    }
    switch (d.kind) {
    case render::DestinationKind::Bmd:
        m.insert(QStringLiteral("modeKey"), d.mode_key);
        m.insert(QStringLiteral("bmdKeying"), bmd_keying_name(d));
        m.insert(QStringLiteral("premultiplied"), d.premultiplied);
        break;
    case render::DestinationKind::Display:
        m.insert(QStringLiteral("audioDevice"), d.audio_device);
        break;
    case render::DestinationKind::Window:
        m.insert(QStringLiteral("audioDevice"), d.audio_device);
        m.insert(QStringLiteral("keepAspect"), d.keep_aspect);
        break;
    case render::DestinationKind::Srt:
    case render::DestinationKind::Rtmp:
    case render::DestinationKind::Record:
        m.insert(QStringLiteral("stream"), stream_row(d.stream));
        break;
    case render::DestinationKind::Ndi:
    case render::DestinationKind::Syphon:
    case render::DestinationKind::Vcam:
    case render::DestinationKind::Audio:
        break;
    }
    if (render::destination_kind_has_sound_device(d.kind)) {
        m.insert(QStringLiteral("sound"), sound_layout_row(d.sound));
    }
    m.insert(QStringLiteral("conflictOutput"), registry.conflict_output(d));
    return m;
}

QVariantList destination_rows(const render::OutputWindowHost& host, const QString& output_id)
{
    const auto& registry = host.registry();
    const auto& all = registry.all();
    const QStringList titles = registry.titles();
    QVariantList out;
    for (int i = 0; i < all.size(); ++i) {
        const auto& d = all[i];
        if (!output_id.isEmpty() && d.output_id != output_id) {
            continue;
        }
        QVariantMap m = destination_setting_row(registry, d, titles[i]);
        m.insert(QStringLiteral("screenLabel"), host.devices().target_label(d));
        m.insert(QStringLiteral("live"), host.is_live(d));
        // Its window was closed while it stayed on (OutputWindowHost::is_closed).
        m.insert(QStringLiteral("closed"), host.is_closed(d.id));
        m.insert(QStringLiteral("missing"), host.devices().target_missing(d));
        const auto status = host.sink_status(d.id);
        switch (d.kind) {
        case render::DestinationKind::Bmd:
            m.insert(QStringLiteral("modeName"), status.mode_name);
            m.insert(QStringLiteral("keying"), status.keying);
            // Why it is not keyed as asked, or that the card stopped taking
            // pictures; empty when all is well.
            m.insert(QStringLiteral("bmdProblem"), status.error);
            // Keyed, and nothing in the picture is see-through.
            m.insert(QStringLiteral("solidKey"), status.solid_key);
            break;
        case render::DestinationKind::Ndi:
            m.insert(QStringLiteral("solidKey"), status.solid_key);
            m.insert(QStringLiteral("receivers"), status.receivers);
            break;
        case render::DestinationKind::Syphon:
            m.insert(QStringLiteral("solidKey"), status.solid_key);
            break;
        case render::DestinationKind::Display:
        case render::DestinationKind::Window:
        case render::DestinationKind::Audio: {
            const auto sound = host.sound_state(d.id);
            m.insert(QStringLiteral("soundPlaying"), sound.playing);
            m.insert(QStringLiteral("deviceChannels"), sound.device_channels);
            m.insert(QStringLiteral("soundFits"), sound.fits);
            break;
        }
        case render::DestinationKind::Vcam:
            break;
        case render::DestinationKind::Srt:
        case render::DestinationKind::Rtmp:
        case render::DestinationKind::Record:
            m.insert(QStringLiteral("streamState"),
                     status.stream_state.isEmpty() ? QStringLiteral("stopped") : status.stream_state);
            m.insert(QStringLiteral("encoderText"), stream_encoder_text(status.encoder));
            m.insert(QStringLiteral("bitrateKbps"), status.bitrate_kbps);
            m.insert(QStringLiteral("streamFile"), status.file);
            m.insert(QStringLiteral("streamError"), status.error);
            break;
        }
        out.push_back(m);
    }
    return out;
}

namespace {

/// What ``d`` sends to. A camera or a card goes by the name it was picked
/// under: its name now would take listing every one.
[[nodiscard]] QString target_name(const render::OutputWindowHost& host, const render::Destination& d)
{
    using Kind = render::DestinationKind;
    if (d.kind == Kind::Window || d.target_key.isEmpty()) {
        return {};
    }
    if (d.kind == Kind::Bmd || d.kind == Kind::Vcam) {
        return d.label.isEmpty() ? d.target_key : d.label;
    }
    return host.devices().target_label(d);
}

/// ``DestinationState::state`` of ``d``.
[[nodiscard]] QString state_of(const render::OutputWindowHost& host, const render::Destination& d,
                               const render::OffscreenSink::Status& status)
{
    using Kind = render::DestinationKind;
    if (!d.enabled) {
        return QStringLiteral("off");
    }
    if (host.is_closed(d.id)) {
        return QStringLiteral("closed");
    }
    // A sound device's sink stays while the device is away, and a card's
    // while it says why it stopped.
    const bool open = host.is_live(d);
    if ((!open || d.kind == Kind::Audio || !status.error.isEmpty())
        && host.devices().target_missing(d)) {
        return QStringLiteral("missing");
    }
    if (host.output_is_off(d.output_id) || (!host.live() && !d.ignore_live)) {
        return QStringLiteral("held");
    }
    if (render::destination_kind_info(d.kind).stream && !status.stream_state.isEmpty()) {
        return status.stream_state;
    }
    const bool sends = d.kind == Kind::Audio ? host.sound_state(d.id).playing : open;
    return sends ? QStringLiteral("sending") : QStringLiteral("stopped");
}

}  // namespace

std::vector<DestinationState> destination_states(const render::OutputWindowHost& host)
{
    const auto& all = host.registry().all();
    const QStringList titles = host.registry().titles();
    std::vector<DestinationState> out;
    out.reserve(static_cast<std::size_t>(all.size()));
    for (qsizetype i = 0; i < all.size(); ++i) {
        const auto& d = all[i];
        const auto status = host.sink_status(d.id);
        out.push_back({.id = d.id,
                       .output_id = d.output_id,
                       .name = titles[i],
                       .type = render::destination_kind_name(d.kind),
                       .target = target_name(host, d),
                       .on = d.enabled,
                       .ignore_live = d.ignore_live,
                       .state = state_of(host, d, status),
                       .problem = status.error});
    }
    return out;
}

QVariantList destination_size_rows(QSize canvas, const render::OutputView& view)
{
    QVariantList out;
    if (canvas.width() <= 0 || canvas.height() <= 0) {
        return out;
    }
    const auto row = [&out](QSize size) {
        out.push_back(QVariantMap{{QStringLiteral("w"), size.width()},
                                  {QStringLiteral("h"), size.height()}});
    };
    const QSize largest = render::part_send_size(canvas, view, 0);
    row(largest);
    for (const int h : {2160, 1440, 1080, 720, 540, 480, 360}) {
        if (h < largest.height()) {
            row(render::part_send_size(canvas, view, h));
        }
    }
    return out;
}

QVariantList display_rows(const render::OutputWindowHost& host)
{
    const auto open = host.open_screens();
    QVariantList out;
    for (const auto& s : render::DeviceCatalog::screens()) {
        out.push_back(QVariantMap{
            {QStringLiteral("key"), s.key},
            {QStringLiteral("label"), s.label},
            {QStringLiteral("assignedOutput"), open.value(s.key)}});
    }
    return out;
}

QVariantList virtual_camera_rows(const render::OutputWindowHost* host)
{
    const auto assigned = host != nullptr ? host->live_targets(render::DestinationKind::Vcam)
                                          : QHash<QString, QString>{};
    QVariantList out;
    for (const auto& info : render::list_virtual_camera_devices()) {
        out.push_back(QVariantMap{{QStringLiteral("key"), info.path},
                                  {QStringLiteral("label"), info.label},
                                  {QStringLiteral("assignedOutput"), assigned.value(info.path)}});
    }
    return out;
}

QVariantList blackmagic_device_rows(const render::OutputWindowHost* host)
{
    const auto assigned = host != nullptr ? host->live_targets(render::DestinationKind::Bmd)
                                          : QHash<QString, QString>{};
    QVariantList out;
    for (const auto& d : render::bmd_list_devices()) {
        out.push_back(QVariantMap{
            {QStringLiteral("key"), d.id},
            {QStringLiteral("label"), d.label},
            {QStringLiteral("supportsInternalKeying"), d.supports_internal_key},
            {QStringLiteral("supportsExternalKeying"), d.supports_external_key},
            {QStringLiteral("assignedOutput"), assigned.value(d.id)}});
    }
    return out;
}

QVariantList blackmagic_mode_rows(const QString& device_id)
{
    QVariantList out;
    for (const auto& mode : render::bmd_list_display_modes(device_id)) {
        out.push_back(QVariantMap{{QStringLiteral("key"), mode.key},
                                  {QStringLiteral("name"), mode.name},
                                  {QStringLiteral("canKey"), mode.can_key}});
    }
    return out;
}

QVariantMap ndi_runtime_row()
{
    const bool available = render::ndi_runtime_available();
    return {{QStringLiteral("available"), available},
            {QStringLiteral("version"), render::ndi_runtime_version()},
            {QStringLiteral("message"), available ? QString{} : render::ndi_missing_message()}};
}

QVariantMap bmd_runtime_row()
{
    const bool available = render::bmd_runtime_available();
    const bool no_device = available && render::bmd_list_devices().empty();
    return {{QStringLiteral("available"), available},
            {QStringLiteral("installed"),
             render::bmd_runtime_state() != render::BmdDriverState::Missing},
            {QStringLiteral("message"), !available  ? render::bmd_missing_message()
                                        : no_device ? render::bmd_no_device_message()
                                                    : QString{}}};
}

namespace {

/// The words of a name worth matching on: letters and digits, three or more.
QSet<QString> name_words(const QString& name)
{
    static const QRegularExpression word(QStringLiteral("[A-Za-z0-9]{3,}"));
    QSet<QString> out;
    for (auto it = word.globalMatch(name); it.hasNext();) {
        out.insert(it.next().captured().toLower());
    }
    return out;
}

}  // namespace

QVariantList sound_device_rows(const QString& screen_label, std::vector<audio::DeviceInfo> devices,
                               bool with_none)
{
    // A screen does not say which sound device is its own; one whose name
    // shares words with the screen's (its model, "HDMI") is likeliest.
    const QSet<QString> screen = name_words(screen_label);
    std::ranges::stable_sort(devices, std::ranges::greater{}, [&screen](const audio::DeviceInfo& d) {
        return name_words(QString::fromStdString(d.name)).intersect(screen).size();
    });
    QVariantList out;
    // "None": the view names it.
    if (with_none) {
        out.push_back(QVariantMap{{QStringLiteral("key"), QString()},
                                  {QStringLiteral("label"), QString()}});
    }
    for (const auto& d : devices) {
        out.push_back(QVariantMap{{QStringLiteral("key"), QString::fromStdString(d.id)},
                                  {QStringLiteral("label"), QString::fromStdString(d.name)}});
    }
    return out;
}

QVariantMap sound_layout_row(const audio::SoundLayout& layout)
{
    return {{QStringLiteral("first"), layout.first_channel},
            {QStringLiteral("channels"), layout.channels},
            {QStringLiteral("mono"), layout.mono},
            {QStringLiteral("delayMs"), layout.delay_ms}};
}

std::optional<audio::SoundLayout> sound_layout_from(const QVariantMap& changes,
                                                    audio::SoundLayout base)
{
    const auto number = [&changes](const char* key, int& into) {
        const QVariant v = changes.value(QLatin1String(key));
        if (!v.isValid()) {
            return true;
        }
        bool ok = false;
        into = v.toInt(&ok);
        return ok;
    };
    if (!number("first", base.first_channel) || !number("channels", base.channels)
        || !number("delayMs", base.delay_ms)) {
        return std::nullopt;
    }
    if (const QVariant mono = changes.value(QStringLiteral("mono")); mono.isValid()) {
        if (mono.typeId() != QMetaType::Bool) {
            return std::nullopt;
        }
        base.mono = mono.toBool();
    }
    return base.normalized();
}

QVariantMap output_part_row(const render::OutputPart& part)
{
    const render::GridPart grid = part.grid.normalized();
    const render::CanvasRegion cell = grid.view().region;
    const render::OutputView view = part.view();
    return {{QStringLiteral("shows"), QString::fromUtf8(render::part_shown_name(part.shown))},
            {QStringLiteral("columns"), grid.columns},
            {QStringLiteral("rows"), grid.rows},
            {QStringLiteral("column"), grid.column},
            {QStringLiteral("row"), grid.row},
            {QStringLiteral("overlapX"), grid.overlap_x},
            {QStringLiteral("overlapY"), grid.overlap_y},
            {QStringLiteral("maxOverlapX"), render::GridPart::max_overlap(grid.columns)},
            {QStringLiteral("maxOverlapY"), render::GridPart::max_overlap(grid.rows)},
            {QStringLiteral("cellWidth"), cell.right - cell.left},
            {QStringLiteral("cellHeight"), cell.bottom - cell.top},
            {QStringLiteral("softEdges"), grid.soft_edges},
            {QStringLiteral("x"), view.region.left},
            {QStringLiteral("y"), view.region.top},
            {QStringLiteral("width"), view.region.right - view.region.left},
            {QStringLiteral("height"), view.region.bottom - view.region.top},
            {QStringLiteral("softLeft"), view.blend.left},
            {QStringLiteral("softRight"), view.blend.right},
            {QStringLiteral("softTop"), view.blend.top},
            {QStringLiteral("softBottom"), view.blend.bottom}};
}

namespace {

/// One axis of a part placed by hand.
struct PartAxis {
    double from = 0.0;
    double size = 1.0;
    double soft_near = 0.0;
    double soft_far = 0.0;

    [[nodiscard]] double to() const { return std::min(1.0, from + size); }
};

}  // namespace

std::optional<render::OutputPart> output_part_from(const QVariantMap& changes, render::OutputPart base)
{
    bool ok = true;
    // ``into`` as ``changes`` gives it: whether they do.
    const auto number = [&](const char* key, double& into) {
        const QVariant v = changes.value(QLatin1String(key));
        if (!v.isValid()) {
            return false;
        }
        bool is_number = false;
        const double n = v.toDouble(&is_number);
        if (!is_number || !std::isfinite(n)) {
            ok = false;
            return false;
        }
        into = n;
        return true;
    };
    const auto whole = [&](const char* key, int& into) {
        double n = into;
        if (number(key, n)) {
            into = util::int_from(n).value_or(into);
        }
    };

    if (const QVariant v = changes.value(QStringLiteral("shows")); v.isValid()) {
        const auto shown = render::part_shown_from_name(v.toString().toStdString());
        if (!shown) {
            return std::nullopt;
        }
        base.custom = base.view();
        base.shown = *shown;
    }

    whole("columns", base.grid.columns);
    whole("rows", base.grid.rows);
    whole("column", base.grid.column);
    whole("row", base.grid.row);
    number("overlapX", base.grid.overlap_x);
    number("overlapY", base.grid.overlap_y);
    if (const QVariant soft = changes.value(QStringLiteral("softEdges")); soft.isValid()) {
        ok = ok && soft.typeId() == QMetaType::Bool;
        base.grid.soft_edges = soft.toBool();
    }

    render::CanvasRegion& region = base.custom.region;
    render::EdgeBlend& blend = base.custom.blend;
    PartAxis x{region.left, region.right - region.left, blend.left, blend.right};
    PartAxis y{region.top, region.bottom - region.top, blend.top, blend.bottom};
    // Whether ``changes`` place ``axis``, then brought into range: its size
    // first, its start moved to fit that, then its soft edges.
    const auto place = [&](PartAxis& axis, double smallest, const char* from, const char* size,
                           const char* soft_near, const char* soft_far) {
        const bool moved = number(from, axis.from);
        const bool sized = number(size, axis.size);
        const bool near_given = number(soft_near, axis.soft_near);
        const bool far_given = number(soft_far, axis.soft_far);
        // One as long as the output has nowhere to move to: it is cut.
        if (moved && !sized && axis.size >= 1.0 && axis.from > 0.0 && axis.from < 1.0) {
            axis.size = 1.0 - axis.from;
        }
        axis.size = std::clamp(axis.size, smallest, 1.0);
        axis.from = std::clamp(axis.from, 0.0, 1.0 - axis.size);
        // A soft edge given alone stops at the other.
        const bool keep_far = near_given && !far_given;
        double& kept = keep_far ? axis.soft_far : axis.soft_near;
        double& other = keep_far ? axis.soft_near : axis.soft_far;
        kept = std::clamp(kept, 0.0, axis.size);
        other = std::clamp(other, 0.0, axis.size - kept);
        return moved || sized || near_given || far_given;
    };
    const bool placed_x = place(x, 1.0 / geom::k_max_canvas.width, "x", "width", "softLeft", "softRight");
    const bool placed_y = place(y, 1.0 / geom::k_max_canvas.height, "y", "height", "softTop", "softBottom");
    if (!ok) {
        return std::nullopt;
    }
    if (placed_x || placed_y) {
        region = {.left = x.from, .top = y.from, .right = x.to(), .bottom = y.to()};
        blend.left = x.soft_near;
        blend.right = x.soft_far;
        blend.top = y.soft_near;
        blend.bottom = y.soft_far;
    }
    return base.normalized();
}

QVariantList sound_channel_rows(int device_channels)
{
    // Not known until its device opens: as many as most interfaces have.
    const int count = device_channels > 0 ? device_channels : 8;
    QVariantList out;
    const auto row = [&out](int first, int channels, const QString& label) {
        out.push_back(QVariantMap{
            {QStringLiteral("key"), QStringLiteral("%1:%2").arg(first).arg(channels)},
            {QStringLiteral("first"), first},
            {QStringLiteral("channels"), channels},
            {QStringLiteral("label"), label}});
    };
    for (int first = 0; first == 0 || first + 2 <= count; first += 2) {
        row(first, 2,
            QCoreApplication::translate("DestinationRows", "Channels %1–%2").arg(first + 1).arg(first + 2));
    }
    for (int first = 0; first < count; ++first) {
        row(first, 1, QCoreApplication::translate("DestinationRows", "Channel %1").arg(first + 1));
    }
    return out;
}

}  // namespace seventhslide::app
