#pragma once

// A list the song editor edits one row at a time (a song's authors, its
// songbooks): the row picked, and the rule that a row let go of with nothing
// in it goes, the rows below it moving up one. The models built on it say
// what an empty row is and keep the pick on its row as rows go and move.

#include <QtQml/qqmlregistration.h>
#include <QAbstractListModel>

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
    /// Row ``row`` went: the pick goes with it, or moves up one with its row.
    void removed(int row);
    /// Row ``from`` moved to ``to``: the pick follows its row.
    void moved(int from, int to);
    /// Every row is about to be replaced: none is picked.
    void reset_pick() { setPicked(-1); }

private:
    [[nodiscard]] bool has(int row) const { return row >= 0 && row < count(); }

    void bump();

    int picked_ = -1;
    int revision_ = 0;
};

} // namespace seventhslide::app
