#include "author_list_model.hpp"
#include "list_model_replace.hpp"

#include <QVariantMap>

#include <algorithm>

namespace seventhslide::app {
namespace {

const QString k_type = QStringLiteral("type");
const QString k_lang = QStringLiteral("lang");

[[nodiscard]] QVariantMap credit(const QString& type, const QString& lang = {})
{
    return {{k_type, type}, {k_lang, lang}};
}

} // namespace

int AuthorListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant AuthorListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || !has_row(index.row())) {
        return {};
    }
    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case NameRole:
        return row.name;
    case CreditsRole:
        return row.credits;
    default:
        return {};
    }
}

QHash<int, QByteArray> AuthorListModel::roleNames() const
{
    return {{NameRole, "name"}, {CreditsRole, "credits"}};
}

void AuthorListModel::load(const QVariantList& authors)
{
    reset_pick();
    beginResetModel();
    rows_.clear();
    for (const auto& entry : authors) {
        const auto map = entry.toMap();
        Row row{map.value(QStringLiteral("name")).toString().trimmed(), {}};
        if (row.name.isEmpty()) {
            continue;
        }
        for (const auto& raw : map.value(QStringLiteral("roles")).toList()) {
            const auto r = raw.toMap();
            const auto type = r.value(k_type).toString();
            if (!type.isEmpty()) {
                row.credits.push_back(credit(type, r.value(k_lang).toString()));
            }
        }
        rows_.push_back(std::move(row));
    }
    endResetModel();
    emit countChanged();
}

void AuthorListModel::clear()
{
    load({});
}

void AuthorListModel::append(const QString& name)
{
    beginInsertRows({}, count(), count());
    rows_.push_back(Row{name, {}});
    endInsertRows();
    emit countChanged();
}

void AuthorListModel::remove(int row)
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

void AuthorListModel::move(int from, int to)
{
    if (!has_row(from) || !has_row(to) || from == to) {
        return;
    }
    beginMoveRows({}, from, from, {}, move_destination(from, to));
    move_element(rows_, static_cast<std::size_t>(from), static_cast<std::size_t>(to));
    endMoveRows();
    moved(from, to);
}

bool AuthorListModel::empty_at(int row) const
{
    return has_row(row) && name_at(row).trimmed().isEmpty();
}

QString AuthorListModel::name_at(int row) const
{
    return has_row(row) ? rows_[static_cast<std::size_t>(row)].name : QString();
}

void AuthorListModel::setName(int row, const QString& name)
{
    if (!has_row(row)) {
        return;
    }
    rows_[static_cast<std::size_t>(row)].name = name;
    const auto at = index(row);
    emit dataChanged(at, at, {NameRole});
}

QVariantList AuthorListModel::credits_at(int row) const
{
    return has_row(row) ? rows_[static_cast<std::size_t>(row)].credits : QVariantList();
}

void AuthorListModel::set_credits(int row, QVariantList credits)
{
    rows_[static_cast<std::size_t>(row)].credits = std::move(credits);
    const auto at = index(row);
    emit dataChanged(at, at, {CreditsRole});
}

void AuthorListModel::toggleCredit(int row, const QString& type)
{
    if (!has_row(row)) {
        return;
    }
    auto credits = credits_at(row);
    const auto found = std::ranges::find_if(
        credits, [&](const QVariant& c) { return c.toMap().value(k_type) == type; });
    if (found != credits.end()) {
        credits.erase(found);
    } else {
        credits.push_back(credit(type));
    }
    set_credits(row, std::move(credits));
}

QVariantList AuthorListModel::authors() const
{
    QVariantList out;
    for (const auto& row : rows_) {
        const auto name = row.name.trimmed();
        if (!name.isEmpty()) {
            out.push_back(QVariantMap{{QStringLiteral("name"), name},
                                      {QStringLiteral("roles"), row.credits}});
        }
    }
    return out;
}

} // namespace seventhslide::app
