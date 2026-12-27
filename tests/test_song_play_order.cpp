// The song editor's play order (SongPlayOrder): which chip is picked, the
// verse it plays and the theme change open, kept on their chips through
// every edit, and each theme change's map.

#include <catch2/catch_test_macros.hpp>

#include "song_play_order.hpp"

#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QVariantMap>

using seventhslide::app::SongPlayOrder;

namespace {

QStringList order(const char* codes)
{
    return QString::fromLatin1(codes).split(u' ', Qt::SkipEmptyParts);
}

QVariantMap map_of(const char* output)
{
    return {{QString::fromLatin1(output), QVariantMap{{QStringLiteral("text"), QStringLiteral("t")}}}};
}

}  // namespace

TEST_CASE("SongPlayOrder picks a chip by its kind", "[app][play-order]")
{
    SongPlayOrder play;
    play.setChips(order("T1 V1 TH1 c1 V1"));

    // A verse shows that verse, in upper case; the theme changes do not show.
    CHECK(play.pick(3) == QStringLiteral("C1"));
    CHECK(play.picked() == 3);
    CHECK(play.pickedVerse() == QStringLiteral("C1"));
    CHECK_FALSE(play.showingThemes());

    // A theme change opens its map and the theme changes show.
    QSignalSpy loaded(&play, &SongPlayOrder::themeChanged);
    CHECK(play.pick(2).isEmpty());
    CHECK(play.themeCode() == QStringLiteral("TH1"));
    CHECK(play.themePlace() == 2);
    CHECK(play.showingThemes());
    CHECK(play.pickedVerse().isEmpty());
    CHECK(loaded.size() == 1);

    // The order rewritten round it, in any case: where it was picked while it
    // is still there, else its first place.
    play.setChips(order("T1 th1 th1 V1"));
    CHECK(play.themePlace() == 2);
    play.setChips(order("T1 V1 V2 th1 c1 th1"));
    CHECK(play.themePlace() == 3);
    play.setChips(order("T1 V1 th1 c1 V1"));
    CHECK(play.themePlace() == 2);

    // A title shows the verses, with no verse picked.
    CHECK(play.pick(0).isEmpty());
    CHECK(play.picked() == 0);
    CHECK(play.pickedVerse().isEmpty());
    CHECK_FALSE(play.showingThemes());

    // No chip there: nothing changes.
    CHECK(play.pick(9).isEmpty());
    CHECK(play.picked() == 0);

    // A verse picked by its code marks its first place.
    play.pickVerse(QStringLiteral("v1"));
    CHECK(play.picked() == 1);
    play.pickVerse(QStringLiteral("B1"));
    CHECK(play.picked() == -1);
}

TEST_CASE("SongPlayOrder keeps its picks on their chips as chips come, go and move",
          "[app][play-order]")
{
    SongPlayOrder play;
    play.setChips(order("V1 TH1 C1 V2"));
    REQUIRE(play.pick(1).isEmpty());  // TH1
    REQUIRE(play.pick(2) == QStringLiteral("C1"));

    SECTION("a chip put before them")
    {
        play.insert(QStringLiteral("V3"), 0);
        CHECK(play.chips() == order("V3 V1 TH1 C1 V2"));
        CHECK(play.picked() == 3);
        CHECK(play.themePlace() == 2);
        // At the end, past the end or with no place given.
        play.insert(QStringLiteral("B1"), 99);
        play.insert(QStringLiteral("B2"));
        CHECK(play.chips() == order("V3 V1 TH1 C1 V2 B1 B2"));
        CHECK(play.picked() == 3);
    }
    SECTION("a chip moved past them")
    {
        play.move(3, 0);  // V2 to the front
        CHECK(play.chips() == order("V2 V1 TH1 C1"));
        CHECK(play.picked() == 3);
        CHECK(play.themePlace() == 2);
        play.move(3, 4);  // C1 to the end, where it is
        CHECK(play.chips() == order("V2 V1 TH1 C1"));
        play.move(3, 0);  // the picked chip itself
        CHECK(play.picked() == 0);
        CHECK(play.themePlace() == 3);
    }
    SECTION("a chip taken out before them, then the one picked")
    {
        play.remove(0);
        CHECK(play.chips() == order("TH1 C1 V2"));
        CHECK(play.picked() == 1);
        CHECK(play.themePlace() == 0);
        play.remove(1);
        CHECK(play.picked() == 1);  // the chip after it
        play.remove(1);
        CHECK(play.picked() == 0);  // the last
    }
    SECTION("a theme change that plays twice, at the place it was picked")
    {
        play.setChips(order("V1 TH1 C1 V2 TH1"));
        REQUIRE(play.pick(4).isEmpty());
        play.remove(3);  // a verse before it
        CHECK(play.picked() == 3);
        CHECK(play.themePlace() == 3);
        play.move(3, 0);  // itself, to the front
        CHECK(play.chips() == order("TH1 V1 TH1 C1"));
        CHECK(play.picked() == 0);
        CHECK(play.themePlace() == 0);
        play.move(2, 0);  // the other one, in front of it
        CHECK(play.chips() == order("TH1 TH1 V1 C1"));
        CHECK(play.picked() == 1);
        CHECK(play.themePlace() == 1);
        play.move(0, 4);  // and from there to the end
        CHECK(play.chips() == order("TH1 V1 C1 TH1"));
        CHECK(play.picked() == 0);
        CHECK(play.themePlace() == 0);
    }
}

TEST_CASE("SongPlayOrder keeps a theme change's map until its last place goes", "[app][play-order]")
{
    SongPlayOrder play;
    play.setChips(order("TH1 V1 TH2 C1 TH1"));
    play.setMaps({{QStringLiteral("TH1"), map_of("out-a")}, {QStringLiteral("TH2"), map_of("out-b")}});
    REQUIRE(play.pick(4).isEmpty());
    REQUIRE(play.themePlace() == 4);
    REQUIRE(play.themeMap() == map_of("out-a"));

    // One place of two goes: the map stays, and the change stays open, at
    // its other place.
    play.remove(4);
    CHECK(play.maps().contains(QStringLiteral("TH1")));
    CHECK(play.themeCode() == QStringLiteral("TH1"));
    CHECK(play.themePlace() == 0);
    CHECK(play.picked() == 0);
    CHECK(play.showingThemes());

    // Its last place goes: so does its map, and the next change opens.
    play.remove(0);
    CHECK_FALSE(play.maps().contains(QStringLiteral("TH1")));
    CHECK(play.themeCode() == QStringLiteral("TH2"));
    CHECK(play.picked() == 1);
    CHECK(play.themeMap() == map_of("out-b"));

    // The last change goes: the verses show again.
    play.remove(1);
    CHECK(play.themeCode().isEmpty());
    CHECK(play.themeChips().isEmpty());
    play.insert(QStringLiteral("TH1"));
    CHECK_FALSE(play.showingThemes());
}

TEST_CASE("SongPlayOrder adds a theme change with a map of its own", "[app][play-order]")
{
    SongPlayOrder play;
    play.setChips(order("V1 TH1"));
    play.setMaps({{QStringLiteral("TH1"), map_of("out-a")}});

    play.appendTheme();
    CHECK(play.chips() == order("V1 TH1 TH2"));
    CHECK(play.picked() == 2);
    CHECK(play.themeCode() == QStringLiteral("TH2"));
    CHECK(play.themeMap().isEmpty());
    CHECK(play.maps().contains(QStringLiteral("TH2")));
    CHECK(play.showingThemes());

    // The open map, as its editor has it, is kept, or only read.
    CHECK(SongPlayOrder::mapsWith(play.maps(), play.themeCode(), map_of("out-c"))
              .value(QStringLiteral("TH2")).toMap() == map_of("out-c"));
    CHECK(SongPlayOrder::mapsWith(play.maps(), QStringLiteral("V1"), map_of("out-c")) == play.maps());
    CHECK(play.themeMap().isEmpty());
    play.keepThemeMap(map_of("out-c"));
    CHECK(play.themeMap() == map_of("out-c"));

    // A verse or title added shows the verses, picked at the end.
    play.append(QStringLiteral("T1"));
    CHECK(play.picked() == 3);
    CHECK_FALSE(play.showingThemes());
}

TEST_CASE("SongPlayOrder numbers titles by their place", "[app][play-order][title]")
{
    SongPlayOrder play;
    play.load(QStringLiteral("t1 v1 t1"), {});
    CHECK(play.chips() == order("T1 V1 T2"));
    play.append(QStringLiteral("T1"));
    CHECK(play.chips() == order("T1 V1 T2 T3"));

    // The pick stays on its chip as the titles are numbered again.
    play.move(3, 0);
    CHECK(play.chips() == order("T1 T2 V1 T3"));
    CHECK(play.picked() == 0);
    play.move(0, 2);  // past its neighbour, which reads the same
    CHECK(play.chips() == order("T1 T2 V1 T3"));
    CHECK(play.picked() == 1);
    play.insert(QStringLiteral("T1"), 0);
    CHECK(play.chips() == order("T1 T2 T3 V1 T4"));
    CHECK(play.picked() == 2);
    play.remove(0);
    CHECK(play.chips() == order("T1 T2 V1 T3"));
    CHECK(play.picked() == 1);
}

TEST_CASE("SongPlayOrder shows an arrangement from its first chip", "[app][play-order]")
{
    SongPlayOrder play;
    play.setChips(order("V1 TH1"));
    REQUIRE(play.pick(1).isEmpty());
    REQUIRE(play.showingThemes());

    // The theme changes keep showing, the new first change open and picked.
    play.load(QStringLiteral(" v1 c1 th2 "), {{QStringLiteral("TH2"), map_of("out-b")}});
    CHECK(play.chips() == order("V1 C1 TH2"));
    CHECK(play.maps().contains(QStringLiteral("TH2")));
    CHECK(play.themeCode() == QStringLiteral("TH2"));
    CHECK(play.picked() == 2);
    CHECK(play.showingThemes());

    // One without a theme change: its first chip, and the verses.
    play.load(QStringLiteral("c1 v1"), {});
    CHECK(play.picked() == 0);
    CHECK(play.themeCode().isEmpty());
    play.load(QStringLiteral("th1 v1"), {});
    CHECK_FALSE(play.showingThemes());
    play.load(QString(), {});
    CHECK(play.picked() == -1);
}
