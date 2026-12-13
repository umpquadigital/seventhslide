#pragma once

// A song's authors as the song editor edits them: one row per author, with
// the name and the credits (``[{type, lang}]``) it carries. The song
// editor's state creates one (``AuthorListModel {}``) and saves ``authors()``;
// core validates what is saved, so these rules only shape the editing. An
// author without a name is an empty row (PickedRowsModel).

#include "picked_rows_model.hpp"

#include <QtQml/qqmlregistration.h>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariantList>

#include <vector>

namespace seventhslide::app {

class AuthorListModel : public PickedRowsModel {
    Q_OBJECT
    QML_ELEMENT

public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        /// The author's credits, ``[{type, lang}]``.
        CreditsRole,
    };
    Q_ENUM(Roles)

    using PickedRowsModel::PickedRowsModel;

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    /// Replace the rows with ``authors`` (``[{name, roles}]`` as a song stores
    /// them): names trimmed, unnamed authors and credits without a type left
    /// out.
    Q_INVOKABLE void load(const QVariantList& authors);
    Q_INVOKABLE void clear();
    /// A new row named ``name``, with no credits.
    Q_INVOKABLE void append(const QString& name);
    void remove(int row) override;
    /// Move row ``from`` to ``to``: the order the song credits its authors in.
    Q_INVOKABLE void move(int from, int to);

    [[nodiscard]] QString name_at(int row) const;
    Q_INVOKABLE void setName(int row, const QString& name);
    [[nodiscard]] QVariantList credits_at(int row) const;

    // Credits are a set: one person can be words *and* arrangement.
    /// Credit ``type`` (``words``, ``music``, ...), or take it away again.
    Q_INVOKABLE void toggleCredit(int row, const QString& type);

    /// What Save stores: ``[{name, roles}]``, names trimmed, unnamed rows left out.
    Q_INVOKABLE [[nodiscard]] QVariantList authors() const;

    /// Whether ``row`` has no name (one added and left without one).
    [[nodiscard]] bool empty_at(int row) const override;

private:
    struct Row {
        QString name;
        QVariantList credits;
    };

    [[nodiscard]] bool has_row(int row) const noexcept
    {
        return row >= 0 && row < static_cast<int>(rows_.size());
    }
    void set_credits(int row, QVariantList credits);

    std::vector<Row> rows_;
};

} // namespace seventhslide::app
