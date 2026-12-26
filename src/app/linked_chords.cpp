#include "linked_chords.hpp"

#include <QVariantMap>

#include <algorithm>

namespace seventhslide::app::linked_chords {
namespace {

[[nodiscard]] QVariantMap cue_at(const QVariantList& cues, qsizetype i)
{
    return i >= 0 && i < cues.size() ? cues.at(i).toMap() : QVariantMap{};
}

[[nodiscard]] int field(const QVariantMap& map, const char* name)
{
    return map.value(QLatin1String(name)).toInt();
}

[[nodiscard]] QVariantList chords_of(const QVariantMap& cue)
{
    return cue.value(QStringLiteral("chords")).toList();
}

[[nodiscard]] bool is_line_break(QChar c)
{
    return c == QLatin1Char('\n') || c == QLatin1Char('\r');
}

/// Where cue ``cue`` starts, in characters that are not line breaks.
[[nodiscard]] int cue_start(const QVariantList& cues, int cue)
{
    int start = 0;
    for (int k = 0; k < cue && k < cues.size(); ++k) {
        start += field(cue_at(cues, k), "length") + field(cue_at(cues, k + 1), "before");
    }
    return start;
}

/// Where in ``draft`` the ``n``th character that is not a line break is;
/// the draft's end past the last.
[[nodiscard]] int draft_pos_of_char(const QString& draft, int n)
{
    int seen = 0;
    for (qsizetype i = 0; i < draft.size(); ++i) {
        if (is_line_break(draft.at(i))) {
            continue;
        }
        if (seen == n) {
            return static_cast<int>(i);
        }
        ++seen;
    }
    return static_cast<int>(draft.size());
}

/// How many characters before ``pos`` in ``draft`` are not line breaks.
[[nodiscard]] int chars_before(const QString& draft, int pos)
{
    int n = 0;
    for (qsizetype i = 0; i < pos && i < draft.size(); ++i) {
        if (!is_line_break(draft.at(i))) {
            ++n;
        }
    }
    return n;
}

/// Where the chord of character ``at`` of ``cue`` (from ``start`` in the
/// draft) is: there, or on the space before when ``at`` starts a word and only
/// the space has one, as a song may write it (``How[E2] deep``).
[[nodiscard]] int chord_place(const QVariantMap& cue, const QString& draft, int start, int at)
{
    const auto has = [&](int place) {
        const auto chords = chords_of(cue);
        return std::ranges::any_of(chords, [&](const QVariant& c) { return field(c.toMap(), "at") == place; });
    };
    if (has(at)) {
        return at;
    }
    const auto spaced = [&](int place) {
        const int pos = draft_pos_of_char(draft, start + place);
        return pos < draft.size() && draft.at(pos).isSpace();
    };
    if (spaced(at)) {
        return at;
    }
    for (int place = at - 1; place >= 0 && spaced(place); --place) {
        if (has(place)) {
            return place;
        }
    }
    return at;
}

}  // namespace

int draft_pos(const QVariantList& cues, const QString& draft, int cue, int at)
{
    const int length = field(cue_at(cues, cue), "length");
    const int g = cue_start(cues, cue) + at;
    if (at >= length && length > 0) {
        return draft_pos_of_char(draft, g - 1) + 1;
    }
    return draft_pos_of_char(draft, g);
}

QVariantList places(const QVariantList& cues, const QString& draft)
{
    QVariantList out;
    for (int i = 0; i < cues.size(); ++i) {
        for (const auto& chord : chords_of(cue_at(cues, i))) {
            const QVariantMap c = chord.toMap();
            out.push_back(QVariantMap{
                {QStringLiteral("pos"), draft_pos(cues, draft, i, field(c, "at"))},
                {QStringLiteral("chord"), c.value(QStringLiteral("chord")).toString()}});
        }
    }
    return out;
}

QVariantList numbers_among(const QVariantList& cues, const QString& draft, int from, int to)
{
    const auto words = [&](int start, int end) {
        return start < end && !draft.mid(start, end - start).trimmed().isEmpty();
    };
    QVariantList out;
    for (int i = 0; i < cues.size(); ++i) {
        const QVariantMap cue = cue_at(cues, i);
        const int length = field(cue, "number");
        const int start = draft_pos(cues, draft, i, 0);
        const int end = draft_pos(cues, draft, i, length);
        if (length > 0 && from < end && to > start && (words(from, start) || words(end, to))) {
            out.push_back(QVariantMap{{QStringLiteral("start"), start},
                                      {QStringLiteral("end"), end},
                                      {QStringLiteral("rise"), field(cue, "rise")}});
        }
    }
    return out;
}

std::optional<Slot> slot_at(const QVariantList& cues, const QString& draft, int sel_start, int sel_end)
{
    const int pos = std::max(0, std::min({sel_start, sel_end, static_cast<int>(draft.size())}));
    const int g = chars_before(draft, pos);
    const bool line_end = pos >= draft.size() || is_line_break(draft.at(pos));
    int start = 0;
    for (int i = 0; i < cues.size(); ++i) {
        const QVariantMap cue = cue_at(cues, i);
        const int length = field(cue, "length");
        const int before = field(cue, "before");
        if (i > 0 && g < start + before) {
            return Slot{i - 1, field(cue_at(cues, i - 1), "length")};
        }
        start += before;
        if (g < start + length || (line_end && g == start + length)) {
            const int at = g - start;
            if (at >= length) {
                return Slot{i, at};
            }
            if (sel_end != sel_start) {
                return Slot{i, chord_place(cue, draft, start, at)};
            }
            // A caret inside a word: the word's start, or a chord already
            // between it and the caret.
            int word = pos;
            while (word > 0 && !draft.at(word - 1).isSpace()) {
                --word;
            }
            int slot = std::max(0, chars_before(draft, word) - start);
            for (const auto& chord : chords_of(cue)) {
                const int c = field(chord.toMap(), "at");
                if (c >= slot && c <= at) {
                    slot = c;
                }
            }
            return Slot{i, chord_place(cue, draft, start, slot)};
        }
        start += length;
    }
    return std::nullopt;
}

QString chord_at(const QVariantList& cues, Slot slot)
{
    for (const auto& chord : chords_of(cue_at(cues, slot.cue))) {
        const QVariantMap c = chord.toMap();
        if (field(c, "at") == slot.at) {
            return c.value(QStringLiteral("chord")).toString();
        }
    }
    return {};
}

QVariantList with_chord(const QVariantList& cues, Slot slot, const QString& name)
{
    if (slot.cue < 0 || slot.cue >= cues.size()) {
        return cues;
    }
    QString chord = name;
    chord.remove(QLatin1Char('[')).remove(QLatin1Char(']'));
    chord = chord.trimmed();
    QVariantMap cue = cues.at(slot.cue).toMap();
    QVariantList kept;
    for (const auto& c : chords_of(cue)) {
        if (field(c.toMap(), "at") != slot.at) {
            kept.push_back(c);
        }
    }
    if (!chord.isEmpty()) {
        kept.push_back(QVariantMap{{QStringLiteral("at"), slot.at}, {QStringLiteral("chord"), chord}});
    }
    std::stable_sort(kept.begin(), kept.end(), [](const QVariant& a, const QVariant& b) {
        return field(a.toMap(), "at") < field(b.toMap(), "at");
    });
    cue.insert(QStringLiteral("chords"), kept);
    QVariantList out = cues;
    out[slot.cue] = cue;
    return out;
}

}  // namespace seventhslide::app::linked_chords
