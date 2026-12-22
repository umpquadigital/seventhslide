#pragma once

// The service's sections played as a whole. QML: ``show.sections``.
//
// A divider's play button plays the rows under it, one after another, each
// on its own stack (session::SectionPlay says how), and stops them when
// pressed again. Several sections play at once. The console tells it of the
// advance timer's steps, and of every change to what is live or to the
// service (``follow``): it goes on, or stops a section that lost its stack,
// once that change is done, never inside it. What it lands it announces as
// any controller does (liveChanged).
//
// Seam: Qt Core. Call on the GUI thread.

#include <seventhslide/session/section_play.hpp>

#include <QtQml/qqmlregistration.h>

#include <QObject>
#include <QString>
#include <QVariantList>

#include <vector>

namespace seventhslide::session {
class Session;
}

namespace seventhslide::app {

class AdvanceTimer;

class SectionController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    /// The item ids of the dividers whose sections play.
    Q_PROPERTY(QVariantList playingIds READ playingIds NOTIFY playingChanged)

public:
    /// Plays the sections of ``session``'s service, timed by ``advance``;
    /// both must outlive it.
    SectionController(session::Session& session, AdvanceTimer& advance, QObject* parent = nullptr);

    /// Play the section under divider ``divider_id`` from its first item, or
    /// stop it if it plays. Empty return = ok.
    Q_INVOKABLE QString play(qint64 divider_id);
    /// Play the section under divider ``divider_id``, or stop it, unless it
    /// already does. A section whose stack was just taken from it no longer
    /// plays, though ``follow`` has not come round to it yet. Empty return =
    /// ok.
    [[nodiscard]] QString set_playing(qint64 divider_id, bool on);
    [[nodiscard]] QVariantList playingIds() const;

    /// The advance timer took ``steps``.
    void stepped(const std::vector<session::StackAdvance>& steps);
    /// What is live, a stack's auto-advance or the service changed, or media
    /// ended: look at the sections playing once the event loop is back.
    void follow();

signals:
    /// What is live changed (see ShowConsole::after_mutation).
    void liveChanged(bool rebuild_models);
    void playingChanged();

private:
    void check();
    /// ``play_`` changed what is live, and maybe what plays (``was``).
    void announce(const std::vector<std::int64_t>& was);

    session::SectionPlay play_;
    bool check_queued_ = false;
};

} // namespace seventhslide::app
