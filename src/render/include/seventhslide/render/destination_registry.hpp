#pragma once

// The open library's destinations: what each output sends to, and the rules
// the list keeps - one destination per target, unique source names, a
// port of its own for each new SRT stream, a title for each. Holds no
// windows or sinks (see OutputWindowHost).
// Stores nothing; see library::DestinationStore.

#include "seventhslide/render/destination.hpp"

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <nlohmann/json.hpp>

class QScreen;

namespace seventhslide::render {

class DestinationRegistry {
public:
    [[nodiscard]] const QVector<Destination>& all() const noexcept { return destinations_; }
    /// The destinations, to change their fields; ``add``, ``duplicate`` and
    /// ``remove`` change the list.
    [[nodiscard]] QVector<Destination>& all() noexcept { return destinations_; }
    [[nodiscard]] Destination* find(const QString& dest_id);
    [[nodiscard]] const Destination* find(const QString& dest_id) const;

    /// The outputs' display names, by output id. False when nothing changed.
    bool set_output_names(QHash<QString, QString> names_by_id);
    /// The display name of ``output_id``; the id itself when none was given.
    [[nodiscard]] QString output_label(const QString& output_id) const;

    /// Add a disabled destination of ``kind`` to ``output_id``, pointed at a
    /// target of its kind nothing else uses, with a title of its own.
    Destination& add(const QString& output_id, DestinationKind kind);
    /// Add a disabled copy of ``dest_id``, last, with what it cannot share its
    /// own: its title, source name and the port it waits on for a receiver,
    /// and no ``audio_device`` or stream key. It is still on the same screen
    /// or device (``move_to_unused``). Null when there is no such destination.
    Destination* duplicate(const QString& dest_id);
    void remove(const QString& dest_id);
    /// Move ``dest_id`` past the next destination of its own output, up
    /// (``step`` < 0, nearer the top) or down. False when there is no such
    /// destination or none to pass.
    bool move(const QString& dest_id, int step);
    /// Remove every destination of ``output_id``; returns their ids.
    QStringList remove_output(const QString& output_id);

    /// Enabled destinations of ``kind`` on ``target_key`` other than
    /// ``keep_id``. A target (a screen, a camera device, a DeckLink
    /// sub-device) can serve one destination at a time.
    [[nodiscard]] QStringList others_on_target(DestinationKind kind,
                                               const QString& target_key,
                                               const QString& keep_id) const;
    /// The id of the output of another enabled destination on ``d``'s target;
    /// empty when there is none.
    [[nodiscard]] QString conflict_output(const Destination& d) const;
    /// What the destination list calls each destination, in ``all()`` order:
    /// its title, or for one without a usable title ("", "0x40a0") the next
    /// free "Display 1", "Display 2", ... on its output.
    [[nodiscard]] QStringList titles() const;

    /// Point ``dest``, which has none, at a target of its kind nothing else
    /// uses.
    void choose_target(Destination& dest);
    /// Move ``dest`` to a screen, camera or DeckLink device no destination
    /// has, on or off. It stays where it is when there is none.
    void move_to_unused(Destination& dest) const;
    /// Every target the destinations of ``kind`` have, of the enabled ones
    /// alone with ``enabled_only``. For sound devices, those that displays and
    /// windows play on too, on or off.
    [[nodiscard]] QSet<QString> claimed_targets(DestinationKind kind, bool enabled_only) const;
    /// A source of ``kind`` other than ``dest_id`` is already called ``name``
    /// (ignoring case). Two NDI senders with one name collide on the network,
    /// and a Syphon client finds a source again by its name.
    [[nodiscard]] bool source_name_taken(DestinationKind kind, const QString& name,
                                         const QString& dest_id) const;

    /// Every destination as a record naming its output's id in "output": what
    /// ``replace`` reads back.
    [[nodiscard]] nlohmann::json records() const;
    /// Swap in another library's destinations. A record of no known kind is
    /// skipped; one without a usable title gets one, as a new destination
    /// would. Anything but an array is no destinations.
    void replace(const nlohmann::json& records);

private:
    /// A screen no display destination has, one the operator is not on first;
    /// with none, the audience's. Null when there is no screen.
    [[nodiscard]] QScreen* unused_screen() const;
    /// A camera device not in ``claimed``, SeventhSlide's own loopback first.
    [[nodiscard]] static QString unused_camera_key(const QSet<QString>& claimed);
    /// A DeckLink device not in ``claimed``.
    [[nodiscard]] static QString unused_bmd_device(const QSet<QString>& claimed);
    /// A port no SRT destination streams on yet, from
    /// ``stream::k_default_port`` up.
    [[nodiscard]] int unused_srt_port() const;
    /// A name for ``output_id`` no other source of ``kind`` has. A Syphon
    /// client shows the app's name beside it, so it is the output's alone.
    [[nodiscard]] QString unused_source_name(DestinationKind kind, const QString& output_id) const;

    QVector<Destination> destinations_;
    QHash<QString, QString> output_names_;  // output id -> display name
};

}  // namespace seventhslide::render
