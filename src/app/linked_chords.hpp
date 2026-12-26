#pragma once

// The chords of a linked text box while its words are edited. The text edit
// holds the slide's cues one after another, with line breaks between them
// (and any the operator added). ``cues`` is linkedEditInfo's list, as the
// edit changes it: ``[{length, number, rise, before, chords: [{at, chord}]}]``,
// where ``length`` is a cue's characters, ``number`` how many of them are its
// verse number, ``rise`` how far the box raises that (a percent of its type)
// and ``before`` the spaces before the cue, and a chord's ``at`` a place in
// its cue's text as shown, line breaks not counted. ``draft`` is the text
// being edited; places in it are its characters (UTF-16, as QML's are).

#include <QString>
#include <QVariantList>

#include <optional>

namespace seventhslide::app::linked_chords {

/// Where a chord goes: cue ``cue``, at ``at`` in its text.
struct Slot {
    int cue = 0;
    int at = 0;

    [[nodiscard]] bool operator==(const Slot&) const noexcept = default;
};

/// Where in ``draft`` a chord at ``at`` in cue ``cue`` sits. One at a
/// cue's end sits right after its last character, before any line break.
[[nodiscard]] int draft_pos(const QVariantList& cues, const QString& draft, int cue, int at);

/// Each chord's place in ``draft``: ``[{pos, chord}]``, in cue order.
[[nodiscard]] QVariantList places(const QVariantList& cues, const QString& draft);

/// The verse numbers that ``from`` to ``to`` in ``draft`` takes in along with
/// words (a number and the space beside it are that number by itself):
/// ``[{start, end, rise}]``.
[[nodiscard]] QVariantList numbers_among(const QVariantList& cues, const QString& draft, int from, int to);

/// The chord slot the selection ``sel_start``..``sel_end`` stands on. With
/// only a caret inside a word, that word's start, or a chord already between
/// it and the caret; a selection, or a caret at a cue's end, is its own
/// place. The spaces between two cues go with the end of the first. A word
/// with its chord on the space before it stands on that chord.
/// Nothing past the last cue.
[[nodiscard]] std::optional<Slot> slot_at(const QVariantList& cues,
                                          const QString& draft,
                                          int sel_start,
                                          int sel_end);

/// The chord at ``slot``; empty for none.
[[nodiscard]] QString chord_at(const QVariantList& cues, Slot slot);

/// ``cues`` with the chord at ``slot`` made ``name``: ``[`` and ``]`` left
/// out and trimmed, and none for an empty name. A cue's chords stay in order.
[[nodiscard]] QVariantList with_chord(const QVariantList& cues, Slot slot, const QString& name);

}  // namespace seventhslide::app::linked_chords
