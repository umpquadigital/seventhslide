#include "service_browser.hpp"

#include "list_model_replace.hpp"

#include <seventhslide/db/search_text.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/util/strings.hpp>

#include <QCollator>
#include <QDateTime>
#include <QLocale>
#include <QStringList>
#include <QVariantMap>

#include <utility>

#include <algorithm>
#include <cstdint>
#include <optional>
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
    emit servicesChanged();
    rebuild();
}

void ServiceBrowser::setFilterTags(const QStringList& tags)
{
    if (filter_tags_ == tags) {
        return;
    }
    filter_tags_ = tags;
    emit filterTagsChanged();
    rebuild();
}

void ServiceBrowser::setSearch(const QString& search)
{
    if (search_ == search) {
        return;
    }
    search_ = search;
    emit searchChanged();
    rebuild();
}

void ServiceBrowser::setSortKey(const QString& key)
{
    const QString k = key == QStringLiteral("name") ? key : QStringLiteral("date");
    if (sort_key_ == k) {
        return;
    }
    sort_key_ = k;
    emit sortChanged();
    rebuild();
}

void ServiceBrowser::setSortAscending(bool ascending)
{
    if (sort_ascending_ == ascending) {
        return;
    }
    sort_ascending_ = ascending;
    emit sortChanged();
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
    if (!index.isValid() || index.row() < 0 || static_cast<std::size_t>(index.row()) >= rows_.size()) {
        return {};
    }
    const Row& r = rows_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case ServiceIdRole:
        return QVariant::fromValue<qint64>(r.id);
    case NameRole:
        return r.name;
    case TimeLabelRole:
        return r.time_label;
    case IsOpenRole:
        return r.open;
    case DateLabelRole:
        return r.date_label;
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
        std::vector<std::string> wanted;
        for (const auto& t : filter_tags_) {
            if (!t.isEmpty()) {
                wanted.push_back(t.toStdString());
            }
        }
        const auto has_every_tag = [&wanted](const model::Service& s) {
            return std::ranges::all_of(wanted, [&s](const std::string& t) { return has_tag(s, t); });
        };
        // Each shown service's date and name, read once for the sort and
        // its row.
        struct Shown {
            const model::Service* service;
            QDateTime when;
            QString name;
        };
        std::vector<Shown> shown;
        for (const auto& s : all) {
            if (s.id && has_every_tag(s) && matches(s, query)) {
                shown.push_back({&s, db::service_date(s.service_at), QString::fromStdString(s.name)});
            }
        }
        // By day (newest first unless ascending), earliest time first within
        // it, no date last; or by name, one name's services newest first.
        // Ties keep the library's order.
        const bool up = sort_ascending_;
        const auto by_day = [](const Shown& a, const Shown& b, bool ascending) {
            const QDateTime& wa = a.when;
            const QDateTime& wb = b.when;
            if (wa.isValid() != wb.isValid()) {
                return wa.isValid() ? -1 : 1;
            }
            if (!wa.isValid()) {
                return 0;
            }
            if (wa.date() != wb.date()) {
                return (wa.date() < wb.date()) == ascending ? -1 : 1;
            }
            return wa.time() < wb.time() ? -1 : (wb.time() < wa.time() ? 1 : 0);
        };
        if (sort_key_ == QStringLiteral("name")) {
            const QCollator& c = db::name_collator();
            std::ranges::stable_sort(shown, [&](const Shown& a, const Shown& b) {
                const int by_name = c.compare(a.name, b.name);
                if (by_name != 0) {
                    return up ? by_name < 0 : by_name > 0;
                }
                return by_day(a, b, false) < 0;
            });
        } else {
            std::ranges::stable_sort(shown, [&](const Shown& a, const Shown& b) {
                return by_day(a, b, up) < 0;
            });
        }

        const QLocale locale;
        const QString medium_date = medium_date_format(locale);
        const std::optional<std::int64_t> open = services_->open_service_id();
        for (auto& [s, w, name] : shown) {
            Row r;
            // NOLINTNEXTLINE(bugprone-unchecked-optional-access): shown holds only services with an id.
            r.id = *s->id;
            r.name = std::move(name);
            r.time_label = w.isValid() ? locale.toString(w.time(), QLocale::ShortFormat) : QString();
            r.open = open && *open == r.id;
            r.date_label = w.isValid() ? locale.toString(w.date(), medium_date) : QString();
            next.push_back(std::move(r));
        }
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
