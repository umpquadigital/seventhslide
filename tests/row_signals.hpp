#pragma once

// What a list model tells the views of it, counted, and what its rows hold,
// read through roles as a view does.

#include <QAbstractItemModel>
#include <QModelIndex>
#include <QObject>
#include <QStringList>
#include <QVariant>

namespace seventhslide::test {

/// Every signal a list model tells a view its rows changed by, counted
/// while this lives.
struct RowSignals {
    explicit RowSignals(QAbstractItemModel& model)
    {
        QObject::connect(&model, &QAbstractItemModel::modelReset, &context, [this] { ++resets; });
        QObject::connect(&model, &QAbstractItemModel::rowsRemoved, &context, [this] { ++removes; });
        QObject::connect(&model, &QAbstractItemModel::rowsInserted, &context, [this] { ++inserts; });
        QObject::connect(&model, &QAbstractItemModel::rowsMoved, &context, [this] { ++moves; });
        QObject::connect(&model, &QAbstractItemModel::layoutChanged, &context, [this] { ++layouts; });
        QObject::connect(&model, &QAbstractItemModel::dataChanged, &context, [this] { ++changes; });
    }

    /// Whether the same rows are in the same places; one may read otherwise.
    [[nodiscard]] bool rows_untouched() const { return resets + removes + inserts + moves + layouts == 0; }

    /// How many were told, of any kind.
    [[nodiscard]] int total() const { return resets + removes + inserts + moves + layouts + changes; }

    /// The connections end with it.
    QObject context;
    int resets = 0;
    int removes = 0;
    int inserts = 0;
    int moves = 0;
    int layouts = 0;
    int changes = 0;
};

/// What row ``row`` gives for ``role``; empty when there is no such row.
[[nodiscard]] inline QVariant cell(const QAbstractItemModel& model, int row, int role)
{
    return model.data(model.index(row, 0), role);
}

/// What every row gives for ``role``, in order, each as the type ``List``
/// holds, which has to be one a QVariant converts to: a QString unless said.
template <class List = QStringList>
[[nodiscard]] List role_values(const QAbstractItemModel& model, int role)
{
    List out;
    for (int row = 0; row < model.rowCount(); ++row) {
        out.push_back(cell(model, row, role).template value<typename List::value_type>());
    }
    return out;
}

/// The first row that gives ``value`` for ``role``. When none does the index
/// is not valid, and reads as empty for every role. ``value`` is of the role's
/// own type: a QString for a text, a qint64 for an id.
[[nodiscard]] inline QModelIndex row_with(const QAbstractItemModel& model, int role, const QVariant& value)
{
    return model.match(model.index(0, 0), role, value, 1, Qt::MatchExactly).value(0);
}

}  // namespace seventhslide::test
