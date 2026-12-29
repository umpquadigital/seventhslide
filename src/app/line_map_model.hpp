#pragma once

// QAbstractListModel over one side's line map (or an image folder's
// pictures): the focused stack's Program, or its Preview.

#include <seventhslide/build/sections.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/session/session.hpp>

#include <QtQml/qqmlregistration.h>
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>

#include <string>
#include <vector>

namespace seventhslide::app {

class LineMapModel : public QAbstractListModel {
    Q_OBJECT
    QML_ANONYMOUS

public:
    enum Roles {
        LineIndexRole = Qt::UserRole + 1,
        /// Plain text of the line: tags removed, entities decoded.
        TextRole,
        LabelRole,
        IsCurrentRole,
        IsVisibleRole,
        /// The line the next change starts at; no picture of an image folder is.
        IsNextRole,
        /// The line for a ``Text.StyledText`` item: HTML-escaped text with
        /// only its bold / italic / underline kept.
        RichTextRole,
        /// How many build steps the line's slide has: 1 for none.
        StepsRole,
        /// The step on the current line; -1 on any other.
        CurrentStepRole,
        /// The line is a section's first (a verse's, a chorus's): it plays
        /// another entry of the verse order than the line above. The list's
        /// first line is one; an image folder's pictures are none.
        SectionStartRole,
        /// On a section's first line, its code (``build::SectionStart``); empty
        /// on every other line.
        SectionRole,
    };

    LineMapModel(session::Session& session, session::StackSide side);

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    void reload();
    /// Refresh current / visible / next flags without resetting the model.
    void notify_rows_changed();

    /// The runtime listed; an empty one for a Preview the stack does not have.
    [[nodiscard]] const session::StackRuntime& shown() const;

private:
    /// Row ``row``'s spans, without the ``ch:v `` prefix a Bible chunk keeps
    /// for layout (the label already shows it).
    [[nodiscard]] model::RichLine line_spans(std::size_t row) const;
    [[nodiscard]] bool line_is_visible(int line) const;
    /// The section starting on row ``row``, or null.
    [[nodiscard]] const build::SectionStart* section_from(int row) const;
    [[nodiscard]] int next_change_line() const;

    session::Session& session_;
    session::StackSide side_;
    /// The lines (or image files) the rows were last reset to.
    std::vector<std::string> shown_;
    /// ``next_change_line()`` as of the last reload / notify; ``IsNextRole`` is
    /// read for every row, and the player scan behind it is the same for all.
    int next_line_ = -1;
    /// Found on each reload: only a rebuild moves sections.
    std::vector<build::SectionStart> sections_;
};

} // namespace seventhslide::app
