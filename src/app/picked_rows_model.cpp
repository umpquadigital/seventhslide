#include "picked_rows_model.hpp"

namespace seventhslide::app {

PickedRowsModel::PickedRowsModel(QObject* parent)
    : QAbstractListModel(parent)
{
    connect(this, &QAbstractListModel::dataChanged, this, &PickedRowsModel::bump);
    connect(this, &QAbstractListModel::rowsInserted, this, &PickedRowsModel::bump);
    connect(this, &QAbstractListModel::rowsRemoved, this, &PickedRowsModel::bump);
    connect(this, &QAbstractListModel::rowsMoved, this, &PickedRowsModel::bump);
    connect(this, &QAbstractListModel::modelReset, this, &PickedRowsModel::bump);
    connect(this, &QAbstractListModel::rowsInserted, this, &PickedRowsModel::countChanged);
    connect(this, &QAbstractListModel::rowsRemoved, this, &PickedRowsModel::countChanged);
    connect(this, &QAbstractListModel::modelReset, this, &PickedRowsModel::countChanged);
}

void PickedRowsModel::bump()
{
    ++revision_;
    emit revisionChanged();
}

void PickedRowsModel::setPicked(int row)
{
    if (row == -1 || has_row(row)) {
        pick_ = index(row);
        follow_pick();
    }
}

void PickedRowsModel::pick(int row)
{
    if (!has_row(row) || row == picked_) {
        return;
    }
    const QPersistentModelIndex next = index(row);
    letGo();
    setPicked(next.row());
}

void PickedRowsModel::letGo()
{
    const int closing = picked_;
    setPicked(-1);
    removeIfEmpty(closing);
}

void PickedRowsModel::removeIfEmpty(int row)
{
    if (has_row(row) && empty_at(row)) {
        remove(row);
    }
}

void PickedRowsModel::follow_pick()
{
    if (picked_ != pick_.row()) {
        picked_ = pick_.row();
        emit pickedChanged();
    }
}

} // namespace seventhslide::app
