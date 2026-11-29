#pragma once

// A song's songbooks as the song editor edits them: one row per hymnal, with
// the book's name, the song's number in it and the tune it is set to there.
// Rows keep the order they were added in. The song editor's state creates one
// (``SongbookListModel {}``) and saves ``songbooks()``; core trims and
// validates what is saved (``model::songbooks_from_json``), so these rules
// only shape the editing.

#include <QtQml/qqmlregistration.h>
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariantList>

#include <vector>

namespace seventhslide::app {

class SongbookListModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        /// The book's name.
        NameRole = Qt::UserRole + 1,
        /// The song's number in it.
        EntryRole,
        /// The tune the book sets it to.
        TuneRole,
    };
    Q_ENUM(Roles)

    using QAbstractListModel::QAbstractListModel;

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    [[nodiscard]] int count() const noexcept { return static_cast<int>(rows_.size()); }

    /// Replace the rows with ``songbooks`` (``[{name, entry, tune}]`` as a
    /// song stores them).
    Q_INVOKABLE void load(const QVariantList& songbooks);
    Q_INVOKABLE void clear();
    /// A new, empty row at the end.
    Q_INVOKABLE void append();
    Q_INVOKABLE void remove(int row);

    /// Set ``field`` (``name``, ``entry`` or ``tune``) of ``row`` to ``value``,
    /// trimmed.
    Q_INVOKABLE void setField(int row, const QString& field, const QString& value);
    /// Whether ``row`` holds nothing yet (one added and left as it was).
    Q_INVOKABLE [[nodiscard]] bool isEmptyAt(int row) const;

    /// What Save stores: ``[{name, entry, tune}]``, empty rows left out.
    Q_INVOKABLE [[nodiscard]] QVariantList songbooks() const;

signals:
    void countChanged();

private:
    struct Row {
        QString name;
        QString entry;
        QString tune;

        [[nodiscard]] bool empty() const noexcept
        {
            return name.isEmpty() && entry.isEmpty() && tune.isEmpty();
        }
    };

    [[nodiscard]] bool has_row(int row) const noexcept
    {
        return row >= 0 && row < count();
    }

    std::vector<Row> rows_;
};

} // namespace seventhslide::app
