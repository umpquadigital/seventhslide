#include "service_browser.hpp"

#include "list_model_replace.hpp"

#include <seventhslide/db/search_text.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/util/strings.hpp>

#include <QCollator>
#include <QLocale>
#include <QStringList>
#include <QVariantMap>

#include <utility>

#include <algorithm>
#include <vector>

namespace seventhslide::app {

namespace {

/// ``s`` carries ``tag``, by the rule that counts tags (db::service_tag_counts),
/// so a tag lists the services its count counted.
bool has_tag(const model::Service& s, const std::string& tag)
{
    return std::ranges::any_of(s.tags, [&tag](const std::string& t) {
        return util::iequals(t, tag);
    });
}

bool matches(const model::Service& s, const db::SearchQuery& query)
{
    if (query.matches(std::string_view(s.name))) {
        return true;
    }
    return std::ranges::any_of(s.tags, [&query](const std::string& t) {
        return query.matches(std::string_view(t));
    });
}

/// The locale's long date with its day and month names shortened: "Fri, Apr
/// 3, 2026" where the long one is "Friday, April 3, 2026".
QString medium_date_format(const QLocale& locale)
{
    // The language's own long date, not the system's: macOS's long style has
    // no weekday ("March 7, 2026"), and the day is the point here.
    const QLocale named(locale.language(), locale.script(), locale.territory());
    QString format = named.dateFormat(QLocale::LongFormat);
    format.replace(QStringLiteral("dddd"), QStringLiteral("ddd"));
    format.replace(QStringLiteral("MMMM"), QStringLiteral("MMM"));
    return format;
}

}  // namespace

ServiceBrowser::ServiceBrowser(QObject* parent)
    : QAbstractListModel(parent)
{
    connect(this, &ServiceBrowser::viewChanged, this, [this] { rebuild(); });
}

void ServiceBrowser::setServices(ServiceListModel* services)
{
    if (services_ == services) {
        return;
    }
    if (services_) {
        disconnect(services_, nullptr, this, nullptr);
    }
    services_ = services;
    if (services_) {
        connect(services_, &ServiceListModel::servicesChanged, this, [this] { rebuild(Rebuild::SameView); });
    }
    rebuild();
}

void ServiceBrowser::componentComplete()
{
    complete_ = true;
    rebuild();
}

int ServiceBrowser::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant ServiceBrowser::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || static_cast<std::size_t>(index.row()) >= rows_.size()) {
        return {};
    }
    const Row& r = rows_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case ServiceIdRole:
        return QVariant::fromValue<qint64>(r.id);
    case NameRole:
        return r.name;
    case TimeLabelRole:
        return r.when.isValid() ? QLocale().toString(r.when.time(), QLocale::ShortFormat) : QString();
    case IsOpenRole:
        return r.open;
    case DateLabelRole:
        return r.when.isValid() ? QLocale().toString(r.when.date(), medium_date_format(QLocale())) : QString();
    default:
        return {};
    }
}

QHash<int, QByteArray> ServiceBrowser::roleNames() const
{
    return {
        {ServiceIdRole, "serviceId"},
        {NameRole, "name"},
        {TimeLabelRole, "timeLabel"},
        {IsOpenRole, "isOpen"},
        {DateLabelRole, "dateLabel"},
    };
}

QVariantList ServiceBrowser::shownIds() const
{
    QVariantList out;
    for (const auto& r : rows_) {
        out.push_back(QVariant::fromValue<qint64>(r.id));
    }
    return out;
}

void ServiceBrowser::rebuild(Rebuild what)
{
    if (!complete_) {
        return;
    }
    tags_.clear();
    std::vector<Row> next;
    if (services_) {
        const auto& all = services_->services();
        for (const auto& t : db::service_tag_counts(all)) {
            tags_.push_back(QVariantMap{{QStringLiteral("name"), QString::fromStdString(t.name)},
                                        {QStringLiteral("count"), t.count}});
        }

        const db::SearchQuery query(search_);
        const auto open = services_->open_service_id();
        for (const auto& s : all) {
            const bool tagged = std::ranges::all_of(
                filter_tags_, [&s](const QString& tag) { return has_tag(s, tag.toStdString()); });
            if (s.id && tagged && matches(s, query)) {
                next.push_back({*s.id, QString::fromStdString(s.name), db::service_date(s.service_at),
                                open == s.id});
            }
        }
        // By day (newest first unless ascending), earliest time first within
        // it, no date last; or by name, one name's services newest first.
        // Ties keep the library's order.
        const bool by_name = sort_key_ == QLatin1String("name");
        const bool oldest_first = sort_ascending_ && !by_name;
        const QCollator& collator = db::name_collator();
        std::ranges::stable_sort(next, [&](const Row& a, const Row& b) {
            if (by_name) {
                if (const int order = collator.compare(a.name, b.name); order != 0) {
                    return sort_ascending_ ? order < 0 : order > 0;
                }
            }
            if (a.when.isValid() != b.when.isValid()) {
                return a.when.isValid();
            }
            if (a.when.date() != b.when.date()) {
                return (a.when.date() < b.when.date()) == oldest_first;
            }
            return a.when.time() < b.when.time();
        });
    }

    // The same services in the same order change where they are, in a new
    // view too.
    const bool same = std::ranges::equal(next, rows_, {}, &Row::id, &Row::id);
    if (same || what == Rebuild::SameView) {
        RowSteps::replace(*this, rows_, std::move(next), [](const Row& row) { return row.id; });
    } else {
        beginResetModel();
        rows_ = std::move(next);
        endResetModel();
    }
    emit changed();
}

} // namespace seventhslide::app
