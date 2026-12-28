#pragma once

// A song's songbooks as the song editor edits them, a row per hymnal, in the
// order they were added. Core trims and validates what is saved
// (``model::songbooks_from_json``).

#include "picked_rows_model.hpp"

#include <QtQml/qqmlregistration.h>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariantList>

#include <vector>

namespace seventhslide::app {

class SongbookListModel : public PickedRowsModel {
    Q_OBJECT
    QML_ELEMENT

public:
    enum Roles {
        /// The book's name.
        NameRole = Qt::UserRole + 1,
        /// The song's number in it.
        EntryRole,
        /// The tune the book sets it to.
        TuneRole,
    };

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    /// Replace the rows with ``songbooks`` (``[{name, entry, tune}]`` as a
    /// song stores them).
    Q_INVOKABLE void load(const QVariantList& songbooks);
    /// A new, empty row at the end.
    Q_INVOKABLE void append();
    void remove(int row) override;

    /// Set ``field`` (``name``, ``entry`` or ``tune``) of ``row`` to ``value``,
    /// trimmed.
    Q_INVOKABLE void setField(int row, const QString& field, const QString& value);
    /// Whether ``row`` holds nothing yet (one added and left as it was).
    [[nodiscard]] bool empty_at(int row) const override;

    /// What Save stores: ``[{name, entry, tune}]``, empty rows left out.
    Q_INVOKABLE [[nodiscard]] QVariantList songbooks() const;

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

    std::vector<Row> rows_;
};

} // namespace seventhslide::app
