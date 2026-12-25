#pragma once

// The open library's timers: its own and its services', and how each runs on
// this computer. A timer's settings are the library's and sync with it; how
// far it has got is this computer's (library::TimerRunStore), so a timer
// running when SeventhSlide closed, or crashed, is right when it is back.
//
// Whatever works a timer, the operator or anything else in the application,
// does it here by the timer's uid. SessionFacade owns one, tells it which
// library and service are open, and passes on what sync brings.
//
// How the timers run is written off the GUI thread, as a disk may be slow and
// a timer is worked during a show: one job at a time, in order. With another
// copy of SeventhSlide on the same data folder the file is that one's, and
// this one only reads it.
//
// Seam: Qt Core + Qt Sql through db/. Call on the GUI thread.

#include "off_gui.hpp"
#include "open_library.hpp"
#include "timer_list_model.hpp"

#include <seventhslide/session/timer_board.hpp>

#include <QtQml/qqmlregistration.h>
#include <QDateTime>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::app {

class TimersController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The session owns the timers: session.timers")

    /// The Timers panel's tabs: the open service's timers, its start first
    /// when it has a date, and the library's own.
    Q_PROPERTY(seventhslide::app::TimerListModel* serviceList READ serviceList CONSTANT)
    Q_PROPERTY(seventhslide::app::TimerListModel* globalList READ globalList CONSTANT)
    /// The one showing: "service" or "global". Kept on this computer.
    Q_PROPERTY(QString shownTab READ shownTab WRITE setShownTab NOTIFY shownTabChanged)
    /// The library's own timers' settings (timer_fields.hpp), in order.
    Q_PROPERTY(QVariantList globalFields READ globalFields NOTIFY timersChanged)
    /// A service is open, whose timers can be set.
    Q_PROPERTY(bool serviceOpen READ serviceOpen NOTIFY timersChanged)
    /// The panel is on screen, so its times run.
    Q_PROPERTY(bool listed READ listed WRITE setListed NOTIFY listedChanged)

public:
    explicit TimersController(OpenLibrary& library, QObject* parent = nullptr);
    /// Once everything is written.
    ~TimersController() override;

    /// Read the timers of the library just opened, and take up how they ran
    /// under ``store_key`` (empty: nothing is kept, as in tests).
    void library_opened(std::string store_key);
    /// Let go of the library's timers. How they run stays kept.
    void library_closing();
    /// Library ``id``, not the open one, was removed: forget how its timers
    /// ran, so a later library given the same id starts clean.
    void library_removed(const QString& id);
    /// Read the timers again: they were edited, arrived by sync, or a service
    /// went with its own. The first time they can be read since the library was
    /// opened, take up how they ran too.
    void refresh();
    /// Service ``service_id`` is open (nullopt: none), or its date changed.
    void follow_service(std::optional<std::int64_t> service_id);

    /// The board as it is, for what reads it on another thread: the clocks on
    /// the outputs. A new one is wanted at each signal below.
    [[nodiscard]] std::shared_ptr<const session::TimerBoard> snapshot() const
    {
        return std::make_shared<const session::TimerBoard>(board_);
    }

    // As TimerBoard's, now, and kept for the next start of the application.
    bool start(std::string_view uid);
    bool pause(std::string_view uid);
    bool reset(std::string_view uid);

    // For the Timers panel, and Settings' and Service Settings' Timers pages.
    // ``fields`` are a timer's settings (timer_fields.hpp). Those that return
    // a sentence say why they refused, or "".

    [[nodiscard]] TimerListModel* serviceList() noexcept { return &service_list_; }
    [[nodiscard]] TimerListModel* globalList() noexcept { return &global_list_; }
    [[nodiscard]] QString shownTab() const { return shown_tab_; }
    void setShownTab(const QString& tab);
    [[nodiscard]] QVariantList globalFields() const { return fields_at(std::nullopt); }
    [[nodiscard]] bool serviceOpen() const noexcept { return board_.open_service().has_value(); }
    [[nodiscard]] bool listed() const noexcept { return listed_; }
    void setListed(bool listed);

    /// Start timer ``uid``, or pause it while it runs.
    Q_INVOKABLE void startOrPause(const QString& uid);
    Q_INVOKABLE void resetTimer(const QString& uid);

    /// The settings a new timer starts with.
    Q_INVOKABLE [[nodiscard]] QVariantMap newFields() const;
    /// Every timer's of service ``service_id``, in order.
    Q_INVOKABLE [[nodiscard]] QVariantList fieldsOfService(qint64 service_id) const { return fields_at(service_id); }
    /// Keep ``fields``: a new timer of the library's own, or the one of them
    /// they name as it is now set. A service's are kept with its other
    /// settings (LibraryController::updateService).
    Q_INVOKABLE [[nodiscard]] QString keepTimer(const QVariantMap& fields);
    Q_INVOKABLE [[nodiscard]] QString deleteTimer(const QString& uid);
    /// Move the library's own timer ``uid`` up its list by one (-1), or down
    /// it (1).
    Q_INVOKABLE [[nodiscard]] QString moveTimer(const QString& uid, int by);

    /// Why ``name`` may not join ``names`` (``timer_name_taken``).
    Q_INVOKABLE [[nodiscard]] QString nameRefusal(const QString& name, const QStringList& names) const;
    /// Whether a clock finds the same timer by either name.
    Q_INVOKABLE [[nodiscard]] bool sameName(const QString& a, const QString& b) const;
    /// What is lost when no timer is called ``name`` any more, a service's or
    /// the library's: where a clock looks for one (``db::clocks_looking_for``),
    /// in a sentence. "" when none does.
    Q_INVOKABLE [[nodiscard]] QString clocksNote(const QString& name, bool service);

    /// ``seconds`` as a timer shows them, and back (``scene::parse_timer``):
    /// -1 for what is not a length of time.
    Q_INVOKABLE [[nodiscard]] QString lengthText(int seconds) const;
    Q_INVOKABLE [[nodiscard]] int parseLength(const QString& text) const;

    // ---- For tests ----------------------------------------------------
    /// Wait until how the timers run is written.
    void finish_saving() { saves_.waitForDone(); }

    /// The computer's clock, and platform::since_boot_ms at the same moment.
    struct Clocks {
        QDateTime now;
        std::int64_t since_boot_ms = 0;
    };
    /// Read these clocks and not the computer's.
    void set_clocks(std::function<Clocks()> clocks) { clocks_ = std::move(clocks); }

signals:
    // Neither is for time passing.
    /// The timers changed, or how any number of them run, or another service
    /// is open: read all again.
    void timersChanged();
    /// Only how timer ``uid`` runs changed; or, for the service's start
    /// (``model::k_service_start_timer``), what it counts to.
    void runChanged(const QString& uid);
    void listedChanged();
    void shownTabChanged();
    void errorOccurred(const QString& message);

private:
    /// The time, with the runs moved along first if the clock was set.
    [[nodiscard]] QDateTime now();
    /// The settings of every timer of service ``service_id``, or of the
    /// library's own for none.
    [[nodiscard]] QVariantList fields_at(std::optional<std::int64_t> service_id) const;
    /// Fill the lists with what the timers read now, and while they are on
    /// screen, do it again as the first of them changes.
    void list_timers();
    /// Write how the timers run.
    void save();
    /// Tell the operator what a write came to: nothing when it was done, or
    /// when they know already why it is refused.
    void tell(const OffGui<std::optional<QString>>& saved);
    /// Timer ``uid`` was ``worked``: keep that, and say so. Returns it.
    bool worked(std::string_view uid, bool worked);

    OpenLibrary& library_;
    session::TimerBoard board_;
    std::function<Clocks()> clocks_;
    /// ``Clocks::now`` less ``since_boot_ms``, when they were last read.
    std::optional<std::int64_t> clocks_apart_;
    /// What the open library's runs are kept under.
    std::string store_key_;
    /// ``refresh`` read everything. Until it has, nothing is written: it would
    /// put nothing in place of what is kept.
    bool loaded_ = false;
    QTimer clock_check_;
    TimerListModel service_list_;
    TimerListModel global_list_;
    QString shown_tab_;
    bool listed_ = false;
    QTimer list_tick_;
    /// Writes the runs. Nothing else uses their store until it is done.
    QThreadPool saves_;
};

}  // namespace seventhslide::app
