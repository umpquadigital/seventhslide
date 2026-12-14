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
}

void PickedRowsModel::bump()
{
    ++revision_;
    emit revisionChanged();
}

void PickedRowsModel::setPicked(int row)
{
    if ((row != -1 && !has(row)) || row == picked_) {
        return;
    }
    picked_ = row;
    emit pickedChanged();
}

void PickedRowsModel::pick(int row)
{
    if (!has(row)) {
        return;
    }
    if (row != picked_) {
        const int before = count();
        const int closing = picked_;
        letGo();
        if (count() < before && closing < row) {
            row -= 1;
        }
    }
    setPicked(row);
}

void PickedRowsModel::letGo()
{
    const int closing = picked_;
    setPicked(-1);
    removeIfEmpty(closing);
}

void PickedRowsModel::removeIfEmpty(int row)
{
    if (has(row) && empty_at(row)) {
        remove(row);
    }
}

void PickedRowsModel::removed(int row)
{
    if (picked_ == row) {
        setPicked(-1);
    } else if (picked_ > row) {
        setPicked(picked_ - 1);
    }
}

void PickedRowsModel::moved(int from, int to)
{
    if (picked_ == from) {
        picked_ = to;
    } else if (from < picked_ && picked_ <= to) {
        picked_ -= 1;
    } else if (to <= picked_ && picked_ < from) {
        picked_ += 1;
    } else {
        return;
    }
    emit pickedChanged();
}

} // namespace seventhslide::app
