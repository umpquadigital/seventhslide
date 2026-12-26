// What the song editor shows of a song's key comes from C++ (SongKeys), the
// rules the slides are drawn by, not from JavaScript copies of them.

#include <catch2/catch_test_macros.hpp>

#include "song_keys.hpp"

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>

using seventhslide::app::SongKeys;

namespace {

const QString k_lyrics = QStringLiteral(
    "---[Verse:1]---\n[G]Amazing [C]grace how [G]sweet the [D7]sound\n[G]that saved");

}  // namespace

TEST_CASE("SongKeys: a song written in G, played in A with a capo on 2", "[app][songkeys]")
{
    const auto view = SongKeys::describe(QStringLiteral("G"), QString(), 2, QString());
    CHECK(view.value(QStringLiteral("readable")).toBool());
    CHECK(view.value(QStringLiteral("written")).toString() == QStringLiteral("G"));
    CHECK(view.value(QStringLiteral("moved")).toBool());
    CHECK(view.value(QStringLiteral("offset")).toInt() == 2);
    CHECK(view.value(QStringLiteral("playing")).toString() == QStringLiteral("A"));
    CHECK(view.value(QStringLiteral("playingText")).toString() == QStringLiteral("A"));
    CHECK(view.value(QStringLiteral("from")).toString() == QStringLiteral("G"));
    const auto shapes = SongKeys::capoShapes(QStringLiteral("G"), 2, QString());
    REQUIRE(shapes.size() == 12);
    CHECK(shapes.at(0).isEmpty());
    CHECK(shapes.at(2) == QStringLiteral("G"));
    // With a key typed, nothing is suggested.
    CHECK(view.value(QStringLiteral("suggested")).toString().isEmpty());
}

TEST_CASE("SongKeys: a key with two names offers both", "[app][songkeys]")
{
    const auto view = SongKeys::describe(QStringLiteral("E"), QString(), 2, QStringLiteral("flats"));
    CHECK(view.value(QStringLiteral("playing")).toString() == QStringLiteral("G♭"));
    CHECK(view.value(QStringLiteral("playingText")).toString() == QStringLiteral("Gb"));
    const auto names = [](const QString& key, int steps) {
        QStringList out;
        for (const auto& choice : SongKeys::playChoices(key)) {
            const auto c = choice.toMap();
            if (c.value(QStringLiteral("steps")).toInt() == steps) {
                out << c.value(QStringLiteral("spelling")).toString() + QLatin1Char(':')
                           + c.value(QStringLiteral("label")).toString();
            }
        }
        return out;
    };
    CHECK(names(QStringLiteral("E"), 2) == QStringList{QStringLiteral("sharps:F♯"), QStringLiteral("flats:G♭")});
    CHECK(names(QStringLiteral("E"), 1) == QStringList{QStringLiteral(":F")});
    // Minor keys too; the key it is written in keeps the name it has.
    CHECK(names(QStringLiteral("C#m"), 2).size() == 2);
    CHECK(names(QStringLiteral("F#"), 0) == QStringList{QStringLiteral(":F♯")});
}

// Every key a song can be moved to is one the menu has to pick, and a pick
// gives the key it is labelled with.
TEST_CASE("SongKeys: the keys to play in are the ones a song plays in", "[app][songkeys]")
{
    for (const char* key : {"C", "C#", "Db", "D", "D#", "Eb", "E", "F", "F#", "Gb", "G", "G#", "Ab", "A",
                            "Bb", "B", "Cb", "Am", "C#m", "Ebm", "F#m", "Bbm"}) {
        const auto name = QString::fromUtf8(key);
        const auto choices = SongKeys::playChoices(name);
        for (const auto& choice : choices) {
            const auto c = choice.toMap();
            const auto view = SongKeys::describe(name, QString(), c.value(QStringLiteral("steps")).toInt(),
                                                 c.value(QStringLiteral("spelling")).toString());
            CAPTURE(key, c.value(QStringLiteral("steps")).toInt());
            CHECK(view.value(QStringLiteral("playing")) == c.value(QStringLiteral("label")));
        }
        for (int steps = -11; steps <= 11; ++steps) {
            const auto playing = SongKeys::describe(name, QString(), steps, QString()).value(QStringLiteral("playing"));
            CAPTURE(key, steps);
            CHECK(std::ranges::count_if(choices, [&](const QVariant& choice) {
                      const auto c = choice.toMap();
                      return (c.value(QStringLiteral("steps")).toInt() - steps) % 12 == 0
                             && c.value(QStringLiteral("label")) == playing;
                  }) == 1);
        }
    }
    // With no key to name, only the moves.
    const auto moves = SongKeys::playChoices(QStringLiteral("Key of G"));
    REQUIRE(moves.size() == 12);
    CHECK(moves.first().toMap().value(QStringLiteral("steps")).toInt() == 6);
    CHECK(moves.last().toMap().value(QStringLiteral("steps")).toInt() == -5);
    CHECK(moves.first().toMap().value(QStringLiteral("label")).toString().isEmpty());
    CHECK(SongKeys::capoShapes(QStringLiteral("Key of G"), 0, QString()).at(3).isEmpty());
}

TEST_CASE("SongKeys: a blank key is suggested from the chords, one that names none is kept",
          "[app][songkeys]")
{
    auto view = SongKeys::describe(QString(), k_lyrics, 0, QString());
    CHECK_FALSE(view.value(QStringLiteral("readable")).toBool());
    CHECK(view.value(QStringLiteral("suggested")).toString() == QStringLiteral("G"));
    CHECK(view.value(QStringLiteral("suggestedLabel")).toString() == QStringLiteral("G"));
    // It is played from the key suggested.
    CHECK(view.value(QStringLiteral("from")).toString() == QStringLiteral("G"));
    CHECK(view.value(QStringLiteral("playing")).toString() == QStringLiteral("G"));
    // Nothing to suggest from words alone.
    CHECK(SongKeys::describe(QStringLiteral("  "), QStringLiteral("Amazing grace"), 0, QString())
              .value(QStringLiteral("suggested")).toString().isEmpty());
    // What is typed is never replaced by a suggestion; moved, it plays
    // without a key to show.
    view = SongKeys::describe(QStringLiteral("Key of G"), k_lyrics, 14, QString());
    CHECK_FALSE(view.value(QStringLiteral("readable")).toBool());
    CHECK(view.value(QStringLiteral("suggested")).toString().isEmpty());
    CHECK(view.value(QStringLiteral("offset")).toInt() == 2);
    CHECK(view.value(QStringLiteral("moved")).toBool());
    CHECK(view.value(QStringLiteral("written")).toString().isEmpty());
    CHECK(view.value(QStringLiteral("playing")).toString().isEmpty());
    CHECK(view.value(QStringLiteral("from")).toString().isEmpty());
}

TEST_CASE("SongKeys: rewritten chords and chord names", "[app][songkeys]")
{
    CHECK(SongKeys::lyricsAsPlayed(QStringLiteral("G"), k_lyrics, 2, QString())
          == QStringLiteral("---[Verse:1]---\n[A]Amazing [D]grace how [A]sweet the [E7]sound\n[A]that saved"));
    CHECK(SongKeys::lyricsAsPlayed(QStringLiteral("G"), k_lyrics, 0, QString()) == k_lyrics);
    CHECK(SongKeys::isChord(QStringLiteral("F#m7/C#")));
    CHECK(SongKeys::isChord(QStringLiteral(" Bb ")));
    CHECK_FALSE(SongKeys::isChord(QStringLiteral("break")));
    CHECK_FALSE(SongKeys::isChord(QStringLiteral("N.C.")));
    // A change of key is named as shown; anything else is none.
    CHECK(SongKeys::keyChangeName(QStringLiteral("=F#m")) == QStringLiteral("F\u266fm"));
    CHECK(SongKeys::keyChangeName(QStringLiteral(" = Bb ")) == QStringLiteral("B\u266d"));
    CHECK(SongKeys::keyChangeName(QStringLiteral("D")).isEmpty());
    CHECK(SongKeys::keyChangeName(QStringLiteral("=x")).isEmpty());
    CHECK_FALSE(SongKeys::isChord(QStringLiteral("=D")));
}
