#include <seventhslide/render/destination_registry.hpp>

#include <seventhslide/json/read.hpp>
#include <seventhslide/render/device_catalog.hpp>
#include <seventhslide/render/ndi_output.hpp>
#include <seventhslide/stream/encoder_catalog.hpp>
#include <seventhslide/util/find.hpp>

#include <QDir>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>
#include <optional>
#include <utility>

namespace seventhslide::render {
namespace {

[[nodiscard]] QString unique_destination_title(DestinationKind kind,
                                               const QStringList& taken_titles)
{
    const QString base = QString::fromUtf8(destination_kind_info(kind).title);
    for (int n = 1;; ++n) {
        const QString candidate = QStringLiteral("%1 %2").arg(base).arg(n);
        if (!taken_titles.contains(candidate, Qt::CaseInsensitive)) {
            return candidate;
        }
    }
}

/// ``name`` with the next number not ``taken``: "Wall 2" after "Wall" or
/// "Wall 1".
template <class Taken>
[[nodiscard]] QString next_name(const QString& name, const Taken& taken)
{
    static const QRegularExpression numbered(QStringLiteral("^(.+) (\\d{1,4})$"));
    const auto match = numbered.match(name);
    const QString base = match.hasMatch() ? match.captured(1) : name;
    for (int n = match.hasMatch() ? match.captured(2).toInt() + 1 : 2;; ++n) {
        const QString candidate = QStringLiteral("%1 %2").arg(base).arg(n);
        if (!taken(candidate)) {
            return candidate;
        }
    }
}

[[nodiscard]] nlohmann::json stream_record(const stream::StreamSettings& s)
{
    switch (s.kind) {
    case stream::StreamKind::Srt:
        break;
    case stream::StreamKind::Rtmp:
        return {{"server", s.server}, {"stream_key", s.stream_key}, {"bitrate_kbps", s.bitrate_kbps}};
    case stream::StreamKind::Recording:
        return {
            {"folder", s.folder},
            {"file_name", s.file_name},
            {"format", std::string(stream::format_name(s.format))},
            {"codec", std::string(stream::codec_name(s.codec))},
            {"bitrate_kbps", s.bitrate_kbps},
        };
    }
    return {
        {"mode", std::string(stream::mode_name(s.mode))},
        {"host", s.host},
        {"port", s.port},
        {"preset", std::string(stream::preset_name(s.preset))},
        {"codec", std::string(stream::codec_name(s.codec))},
        {"bitrate_kbps", s.bitrate_kbps},
        {"passphrase", s.passphrase},
    };
}

/// A part missing or not understood is read as a new destination has it.
[[nodiscard]] stream::StreamSettings stream_from_record(stream::StreamKind kind,
                                                        const nlohmann::json& o)
{
    auto s = stream::new_stream(kind);
    s.server = json::str_or(o, "server");
    s.stream_key = json::str_or(o, "stream_key");
    s.folder = json::str_or(o, "folder");
    s.file_name = json::str_or(o, "file_name", s.file_name);
    s.format = stream::format_from_name(json::str_or(o, "format")).value_or(s.format);
    s.mode = stream::mode_from_name(json::str_or(o, "mode")).value_or(s.mode);
    s.host = json::str_or(o, "host");
    s.port = json::int_or(o, "port", s.port);
    s.preset = stream::preset_from_name(json::str_or(o, "preset")).value_or(s.preset);
    s.codec = stream::codec_from_name(json::str_or(o, "codec")).value_or(s.codec);
    s.bitrate_kbps = json::int_or(o, "bitrate_kbps", 0);
    s.passphrase = json::str_or(o, "passphrase");
    return s;
}

[[nodiscard]] nlohmann::json region_record(const CanvasRegion& r)
{
    return {{"left", r.left}, {"top", r.top}, {"right", r.right}, {"bottom", r.bottom}};
}

/// The region ``record`` keeps. An edge missing is where all of the canvas
/// has it, so ``{"right": 0.5}`` is the left half; none at all is the whole
/// canvas. Nullopt for a record that is not an object, an edge that is not a
/// number, or a region not ``valid``.
[[nodiscard]] std::optional<CanvasRegion> region_from_record(const nlohmann::json& record)
{
    if (!record.is_object()) {
        return std::nullopt;
    }
    for (const char* key : {"left", "top", "right", "bottom"}) {
        if (const nlohmann::json* edge = json::find(record, key);
            edge != nullptr && !edge->is_number()) {
            return std::nullopt;
        }
    }
    const CanvasRegion all;
    const CanvasRegion r{.left = json::num_or(record, "left", all.left),
                         .top = json::num_or(record, "top", all.top),
                         .right = json::num_or(record, "right", all.right),
                         .bottom = json::num_or(record, "bottom", all.bottom)};
    if (!r.valid()) {
        return std::nullopt;
    }
    return r;
}

[[nodiscard]] nlohmann::json blend_record(const EdgeBlend& b)
{
    return {{"left", b.left},
            {"right", b.right},
            {"top", b.top},
            {"bottom", b.bottom},
            {"gamma", b.gamma}};
}

/// A width missing is none; a blend not ``valid_for`` ``region`` is none at
/// all.
[[nodiscard]] EdgeBlend blend_from_record(const nlohmann::json& o, const CanvasRegion& region)
{
    const EdgeBlend none;
    const EdgeBlend b{.left = json::num_or(o, "left", none.left),
                      .right = json::num_or(o, "right", none.right),
                      .top = json::num_or(o, "top", none.top),
                      .bottom = json::num_or(o, "bottom", none.bottom),
                      .gamma = json::num_or(o, "gamma", none.gamma)};
    return b.valid_for(region) ? b : none;
}

[[nodiscard]] nlohmann::json grid_record(const GridPart& g)
{
    return {{"columns", g.columns},     {"rows", g.rows},
            {"column", g.column},       {"row", g.row},
            {"overlap_x", g.overlap_x}, {"overlap_y", g.overlap_y},
            {"soft_edges", g.soft_edges}};
}

/// A setting missing is the default's; brought into range.
[[nodiscard]] GridPart grid_from_record(const nlohmann::json& o)
{
    const GridPart plain;
    const GridPart g{.columns = json::int_or(o, "columns", plain.columns),
                     .rows = json::int_or(o, "rows", plain.rows),
                     .column = json::int_or(o, "column", plain.column),
                     .row = json::int_or(o, "row", plain.row),
                     .overlap_x = json::num_or(o, "overlap_x", plain.overlap_x),
                     .overlap_y = json::num_or(o, "overlap_y", plain.overlap_y),
                     .soft_edges = json::bool_or(o, "soft_edges", plain.soft_edges)};
    return g.normalized();
}

/// The part destination record ``o`` keeps. A region or soft edge that cannot
/// be is none, never one nobody chose: a soft edge kept with a region that
/// cannot be goes with it. One with a region that does not say how it was
/// chosen is ``Custom``.
[[nodiscard]] OutputPart part_from_record(const nlohmann::json& o)
{
    OutputPart part;
    part.shown = part_shown_from_name(json::str_or(o, "shows")).value_or(PartShown::All);
    part.grid = grid_from_record(json::object_or_empty(o, "grid"));
    if (part.shown == PartShown::Grid) {
        return part;
    }
    const nlohmann::json* stored = json::find(o, "region");
    if (const auto region =
            stored != nullptr ? region_from_record(*stored) : std::optional(CanvasRegion{})) {
        part.custom = {.region = *region,
                       .blend = blend_from_record(json::object_or_empty(o, "blend"), *region)};
    }
    if (part.custom != OutputView{}) {
        part.shown = PartShown::Custom;
    }
    return part;
}

/// Written only when it is not the default stereo on time.
[[nodiscard]] nlohmann::json sound_record(const audio::SoundLayout& l)
{
    return {{"first", l.first_channel}, {"channels", l.channels}, {"mono", l.mono},
            {"delay_ms", l.delay_ms}};
}

/// A part missing is the default's; brought into range.
[[nodiscard]] audio::SoundLayout sound_from_record(const nlohmann::json& o)
{
    const audio::SoundLayout plain;
    audio::SoundLayout l;
    l.first_channel = json::int_or(o, "first", plain.first_channel);
    l.channels = json::int_or(o, "channels", plain.channels);
    l.mono = json::bool_or(o, "mono", plain.mono);
    l.delay_ms = json::int_or(o, "delay_ms", plain.delay_ms);
    return l.normalized();
}

/// The text ``key`` holds in ``o``; empty when it holds none.
[[nodiscard]] QString text_of(const nlohmann::json& o, const char* key)
{
    return QString::fromStdString(json::str_or(o, key));
}

}  // namespace

Destination* DestinationRegistry::find(const QString& dest_id)
{
    return util::find_by(destinations_, dest_id, &Destination::id);
}

const Destination* DestinationRegistry::find(const QString& dest_id) const
{
    return util::find_by(destinations_, dest_id, &Destination::id);
}

bool DestinationRegistry::set_output_names(QHash<QString, QString> names_by_id)
{
    if (names_by_id == output_names_) {
        return false;
    }
    output_names_ = std::move(names_by_id);
    return true;
}

QString DestinationRegistry::output_label(const QString& output_id) const
{
    return output_names_.value(output_id, output_id);
}

Destination& DestinationRegistry::add(const QString& output_id, DestinationKind kind)
{
    Destination d;
    d.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    d.output_id = output_id;
    d.kind = kind;
    // A new window opens in its output's shape, and keeps it.
    d.keep_aspect = kind == DestinationKind::Window;
    // A sound device is its output's sound, with no picture.
    d.video = destination_kind_info(kind).picture;
    if (const auto stream = destination_kind_info(kind).stream) {
        d.stream = stream::new_stream(*stream);
    }
    choose_target(d);
    destinations_.push_back(std::move(d));
    // What the list calls it: last there, it is numbered past every title
    // shown, a stored name or not.
    destinations_.back().name = titles().back();
    return destinations_.back();
}

Destination* DestinationRegistry::duplicate(const QString& dest_id)
{
    const Destination* source = std::as_const(*this).find(dest_id);
    if (source == nullptr) {
        return nullptr;
    }
    Destination copy = *source;
    copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    copy.enabled = false;
    const QStringList shown = titles();
    copy.name = next_name(shown[source - destinations_.constData()], [&](const QString& title) {
        for (qsizetype i = 0; i < shown.size(); ++i) {
            if (destinations_[i].output_id == copy.output_id
                && shown[i].compare(title, Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
        return false;
    });
    copy.audio_device.clear();
    // A key takes one stream.
    copy.stream.stream_key.clear();
    if (destination_kind_is_source(copy.kind)) {
        copy.target_key = copy.target_key.isEmpty()
                              ? unused_source_name(copy.kind, copy.output_id)
                              : next_name(copy.target_key, [&](const QString& name) {
                                    return source_name_taken(copy.kind, name, {});
                                });
    } else if (copy.kind == DestinationKind::Srt && copy.stream.mode == stream::SrtMode::Listener) {
        copy.stream.port = unused_srt_port();
        copy.target_key = QString::fromStdString(stream::address_text(copy.stream));
    }
    destinations_.push_back(std::move(copy));
    return &destinations_.back();
}

void DestinationRegistry::choose_target(Destination& dest)
{
    switch (dest.kind) {
    case DestinationKind::Display:
        DeviceCatalog::apply_screen(dest, unused_screen());
        break;
    case DestinationKind::Vcam:
        dest.target_key = unused_camera_key(claimed_targets(dest.kind, true));
        dest.label = DeviceCatalog::camera_label(dest.target_key);
        break;
    case DestinationKind::Ndi:
    case DestinationKind::Syphon:
        dest.target_key = unused_source_name(dest.kind, dest.output_id);
        break;
    case DestinationKind::Bmd:
        // mode_key stays empty: the sink picks the card's usual 1080p mode
        // until the operator chooses one.
        dest.target_key = unused_bmd_device(claimed_targets(dest.kind, true));
        dest.label = DeviceCatalog::bmd_device_label(dest.target_key);
        break;
    case DestinationKind::Srt:
        // Waiting for a receiver, the simplest to point one at: H.265 where
        // this computer can encode it. This runs on the window's thread, so
        // it does not try the encoders itself (the output editor has them
        // tried on a worker when it opens); until they are known, H.264.
        dest.stream.port = unused_srt_port();
        if (const auto h265 = stream::known_encoders(stream::VideoCodec::H265); !h265 || h265->empty()) {
            dest.stream.codec = stream::VideoCodec::H264;
        }
        dest.target_key = QString::fromStdString(stream::address_text(dest.stream));
        break;
    case DestinationKind::Rtmp:
        // The operator's to give.
        break;
    case DestinationKind::Record: {
        // Where videos go, on a system that has such a folder.
        const QString movies = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
        dest.stream.folder = (QDir(movies).exists() ? movies : QDir::homePath()).toStdString();
        dest.target_key = QString::fromStdString(stream::address_text(dest.stream));
        break;
    }
    case DestinationKind::Window:
        // No target: any number of windows can be open, and the first opens
        // where the host puts a new one (its bounds empty).
        break;
    case DestinationKind::Audio:
        // Listing the sound devices asks the sound system, which this does
        // not do on the window's thread: the host picks one from those its
        // watch last saw (OutputWindowHost::add_destination).
        break;
    }
}

void DestinationRegistry::move_to_unused(Destination& dest) const
{
    const QSet<QString> claimed = claimed_targets(dest.kind, false);
    if (dest.kind == DestinationKind::Display) {
        // With none unused, ``unused_screen`` gives one that is claimed.
        if (const QScreen* screen = unused_screen();
            screen != nullptr && !claimed.contains(DeviceCatalog::screen_key(screen))) {
            DeviceCatalog::apply_screen(dest, screen);
        }
    } else if (dest.kind == DestinationKind::Vcam) {
        if (const QString key = unused_camera_key(claimed); !key.isEmpty()) {
            dest.target_key = key;
            dest.label = DeviceCatalog::camera_label(key);
        }
    } else if (dest.kind == DestinationKind::Bmd) {
        // The video mode is kept: a card without it picks its own.
        if (const QString key = unused_bmd_device(claimed); !key.isEmpty()) {
            dest.target_key = key;
            dest.label = DeviceCatalog::bmd_device_label(key);
        }
    }
}

void DestinationRegistry::remove(const QString& dest_id)
{
    destinations_.removeIf([&](const Destination& d) { return d.id == dest_id; });
}

bool DestinationRegistry::move(const QString& dest_id, int step)
{
    if (step == 0) {
        return false;
    }
    const int dir = step < 0 ? -1 : 1;
    for (int i = 0; i < destinations_.size(); ++i) {
        if (destinations_[i].id != dest_id) {
            continue;
        }
        // Other outputs' destinations share the list; step over them.
        for (int j = i + dir; j >= 0 && j < destinations_.size(); j += dir) {
            if (destinations_[j].output_id == destinations_[i].output_id) {
                std::swap(destinations_[i], destinations_[j]);
                return true;
            }
        }
        return false;
    }
    return false;
}

QStringList DestinationRegistry::remove_output(const QString& output_id)
{
    QStringList removed;
    for (const auto& d : destinations_) {
        if (d.output_id == output_id) {
            removed.push_back(d.id);
        }
    }
    destinations_.removeIf([&](const Destination& d) { return d.output_id == output_id; });
    return removed;
}

QStringList DestinationRegistry::others_on_target(DestinationKind kind,
                                                  const QString& target_key,
                                                  const QString& keep_id) const
{
    QStringList out;
    // An RTMP server takes any number of streams, each with its key, and each
    // recording has a file of its own.
    if (target_key.isEmpty() || kind == DestinationKind::Rtmp || kind == DestinationKind::Record) {
        return out;
    }
    for (const auto& d : destinations_) {
        if (d.id != keep_id && d.enabled && d.kind == kind && d.target_key == target_key) {
            out.push_back(d.id);
        }
    }
    return out;
}

QString DestinationRegistry::conflict_output(const Destination& d) const
{
    const QStringList others = others_on_target(d.kind, d.target_key, d.id);
    return others.isEmpty() ? QString() : find(others.front())->output_id;
}

QStringList DestinationRegistry::titles() const
{
    QHash<QString, QStringList> claimed;
    for (const auto& d : destinations_) {
        if (!DeviceCatalog::opaque_name(d.name)) {
            claimed[d.output_id].push_back(d.name);
        }
    }
    QStringList out;
    out.reserve(destinations_.size());
    for (const auto& d : destinations_) {
        QString title = d.name;
        if (DeviceCatalog::opaque_name(title)) {
            title = unique_destination_title(d.kind, claimed.value(d.output_id));
            claimed[d.output_id].push_back(title);
        }
        out.push_back(title);
    }
    return out;
}

QSet<QString> DestinationRegistry::claimed_targets(DestinationKind kind, bool enabled_only) const
{
    QSet<QString> claimed;
    for (const auto& d : destinations_) {
        if (d.kind == kind && !d.target_key.isEmpty() && (d.enabled || !enabled_only)) {
            claimed.insert(d.target_key);
        }
        if (kind == DestinationKind::Audio && !d.audio_device.isEmpty()) {
            claimed.insert(d.audio_device);
        }
    }
    return claimed;
}

QScreen* DestinationRegistry::unused_screen() const
{
    // One switched off has its screen too, for when it is on again.
    const QSet<QString> claimed = claimed_targets(DestinationKind::Display, false);
    // A screen the operator is not on first: an output opened over the
    // operator's own window hides what they work in.
    QList<QScreen*> screens = QGuiApplication::screens();
    if (QScreen* own = DeviceCatalog::operator_screen(); own != nullptr && screens.removeOne(own)) {
        screens.push_back(own);
    }
    for (QScreen* s : screens) {
        if (!claimed.contains(DeviceCatalog::screen_key(s))) {
            return s;
        }
    }
    return DeviceCatalog::audience_screen();
}

QString DestinationRegistry::unused_camera_key(const QSet<QString>& claimed)
{
    QString fallback;
    for (const auto& info : list_virtual_camera_devices()) {
        if (claimed.contains(info.path)) {
            continue;
        }
        if (info.card.contains(QLatin1String("SeventhSlide"), Qt::CaseInsensitive)) {
            return info.path;
        }
        if (fallback.isEmpty()) {
            fallback = info.path;
        }
    }
    return fallback;
}

QString DestinationRegistry::unused_source_name(DestinationKind kind,
                                                const QString& output_id) const
{
    const QString output = output_label(output_id);
    QString base = kind == DestinationKind::Ndi ? ndi_default_source_name(output)
                                                : clean_source_name(kind, output);
    if (base.isEmpty()) {
        base = QStringLiteral("Output");
    }
    QString name = base;
    for (int n = 2; source_name_taken(kind, name, {}); ++n) {
        name = QStringLiteral("%1 %2").arg(base).arg(n);
    }
    return name;
}

QString DestinationRegistry::unused_bmd_device(const QSet<QString>& claimed)
{
    for (const auto& info : bmd_list_devices()) {
        if (!claimed.contains(info.id)) {
            return info.id;
        }
    }
    return {};
}

int DestinationRegistry::unused_srt_port() const
{
    QSet<int> claimed;
    for (const auto& d : destinations_) {
        if (d.kind == DestinationKind::Srt) {
            claimed.insert(d.stream.port);
        }
    }
    int port = stream::k_default_port;
    while (claimed.contains(port)) {
        ++port;
    }
    return port;
}

bool DestinationRegistry::source_name_taken(DestinationKind kind, const QString& name,
                                            const QString& dest_id) const
{
    return std::ranges::any_of(destinations_, [&](const Destination& other) {
        return other.id != dest_id && other.kind == kind
               && other.target_key.compare(name, Qt::CaseInsensitive) == 0;
    });
}

nlohmann::json DestinationRegistry::records() const
{
    auto arr = nlohmann::json::array();
    for (const auto& d : destinations_) {
        nlohmann::json o = {
            {"id", d.id.toStdString()},
            {"output", d.output_id.toStdString()},
            {"type", destination_kind_name(d.kind).toStdString()},
            {"enabled", d.enabled},
            {"ignore_live", d.ignore_live},
            {"key", d.target_key.toStdString()},
            {"name", d.name.toStdString()},
            {"label", d.label.toStdString()},
            {"bounds", d.bounds.toStdString()},
            {"mode", d.mode_key.toStdString()},
            {"alpha", d.alpha},
            {"external_key", d.external_key},
            {"premultiplied", d.premultiplied},
            {"audio", d.audio},
            {"audio_device", d.audio_device.toStdString()},
            {"max_height", d.max_height},
            {"video", d.video},
            {"keep_aspect", d.keep_aspect},
        };
        if (destination_kind_info(d.kind).stream) {
            o["stream"] = stream_record(d.stream);
        }
        // Only when set, as the part of the output below.
        if (d.frame_rate != k_default_frame_rate) {
            o["frame_rate"] = d.frame_rate;
        }
        // Only when set: a destination showing all of its output upright has none.
        if (d.part.shown != PartShown::All) {
            o["shows"] = std::string(part_shown_name(d.part.shown));
        }
        if (d.part.grid != GridPart{}) {
            o["grid"] = grid_record(d.part.grid);
        }
        // What a grid comes to as well, for a build that knows no grid (a
        // signage machine not updated yet).
        const OutputView view = d.part.view();
        if (view.region != CanvasRegion{}) {
            o["region"] = region_record(view.region);
        }
        if (view.blend != EdgeBlend{}) {
            o["blend"] = blend_record(view.blend);
        }
        if (d.rotation != 0) {
            o["rotation"] = d.rotation;
        }
        if (destination_kind_has_sound_device(d.kind) && d.sound != audio::SoundLayout{}) {
            o["sound"] = sound_record(d.sound);
        }
        arr.push_back(std::move(o));
    }
    return arr;
}

void DestinationRegistry::replace(const nlohmann::json& records)
{
    destinations_.clear();
    if (!records.is_array()) {
        return;
    }
    for (const auto& o : records) {
        if (!o.is_object()) {
            continue;
        }
        const QString output_id = text_of(o, "output");
        if (output_id.isEmpty()) {
            continue;
        }
        const QString type = text_of(o, "type");
        const auto kind = destination_kind_from_name(type);
        if (!kind) {
            qWarning("SeventhSlide: skipping an output destination of unknown type \"%s\"",
                     qUtf8Printable(type));
            continue;
        }
        Destination d;
        d.output_id = output_id;
        d.kind = *kind;
        d.id = text_of(o, "id");
        if (d.id.isEmpty()) {
            qWarning("SeventhSlide: skipping an output destination with no id");
            continue;
        }
        d.enabled = json::bool_or(o, "enabled", true);
        d.ignore_live = json::bool_or(o, "ignore_live", false);
        d.target_key = text_of(o, "key");
        d.name = text_of(o, "name");
        d.label = text_of(o, "label");
        d.bounds = text_of(o, "bounds");
        // An empty mode means "let the card pick".
        d.mode_key = text_of(o, "mode");
        d.alpha = json::bool_or(o, "alpha", false);
        d.external_key = d.kind == DestinationKind::Bmd && json::bool_or(o, "external_key", false);
        d.premultiplied = json::bool_or(o, "premultiplied", true);
        d.audio = json::bool_or(o, "audio", true);
        d.audio_device = text_of(o, "audio_device");
        // No height limit: as the output is.
        d.max_height = std::max(0, json::int_or(o, "max_height", 0));
        d.video = json::bool_or(o, "video", true);
        d.keep_aspect = d.kind == DestinationKind::Window && json::bool_or(o, "keep_aspect", false);
        d.frame_rate = kept_frame_rate(json::num_or(o, "frame_rate", k_default_frame_rate));
        if (!is_frame_rate(d.frame_rate)) {
            d.frame_rate = k_default_frame_rate;
        }
        if (!destination_kind_info(d.kind).sizable) {
            d.max_height = 0;
            d.frame_rate = k_default_frame_rate;
        }
        // Only NDI chooses: a sound device never has a picture, the rest
        // always do.
        if (!destination_kind_info(d.kind).picture) {
            d.video = false;
        } else if (!destination_kind_info(d.kind).sound_alone) {
            d.video = true;
        }
        if (!d.video) {
            d.audio = true;
        }
        d.part = part_from_record(o);
        if (const int rotation = json::int_or(o, "rotation", 0);
            is_view_rotation(rotation) && destination_kind_info(d.kind).picture) {
            d.rotation = rotation;
        }
        if (destination_kind_has_sound_device(d.kind)) {
            d.sound = sound_from_record(json::object_or_empty(o, "sound"));
        }
        if (const auto stream = destination_kind_info(d.kind).stream) {
            d.stream = stream_from_record(*stream, json::object_or_empty(o, "stream"));
            d.target_key = QString::fromStdString(stream::address_text(d.stream));
        }
        destinations_.push_back(std::move(d));
    }
    const QStringList shown = titles();
    for (qsizetype i = 0; i < shown.size(); ++i) {
        destinations_[i].name = shown[i];
    }
}

}  // namespace seventhslide::render
