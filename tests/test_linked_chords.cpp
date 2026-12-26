// The chords of a linked text box while its words are edited
// (linked_chords.hpp): where each sits in the text, which one the caret is
// on, and setting one there.

#include <catch2/catch_test_macros.hpp>

#include "linked_chords.hpp"

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

namespace lc = seventhslide::app::linked_chords;

namespace {

QVariantMap cue(int length, int before, const QVariantList& chords = {})
{
    return {{QStringLiteral("length"), length},
            {QStringLiteral("before"), before},
            {QStringLiteral("chords"), chords}};
}

QVariantMap chord(int at, const char* name)
{
    return {{QStringLiteral("at"), at}, {QStringLiteral("chord"), QString::fromUtf8(name)}};
}

/// ``cue`` with a verse number of ``number`` characters, raised ``rise``.
QVariantMap verse(int length, int before, int number, int rise)
{
    QVariantMap out = cue(length, before);
    out.insert(QStringLiteral("number"), number);
    out.insert(QStringLiteral("rise"), rise);
    return out;
}

}  // namespace

// The text being edited holds the spaces between cues that run on; chords are
// counted within each cue.
TEST_CASE("Chords stay on their words where edited cues run on", "[app][freeform][chords]")
{
    const QVariantList cues{cue(2, 0), cue(2, 1)};
    const QString draft = QStringLiteral("Ab Cd");
    CHECK(lc::draft_pos(cues, draft, 0, 0) == 0);
    CHECK(lc::draft_pos(cues, draft, 0, 2) == 2);
    CHECK(lc::draft_pos(cues, draft, 1, 0) == 3);
    CHECK(lc::draft_pos(cues, draft, 1, 1) == 4);

    const auto slot = [&](int pos) { return lc::slot_at(cues, draft, pos, pos + 1); };
    CHECK(slot(0) == lc::Slot{0, 0});
    CHECK(slot(3) == lc::Slot{1, 0});
    CHECK(slot(4) == lc::Slot{1, 1});
    // The space between them goes with the end of the first.
    CHECK(slot(2) == lc::Slot{0, 2});
}

TEST_CASE("A chord at a cue's end sits before the line break after it", "[app][freeform][chords]")
{
    const QVariantList cues{cue(5, 0, {chord(5, "G")}), cue(3, 0, {chord(0, "C"), chord(2, "D")})};
    const QString draft = QStringLiteral("Grace\nhow");
    const auto placed = lc::places(cues, draft);
    REQUIRE(placed.size() == 3);
    CHECK(placed.at(0).toMap().value(QStringLiteral("pos")) == 5);
    CHECK(placed.at(1).toMap().value(QStringLiteral("pos")) == 6);
    CHECK(placed.at(2).toMap().value(QStringLiteral("pos")) == 8);
    CHECK(placed.at(2).toMap().value(QStringLiteral("chord")) == QStringLiteral("D"));
}

TEST_CASE("A caret inside a word stands on the word's start, or a chord before it",
          "[app][freeform][chords]")
{
    const QVariantList cues{cue(11, 0, {chord(9, "Em")})};
    const QString draft = QStringLiteral("Amazing gra");
    // The caret in "Amazing": its start.
    CHECK(lc::slot_at(cues, draft, 4, 4) == lc::Slot{0, 0});
    // The caret in "gra", past the chord on its "r": the chord.
    CHECK(lc::slot_at(cues, draft, 10, 10) == lc::Slot{0, 9});
    // Before the chord's letter: the word's start.
    CHECK(lc::slot_at(cues, draft, 8, 8) == lc::Slot{0, 8});
    CHECK(lc::chord_at(cues, lc::Slot{0, 9}) == QStringLiteral("Em"));
    CHECK(lc::chord_at(cues, lc::Slot{0, 0}).isEmpty());
    // A selection is its own place; so is the caret at the cue's end.
    CHECK(lc::slot_at(cues, draft, 3, 5) == lc::Slot{0, 3});
    CHECK(lc::slot_at(cues, draft, 11, 11) == lc::Slot{0, 11});
    // Nothing past the last cue.
    CHECK_FALSE(lc::slot_at({}, draft, 0, 0).has_value());
}

// A song may write a chord on the space before its word: How[E2] deep.
TEST_CASE("A word stands on the chord written on the space before it", "[app][freeform][chords]")
{
    const QVariantList cues{cue(8, 0, {chord(3, "E2")}), cue(3, 0)};
    const QString draft = QStringLiteral("How deep\nthe");
    // "deep" highlighted, or the caret in it.
    CHECK(lc::slot_at(cues, draft, 4, 8) == lc::Slot{0, 3});
    CHECK(lc::slot_at(cues, draft, 6, 6) == lc::Slot{0, 3});
    // Letters inside it are a place of their own, as is the word before.
    CHECK(lc::slot_at(cues, draft, 5, 8) == lc::Slot{0, 5});
    CHECK(lc::slot_at(cues, draft, 0, 3) == lc::Slot{0, 0});
    // Not the next cue's word.
    CHECK(lc::slot_at(cues, draft, 9, 12) == lc::Slot{1, 0});
}

TEST_CASE("A chord set where the caret stands replaces the one there, and stays in order",
          "[app][freeform][chords]")
{
    const QVariantList cues{cue(11, 0, {chord(0, "G"), chord(8, "Em")})};
    const auto chords_of = [](const QVariantList& list) {
        QStringList out;
        for (const auto& c : list.at(0).toMap().value(QStringLiteral("chords")).toList()) {
            const auto m = c.toMap();
            out << QStringLiteral("%1@%2").arg(m.value(QStringLiteral("chord")).toString(),
                                              m.value(QStringLiteral("at")).toString());
        }
        return out;
    };
    CHECK(chords_of(lc::with_chord(cues, lc::Slot{0, 3}, QStringLiteral(" [D7] ")))
          == QStringList{QStringLiteral("G@0"), QStringLiteral("D7@3"), QStringLiteral("Em@8")});
    CHECK(chords_of(lc::with_chord(cues, lc::Slot{0, 0}, QStringLiteral("C")))
          == QStringList{QStringLiteral("C@0"), QStringLiteral("Em@8")});
    CHECK(chords_of(lc::with_chord(cues, lc::Slot{0, 8}, QStringLiteral("[]")))
          == QStringList{QStringLiteral("G@0")});
}

TEST_CASE("The verse numbers a range takes in along with words", "[app][freeform][chords]")
{
    // The operator broke the lines after each number.
    const QVariantList cues{verse(12, 0, 4, 40), cue(5, 1), verse(10, 1, 4, 20)};
    const QString draft = QStringLiteral("3:16 \nAmazing grace 3:17\n sound");
    const auto among = [&](int from, int to) {
        QStringList out;
        for (const auto& v : lc::numbers_among(cues, draft, from, to)) {
            const auto n = v.toMap();
            out << QStringLiteral("%1-%2 %3").arg(n.value(QStringLiteral("start")).toInt())
                       .arg(n.value(QStringLiteral("end")).toInt()).arg(n.value(QStringLiteral("rise")).toInt());
        }
        return out;
    };
    const QString first = QStringLiteral("0-4 40");
    const QString second = QStringLiteral("20-25 20");
    CHECK(among(0, static_cast<int>(draft.size())) == QStringList{first, second});
    CHECK(among(2, 8) == QStringList{first});
    CHECK(among(18, 22) == QStringList{second});
    // By itself, or with the space beside it, or not at all.
    CHECK(among(0, 4).isEmpty());
    CHECK(among(1, 6).isEmpty());
    CHECK(among(19, 24).isEmpty());
    CHECK(among(6, 19).isEmpty());
    CHECK(among(2, 2).isEmpty());
}
