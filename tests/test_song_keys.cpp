// What the song editor shows of a song's key comes from C++ (SongKeys), the
// rules the slides are drawn by, not from JavaScript copies of them.

#include <catch2/catch_test_macros.hpp>

#include "song_keys.hpp"

#include <QString>
#include <QVariantList>
#include <QVariantMap>

using seventhslide::app::SongKeys;

namespace {

const QString k_lyrics = QStringLiteral(
    "---[Verse:1]---\n[G]Amazing [C]grace how [G]sweet the [D7]sound\n[G]that saved");

}  // namespace

TEST_CASE("SongKeys: a song written in G, played in A with a capo on 2", "[app][songkeys]")
{
    const auto view = SongKeys::describe(QStringLiteral("G"), QString(), 2, 2, QString());
    CHECK(view.value(QStringLiteral("readable")).toBool());
    CHECK(view.value(QStringLiteral("written")).toString() == QStringLiteral("G"));
    CHECK(view.value(QStringLiteral("moved")).toBool());
    CHECK(view.value(QStringLiteral("offset")).toInt() == 2);
    CHECK(view.value(QStringLiteral("playing")).toString() == QStringLiteral("A"));
    CHECK(view.value(QStringLiteral("playingText")).toString() == QStringLiteral("A"));
    CHECK(view.value(QStringLiteral("shapes")).toString() == QStringLiteral("G"));
    // A has one name; with a key typed, nothing is suggested.
    CHECK(view.value(QStringLiteral("spellings")).toList().isEmpty());
    CHECK(view.value(QStringLiteral("suggested")).toString().isEmpty());
}

TEST_CASE("SongKeys: a key with two names offers both", "[app][songkeys]")
{
    const auto view = SongKeys::describe(QStringLiteral("E"), QString(), 2, 0, QStringLiteral("flats"));
    CHECK(view.value(QStringLiteral("playing")).toString() == QStringLiteral("G♭"));
    CHECK(view.value(QStringLiteral("playingText")).toString() == QStringLiteral("Gb"));
    const auto choices = view.value(QStringLiteral("spellings")).toList();
    REQUIRE(choices.size() == 2);
    CHECK(choices.at(0).toMap()
          == QVariantMap{{QStringLiteral("value"), QStringLiteral("sharps")},
                         {QStringLiteral("label"), QStringLiteral("F♯")}});
    CHECK(choices.at(1).toMap()
          == QVariantMap{{QStringLiteral("value"), QStringLiteral("flats")},
                         {QStringLiteral("label"), QStringLiteral("G♭")}});
    // Minor keys too; not moved, there is nothing to name.
    CHECK(SongKeys::describe(QStringLiteral("C#m"), QString(), 2, 0, QString())
              .value(QStringLiteral("spellings")).toList().size() == 2);
    CHECK(SongKeys::describe(QStringLiteral("F#"), QString(), 0, 0, QString())
              .value(QStringLiteral("spellings")).toList().isEmpty());
    // No capo, no shapes.
    CHECK(view.value(QStringLiteral("shapes")).toString().isEmpty());
}

TEST_CASE("SongKeys: a blank key is suggested from the chords, one that names none is kept",
          "[app][songkeys]")
{
    auto view = SongKeys::describe(QString(), k_lyrics, 0, 0, QString());
    CHECK_FALSE(view.value(QStringLiteral("readable")).toBool());
    CHECK(view.value(QStringLiteral("suggested")).toString() == QStringLiteral("G"));
    CHECK(view.value(QStringLiteral("suggestedLabel")).toString() == QStringLiteral("G"));
    // Nothing to suggest from words alone.
    CHECK(SongKeys::describe(QStringLiteral("  "), QStringLiteral("Amazing grace"), 0, 0, QString())
              .value(QStringLiteral("suggested")).toString().isEmpty());
    // What is typed is never replaced by a suggestion; moved, it plays
    // without a key to show.
    view = SongKeys::describe(QStringLiteral("Key of G"), k_lyrics, 14, 3, QString());
    CHECK_FALSE(view.value(QStringLiteral("readable")).toBool());
    CHECK(view.value(QStringLiteral("suggested")).toString().isEmpty());
    CHECK(view.value(QStringLiteral("offset")).toInt() == 2);
    CHECK(view.value(QStringLiteral("moved")).toBool());
    CHECK(view.value(QStringLiteral("written")).toString().isEmpty());
    CHECK(view.value(QStringLiteral("playing")).toString().isEmpty());
    CHECK(view.value(QStringLiteral("shapes")).toString().isEmpty());
}

TEST_CASE("SongKeys: moves, rewritten chords and chord names", "[app][songkeys]")
{
    CHECK(SongKeys::transposeAmount(12) == 0);
    CHECK(SongKeys::transposeAmount(-13) == -1);
    CHECK(SongKeys::maxCapo() == 11);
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
