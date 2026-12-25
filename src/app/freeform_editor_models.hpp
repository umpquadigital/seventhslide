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

#include <vector>

namespace seventhslide::freeform {
class Editor;
} // namespace seventhslide::freeform

namespace seventhslide::layout {
struct ChordMarks;
} // namespace seventhslide::layout

namespace seventhslide::app {

/// The names of a cue's chords, for one that has no words to read in a list;
/// empty for any other.
[[nodiscard]] QString chords_alone(const layout::ChordMarks& taken);

class FreeformSlideListModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
public:
    enum Roles {
        IndexRole = Qt::UserRole + 1,
        SlideIdRole,
        SelectedRole,
        KindRole,
        CueIndexRole,
        CueTextRole,
        CueSelectedRole,
        CueIndicatorRole,
        /// The chords of a cue with no words, which its row shows in their
        /// place; empty for any other, whose chords show on the slide.
        CueChordsRole,
        ThumbUrlRole,
    };

    explicit FreeformSlideListModel(QObject* parent = nullptr);
    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    /// Rebuild every row from ``editor``.
    void reload(const freeform::Editor& editor, int canvas_w = geom::k_reference_canvas.width, int canvas_h = geom::k_reference_canvas.height,
                int theme_rev = 0);
    /// The slides (``first``..``last``) and cue picked moved, and nothing
    /// else: the rows' selected flags follow.
    void set_current(int first, int last, int cue_index);
    /// Recompute one slide's preview key and thumb URL, after an edit that
    /// changed nothing but how that slide looks (moving objects on it, say).
    /// Every other row, and the row order, is left as it is.
    void refresh_slide(const freeform::Editor& editor, int slide_index, int canvas_w,
                       int canvas_h, int theme_rev);
    Q_INVOKABLE [[nodiscard]] QVariantMap rowAt(int row) const;

private:
    friend struct RowSteps;

    struct Row {
        int index = 0;
        QString slide_id;
        bool selected = false;
        QString kind = QStringLiteral("slide");
        int cue_index = -1;
        QString cue_id;
        QString cue_text;
        QString cue_chords;
        QString cue_indicator;
        bool cue_selected = false;
        QString preview_key;
        QString thumb_url;

        [[nodiscard]] bool operator==(const Row&) const noexcept = default;
    };
    /// What a row is kept by: its slide's or cue's id (its place, without
    /// one).
    [[nodiscard]] static QString row_key(const Row& row);
    std::vector<Row> rows_;
    freeform::SlidePreviewKeys preview_keys_;
};

class FreeformFieldListModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS
public:
    enum Roles { NameRole = Qt::UserRole + 1, ValueRole };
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
