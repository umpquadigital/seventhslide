#pragma once

// QAbstractListModel projections of a Freeform editor draft.

#include <seventhslide/freeform/compile.hpp>
#include <seventhslide/geom/canvas.hpp>

#include <QtQml/qqmlregistration.h>
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QVariant>
#include <QVariantMap>

#include <string>
#include <vector>

namespace seventhslide::freeform {
struct Document;
class Editor;
} // namespace seventhslide::freeform

namespace seventhslide::app {

class FreeformSlideListModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
public:
    enum Roles {
        IndexRole = Qt::UserRole + 1,
        SlideIdRole,
        LabelRole,
        PreviewRole,
        SelectedRole,
        KindRole,
        CueIndexRole,
        CueTextRole,
        CueSelectedRole,
        CueIndicatorRole,
        /// The cue's chords over its row's text: ``[{at, label}]``, ``at`` a
        /// QML string index into CuePlainRole's text, ``label`` the chord with
        /// sharps and flats. Empty when it has none.
        CueChordsRole,
        /// The cue's words as its row shows them: tags read, entities decoded.
        CuePlainRole,
        PreviewKeyRole,
        ThumbUrlRole,
    };

    explicit FreeformSlideListModel(QObject* parent = nullptr);
    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    /// Rebuild every row from ``editor``. True when a slide's preview key
    /// changed (a thumbnail now shows something else).
    bool reload(const freeform::Editor& editor, int canvas_w = geom::k_reference_canvas.width, int canvas_h = geom::k_reference_canvas.height,
                int theme_rev = 0);
    /// The slides (``first``..``last``) and cue picked moved, and nothing
    /// else: the rows' selected flags follow.
    void set_current(int first, int last, int cue_index);
    /// Recompute one slide's preview key and thumb URL, after an edit that
    /// changed nothing but how that slide looks (moving objects on it, say).
    /// Every other row, and the row order, is left as it is. True when the
    /// key changed.
    bool refresh_slide(const freeform::Editor& editor, int slide_index, int canvas_w,
                       int canvas_h, int theme_rev);
    Q_INVOKABLE [[nodiscard]] QVariantMap rowAt(int row) const;

private:
    friend struct RowSteps;

    struct Row {
        int index = 0;
        QString slide_id;
        QString label;
        QString preview;
        bool selected = false;
        QString kind = QStringLiteral("slide");
        int cue_index = -1;
        QString cue_id;
        QString cue_text;
        QString cue_plain;
        QVariantList cue_chords;
        QString cue_indicator;
        bool cue_selected = false;
        QString preview_key;
        QString thumb_url;

        [[nodiscard]] bool operator==(const Row&) const noexcept = default;
    };
    /// What a row is kept by: its slide's or cue's id (its place, without
    /// one).
    [[nodiscard]] static QString row_key(const Row& row);
    /// The preview keys of the slide rows, in order.
    [[nodiscard]] static std::vector<QString> slide_preview_keys(const std::vector<Row>& rows);
    std::vector<Row> rows_;
    freeform::SlidePreviewKeys preview_keys_;
};

class FreeformFieldListModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
public:
    enum Roles { NameRole = Qt::UserRole + 1, ValueRole, UnusedRole, TokenRole, HideRole };
    explicit FreeformFieldListModel(QObject* parent = nullptr);
    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    void reload(const freeform::Editor& editor);

private:
    friend struct RowSteps;

    struct Row {
        QString name;
        QString value;
        bool unused = false;
        bool hide = false;

        [[nodiscard]] bool operator==(const Row&) const noexcept = default;
    };
    std::vector<Row> rows_;
};

/// The objects on the stage, back to front, one row each (``obj``: the
/// object's values, with the ``id`` the rows are kept by). An edit changes
/// only the rows it touched, so the stage keeps the items of every other
/// object; a row that comes, goes or moves is inserted, removed or moved
/// (a move, not a row gone and come back, so the stage keeps its item). Ids
/// that repeat, before or after, reset the rows.
class CanvasObjectModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
public:
    enum Roles { ObjectRole = Qt::UserRole + 1 };
    explicit CanvasObjectModel(QObject* parent = nullptr);
    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    /// The rows become ``objects`` by the fewest changes.
    void apply(const QVariantList& objects);

private:
    friend struct RowSteps;

    struct Row {
        /// The object's ``id``, read once.
        QString id;
        QVariant object;

        [[nodiscard]] bool operator==(const Row&) const = default;
    };
    std::vector<Row> rows_;
};

} // namespace seventhslide::app
