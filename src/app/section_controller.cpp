#include "section_controller.hpp"

#include "advance_timer.hpp"
#include "entry_error.hpp"

#include <QMetaObject>

#include <algorithm>

namespace seventhslide::app {

SectionController::SectionController(session::Session& session, AdvanceTimer& advance, QObject* parent)
    : QObject(parent)
    , play_(session, advance)
{
}

QString SectionController::play(qint64 divider_id)
{
    const auto was = play_.playing();
    QString error;
    try {
        if (std::ranges::find(was, divider_id) != was.end()) {
            play_.stop(divider_id);
        } else if (!play_.start(divider_id)) {
            error = tr("Nothing in that section can play.");
        }
    } catch (const std::exception& ex) {
        error = report_entry_error(__func__, ex);
    }
    // Even refused, or failed part way, it may have stopped or landed something.
    announce(was);
    return error;
}

QString SectionController::set_playing(qint64 divider_id, bool on)
{
    check();
    const auto playing = play_.playing();
    const bool plays = std::ranges::find(playing, divider_id) != playing.end();
    return plays == on ? QString() : play(divider_id);
}

QVariantList SectionController::playingIds() const
{
    QVariantList out;
    for (const auto id : play_.playing()) {
        out.push_back(QVariant::fromValue(static_cast<qint64>(id)));
    }
    return out;
}

void SectionController::stepped(const std::vector<session::StackAdvance>& steps)
{
    play_.stepped(steps);
    follow();
}

void SectionController::follow()
{
    if (check_queued_ || play_.playing().empty()) {
        return;
    }
    check_queued_ = true;
    QMetaObject::invokeMethod(this, &SectionController::check, Qt::QueuedConnection);
}

void SectionController::check()
{
    check_queued_ = false;
    const auto was = play_.playing();
    try {
        if (play_.check()) {
            announce(was);
        }
    } catch (const std::exception& ex) {
        // Nothing asked for this: the log has it, and the next change looks again.
        (void)report_entry_error(__func__, ex);
    }
}

void SectionController::announce(const std::vector<std::int64_t>& was)
{
    emit liveChanged(true);
    if (play_.playing() != was) {
        emit playingChanged();
    }
}

} // namespace seventhslide::app
