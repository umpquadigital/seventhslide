#pragma once

// The output dialog's rows for render::OutputWindowHost: its destinations, the
// screens, cameras, DeckLink devices and sound devices they can point at, the
// kinds that can be added, and what the NDI and Blackmagic probes found. Each
// row is a QVariantMap with QML's field names; render answers in its own types.

#include <seventhslide/audio/sound_layout.hpp>
#include <seventhslide/render/destination.hpp>
#include <seventhslide/render/output_part.hpp>
#include <seventhslide/stream/stream_settings.hpp>

#include <QSize>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <array>
#include <optional>
#include <vector>

namespace seventhslide::audio {
struct DeviceInfo;
}

namespace seventhslide::render {
class DestinationRegistry;
class OutputWindowHost;
}

namespace seventhslide::app {

/// An SRT destination's settings as the editor shows them: {mode, host,
/// port, preset, codec, bitrateKbps, encrypted, address, reachAt (waiting:
/// the srt:// addresses a receiver on the network can open)}. Not the
/// passphrase, only whether there is one.
[[nodiscard]] QVariantMap stream_row(const stream::StreamSettings& settings);
/// ``base`` with what ``changes`` gives (stream_row's names, plus
/// "passphrase"); nullopt for a mode, preset or codec of no known name.
/// Not checked otherwise: see stream::validate.
[[nodiscard]] std::optional<stream::StreamSettings>
stream_settings_from(const QVariantMap& changes, stream::StreamSettings base);
/// The video codecs an SRT destination can be given: {key, available,
/// encoder, hardware}, the encoder being the one it would use. Empty until
/// this computer's encoders have been tried (stream::known_encoders): it
/// never waits for that.
[[nodiscard]] QVariantList stream_codec_rows();

/// Every kind, in the order the "add destination" menu lists them.
inline constexpr std::array<render::DestinationKind, 7> k_destination_menu_kinds{
    render::DestinationKind::Display, render::DestinationKind::Window, render::DestinationKind::Audio,
    render::DestinationKind::Ndi,     render::DestinationKind::Srt,    render::DestinationKind::Bmd,
    render::DestinationKind::Vcam};

/// How the menu and the list show ``kind``: {type, label, icon (Icons'
/// name)}.
[[nodiscard]] QVariantMap destination_kind_row(render::DestinationKind kind);
/// What an SRT stream's encoder is, by FFmpeg's name for it (``libx264``,
/// ``hevc_vaapi``), as its status line says it: "software (x264)",
/// "hardware (VAAPI)".
[[nodiscard]] QString stream_encoder_text(const QString& encoder);

/// The "add destination" menu, in its order: each row is
/// ``destination_kind_row``'s, with {available, built}; built false is a kind
/// this system cannot have at all (``destination_kind_built``). A virtual
/// camera's also has the {message} for when it has no device, which is its
/// {unavailable} reason while it cannot be added.
[[nodiscard]] QVariantList destination_type_rows();
/// How a Blackmagic destination keys, as its row and ``setBmdKeying`` say
/// it: "off", "external" (fill and key) or "internal" (over the card's input).
[[nodiscard]] QString bmd_keying_name(const render::Destination& d);
/// Whether a Blackmagic destination keys, and whether as fill and key.
struct BmdKeying {
    bool alpha = false;
    bool external = false;
};
/// Keying ``name`` (as ``bmd_keying_name``) for ``d``. Off keeps the kind
/// ``d`` has, for when keying is turned on again. Nullopt for no such name.
[[nodiscard]] std::optional<BmdKeying> bmd_keying_from_name(const QString& name,
                                                            const render::Destination& d);
/// What destination ``d`` of ``registry`` is set to do, as a row, called
/// ``title`` (``registry.titles()``): {id, type, label, icon, enabled,
/// ignoreLive, targetKey, name, alpha, audio, audioCapable, sizable,
/// soundAloneCapable, maxHeight, frameRate, rotation, video, conflictOutput},
/// the part of its output it shows (``part``, ``output_part_row``) unless it is
/// a sound device, and of its kind modeKey with bmdKeying and premultiplied,
/// audioDevice (a window's with keepAspect) or stream, and a sound device's,
/// display's or window's sound (``sound_layout_row``). Not how it runs (screenLabel, live, closed,
/// missing, and its kind's status), which is whoever runs it's to add.
[[nodiscard]] QVariantMap destination_setting_row(const render::DestinationRegistry& registry,
                                                  const render::Destination& d, const QString& title);
/// Destinations of the output ``output_id`` (empty = every output), as they
/// run here.
[[nodiscard]] QVariantList destination_rows(const render::OutputWindowHost& host,
                                            const QString& output_id = {});

struct DestinationState {
    QString id;
    QString output_id;
    QString name;
    QString type;    ///< ``destination_kind_name``
    QString target;  ///< what it sends to, as the operator knows it; empty for none
    bool on = false;
    bool ignore_live = false;
    /// The first that is true: "off"; "closed" (OutputWindowHost::is_closed);
    /// "missing", its screen or device is not there; "held" by Live or its
    /// output being off; a stream's own (stream::state_name); "sending";
    /// "stopped", when it should send and does not.
    QString state;
    QString problem;  ///< what a stream or a card says is wrong; empty for nothing
};
/// Every destination of ``host``, in order. Cheap enough for every change of
/// slide, as destination_rows is not: cameras and cards are looked for only
/// when one that is on is not running, or says something is wrong.
[[nodiscard]] std::vector<DestinationState> destination_states(const render::OutputWindowHost& host);

/// The sizes ``view`` of an output ``canvas`` big can be drawn at, largest
/// first ({w, h}): its own, then each usual height under it, as
/// ``render::part_send_size`` makes them. Empty for no canvas.
[[nodiscard]] QVariantList destination_size_rows(QSize canvas, const render::OutputView& view);
/// Screens a display destination can show on ({key, label, assignedOutput}),
/// assignedOutput the id of the output on it; empty for none.
[[nodiscard]] QVariantList display_rows(const render::OutputWindowHost& host);
/// v4l2loopback devices ({key, label, assignedOutput}); with no host,
/// assignedOutput is empty.
[[nodiscard]] QVariantList virtual_camera_rows(const render::OutputWindowHost* host);
/// Output-capable DeckLink devices ({key, label, supportsInternalKeying,
/// supportsExternalKeying, assignedOutput}); with no host, assignedOutput is
/// empty. Freshly enumerated.
[[nodiscard]] QVariantList blackmagic_device_rows(const render::OutputWindowHost* host);
/// Video modes ``device_id`` can output ({key, name, canKey}).
[[nodiscard]] QVariantList blackmagic_mode_rows(const QString& device_id);
/// The NDI runtime: {available, version, message}; message is empty when it
/// is available.
[[nodiscard]] QVariantMap ndi_runtime_row();
/// The Blackmagic driver: {available, installed, message}. ``installed`` is
/// whether any Desktop Video answered, usable or not. The message says why it
/// cannot be used (missing, too old, not answering), or that there is no card,
/// or is empty when it is ready.
[[nodiscard]] QVariantMap bmd_runtime_row();
/// What a display destination's sound can play on, for its dropdown
/// ({key, label}): none (key and label "") first unless
/// ``with_none`` is false (a sound device destination, which is its device),
/// then ``devices``, those whose names share words with ``screen_label``
/// (likely the screen's own HDMI audio) ahead of the rest.
[[nodiscard]] QVariantList sound_device_rows(const QString& screen_label,
                                             std::vector<audio::DeviceInfo> devices,
                                             bool with_none = true);
/// Where a destination's sound lands on its device, as its row says it:
/// {first (the first channel, from 0), channels (1 or 2), mono, delayMs}.
[[nodiscard]] QVariantMap sound_layout_row(const audio::SoundLayout& layout);
/// ``base`` with what ``changes`` gives (``sound_layout_row``'s names), and
/// normalized; nullopt for a value that is not a number or a switch.
[[nodiscard]] std::optional<audio::SoundLayout> sound_layout_from(const QVariantMap& changes,
                                                                  audio::SoundLayout base);
/// The part of its output a destination shows, as its row says it: {shows
/// (``render::part_shown_name``)}; its grid as {columns, rows, column, row
/// (from 0), overlapX, overlapY, softEdges}, with the widest the overlaps can
/// be {maxOverlapX, maxOverlapY} and a square's size {cellWidth, cellHeight};
/// and what it comes to, {x, y, width, height, softLeft, softRight, softTop,
/// softBottom}. Lengths are fractions of the output's width or height.
[[nodiscard]] QVariantMap output_part_row(const render::OutputPart& part);
/// ``base`` with what ``changes`` gives (``output_part_row``'s names, but for
/// those of a square's size and the widest overlap), in range. "custom" starts
/// as the part shown until then; x to softBottom place that part. Nullopt for
/// a value of the wrong kind.
[[nodiscard]] std::optional<render::OutputPart> output_part_from(const QVariantMap& changes,
                                                                 render::OutputPart base);
/// The bars the part ``d`` shows of an output ``canvas`` big leaves on a screen
/// ``screen`` big, seen as ``d`` is turned: {screenW, screenH, atSides (else
/// above and below), fillW, fillH (the output on which a grid's square would
/// fill it; not given where no output is that large)}. Empty for none, for all
/// of the output, and for no size.
[[nodiscard]] QVariantMap part_fit_row(const render::Destination& d, QSize canvas, QSize screen);
/// The channels a destination's sound can be put on, for its dropdown
/// ({key "first:channels", first, channels, label}): each pair (1-2, 3-4,
/// ...) then each channel alone, up to ``device_channels``, or up to 8 when
/// it is not known (0). The first pair is always there: it opens as stereo,
/// which the system plays on any device.
[[nodiscard]] QVariantList sound_channel_rows(int device_channels);

}  // namespace seventhslide::app
