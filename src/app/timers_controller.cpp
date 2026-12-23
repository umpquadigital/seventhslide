#include "timers_controller.hpp"

#include "entry_error.hpp"
#include "refusals.hpp"
#include "store_problems.hpp"
#include "timer_fields.hpp"

#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/timer_names.hpp>
#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/platform/since_boot.hpp>
#include <seventhslide/scene/chrome_text.hpp>

#include <QLatin1StringView>
#include <QSettings>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <ranges>
#include <utility>
#include <vector>

namespace seventhslide::app {
namespace {

// Which tab shows follows the machine, as the Audio Mixer's does.
constexpr QLatin1StringView k_tab_setting{"timers/tab"};

/// By how much the computer's clock is set at least. Less is it and the time
/// since the computer started drifting apart.
constexpr std::int64_t k_clock_set_ms = 1000;

/// ``tab``, or the service's for one there is not.
QString normalized_tab(const QString& tab)
{
    return tab == QLatin1StringView("global") ? tab : QStringLiteral("service");
}

}  // namespace

TimersController::TimersController(OpenLibrary& library, QObject* parent)
    : QObject(parent)
    , library_(library)
    , clocks_([] { return Clocks{QDateTime::currentDateTime(), platform::since_boot_ms()}; })
    , shown_tab_(normalized_tab(QSettings().value(k_tab_setting).toString()))
{
    saves_.setMaxThreadCount(1);
    // The clocks showing a timer read the board by themselves, so a clock set
    // while they do is looked for here.
    clock_check_.setInterval(1000);
    connect(&clock_check_, &QTimer::timeout, this, [this] { (void)now(); });
    const auto watch = [this] {
        if (board_.runs().empty()) {
            clock_check_.stop();
        } else if (!clock_check_.isActive()) {
            clock_check_.start();
        }
    };
    connect(this, &TimersController::timersChanged, this, watch);
    connect(this, &TimersController::runChanged, this, watch);
    list_tick_.setSingleShot(true);
    list_tick_.setTimerType(Qt::PreciseTimer);
    connect(&list_tick_, &QTimer::timeout, this, &TimersController::list_timers);
    connect(this, &TimersController::timersChanged, this, &TimersController::list_timers);
    connect(this, &TimersController::runChanged, this, &TimersController::list_timers);
}

TimersController::~TimersController()
{
    saves_.waitForDone();
}

void TimersController::library_opened(std::string store_key)
{
    store_key_ = std::move(store_key);
    loaded_ = false;
    refresh();
}

void TimersController::load()
{
    auto* db = library_.database();
    auto timers = db != nullptr ? db::TimerRepository(*db).list_all() : std::vector<model::Timer>{};
    const auto at = now();
    (void)board_.set_timers(std::move(timers), at);
    if (const auto* store = library_.timer_run_store(); store != nullptr && !store_key_.empty()) {
        // What the last library's timers did may still be being written.
        saves_.waitForDone();
        board_.restore(store->load(store_key_), at);
    }
    loaded_ = true;
}

void TimersController::library_closing()
{
    saves_.waitForDone();
    // Before the timers go, which takes their runs off the board: those stay
    // kept.
    loaded_ = false;
    store_key_.clear();
    board_ = {};
    emit timersChanged();
}

void TimersController::library_removed(const QString& id)
{
    const auto* store = library_.timer_run_store();
    if (store == nullptr) {
        return;
    }
    run_off_gui(
        this, saves_,
        [store, id = id.toStdString()]() -> std::optional<QString> {
            if (store->remove_library(id)) {
                return std::nullopt;
            }
            return store_write_failure(
                *store, tr("The library was removed, but how its timers ran could not be cleared "
                           "from %1")
                            .arg(QString::fromStdString(store->file().string())));
        },
        [this](const OffGui<std::optional<QString>>& told) { tell(told); });
}

void TimersController::refresh()
try {
    if (!loaded_) {
        load();
        emit timersChanged();
        return;
    }
    auto* db = library_.database();
    auto timers = db != nullptr ? db::TimerRepository(*db).list_all() : std::vector<model::Timer>{};
    if (timers == board_.timers()) {
        return;
    }
    if (board_.set_timers(std::move(timers), now())) {
        save();
    }
    emit timersChanged();
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

void TimersController::follow_service(std::optional<std::int64_t> service_id)
try {
    std::optional<QDateTime> at;
    if (auto* db = library_.database(); db != nullptr && service_id) {
        if (const auto service = db::ServiceRepository(*db).get_service(*service_id)) {
            if (const auto date = db::service_date(service->service_at); date.isValid()) {
                at = date;
            }
        }
    }
    const bool another = service_id != board_.open_service();
    if (!another && at == board_.service_start()) {
        return;
    }
    board_.set_open_service(service_id, at);
    if (another) {
        // A clock that names a service's timer finds this service's.
        emit timersChanged();
    } else {
        emit runChanged(QString::fromUtf8(model::k_service_start_timer));
    }
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

QDateTime TimersController::now()
{
    const auto read = clocks_();
    const auto now_ms = read.now.toMSecsSinceEpoch();
    const auto apart = now_ms - read.since_boot_ms;
    const auto by = apart - std::exchange(clocks_apart_, apart).value_or(apart);
    if (std::abs(by) >= k_clock_set_ms && board_.clock_moved(now_ms - by, by)) {
        save();
        emit timersChanged();
    }
    return read.now;
}

void TimersController::save()
{
    const auto* store = library_.timer_run_store();
    if (store == nullptr || !loaded_ || store_key_.empty() || library_.beside_another()) {
        return;
    }
    run_off_gui(
        this, saves_,
        [store, key = store_key_, runs = board_.runs()]() -> std::optional<QString> {
            if (store->save(key, runs)) {
                return std::nullopt;
            }
            // The timers run all the same: only a restart would lose them.
            return store_write_failure(*store, tr("Could not save how the timers run to %1")
                                                   .arg(QString::fromStdString(store->file().string())));
        },
        [this](const OffGui<std::optional<QString>>& told) { tell(told); });
}

void TimersController::tell(const OffGui<std::optional<QString>>& saved)
{
    const auto why = saved.value ? saved.value->value_or(QString()) : saved.error_text("TimerRunStore");
    if (!why.isEmpty()) {
        emit errorOccurred(why);
    }
}

bool TimersController::worked(std::string_view uid, bool worked)
{
    if (worked) {
        save();
        emit runChanged(QString::fromUtf8(uid));
    }
    return worked;
}

bool TimersController::start(std::string_view uid)
{
    const auto at = now();
    return worked(uid, board_.start(uid, at));
}

bool TimersController::pause(std::string_view uid)
{
    const auto at = now();
    return worked(uid, board_.pause(uid, at));
}

bool TimersController::reset(std::string_view uid)
{
    return worked(uid, board_.reset(uid));
}

namespace {

/// ``TimerListModel::Row::progress`` of a timer that reads ``reading``.
double progress_of(const session::TimerReading& reading)
{
    if (reading.left_ms && *reading.left_ms <= 0) {
        return 1;
    }
    return reading.length_ms ? static_cast<double>(reading.elapsed_ms) / static_cast<double>(*reading.length_ms) : 0;
}

QString timer_gone()
{
    return TimersController::tr("That timer is no longer in the library.");
}

}  // namespace

void TimersController::list_timers()
{
    const auto at = now();
    std::vector<TimerListModel::Row> of_service;
    std::vector<TimerListModel::Row> global;
    // The clocks can be set, and a timer that stands still can come back by
    // itself: looked at each second all the same.
    std::int64_t soonest = 1000;
    const auto changes_in = [&](const scene::ClockReading& reading) {
        if (reading.changes_in_ms > 0) {
            soonest = std::min(soonest, reading.changes_in_ms);
        }
    };
    // Past its start, the operator sees by how much, whatever the clocks do.
    const canvas::ClockTimer start{.at_end = canvas::ClockEnd::KeepCounting};
    const auto starts = board_.service_start();
    const auto to_start = board_.read_clock(start, at.toMSecsSinceEpoch());
    if (starts && to_start) {
        of_service.push_back({.id = std::string(model::k_service_start_timer),
                              .name = tr("Service start"),
                              .time = QString::fromUtf8(to_start->text),
                              .progress = at >= *starts ? 1.0 : 0.0});
        changes_in(*to_start);
    }
    for (const auto& timer : board_.timers()) {
        if (timer.service_id && timer.service_id != board_.open_service()) {
            continue;
        }
        const auto reading = board_.read(timer.uid, at);
        if (!reading) {
            continue;
        }
        const auto text = session::clock_reading(timer, *reading);
        const bool worked = timer.kind != model::TimerKind::CountdownTo;
        (timer.service_id ? of_service : global)
            .push_back({.id = timer.uid,
                        .name = QString::fromUtf8(timer.name),
                        .time = QString::fromUtf8(text.text),
                        .progress = progress_of(*reading),
                        .running = worked && reading->state == session::TimerState::Running,
                        .started = worked && reading->state != session::TimerState::Idle,
                        .worked = worked});
        changes_in(text);
    }
    service_list_.set_rows(std::move(of_service));
    global_list_.set_rows(std::move(global));
    if (listed_) {
        // A moment past it: the times are whole milliseconds.
        list_tick_.start(static_cast<int>(std::clamp<std::int64_t>(soonest, 1, 1000)) + 1);
    } else {
        list_tick_.stop();
    }
}

void TimersController::setShownTab(const QString& tab)
{
    const auto next = normalized_tab(tab);
    if (shown_tab_ == next) {
        return;
    }
    shown_tab_ = next;
    QSettings().setValue(k_tab_setting, shown_tab_);
    emit shownTabChanged();
}

void TimersController::setListed(bool listed)
{
    if (listed_ == listed) {
        return;
    }
    listed_ = listed;
    emit listedChanged();
    list_timers();
}

void TimersController::startOrPause(const QString& uid)
{
    const auto id = uid.toStdString();
    if (!pause(id)) {
        (void)start(id);
    }
}

void TimersController::resetTimer(const QString& uid)
{
    (void)reset(uid.toStdString());
}

QVariantMap TimersController::newFields() const
{
    // One made to count to a time starts at a likely one.
    return timer_to_fields({.time_of_day_s = 10 * 3600});
}

QVariantList TimersController::fields_at(std::optional<std::int64_t> service_id) const
{
    QVariantList out;
    for (const auto& timer : board_.timers()) {
        if (timer.service_id == service_id) {
            out.push_back(timer_to_fields(timer));
        }
    }
    return out;
}

QString TimersController::keepTimer(const QVariantMap& fields)
try {
    auto* db = library_.database();
    if (db == nullptr) {
        return refusal::no_library();
    }
    auto timer = timer_from_fields(fields);
    if (timer.name.empty()) {
        return refusal::name_required();
    }
    {
        // Looked for with the library held for writing, as LibraryController
        // looks for a service it changes.
        db::Transaction tx(*db);
        db::TimerRepository repo(*db);
        const auto key = db::timer_name_key(timer.name);
        for (const auto& other : repo.list(std::nullopt)) {
            if (other.uid == timer.uid) {
                timer.id = other.id;
            } else if (db::timer_name_key(other.name) == key) {
                return timer_name_taken(QString::fromUtf8(other.name));
            }
        }
        if (timer.uid.empty()) {
            (void)repo.create(timer);
        } else if (!timer.id || !repo.update(timer)) {
            return timer_gone();
        }
        tx.commit();
    }
    refresh();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString TimersController::deleteTimer(const QString& uid)
try {
    auto* db = library_.database();
    if (db == nullptr) {
        return refusal::no_library();
    }
    const auto& timers = board_.timers();
    const auto it = std::ranges::find(timers, uid.toStdString(), &model::Timer::uid);
    // One gone already is deleted.
    if (const auto id = it != timers.end() ? it->id : std::nullopt) {
        (void)db::TimerRepository(*db).remove(*id);
    }
    refresh();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString TimersController::moveTimer(const QString& uid, int by)
try {
    auto* db = library_.database();
    if (db == nullptr) {
        return refusal::no_library();
    }
    {
        db::Transaction tx(*db);
        db::TimerRepository repo(*db);
        auto timers = repo.list(std::nullopt);
        const auto moving = std::ranges::find(timers, uid.toStdString(), &model::Timer::uid);
        if (moving == timers.end()) {
            return timer_gone();
        }
        if (by < 0 ? moving == timers.begin() : moving + 1 == timers.end()) {
            return {};
        }
        std::iter_swap(moving, by < 0 ? moving - 1 : moving + 1);
        std::vector<std::int64_t> ids;
        for (const auto& timer : timers) {
            // NOLINTNEXTLINE(bugprone-unchecked-optional-access): list gives every timer its id
            ids.push_back(*timer.id);
        }
        repo.reorder(std::nullopt, ids);
        tx.commit();
    }
    refresh();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString TimersController::nameRefusal(const QString& name, const QStringList& names) const
{
    const auto it = std::ranges::find_if(names, [&](const QString& other) { return sameName(name, other); });
    return it != names.end() ? timer_name_taken(*it) : QString();
}

bool TimersController::sameName(const QString& a, const QString& b) const
{
    return db::timer_name_key(a.toStdString()) == db::timer_name_key(b.toStdString());
}

QString TimersController::clocksNote(const QString& name, bool service)
try {
    auto* db = library_.database();
    if (db == nullptr) {
        return {};
    }
    const auto follows = service ? canvas::ClockFollows::Service : canvas::ClockFollows::Library;
    const auto found = db::clocks_looking_for(*db, follows, name.toStdString());
    if (found.empty()) {
        return {};
    }
    // The first few by name: enough to know which.
    constexpr std::size_t k_named = 3;
    QStringList where;
    for (const auto& one : found | std::views::take(k_named)) {
        where.push_back(QString::fromUtf8(one));
    }
    auto list = QLocale().createSeparatedList(where);
    if (found.size() > k_named) {
        list = tr("%1 and %n more", "", static_cast<int>(found.size() - k_named)).arg(where.join(QStringLiteral(", ")));
    }
    return tr("Used by a clock on: %1. With no timer called “%2”, that clock shows nothing.").arg(list, name);
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return {};
}

QString TimersController::lengthText(int seconds) const
{
    return QString::fromStdString(scene::format_timer(seconds));
}

int TimersController::parseLength(const QString& text) const
{
    return scene::parse_timer(text.toStdString()).value_or(-1);
}

}  // namespace seventhslide::app
