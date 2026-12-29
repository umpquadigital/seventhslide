#include "line_map_model.hpp"

#include "canvas_rich_edit.hpp"

#include <seventhslide/util/find.hpp>

#include <QRegularExpression>

namespace seventhslide::app {
namespace {

/// Drop the first ``bytes`` bytes of text from ``spans``.
void drop_leading_bytes(model::RichLine& spans, std::size_t bytes)
{
    while (bytes > 0 && !spans.empty()) {
        auto& front = spans.front().text;
        if (front.size() > bytes) {
            front.erase(0, bytes);
            return;
        }
        bytes -= front.size();
        spans.erase(spans.begin());
    }
}

}  // namespace

LineMapModel::LineMapModel(session::Session& session, session::StackSide side)
    : session_(session)
    , side_(side)
{
}

const session::StackRuntime& LineMapModel::shown() const
{
    // A side the stack does not have lists nothing, as an empty one does.
    static const session::StackRuntime k_nothing;
    const auto* st = session_.runtime({session_.focused_stack_id(), side_});
    return st != nullptr ? *st : k_nothing;
}

int LineMapModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    if (shown().image_mode_active()) {
        return shown().image_playlist().count();
    }
    return shown().player().total_lines();
}

bool LineMapModel::line_is_visible(int line) const
{
    const auto& player = shown().player();
    for (const auto& oc : player.outputs()) {
        if (const auto* slide = util::at(oc.line_to_slide, line);
            slide != nullptr && *slide == oc.index) {
            return true;
        }
    }
    return false;
}

const build::SectionStart* LineMapModel::section_from(int row) const
{
    return util::find_by(sections_, row, &build::SectionStart::line);
}

int LineMapModel::next_change_line() const
{
    const auto next = shown().player().find_next_change_line(
        shown().player().line_cursor(), +1);
    return next.value_or(-1);
}

QVariant LineMapModel::data(const QModelIndex& index, int role) const
{
    const int row = index.row();
    if (!index.isValid() || row >= rowCount()) {
        return {};
    }

    if (shown().image_mode_active()) {
        const auto& pl = shown().image_playlist();
        switch (role) {
        case LineIndexRole:
            return row;
        case TextRole:
            return QString::fromStdString(pl.images[static_cast<std::size_t>(row)]);
        case RichTextRole:
            return QString::fromStdString(pl.images[static_cast<std::size_t>(row)])
                .toHtmlEscaped();
        case LabelRole:
            return QString::number(row + 1);
        case IsCurrentRole:
            return row == pl.index;
        case IsVisibleRole:
        case IsNextRole:
        case SectionStartRole:
            return false;
        case SectionRole:
            return QString{};
        default:
            return {};
        }
    }

    const auto& player = shown().player();
    const auto urow = static_cast<std::size_t>(row);

    switch (role) {
    case LineIndexRole:
        return row;
    case TextRole:
        return QString::fromStdString(model::plain_text(line_spans(urow)));
    case RichTextRole:
        return styled_text(line_spans(urow));
    case LabelRole: {
        const auto& labels = shown().last_build().player.all_line_labels;
        if (urow >= labels.size()) {
            return QString{};
        }
        QString label = QString::fromStdString(labels[urow]);
        if (label.size() > 5) {
            label = label.left(3) + QStringLiteral("..");
        }
        return label;
    }
    case IsCurrentRole:
        return row == player.line_cursor();
    case IsVisibleRole:
        return line_is_visible(row) && row != player.line_cursor();
    case IsNextRole:
        return row == next_line_ && row != player.line_cursor();
    case StepsRole:
        return player.steps_at(row);
    case CurrentStepRole:
        return row == player.line_cursor() ? player.step() : -1;
    case SectionStartRole:
        return section_from(row) != nullptr;
    case SectionRole: {
        const auto* section = section_from(row);
        return section != nullptr ? QString::fromStdString(section->code) : QString{};
    }
    default:
        return {};
    }
}

QHash<int, QByteArray> LineMapModel::roleNames() const
{
    return {
        {LineIndexRole, "lineIndex"},
        {TextRole, "text"},
        {LabelRole, "label"},
        {IsCurrentRole, "isCurrent"},
        {IsVisibleRole, "isVisible"},
        {IsNextRole, "isNext"},
        {RichTextRole, "richText"},
        {StepsRole, "steps"},
        {CurrentStepRole, "currentStep"},
        {SectionStartRole, "sectionStart"},
        {SectionRole, "section"},
    };
}

model::RichLine LineMapModel::line_spans(std::size_t row) const
{
    const auto& built = shown().last_build().player;
    if (row >= built.all_lines.size()) {
        return {};
    }
    auto spans = model::parse_inline_markup(built.all_lines[row]);
    // A Bible chunk keeps its leading "ch:v " for layout measuring, but the
    // label already shows that reference.
    if (row < built.all_line_labels.size()) {
        static const QRegularExpression k_bible_ref_prefix(QStringLiteral(R"(^(\d+:\d+)\s+)"));
        const QString plain = QString::fromStdString(model::plain_text(spans));
        const auto m = k_bible_ref_prefix.match(plain);
        const QString label = QString::fromStdString(built.all_line_labels[row]);
        if (m.hasMatch() && label.startsWith(m.captured(1))) {
            drop_leading_bytes(spans, static_cast<std::size_t>(m.captured(0).toUtf8().size()));
        }
    }
    return spans;
}

void LineMapModel::reload()
{
    next_line_ = shown().image_mode_active() ? -1 : next_change_line();
    sections_ = build::section_starts(shown().last_build());
    // The same lines (an edit elsewhere in the library, another computer's
    // sync): read again where they are, and the list stays where it is.
    const auto& stack = shown();
    auto rows = stack.image_mode_active() ? stack.image_playlist().images
                                          : stack.last_build().player.all_lines;
    if (!rows.empty() && rows == shown_) {
        emit dataChanged(index(0), index(rowCount() - 1));
        return;
    }
    beginResetModel();
    shown_ = std::move(rows);
    endResetModel();
}

void LineMapModel::notify_rows_changed()
{
    next_line_ = shown().image_mode_active() ? -1 : next_change_line();
    if (const int rows = rowCount(); rows > 0) {
        emit dataChanged(index(0), index(rows - 1),
                         {IsCurrentRole, IsVisibleRole, IsNextRole, CurrentStepRole});
    }
}

} // namespace seventhslide::app
