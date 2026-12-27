#include "live_source_list_model.hpp"

#include "list_model_replace.hpp"

#include <map>
#include <utility>

namespace seventhslide::app {

int LiveSourceListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant LiveSourceListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= rowCount()) {
        return {};
    }
    const Row& row = rows_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case KeyRole:
        return row.key;
    case KindRole:
        return row.kind;
    case KindLabelRole:
        return row.kind_label;
    case NameRole:
        return row.name;
    case UrlRole:
        return row.url;
    case DetailRole:
        return row.detail;
    case SignalRole:
        return row.signal;
    case ThumbRole:
        return row.thumb;
    default:
        return {};
    }
}

QHash<int, QByteArray> LiveSourceListModel::roleNames() const
{
    return {
        {KeyRole, "key"},
        {KindRole, "kind"},
        {KindLabelRole, "kindLabel"},
        {NameRole, "name"},
        {UrlRole, "url"},
        {DetailRole, "detail"},
        {SignalRole, "signal"},
        {ThumbRole, "thumb"},
    };
}

void LiveSourceListModel::set_rows(std::vector<Row> rows)
{
    std::map<QString, int> seen;
    for (Row& row : rows) {
        row.nth = seen[row.key]++;
    }
    RowSteps::replace(
        *this, rows_, std::move(rows), [](const Row& row) { return std::pair(row.key, row.nth); },
        Reordered::Carried);
}

} // namespace seventhslide::app
