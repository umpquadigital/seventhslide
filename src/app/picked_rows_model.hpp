#pragma once

// A list the song editor edits one row at a time (a song's authors, its
// songbooks): the row picked, and the rule that a row let go of with nothing
// in it goes, the rows below it moving up one. A model built on it says what
// an empty row is, picks none before a reset, and calls ``follow_pick`` once
// rows have gone or moved.

#include <QtQml/qqmlregistration.h>
#include <QAbstractListModel>
#include <QPersistentModelIndex>

namespace seventhslide::app {

class PickedRowsModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    /// The row picked, -1 for none. Set, it picks a row (or none; a row it
    /// has not got is ignored) and no row goes; ``pick`` and ``letGo`` let go
    /// of the one picked before.
    Q_PROPERTY(int picked READ picked WRITE setPicked NOTIFY pickedChanged)
    /// Goes up with every change to the rows, so that a binding over what
    /// they hold (``authors()``, ``songbooks()``) follows them.
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)

public:
    explicit PickedRowsModel(QObject* parent = nullptr);

    [[nodiscard]] int count() const { return rowCount(); }
    [[nodiscard]] int revision() const noexcept { return revision_; }
    [[nodiscard]] int picked() const noexcept { return picked_; }
    void setPicked(int row);

    /// Pick ``row``, letting go of the one picked before; when that one goes
    /// and was above it, ``row`` is the row one up. Nothing for no row.
    Q_INVOKABLE void pick(int row);
    /// Pick none. The row picked goes if it has nothing in it.
    Q_INVOKABLE void letGo();
    /// ``row`` goes if it has nothing in it.
    Q_INVOKABLE void removeIfEmpty(int row);
    /// Take ``row`` out of the list.
    Q_INVOKABLE virtual void remove(int row) = 0;
    /// Whether ``row`` has nothing in it (one added and left as it was).
    [[nodiscard]] virtual bool empty_at(int row) const = 0;

signals:
    void countChanged();
    void pickedChanged();
    void revisionChanged();

protected:
    [[nodiscard]] bool has_row(int row) const { return row >= 0 && row < count(); }
    /// The row picked is where the changes to the rows took it, or gone with
    /// its row. For after ``endRemoveRows`` and ``endMoveRows``: a view told of
    /// the pick scrolls to it, so it hears of the rows first.
    void follow_pick();

private:
    void bump();

    QPersistentModelIndex pick_;
    /// Where ``pick_`` was when last told.
    int picked_ = -1;
    int revision_ = 0;
};

} // namespace seventhslide::app
