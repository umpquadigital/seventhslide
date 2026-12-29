#include <seventhslide/render/destination.hpp>

#include <seventhslide/audio/pipewire_source.hpp>

#include <seventhslide/render/bmd_runtime.hpp>
#include <seventhslide/render/ndi_output.hpp>
#include <seventhslide/render/ndi_runtime.hpp>
#include <seventhslide/render/syphon_output.hpp>
#include <seventhslide/render/virtual_camera.hpp>
#include <seventhslide/stream/encoder_catalog.hpp>

#include <QStringList>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cstddef>

namespace seventhslide::render {
namespace {

/// In ``DestinationKind`` order.
constexpr std::array<DestinationKindInfo, 10> k_kinds{{
    {DestinationKind::Display, "display", "Display", true, true, true, false},
    {DestinationKind::Ndi, "ndi", "NDI", false, true, true, true},
    {DestinationKind::Bmd, "bmd", "Blackmagic", false, true, false, false},
    {DestinationKind::Vcam, "vcam", "Virtual camera", false, true, true, false},
    {DestinationKind::Srt, "srt", "SRT", false, true, true, false, stream::StreamKind::Srt},
    {DestinationKind::Rtmp, "rtmp", "RTMP", false, true, true, false, stream::StreamKind::Rtmp},
    {DestinationKind::Record, "record", "Recording", false, true, true, false,
     stream::StreamKind::Recording},
    {DestinationKind::Window, "window", "Window", true, true, true, false},
    {DestinationKind::Audio, "audio", "Sound device", false, false, false, false},
    {DestinationKind::Syphon, "syphon", "Syphon", false, true, true, false},
}};

}  // namespace

const DestinationKindInfo& destination_kind_info(DestinationKind kind)
{
    const auto& info = k_kinds[static_cast<std::size_t>(kind)];
    Q_ASSERT(info.kind == kind);
    return info;
}

QString destination_kind_name(DestinationKind kind)
{
    return QString::fromUtf8(destination_kind_info(kind).name);
}

std::optional<DestinationKind> destination_kind_from_name(const QString& name)
{
    for (const auto& info : k_kinds) {
        if (name == QLatin1String(info.name)) {
            return info.kind;
        }
    }
    return std::nullopt;
}

bool destination_kind_has_sound_device(DestinationKind kind)
{
    return kind == DestinationKind::Audio || destination_kind_info(kind).windowed;
}

bool destination_kind_available(DestinationKind kind)
{
    switch (kind) {
    case DestinationKind::Ndi:
        return ndi_runtime_available();
    case DestinationKind::Bmd:
        return bmd_runtime_available();
    case DestinationKind::Vcam:
        return virtual_camera_implemented();
    case DestinationKind::Srt:
        return stream::srt_supported();
    case DestinationKind::Rtmp:
        return stream::rtmp_supported();
    case DestinationKind::Syphon:
        return syphon_implemented();
    case DestinationKind::Display:
    case DestinationKind::Record:
    case DestinationKind::Window:
    case DestinationKind::Audio:
        break;
    }
    return true;
}

bool destination_kind_built(DestinationKind kind)
{
    switch (kind) {
    case DestinationKind::Vcam:
        return virtual_camera_implemented();
    case DestinationKind::Syphon:
        return syphon_implemented();
    default:
        return true;
    }
}

QSize destination_send_size(QSize full, int max_height)
{
    if (full.isEmpty() || max_height <= 0 || max_height >= full.height()) {
        return full;
    }
    // Even, as video wants, and never under 2: the width to the nearest even
    // number in the full shape.
    const int h = std::max(2, max_height & ~1);
    const qint64 halves = (static_cast<qint64>(full.width()) * h + full.height())
                          / (2 * static_cast<qint64>(full.height()));
    return {std::max(2, static_cast<int>(2 * halves)), h};
}

QSize part_send_size(QSize canvas, const OutputView& view, int max_height)
{
    const PixelRect piece = region_pixels(canvas.width(), canvas.height(), view.region);
    // Both as they are sent.
    const auto sent = [&](QSize size) { return view.on_side() ? size.transposed() : size; };
    const QSize full = sent(canvas);
    const QSize part = sent(QSize(piece.width, piece.height));
    QSize size = destination_send_size(part, max_height);
    if (size.width() % 2 != 0 && part.width() < full.width()) {
        size.rwidth() += 1;
    }
    if (size.height() % 2 != 0 && part.height() < full.height()) {
        size.rheight() += 1;
    }
    return size;
}

OutputView Destination::view() const noexcept
{
    OutputView out = part.view();
    out.rotation = rotation;
    return out;
}

QString bounds_text(QRect r)
{
    return QStringLiteral("%1,%2,%3,%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
}

QRect desktop_window_geometry(const QString& bounds, QSize canvas, const QList<QRect>& screens,
                              QRect home)
{
    const QStringList parts = bounds.split(QLatin1Char(','));
    if (parts.size() == 4) {
        bool ok[4] = {};
        const QRect kept(parts[0].trimmed().toInt(&ok[0]), parts[1].trimmed().toInt(&ok[1]),
                         parts[2].trimmed().toInt(&ok[2]), parts[3].trimmed().toInt(&ok[3]));
        // Enough on a screen to take hold of: its top (where the title bar
        // is) and some of its width. The screen showing most of that is the
        // one it opens on.
        const QRect top(kept.x(), kept.y(), kept.width(), std::min(kept.height(), 40));
        const QRect* on = nullptr;
        int most = 0;
        for (const QRect& screen : screens) {
            const QRect seen = screen.intersected(top);
            if (seen.width() >= 80 && seen.height() >= std::min(top.height(), 20)
                && seen.width() * seen.height() > most) {
                most = seen.width() * seen.height();
                on = &screen;
            }
        }
        if (ok[0] && ok[1] && ok[2] && ok[3] && kept.width() > 0 && kept.height() > 0
            && on != nullptr) {
            // No larger than that screen (left on a larger one), so its
            // edges are there to size it by.
            return {kept.topLeft(),
                    QSize(std::min(kept.width(), on->width()), std::min(kept.height(), on->height()))};
        }
    }
    if (canvas.width() <= 0 || canvas.height() <= 0) {
        canvas = QSize(1920, 1080);
    }
    if (home.isEmpty()) {
        home = QRect(0, 0, 1920, 1080);
    }
    int w = std::min(960, std::max(160, home.width() / 2));
    int h = static_cast<int>(static_cast<qint64>(w) * canvas.height() / canvas.width());
    // A tall canvas: as tall as half the screen instead.
    if (h > home.height() / 2 && home.height() >= 180) {
        h = home.height() / 2;
        w = static_cast<int>(static_cast<qint64>(h) * canvas.width() / canvas.height());
    }
    w = std::max(w, 160);
    h = std::max(h, 90);
    return {home.x() + (home.width() - w) / 2, home.y() + (home.height() - h) / 2, w, h};
}

bool destination_kind_carries_audio(DestinationKind kind)
{
    if (kind == DestinationKind::Vcam) {
        // A microphone beside the camera, where PipeWire answers. Asked once:
        // the probe connects to the server.
        static const bool pipewire = audio::pipewire_available();
        return virtual_camera_implemented() && pipewire;
    }
    return kind == DestinationKind::Ndi || kind == DestinationKind::Bmd
           || destination_kind_info(kind).stream.has_value();
}

bool destination_kind_is_source(DestinationKind kind)
{
    return kind == DestinationKind::Ndi || kind == DestinationKind::Syphon;
}

QString clean_source_name(DestinationKind kind, const QString& name)
{
    return kind == DestinationKind::Ndi ? ndi_sanitize_source_name(name) : name.simplified();
}

}  // namespace seventhslide::render
