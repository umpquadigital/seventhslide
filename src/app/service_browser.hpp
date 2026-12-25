#pragma once

// What the Services window lists: the library's services by date (by time
// within a day, a service with no date last) or by name, narrowed to the
// tags picked and a search; and the tags in use, with counts.
//
// A row per service shown. While the same services stay in the same order, a
// change updates rows in place: a row being edited keeps its delegate, and the
// field being typed in.
//
// QML: ``ServiceBrowser { services: session.library.services; filterTags: [...];
// search: ...; sortKey: "name" }``.

#include "service_list_model.hpp"

#include <QtQml/qqmlregistration.h>
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QPointer>
#include <QQmlParserStatus>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <cstdint>
#include <vector>

namespace seventhslide::app {

class ServiceBrowser : public QAbstractListModel, public QQmlParserStatus {
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT

    Q_PROPERTY(seventhslide::app::ServiceListModel* services READ services WRITE setServices
                   NOTIFY servicesChanged)
    /// Only services with every one of these tags (any case); none, all.
    Q_PROPERTY(QStringList filterTags READ filterTags WRITE setFilterTags NOTIFY filterTagsChanged)
    /// Services whose name or a tag contains this (any case).
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY searchChanged)
    /// "date" (the default: by day, then time) or "name".
    Q_PROPERTY(QString sortKey READ sortKey WRITE setSortKey NOTIFY sortChanged)
    /// A to Z, or oldest day first; the default, false, is newest first.
    Q_PROPERTY(bool sortAscending READ sortAscending WRITE setSortAscending NOTIFY sortChanged)
    /// ``[{name, count}]`` over every service, by name.
    Q_PROPERTY(QVariantList tags READ tags NOTIFY changed)
    /// The services shown, in the order shown.
    Q_PROPERTY(QVariantList shownIds READ shownIds NOTIFY changed)

public:
    enum Roles {
        ServiceIdRole = Qt::UserRole + 1,
        NameRole,
        /// The time as the locale writes it; "" for no date.
        TimeLabelRole,
        IsOpenRole,
        /// The day shortened ("Sat, Mar 7, 2026"); "" for no date.
        DateLabelRole,
    };
    Q_ENUM(Roles)

    explicit ServiceBrowser(QObject* parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] ServiceListModel* services() const noexcept { return services_; }
    void setServices(ServiceListModel* services);
    [[nodiscard]] QStringList filterTags() const { return filter_tags_; }
    void setFilterTags(const QStringList& tags);
    [[nodiscard]] QString search() const { return search_; }
    void setSearch(const QString& search);
    [[nodiscard]] QString sortKey() const { return sort_key_; }
    void setSortKey(const QString& key);
    [[nodiscard]] bool sortAscending() const noexcept { return sort_ascending_; }
    void setSortAscending(bool ascending);

    [[nodiscard]] QVariantList tags() const { return tags_; }
    [[nodiscard]] QVariantList shownIds() const;

    // Made by QML, it reads its inputs once they are all set: a binding that
    // first reads it must not see it change while it reads.
    void classBegin() override { complete_ = false; }
    void componentComplete() override;

signals:
    void servicesChanged();
    void filterTagsChanged();
    void searchChanged();
    void sortChanged();
    void changed();

private:
    struct Row {
        std::int64_t id = -1;
        QString name;
        QString time_label;
        bool open = false;
        QString date_label;
    };

    /// The services changed, shown as they were; or how they are shown, which
    /// starts over from the top unless the rows are the same.
    enum class Rebuild { SameView, NewView };
    void rebuild(Rebuild what = Rebuild::NewView);
    friend struct RowSteps;

    QPointer<ServiceListModel> services_;
    QStringList filter_tags_;
    QString search_;
    QString sort_key_ = QStringLiteral("date");
    bool sort_ascending_ = false;
    std::vector<Row> rows_;
    QVariantList tags_;
    bool complete_ = true;
};

} // namespace seventhslide::app
