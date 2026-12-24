// A signage program's schedule, as the operator works it (see the header).

#include "schedule_controller.hpp"

#include "entry_error.hpp"
#include "freeform_library_controller.hpp"
#include "open_library.hpp"
#include "refusals.hpp"
#include "rundown_controller.hpp"
#include "signage_time.hpp"

#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/library.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/signage/needs.hpp>
#include <seventhslide/signage/schedule.hpp>


#include <algorithm>
#include <exception>
#include <filesystem>
#include <system_error>
#include <utility>

namespace seventhslide::app {
namespace {

[[nodiscard]] QString pace_name(std::optional<signage::Pace> pace)
{
    switch (pace.value_or(signage::Pace::Hold)) {
    case signage::Pace::Steps:
        return QStringLiteral("steps");
    case signage::Pace::Hold:
        return QStringLiteral("hold");
    case signage::Pace::Media:
        return QStringLiteral("media");
    }
    return {};
}

/// "8 s", "2 min", "1 min 30 s".
[[nodiscard]] QString duration_text(std::int64_t ms)
{
    const auto s = ms / 1000;
    if (s < 60) {
        return QObject::tr("%1 s").arg(s);
    }
    if (s % 60 == 0) {
        return QObject::tr("%1 min").arg(s / 60);
    }
    return QObject::tr("%1 min %2 s").arg(s / 60).arg(s % 60);
}

[[nodiscard]] QString speed_text(const model::SignageEntry& e)
{
    switch (signage::pace_of(e.item_type).value_or(signage::Pace::Hold)) {
    case signage::Pace::Steps:
        return QObject::tr("%1 a step").arg(duration_text(e.speed_ms));
    case signage::Pace::Hold:
        return e.speed_ms == 0 ? QObject::tr("Until it ends") : duration_text(e.speed_ms);
    case signage::Pace::Media:
        return e.speed_ms == 0 ? QObject::tr("To the end")
                               : QObject::tr("%1, looping").arg(duration_text(e.speed_ms));
    }
    return {};
}

[[nodiscard]] QString times_text(const model::SignageEntry& e)
{
    const auto starts = e.starts_at.empty() ? QObject::tr("Now") : local_time_text(e.starts_at);
    const auto ends = e.ends_at.empty() ? QObject::tr("Forever") : local_time_text(e.ends_at);
    return QObject::tr("%1 – %2").arg(starts, ends);
}

[[nodiscard]] QString problem_text(signage::EntryProblem problem)
{
    switch (problem) {
    case signage::EntryProblem::NotReady:
        return QObject::tr("Passed over: a file it uses is not on this computer yet.");
    case signage::EntryProblem::Failed:
        return QObject::tr("Stopped: it would not play.");
    }
    return {};
}

}  // namespace

ScheduleController::ScheduleController(Show show,
                                       std::string program,
                                       Sources sources,
                                       QObject* parent)
    : QObject(parent)
    , show_(std::move(show))
    , program_uid_(std::move(program))
    , sources_(std::move(sources))
    , player_({show_.session, show_.timer, show_.in_trouble})
{
    connect(&player_, &SchedulePlayer::liveChanged, this, [this] { emit liveChanged(true); });
    connect(&player_, &SchedulePlayer::errorOccurred, this, &ScheduleController::errorOccurred);
    connect(&player_, &SchedulePlayer::ran, this, &ScheduleController::refresh_entries);
}

ScheduleController::~ScheduleController() = default;

QString ScheduleController::timeZone() const
{
    return zone_name_;
}

QString ScheduleController::zone_refusal() const
{
    return zone_.isValid() ? QString()
                           : tr("This computer does not know the time zone “%1”, so the "
                                "schedule’s times cannot be read here.")
                                 .arg(zone_name_);
}

std::optional<model::SignageProgram> ScheduleController::program() const
{
    auto* db = sources_.library.database();
    if (db == nullptr) {
        return std::nullopt;
    }
    db::SignageRepository repo(*db);
    return repo.program_settings(repo.program_id(program_uid_));
}

std::vector<model::SignageEntry> ScheduleController::list_entries() const
{
    auto* db = sources_.library.database();
    if (db == nullptr) {
        return {};
    }
    db::SignageRepository repo(*db);
    return repo.list_entries(repo.program_id(program_uid_));
}

std::optional<model::SignageEntry> ScheduleController::find_entry(std::int64_t id) const
{
    auto* db = sources_.library.database();
    if (db == nullptr) {
        return std::nullopt;
    }
    db::SignageRepository repo(*db);
    return repo.get_entry(repo.program_id(program_uid_), id);
}

void ScheduleController::open()
{
    auto* db = sources_.library.database();
    if (db == nullptr) {
        return;
    }
    show_.rundown.open_rundown(db::SignageRepository(*db).program_id(program_uid_),
                               std::make_unique<SignageEntryRows>(*db, program_uid_,
                                                                  sources_.library_outputs));
    follow();
}

void ScheduleController::program_changed()
{
    show_.rundown.follow_header();
    (void)show_.rundown.reload();
    follow();
}

std::set<std::int64_t> ScheduleController::ready_entries() const
{
    std::set<std::int64_t> out;
    for (const auto& e : kept_) {
        if (ready(e)) {
            out.insert(e.id);
        }
    }
    return out;
}

void ScheduleController::files_changed()
{
    auto now = ready_entries();
    if (now == ready_) {
        return;
    }
    ready_ = std::move(now);
    player_.set_ready(ready_);
    if (!running()) {
        refresh_entries();
    }
}

void ScheduleController::stepped(const std::vector<session::StackAdvance>& steps)
{
    player_.stepped(steps);
}

void ScheduleController::playing_changed()
{
    player_.playing_changed();
}

void ScheduleController::edited()
{
    if (std::exchange(follow_queued_, true)) {
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this] {
            follow_queued_ = false;
            follow();
        },
        Qt::QueuedConnection);
}

void ScheduleController::follow()
try {
    const auto settings = program();
    if (!settings) {
        return;
    }
    zone_name_ = QString::fromStdString(settings->time_zone);
    zone_ = QTimeZone(zone_name_.toUtf8());
    if (running() && !zone_.isValid()) {
        // Its times can no longer be read here: it stops, and says why.
        const auto why = zone_refusal();
        (void)setRunning(false);
        emit errorOccurred(why);
    }
    kept_ = list_entries();
    ready_ = ready_entries();
    std::set<std::string, std::less<>> looping;
    for (const auto& stack : show_.session.stack_defs()) {
        if (model::stack_loops(*settings, stack.id)) {
            looping.insert(stack.id);
        }
    }
    player_.set_schedule(zone_, kept_, std::move(looping), ready_);
    if (!running()) {
        refresh_entries();
    }
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

bool ScheduleController::ready(const model::SignageEntry& entry) const
{
    const auto needs = signage::needs_of(entry.item_type, entry.data);
    const auto& root = sources_.library.media_root();
    for (const auto& file : needs.files) {
        std::error_code ec;
        if (root.empty() || !std::filesystem::exists(root / file, ec)) {
            return false;
        }
    }
    return std::ranges::all_of(needs.families, [this](const std::string& family) {
        return !sources_.font_here || sources_.font_here(family);
    });
}

void ScheduleController::refresh_entries()
{
    const auto& runner = player_.runner();
    const auto plan = runner.plan_entries();
    const auto unreached = signage::never_reached(plan);
    const auto& stacks = show_.session.stack_defs();
    QVariantMap out;
    for (const auto& e : kept_) {
        const auto pin = json::str_or(e.data, "stack_id");
        const auto problem = running() && runner.problems().contains(e.id)
                                 ? problem_text(runner.problems().at(e.id))
                                 : QString();
        out.insert(QString::number(e.id),
                   QVariantMap{
                       {QStringLiteral("pace"), pace_name(signage::pace_of(e.item_type))},
                       {QStringLiteral("speedMs"), static_cast<qint64>(e.speed_ms)},
                       {QStringLiteral("startsAt"), QString::fromStdString(e.starts_at)},
                       {QStringLiteral("endsAt"), QString::fromStdString(e.ends_at)},
                       {QStringLiteral("speedText"), speed_text(e)},
                       {QStringLiteral("timesText"), times_text(e)},
                       {QStringLiteral("neverReached"), unreached.contains(e.id)},
                       {QStringLiteral("stackGone"),
                        !pin.empty() && model::find_stack(stacks, pin) == nullptr},
                       {QStringLiteral("problem"), problem},
                   });
    }
    if (out != entries_ || zone_name_ != announced_zone_) {
        entries_ = std::move(out);
        announced_zone_ = zone_name_;
        emit entriesChanged();
    }
}

QString ScheduleController::today() const
{
    const auto now = QDateTime::currentDateTimeUtc();
    return (zone_.isValid() ? now.toTimeZone(zone_) : now.toLocalTime()).date().toString(Qt::ISODate);
}

QVariantMap ScheduleController::entry(qint64 entry_id) const
{
    const auto e = find_entry(entry_id);
    if (!e) {
        return {};
    }
    model::ServiceItem row = entry_row(*e);
    const auto pin = model::service_item_stack_id(row);
    return {
        {QStringLiteral("itemType"), QString::fromStdString(e->item_type)},
        {QStringLiteral("pace"), pace_name(signage::pace_of(e->item_type))},
        {QStringLiteral("stackId"),
         QString::fromStdString(show_.session.resolve_planned_stack(e->item_type, pin))},
        {QStringLiteral("speedMs"), static_cast<qint64>(e->speed_ms)},
        {QStringLiteral("startsAt"), QString::fromStdString(e->starts_at)},
        {QStringLiteral("endsAt"), QString::fromStdString(e->ends_at)},
        {QStringLiteral("title"), QString::fromStdString(row.title())},
    };
}

QString ScheduleController::setEntry(qint64 entry_id,
                                     const QString& stack_id,
                                     qint64 speed_ms,
                                     const QString& starts_at,
                                     const QString& ends_at)
try {
    auto* db = sources_.library.database();
    if (db == nullptr) {
        return refusal::no_library();
    }
    const auto e = find_entry(entry_id);
    if (!e) {
        return refusal::entry_gone();
    }
    const auto stack = stack_id.trimmed().toStdString();
    if (model::find_stack(show_.session.stack_defs(), stack) == nullptr) {
        return refusal::stack_gone();
    }
    if (const auto why = signage::speed_refusal(e->item_type, speed_ms); !why.empty()) {
        return QString::fromStdString(why);
    }
    const auto starts = starts_at.trimmed().toStdString();
    const auto ends = ends_at.trimmed().toStdString();
    if (const auto why = times_refusal(starts, ends); !why.isEmpty()) {
        return why;
    }
    db::SignageRepository repo(*db);
    {
        db::Transaction tx(*db);
        if (json::str_or(e->data, "stack_id") != stack) {
            auto data = e->data;
            data["stack_id"] = stack;
            repo.replace_entry_data(entry_id, data);
        }
        if (e->speed_ms != speed_ms) {
            repo.set_entry_speed(entry_id, speed_ms);
        }
        if (e->starts_at != starts || e->ends_at != ends) {
            repo.set_entry_times(entry_id, starts, ends);
        }
        tx.commit();
    }
    // Video or sound that now loops, or now plays to its end, plays as it
    // now does in place.
    const bool loops_now = signage::pace_of(e->item_type) == signage::Pace::Media
                           && (e->speed_ms == 0) != (speed_ms == 0);
    (void)show_.rundown.reload(loops_now ? std::optional<std::int64_t>(entry_id) : std::nullopt);
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString ScheduleController::speedRefusal(const QString& item_type, qint64 speed_ms) const
{
    return QString::fromStdString(signage::speed_refusal(item_type.toStdString(), speed_ms));
}

QString ScheduleController::timesRefusal(const QString& starts_at, const QString& ends_at) const
{
    return times_refusal(starts_at.trimmed().toStdString(), ends_at.trimmed().toStdString());
}

QString ScheduleController::times_refusal(const std::string& starts_at,
                                          const std::string& ends_at) const
{
    if (const auto why = signage::times_refusal(starts_at, ends_at); !why.empty()) {
        return QString::fromStdString(why);
    }
    // Both in the hour the clocks skip, they are one instant there.
    const auto starts = instant_in(zone_, starts_at);
    const auto ends = instant_in(zone_, ends_at);
    if (zone_.isValid() && starts && ends && *ends <= *starts) {
        return tr("The clocks skip the hour these times are in: the end must be after it.");
    }
    return {};
}

QString ScheduleController::setRunning(bool on)
try {
    if (on == running()) {
        return {};
    }
    if (on) {
        // Read again first: the zone may have changed since it was read.
        follow();
        if (const auto why = zone_refusal(); !why.isEmpty()) {
            return why;
        }
        player_.start();
    } else {
        // What it played clears, and each stack steps as it did before.
        player_.stop();
    }
    emit runningChanged();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

// --- an entry's Freeform copy ---------------------------------------------

std::optional<freeform::Document> ScheduleController::load_freeform_document(std::int64_t id)
{
    const auto e = find_entry(id);
    if (!e || e->item_type != model::k_item_type_freeform) {
        return std::nullopt;
    }
    const auto name = model::freeform_name_or_untitled(json::str_or(e->data, "name"));
    const auto* stored = json::member(e->data, "document");
    auto doc = freeform::load_document(stored != nullptr ? *stored : nlohmann::json::object(), name);
    if (!doc) {
        emit errorOccurred(tr("Cannot open \"%1\". %2")
                               .arg(QString::fromStdString(name),
                                    QString::fromStdString(freeform::document_refusal(
                                        stored != nullptr ? *stored : nlohmann::json::object()))));
    }
    return doc;
}

QString ScheduleController::commit_freeform_document(std::int64_t id, const freeform::Document& doc)
try {
    auto* db = sources_.library.database();
    if (db == nullptr) {
        return refusal::no_library();
    }
    const auto e = find_entry(id);
    if (!e || e->item_type != model::k_item_type_freeform) {
        return refusal::entry_gone();
    }
    auto owned = doc;
    sources_.freeform.own_files(owned, e->uid);
    auto data = signage::content_data(e->data);
    data["name"] = owned.name.empty() ? std::string(model::k_untitled_freeform_name) : owned.name;
    data["document"] = owned.to_json();
    db::SignageRepository(*db).replace_entry_data(id, data);
    // What plays the entry shows the saved copy in place.
    (void)show_.rundown.reload(id);
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

std::string ScheduleController::freeform_media_owner(std::int64_t id)
{
    const auto e = find_entry(id);
    return e ? e->uid : std::string();
}

std::optional<std::int64_t> ScheduleController::freeform_item_id(std::string_view uid)
{
    auto* db = sources_.library.database();
    return db != nullptr ? db::record_id(*db, "signage_entries", uid) : std::nullopt;
}

void ScheduleController::freeform_document_closed(std::int64_t id)
try {
    if (const auto owner = freeform_media_owner(id); !owner.empty()) {
        sources_.freeform.prune_own_media({owner});
    }
} catch (const std::exception& ex) {
    // Only tidying: what stays is taken at the next opening.
    qWarning("SeventhSlide: could not tidy a schedule entry's files: %s", ex.what());
}

}  // namespace seventhslide::app
