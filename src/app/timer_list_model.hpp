#pragma once

// One tab of the Timers panel: the open service's timers, or the library's
// own, with what each reads now, and which of them the panel's buttons work.
// TimersController fills it.

#include <QtQml/qqmlregistration.h>
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariant>
#include <QVariantMap>

#include <string>
#include <vector>

namespace seventhslide::app {

class TimerListModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The session's timers list them: session.timers.serviceList")

    /// The timer picked, by its roles: the one last ``pick``ed while it is
    /// listed, or else the first the operator can start. Empty with none.
    Q_PROPERTY(QVariantMap picked READ picked NOTIFY pickedChanged)

public:
    enum Roles {
        UidRole = Qt::UserRole + 1,
        NameRole,
        TimeRole,
        ProgressRole,
        RunningRole,
        StartedRole,
        WorkedRole,
    };

    struct Row {
        std::string id;
        QString name;
        /// What it reads, as a clock that goes into overtime shows it: "4:05";
        /// "-0:45" for a countdown past its end.
        QString time;
        /// How much of what it counts has gone, 0 to 1. One with no length,
        /// counting up without a limit or to a time, stays at 0 until its
        /// time comes.
        double progress = 0;
        bool running = false;
        /// It has something to reset.
        bool started = false;
        /// The operator starts and stops it; not one that counts to a time.
        bool worked = false;

        [[nodiscard]] bool operator==(const Row&) const = default;
    };

    explicit TimerListModel(QObject* parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    /// Show ``rows``. The same timers change in place, so a menu open on one
    /// stays; others reset.
    void set_rows(std::vector<Row> rows);
    [[nodiscard]] const std::vector<Row>& rows() const noexcept { return rows_; }

    [[nodiscard]] QVariantMap picked() const;
    Q_INVOKABLE void pick(const QString& uid);

signals:
    /// Another timer is picked, or what the one picked reads changed.
    void pickedChanged();

private:
    friend struct RowSteps;

    std::vector<Row> rows_;
    /// The timer last picked, by uid; it may be gone.
    std::string picked_;
};

}  // namespace seventhslide::app
