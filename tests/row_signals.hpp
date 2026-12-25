#pragma once

// What a list model tells the views of it, counted.

#include <QAbstractItemModel>
#include <QObject>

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

}  // namespace seventhslide::test
