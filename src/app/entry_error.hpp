#pragma once

// How a QML entry point reports a failure.
//
// A Q_INVOKABLE that reaches the database, files, the network or stored JSON,
// or that rebuilds and presents, must catch what that throws and report it with
// report_entry_error, or run through guarded_change. The operator is shown a
// sentence, never what() or a literal (tools/entry_errors.py): for a refusal,
// tr() where the command refuses, refusals.hpp for one that many share, or
// core's own words where core refuses.
//
// The sentence reaches the operator by what the entry point returns:
//
//   * a QString (empty on success) or a map with an "error" key: there, for
//     the caller to show;
//   * a job's id: among the errors of the job's finished signal;
//   * anything else: errorOccurred(message). A refusal there is the answer
//     itself (false, -1, {}).
//
// Only what nobody asked for, or a view can do without (a thumbnail, a warning
// beside a confirm), is left to the log, with a cast to void.

#include "refusals.hpp"

#include "seventhslide/db/database.hpp"
#include "seventhslide/util/error_text.hpp"

#include <QString>
#include <QVariantMap>

#include <QtGlobal>

#include <exception>

namespace seventhslide::app {

/// What the operator is shown for ``ex``: util::message_for_people, so a
/// database's or a library's own words stay in the log. A write refused
/// because the library is a viewer's (sync opens it with nothing to be
/// written: SessionFacade::set_read_only) says why.
[[nodiscard]] inline QString message_for_operator(const std::exception& ex)
{
    if (const auto* db_error = dynamic_cast<const db::DatabaseError*>(&ex); db_error && db_error->read_only()) {
        return refusal::view_only();
    }
    return QString::fromStdString(util::message_for_people(ex));
}

/// Log ``entry`` failing with ``ex`` and return what the operator is shown
/// (``message_for_operator``).
[[nodiscard]] inline QString report_entry_error(const char* entry, const std::exception& ex)
{
    qWarning("SeventhSlide: %s failed: %s", entry, ex.what());
    return message_for_operator(ex);
}

/// The map an entry point refuses with: ``why``, as its "error".
[[nodiscard]] inline QVariantMap refusal_map(const QString& why)
{
    return {{QStringLiteral("error"), why}};
}

/// Entry point ``entry`` on ``owner``: run ``change``; when it returns true,
/// run ``then`` (the refresh that follows it) and return true. A throw from
/// either is reported through ``owner.errorOccurred`` and returns false.
template <typename Owner, typename Change, typename Then>
bool guarded_change(Owner& owner, const char* entry, Change change, Then then)
{
    try {
        if (!change()) {
            return false;
        }
        then();
        return true;
    } catch (const std::exception& ex) {
        emit owner.errorOccurred(report_entry_error(entry, ex));
        return false;
    }
}

} // namespace seventhslide::app
