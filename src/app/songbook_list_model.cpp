#include "songbook_list_model.hpp"

#include <QVariantMap>

namespace seventhslide::app {
namespace {

const QString k_name = QStringLiteral("name");
const QString k_entry = QStringLiteral("entry");
const QString k_tune = QStringLiteral("tune");

} // namespace

int SongbookListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant SongbookListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || !has_row(index.row())) {
        return {};
    }
    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case NameRole:
        return row.name;
    case EntryRole:
        return row.entry;
    case TuneRole:
        return row.tune;
    default:
        return {};
    }
}

QHash<int, QByteArray> SongbookListModel::roleNames() const
{
    return {{NameRole, "name"}, {EntryRole, "entry"}, {TuneRole, "tune"}};
}

void SongbookListModel::load(const QVariantList& songbooks)
{
    reset_pick();
    beginResetModel();
    rows_.clear();
    for (const auto& raw : songbooks) {
        const auto map = raw.toMap();
        Row row{map.value(k_name).toString().trimmed(), map.value(k_entry).toString().trimmed(),
                map.value(k_tune).toString().trimmed()};
        if (!row.empty()) {
            rows_.push_back(std::move(row));
        }
    }
    endResetModel();
    emit countChanged();
}

void SongbookListModel::clear()
{
    load({});
}

void SongbookListModel::append()
{
    beginInsertRows({}, count(), count());
    rows_.push_back(Row{});
    endInsertRows();
    emit countChanged();
}

void SongbookListModel::remove(int row)
{
    if (!has_row(row)) {
        return;
    }
    beginRemoveRows({}, row, row);
    rows_.erase(rows_.begin() + row);
    endRemoveRows();
    emit countChanged();
    removed(row);
}

void SongbookListModel::setField(int row, const QString& field, const QString& value)
{
    if (!has_row(row)) {
        return;
    }
    auto& r = rows_[static_cast<std::size_t>(row)];
    QString* target = nullptr;
    int role = 0;
    if (field == k_name) {
        target = &r.name;
        role = NameRole;
    } else if (field == k_entry) {
        target = &r.entry;
        role = EntryRole;
    } else if (field == k_tune) {
        target = &r.tune;
        role = TuneRole;
    } else {
        return;
    }
    const auto text = value.trimmed();
    if (*target == text) {
        return;
    }
    *target = text;
    const auto at = index(row);
    emit dataChanged(at, at, {role});
}

bool SongbookListModel::empty_at(int row) const
{
    return has_row(row) && rows_[static_cast<std::size_t>(row)].empty();
}

QVariantList SongbookListModel::songbooks() const
{
    QVariantList out;
    for (const auto& row : rows_) {
        if (!row.empty()) {
            out.push_back(QVariantMap{{k_name, row.name}, {k_entry, row.entry}, {k_tune, row.tune}});
        }
    }
    return out;
}

} // namespace seventhslide::app
