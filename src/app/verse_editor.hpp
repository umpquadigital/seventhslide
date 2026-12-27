#pragma once

// Guided song-editor document helpers. Storage is inline markup (tags,
// `[G]` chords, `[---][---]` breaks). The QTextDocument carries every text
// style the markup stores, so a verse loaded and written back keeps all of
// it; it draws bold, italic, underline, size and colour.
//
// A document is never null, except where ``verse_document_markup``,
// ``verse_pos_in_break`` and ``verse_chord_marks`` take that as an empty one.

#include <QString>
#include <QVariantList>

#include <utility>

class QTextDocument;

namespace seventhslide::app {

/// Lyrics with tags, chords, and slide-break markers stripped.
[[nodiscard]] QString plain_lyric_preview(const QString& markup);

/// ``break_label``: the words a slide break shows, in the operator's language.
void load_verse_document(QTextDocument* doc, const QString& markup, const QString& break_label);
[[nodiscard]] QString verse_document_markup(const QTextDocument* doc);

void toggle_verse_format(QTextDocument* doc, int start, int end, const QString& tag);
[[nodiscard]] bool verse_has_format(const QTextDocument* doc, int start, int end, const QString& tag);

void insert_verse_break(QTextDocument* doc, int pos, const QString& break_label);
/// Put ``text`` in place of ``start`` .. ``end`` as typed words: in the format
/// of the text before it, with no chord. Each line it starts loses its
/// leading spaces and its tabs are spaces. Returns the position after it.
[[nodiscard]] int insert_verse_plain_text(QTextDocument* doc, int start, int end,
                                          const QString& text);
void set_verse_chord(QTextDocument* doc, int start, int end, const QString& chord);
void apply_verse_editor_spacing(QTextDocument* doc, qreal text_width = -1.0);
/// Make each line break inside a line (U+2028, as a pasted ``<br>`` or
/// Shift+Enter gives) a line of its own, as the markup writes it.
void split_verse_soft_breaks(QTextDocument* doc);
void sanitize_verse_breaks(QTextDocument* doc, const QString& break_label);
[[nodiscard]] bool verse_pos_in_break(const QTextDocument* doc, int pos);
void delete_verse_break_at(QTextDocument* doc, int pos);
/// Next insert position after a break block (creates a following block if needed).
[[nodiscard]] int place_after_verse_break(QTextDocument* doc, int pos);
/// The whole slide break ``pos`` is in; ``pos`` .. ``pos`` when it is in none.
[[nodiscard]] std::pair<int, int> verse_break_selection(const QTextDocument* doc, int pos);
/// The chord that ``set_verse_chord`` changes, given the same ``start`` and ``end``.
[[nodiscard]] QString verse_chord_at(const QTextDocument* doc, int start, int end);
/// `{chord, label, color, position, length, bare}` - map to pixels with
/// TextEdit.positionToRectangle. ``label`` shows ♯/♭; ``bare`` is a chord with
/// no word under it.
[[nodiscard]] QVariantList verse_chord_marks(const QTextDocument* doc);

}  // namespace seventhslide::app
