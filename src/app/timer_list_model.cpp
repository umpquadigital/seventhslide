#include "timer_list_model.hpp"

#include "list_model_replace.hpp"

#include <algorithm>
#include <utility>

namespace seventhslide::app {

TimerListModel::TimerListModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int TimerListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant TimerListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || static_cast<std::size_t>(index.row()) >= rows_.size()) {
        return {};
    }
    const Row& row = rows_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case UidRole:
        return QString::fromStdString(row.id);
    case NameRole:
        return row.name;
    case TimeRole:
        return row.time;
    case ProgressRole:
        return row.progress;
    case RunningRole:
        return row.running;
    case StartedRole:
        return row.started;
    case WorkedRole:
        return row.worked;
    default:
        return {};
    }
}

QHash<int, QByteArray> TimerListModel::roleNames() const
{
    return {
        {UidRole, "uid"},         {NameRole, "name"},       {TimeRole, "time"},     {ProgressRole, "progress"},
        {RunningRole, "running"}, {StartedRole, "started"}, {WorkedRole, "worked"},
    };
}

void TimerListModel::set_rows(std::vector<Row> rows)
{
    if (rows == rows_) {
        return;
    }
    RowSteps::replace(*this, rows_, std::move(rows), &Row::id);
    emit pickedChanged();
}

QVariantMap TimerListModel::picked() const
{
    if (rows_.empty()) {
        return {};
    }
    auto row = std::ranges::find(rows_, picked_, &Row::id);
    if (row == rows_.end()) {
        row = std::ranges::find(rows_, true, &Row::worked);
    }
    const auto at = index(row != rows_.end() ? static_cast<int>(row - rows_.begin()) : 0);
    QVariantMap out;
    const auto roles = roleNames();
    for (const auto& [role, name] : roles.asKeyValueRange()) {
        out.insert(QString::fromLatin1(name), data(at, role));
    }
    return out;
}

void TimerListModel::pick(const QString& uid)
{
    picked_ = uid.toStdString();
    emit pickedChanged();
}

}  // namespace seventhslide::app
