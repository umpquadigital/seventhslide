#include "freeform_editor_models.hpp"

#include "list_model_replace.hpp"
#include "text_offsets.hpp"

#include <seventhslide/freeform/compile.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/editor.hpp>
#include <seventhslide/freeform/tokens.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/music/chord.hpp>
#include <seventhslide/parse/lyrics_blocks.hpp>

#include <QStringList>
#include <QUrl>

#include <algorithm>
#include <utility>

namespace seventhslide::app {
namespace {

QString first_preview_line(const freeform::Slide& slide)
{
    for (const auto& obj : slide.objects) {
        if (obj.type != freeform::ObjectType::Text || obj.text.empty()) {
            continue;
        }
        const auto nl = obj.text.find('\n');
        const auto line = nl == std::string::npos ? obj.text : obj.text.substr(0, nl);
        return QString::fromStdString(model::strip_markup_tags(line));
    }
    return {};
}

QString make_thumb_url(const QString& output_id, const QString& slide_id,
                       const QString& preview_key, int canvas_w, int canvas_h, int theme_rev)
{
    if (slide_id.isEmpty() || preview_key.isEmpty()) {
        return {};
    }
    const QString name = QString::fromUtf8(QUrl::toPercentEncoding(output_id));
    const QString id = QString::fromUtf8(QUrl::toPercentEncoding(slide_id));
    return QStringLiteral("image://freeformpreview/%1?id=%2&v=%3&t=%4&cw=%5&ch=%6")
        .arg(name, id, preview_key)
        .arg(theme_rev)
        .arg(canvas_w)
        .arg(canvas_h);
}

} // namespace

std::vector<QString> FreeformSlideListModel::slide_preview_keys(const std::vector<Row>& rows)
{
    std::vector<QString> keys;
    keys.reserve(rows.size());
    for (const auto& row : rows) {
        if (row.kind == QStringLiteral("slide")) {
            keys.push_back(row.preview_key);
        }
    }
    return keys;
}

QString FreeformSlideListModel::row_key(const Row& row)
{
    if (row.kind == QStringLiteral("cue")) {
        if (!row.cue_id.isEmpty()) {
            return QStringLiteral("c:") + row.cue_id;
        }
        return QStringLiteral("c#") + QString::number(row.cue_index);
    }
    if (!row.slide_id.isEmpty()) {
        return QStringLiteral("s:") + row.slide_id;
    }
    return QStringLiteral("s#") + QString::number(row.index);
}

FreeformSlideListModel::FreeformSlideListModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int FreeformSlideListModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(rows_.size());
}

QVariant FreeformSlideListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0
        || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }
    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case IndexRole:
        return row.index;
    case SlideIdRole:
        return row.slide_id;
    case LabelRole:
        return row.label;
    case PreviewRole:
        return row.preview;
    case SelectedRole:
        return row.selected;
    case KindRole:
        return row.kind;
    case CueIndexRole:
        return row.cue_index;
    case CueTextRole:
        return row.cue_text;
    case CueSelectedRole:
        return row.cue_selected;
    case CueIndicatorRole:
        return row.cue_indicator;
    case CueChordsRole:
        return row.cue_chords;
    case CuePlainRole:
        return row.cue_plain;
    case PreviewKeyRole:
        return row.preview_key;
    case ThumbUrlRole:
        return row.thumb_url;
    default:
        return {};
    }
}

QHash<int, QByteArray> FreeformSlideListModel::roleNames() const
{
    return {
        {IndexRole, "slideIndex"},
        {SlideIdRole, "slideId"},
        {LabelRole, "label"},
        {PreviewRole, "preview"},
        {SelectedRole, "selected"},
        {KindRole, "kind"},
        {CueIndexRole, "cueIndex"},
        {CueTextRole, "cueText"},
        {CueSelectedRole, "cueSelected"},
        {CueIndicatorRole, "cueIndicator"},
        {CueChordsRole, "cueChords"},
        {CuePlainRole, "cuePlain"},
        {PreviewKeyRole, "previewKey"},
        {ThumbUrlRole, "thumbUrl"},
    };
}

bool FreeformSlideListModel::reload(const freeform::Editor& editor, int canvas_w, int canvas_h,
                                    int theme_rev)
{
    std::vector<Row> next;
    const auto* deck = editor.current_deck();
    if (deck) {
        next.reserve(deck->slides.size() + editor.document().cues.size());
        const auto list = freeform::deck_list_rows(editor.document(), *deck);
        const auto preview_keys = preview_keys_.keys(editor.document(), *deck);
        const QString output = QString::fromStdString(editor.output_id());
        const int cw = std::max(1, canvas_w);
        const int ch = std::max(1, canvas_h);
        for (const auto& item : list) {
            Row row;
            row.index = item.slide_index;
            if (item.slide_index >= 0 && item.slide_index < deck->slide_count()) {
                const auto& slide = deck->slides[static_cast<std::size_t>(item.slide_index)];
                row.slide_id = QString::fromStdString(slide.id);
                row.preview = first_preview_line(slide);
                row.preview_key = QString::fromStdString(
                    preview_keys[static_cast<std::size_t>(item.slide_index)]);
            }
            row.label = QString::number(item.slide_index + 1);
            row.selected = item.slide_index >= editor.slide_range_first()
                        && item.slide_index <= editor.slide_range_last();
            if (item.kind == freeform::ListRowKind::Cue) {
                row.kind = QStringLiteral("cue");
                row.cue_index = item.cue_index;
                if (item.cue_index >= 0
                    && item.cue_index < static_cast<int>(editor.document().cues.size())) {
                    const auto& cue = editor.document().cues[static_cast<std::size_t>(item.cue_index)];
                    row.cue_id = QString::fromStdString(cue.id);
                    // The row reads the cue's words; its chords are drawn over them.
                    const auto taken = layout::take_chord_marks(cue.text);
                    row.cue_text = QString::fromStdString(taken.markup);
                    const QByteArray plain = QByteArray::fromStdString(model::plain_text_lines(
                        model::parse_markup_lines(taken.markup)));
                    row.cue_plain = QString::fromUtf8(plain);
                    for (const auto& mark : taken.marks) {
                        row.cue_chords.push_back(QVariantMap{
                            {QStringLiteral("at"), utf16_offset(plain, mark.at)},
                            {QStringLiteral("label"), QString::fromStdString(
                                                          music::chord_label(mark.chord))},
                        });
                    }
                    row.cue_indicator = QString::fromStdString(
                        parse::verse_indicator_text(cue.verse_type, cue.verse_number));
                }
                row.cue_selected = item.cue_index == editor.cue_index();
            } else {
                row.kind = QStringLiteral("slide");
                row.thumb_url = make_thumb_url(output, row.slide_id, row.preview_key, cw, ch,
                                               theme_rev);
            }
            next.push_back(std::move(row));
        }
    }
    const bool keys_changed = slide_preview_keys(rows_) != slide_preview_keys(next);
    // Kept by slide and cue id, so an insert, a delete or a move changes
    // only its rows, and the list stays where it is scrolled; a slide that
    // moves keeps its thumbnail.
    RowSteps::replace(*this, rows_, std::move(next), &FreeformSlideListModel::row_key, Reordered::Carried);
    return keys_changed;
}

bool FreeformSlideListModel::refresh_slide(const freeform::Editor& editor, int slide_index,
                                           int canvas_w, int canvas_h, int theme_rev)
{
    const auto* deck = editor.current_deck();
    if (deck == nullptr || slide_index < 0 || slide_index >= deck->slide_count()) {
        return false;
    }
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        if (row.kind != QStringLiteral("slide") || row.index != slide_index) {
            continue;
        }
        const auto key = QString::fromStdString(
            preview_keys_.key(editor.document(), *deck, slide_index));
        if (key == row.preview_key) {
            return false;
        }
        row.preview_key = key;
        row.thumb_url = make_thumb_url(QString::fromStdString(editor.output_id()), row.slide_id,
                                       key, std::max(1, canvas_w), std::max(1, canvas_h),
                                       theme_rev);
        const auto idx = index(static_cast<int>(i));
        emit dataChanged(idx, idx, {PreviewKeyRole, ThumbUrlRole});
        return true;
    }
    return false;
}

void FreeformSlideListModel::set_current(int first, int last, int cue_index)
{
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        auto& row = rows_[i];
        const bool selected = row.index >= first && row.index <= last;
        const bool cue_selected = row.kind == QStringLiteral("cue") && row.cue_index == cue_index;
        if (row.selected == selected && row.cue_selected == cue_selected) {
            continue;
        }
        row.selected = selected;
        row.cue_selected = cue_selected;
        const auto idx = index(static_cast<int>(i));
        emit dataChanged(idx, idx, {SelectedRole, CueSelectedRole});
    }
}

QVariantMap FreeformSlideListModel::rowAt(int row) const
{
    QVariantMap m;
    if (row < 0 || row >= static_cast<int>(rows_.size())) {
        return m;
    }
    const auto& r = rows_[static_cast<std::size_t>(row)];
    m.insert(QStringLiteral("kind"), r.kind);
    m.insert(QStringLiteral("slideIndex"), r.index);
    m.insert(QStringLiteral("cueIndex"), r.cue_index);
    m.insert(QStringLiteral("cueText"), r.cue_text);
    m.insert(QStringLiteral("cueIndicator"), r.cue_indicator);
    m.insert(QStringLiteral("hasChords"), !r.cue_chords.isEmpty());
    m.insert(QStringLiteral("selected"), r.selected);
    return m;
}

FreeformFieldListModel::FreeformFieldListModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int FreeformFieldListModel::rowCount(const QModelIndex& parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(rows_.size());
}

QVariant FreeformFieldListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0
        || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }
    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case NameRole:
        return row.name;
    case ValueRole:
        return row.value;
    case UnusedRole:
        return row.unused;
    case HideRole:
        return row.hide;
    case TokenRole:
        return QString::fromStdString(freeform::field_token(row.name.toStdString(), row.hide));
    default:
        return {};
    }
}

QHash<int, QByteArray> FreeformFieldListModel::roleNames() const
{
    return {
        {NameRole, "name"},
        {ValueRole, "value"},
        {UnusedRole, "unused"},
        {TokenRole, "token"},
        {HideRole, "hide"},
    };
}

void FreeformFieldListModel::reload(const freeform::Editor& editor)
{
    std::vector<Row> next;
    for (const auto& field : editor.field_rows()) {
        Row row;
        row.name = QString::fromStdString(field.name);
        row.value = QString::fromStdString(field.value);
        row.unused = field.unused;
        row.hide = field.hide;
        next.push_back(std::move(row));
    }
    // Rows are kept by name: a value typed, or a field becoming used, unused
    // or hidden, re-reads that row alone, and the delegate holding the caret
    // stays. A field that moves (used ones come first) goes and comes back,
    // so no delegate is left showing another field.
    RowSteps::replace(*this, rows_, std::move(next), &Row::name, Reordered::Moved);
}

CanvasObjectModel::CanvasObjectModel(QObject* parent) : QAbstractListModel(parent) {}

int CanvasObjectModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant CanvasObjectModel::data(const QModelIndex& index, int role) const
{
    if (role != ObjectRole || !index.isValid() || static_cast<std::size_t>(index.row()) >= rows_.size()) {
        return {};
    }
    return rows_[static_cast<std::size_t>(index.row())].object;
}

QHash<int, QByteArray> CanvasObjectModel::roleNames() const
{
    return {{ObjectRole, QByteArrayLiteral("obj")}};
}

void CanvasObjectModel::apply(const QVariantList& objects)
{
    std::vector<Row> next;
    next.reserve(static_cast<std::size_t>(objects.size()));
    for (const auto& object : objects) {
        next.push_back({object.toMap().value(QStringLiteral("id")).toString(), object});
    }
    RowSteps::replace(*this, rows_, std::move(next), &Row::id, Reordered::Carried);
}

} // namespace seventhslide::app
