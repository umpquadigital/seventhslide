#include <catch2/catch_test_macros.hpp>

#include "row_signals.hpp"
#include "song_list_model.hpp"
#include "test_qt_app.hpp"

#include <seventhslide/model/content.hpp>

#include <QAbstractItemModel>
#include <QObject>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

using seventhslide::app::SongListModel;
using seventhslide::model::Song;

namespace {

Song make_song(std::int64_t id, std::string title,
               std::vector<seventhslide::model::Author> authors = {},
               std::vector<seventhslide::model::SongbookEntry> songbooks = {})
{
    return {.id = id, .title = std::move(title), .authors = std::move(authors),
            .songbooks = std::move(songbooks)};
}

QStringList titles(const SongListModel& model)
{
    QStringList out;
    for (int r = 0; r < model.rowCount(); ++r) {
        out.push_back(model.data(model.index(r), SongListModel::TitleRole).toString());
    }
    return out;
}

/// The titles left once the list is searched for ``text``.
QStringList found(SongListModel& model, const char* text)
{
    model.setFilter(QString::fromUtf8(text));
    return titles(model);
}

} // namespace

TEST_CASE("SongListModel filter exposes only matching rows", "[app][songs]")
{
    seventhslide::test::ensure_qt_application();
    const std::vector<Song> songs{
        make_song(1, "Amazing Grace", {"Newton"}, {{"Hymnal", "45", {}}}),
        make_song(2, "How Great Thou Art", {"Hine"}),
        make_song(3, "Holy Holy Holy", {}, {{"Grace Hymns", {}, {}}}),
    };
    SongListModel model;
    model.set_songs(songs);
    REQUIRE(model.rowCount() == 3);

    CHECK(found(model, "grace") == QStringList{"Amazing Grace", "Holy Holy Holy"});
    REQUIRE(found(model, "HINE") == QStringList{"How Great Thou Art"});
    CHECK(model.data(model.index(0), SongListModel::SongIdRole).toLongLong() == 2);
    // A songbook's number finds its song, though the list shows only authors.
    CHECK(found(model, "#45") == QStringList{"Amazing Grace"});
    CHECK(found(model, "   ").size() == 3);
    CHECK(found(model, "nope").isEmpty());

    model.setFilter(QStringLiteral("holy"));
    model.set_songs(songs);
    CHECK(model.filter() == QStringLiteral("holy"));
    CHECK(titles(model) == QStringList{"Holy Holy Holy"});

    CHECK(found(model, "").size() == 3);
}

TEST_CASE("SongListModel finds a song by one of its topics", "[app][songs]")
{
    seventhslide::test::ensure_qt_application();
    SongListModel model;
    auto advent = make_song(1, "O Come, O Come Emmanuel");
    advent.topics = {"Advent", "Second Coming"};
    auto grace = make_song(2, "Amazing Grace");
    grace.topics = {"Assurance"};
    model.set_songs({advent, grace});

    CHECK(found(model, "second com") == QStringList{"O Come, O Come Emmanuel"});
    CHECK(found(model, "assurance") == QStringList{"Amazing Grace"});
    // Not across two topics.
    CHECK(found(model, "advent second").isEmpty());
}

TEST_CASE("SongListModel rename does not reset the model", "[app][songs]")
{
    seventhslide::test::ensure_qt_application();
    SongListModel model;
    seventhslide::test::RowSignals seen(model);

    model.set_songs({
        make_song(1, "Amazing Grace"),
        make_song(2, "How Great Thou Art"),
        make_song(3, "Holy Holy Holy"),
    });
    REQUIRE(seen.resets == 1);
    REQUIRE(model.rowCount() == 3);

    model.set_songs({
        make_song(1, "Amazing Grace"),
        make_song(2, "How Great Thou Art (live)"),
        make_song(3, "Holy Holy Holy"),
    });
    REQUIRE(seen.resets == 1);
    REQUIRE(seen.changes >= 1);
    // The model sorts by title itself.
    REQUIRE(titles(model) == QStringList{"Amazing Grace", "Holy Holy Holy", "How Great Thou Art (live)"});
    REQUIRE(model.data(model.index(2), SongListModel::SongIdRole).toLongLong() == 2);

    // Same identities in a new order still keep the view, in title order.
    const int changes_before_sort = seen.changes;
    model.set_songs({
        make_song(3, "Holy Holy Holy"),
        make_song(1, "Amazing Grace"),
        make_song(2, "How Great Thou Art (live)"),
    });
    REQUIRE(seen.resets == 1);
    REQUIRE(seen.changes > changes_before_sort);
    REQUIRE(titles(model) == QStringList{"Amazing Grace", "Holy Holy Holy", "How Great Thou Art (live)"});

    model.set_songs({
        make_song(1, "Amazing Grace"),
        make_song(2, "How Great Thou Art (live)"),
    });
    // One gone: that row alone.
    REQUIRE(seen.resets == 1);
    REQUIRE(titles(model) == QStringList{"Amazing Grace", "How Great Thou Art (live)"});
}

TEST_CASE("SongListModel changes by the rows that came and went, and keeps the view", "[app][songs]")
{
    seventhslide::test::ensure_qt_application();
    SongListModel model;
    model.set_songs({make_song(1, "Beulah Land"), make_song(2, "Crown Him"), make_song(3, "Doxology")});
    int resets = 0;
    std::vector<std::pair<int, int>> inserted;
    std::vector<std::pair<int, int>> removed;
    QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&model, &QAbstractItemModel::rowsInserted,
                     [&](const QModelIndex&, int first, int last) { inserted.emplace_back(first, last); });
    QObject::connect(&model, &QAbstractItemModel::rowsRemoved,
                     [&](const QModelIndex&, int first, int last) { removed.emplace_back(first, last); });

    // A song added above the others, and one gone below them, as a sync brings.
    model.change_songs({make_song(4, "All Hail the Power")}, {3});
    CHECK(resets == 0);
    CHECK(removed == std::vector<std::pair<int, int>>{{2, 2}});
    CHECK(inserted == std::vector<std::pair<int, int>>{{0, 0}});
    CHECK(titles(model) == QStringList{"All Hail the Power", "Beulah Land", "Crown Him"});

    // Renamed so it moves, while another is added: the row goes and comes
    // back, and the others stay.
    inserted.clear();
    removed.clear();
    model.change_songs({make_song(1, "Zion"), make_song(5, "Blessed Assurance")}, {});
    CHECK(resets == 0);
    CHECK(removed == std::vector<std::pair<int, int>>{{1, 1}});
    CHECK(inserted == std::vector<std::pair<int, int>>{{1, 1}, {3, 3}});
    CHECK(titles(model) == QStringList{"All Hail the Power", "Blessed Assurance", "Crown Him", "Zion"});

    // Within a search, the same.
    model.setFilter(QStringLiteral("o"));
    resets = 0;
    const int shown = model.rowCount();
    model.change_songs({make_song(6, "Over the Sunset")}, {});
    CHECK(resets == 0);
    CHECK(model.rowCount() == shown + 1);

    // Every row replaced is another list.
    model.setFilter({});
    resets = 0;
    model.set_songs({make_song(7, "Rock of Ages")});
    CHECK(resets == 1);
    CHECK(model.rowCount() == 1);
}

TEST_CASE("SongListModel keeps the view through a refresh of the same rows", "[app][songs]")
{
    seventhslide::test::ensure_qt_application();
    SongListModel model;
    seventhslide::test::RowSignals seen(model);
    int about = 0;
    // Every reset is announced first: a view drops its rows only after it.
    QObject::connect(&model, &QAbstractItemModel::modelAboutToBeReset, [&] {
        CHECK(about == seen.resets);
        ++about;
    });

    // Empty to empty says nothing.
    model.set_songs({});
    CHECK(seen.resets == 0);
    CHECK(seen.changes == 0);

    model.set_songs({make_song(1, "Amazing Grace"), make_song(2, "Be Thou My Vision")});
    REQUIRE(seen.resets == 1);
    REQUIRE(found(model, "vision") == QStringList{"Be Thou My Vision"});
    REQUIRE(seen.resets == 2);
    // The same visible song: rows updated in place.
    model.set_songs({make_song(1, "Amazing Grace"), make_song(2, "Be Thou My Vision")});
    CHECK(seen.resets == 2);
    CHECK(seen.changes == 1);
    // A different song now passes the filter: a reset.
    model.set_songs({make_song(1, "Amazing Grace"), make_song(3, "Vision of Glory")});
    CHECK(seen.resets == 3);
    CHECK(titles(model) == QStringList{"Vision of Glory"});
    // Unchanged filter text does nothing.
    model.setFilter(QStringLiteral("vision"));
    CHECK(seen.resets == 3);
    CHECK(about == seen.resets);
}

namespace {

Song with(Song s, std::string lyrics, std::vector<std::string> topics = {}, std::string key = {})
{
    s.lyrics = std::move(lyrics);
    s.topics = std::move(topics);
    s.key = std::move(key);
    return s;
}

QString line_at(const SongListModel& model, int row)
{
    return model.data(model.index(row), SongListModel::MatchedLineRole).toString();
}

} // namespace

TEST_CASE("SongListModel finds a song by a line of its lyrics", "[app][songs]")
{
    seventhslide::test::ensure_qt_application();
    SongListModel model;
    model.set_songs({
        with(make_song(1, "Rock of Ages", {"Toplady"}),
             "---[Verse:1]---\nRock of ages, cleft for me,\nLet me hide myself in Thee\n\n"
             "---[Verse:2]---\nCould my [G]tears for <b>ever</b> flow,\n[---][---]\nAll for sin"),
        with(make_song(2, "Amazing Grace", {"Newton"}),
             "Amazing grace! How sweet the sound\nThat saved a wretch like me"),
        with(make_song(3, "Sweet Hour of Prayer"), "Sweet hour of prayer"),
    });

    // Chords and markup are not in the way, nor case or punctuation.
    REQUIRE(found(model, "TEARS FOR EVER FLOW") == QStringList{"Rock of Ages"});
    CHECK(line_at(model, 0) == QStringLiteral("Could my tears for ever flow,"));

    // Across the end of a line.
    REQUIRE(found(model, "cleft for me let me hide") == QStringList{"Rock of Ages"});
    CHECK(line_at(model, 0) == QStringLiteral("Rock of ages, cleft for me,"));

    // Titles that match come before lyrics that do, and name no line.
    REQUIRE(found(model, "sweet") == QStringList{"Sweet Hour of Prayer", "Amazing Grace"});
    CHECK(line_at(model, 0).isEmpty());
    CHECK(line_at(model, 1) == QStringLiteral("Amazing grace! How sweet the sound"));

    // A section header is not a lyric.
    CHECK(found(model, "verse").isEmpty());
}

TEST_CASE("SongListModel finds a song by its songbook number, topic or key", "[app][songs]")
{
    seventhslide::test::ensure_qt_application();
    SongListModel model;
    model.set_songs({
        with(make_song(1, "Joy to the World", {}, {{"Hymnal", "45", {}}}), "", {"Christmas"}, "D"),
        with(make_song(2, "Silent Night", {}, {{"Hymnal", "145", {}}}), "", {"Christmas"}, "Bb"),
        with(make_song(3, "Be Thou My Vision", {}, {{"Psalter", "450", {}}}), "", {"Devotion"}, "Eb"),
        with(make_song(4, "Here I Am Lord", {}, {{"Hymnal", "45a", {}}}), "", {}, "F#m"),
    });

    // A number whole: 45 and 45a, not 145 or 450.
    CHECK(found(model, "45") == QStringList{"Here I Am Lord", "Joy to the World"});
    CHECK(found(model, "hymnal #145") == QStringList{"Silent Night"});
    CHECK(found(model, "psalter") == QStringList{"Be Thou My Vision"});

    CHECK(found(model, "christmas") == QStringList{"Joy to the World", "Silent Night"});

    // A key whole, with or without "key", flats and sharps either way.
    CHECK(found(model, "key bb") == QStringList{"Silent Night"});
    // A key alone lists the songs in it first, then titles with the letter.
    CHECK(found(model, "B\u266d") == QStringList{"Silent Night", "Be Thou My Vision"});
    CHECK(found(model, "key: f#m") == QStringList{"Here I Am Lord"});
    // No song is in E: E-flat is not E.
    CHECK(found(model, "key e").isEmpty());
}

TEST_CASE("SongListModel finds a song by the key it is played in", "[app][songs]")
{
    seventhslide::test::ensure_qt_application();
    const auto played = [](Song s, std::string key, int transpose) {
        s.key = std::move(key);
        s.transpose = transpose;
        return s;
    };
    SongListModel model;
    model.set_songs({
        played(make_song(1, "Abide With Me"), "Eb", 0),
        played(make_song(2, "Blessed Assurance"), "D", 1),
        played(make_song(3, "Crown Him"), "A#", 0),
        played(make_song(4, "Down to the River"), "Em", 0),
        played(make_song(5, "Eternal Father"), "C", 0),
        played(make_song(6, "Fairest Lord Jesus"), "C", 2),
        // No Key field: the key its chords suggest is never searched.
        with(played(make_song(7, "Glory Be"), "", 5), "[D]Glory [G]be"),
    });

    // Played in E-flat: as written, or moved up from D; A# sounds the same
    // and is a key of two names.
    CHECK(found(model, "key Eb") == QStringList{"Abide With Me", "Blessed Assurance"});
    CHECK(found(model, "key a#") == QStringList{"Crown Him"});
    CHECK(found(model, "key bb") == QStringList{"Crown Him"});
    // The songs played in D, then one written in D but played in E-flat.
    CHECK(found(model, "key D") == QStringList{"Fairest Lord Jesus", "Blessed Assurance"});
    // A bare letter too, before the titles that hold it.
    CHECK(found(model, "d")
          == QStringList{"Fairest Lord Jesus", "Blessed Assurance", "Abide With Me", "Down to the River"});
    CHECK(found(model, "key g").isEmpty());
    // E minor is not E.
    CHECK(found(model, "key e").isEmpty());
    CHECK(found(model, "key em") == QStringList{"Down to the River"});
}

TEST_CASE("SongListModel finds a song by any of its songbooks, one at a time", "[app][songs]")
{
    seventhslide::test::ensure_qt_application();
    SongListModel model;
    model.set_songs({
        make_song(1, "Be Thou My Vision", {},
                  {{"Hymnal", "12", "Slane"}, {"Psalter", "450", "Old 100th"}}),
        make_song(2, "Crown Him", {}, {{"Hymnal", "450", "Diadem"}}),
    });

    // The second book's number finds the song as the first's does.
    CHECK(found(model, "12") == QStringList{"Be Thou My Vision"});
    CHECK(found(model, "450") == QStringList{"Be Thou My Vision", "Crown Him"});
    // So does a tune.
    CHECK(found(model, "slane") == QStringList{"Be Thou My Vision"});
    CHECK(found(model, "diadem") == QStringList{"Crown Him"});
    // A book and a number match within one songbook, not across two.
    CHECK(found(model, "hymnal 450") == QStringList{"Crown Him"});
}

TEST_CASE("SongListModel changes only the rows of the songs that changed", "[app][songs]")
{
    seventhslide::test::ensure_qt_application();
    SongListModel model;
    model.set_songs({with(make_song(1, "Amazing Grace"), "[V1]\nHow sweet the sound"),
                     with(make_song(2, "Be Thou My Vision"), "[V1]\nO Lord of my heart"),
                     with(make_song(3, "Crown Him"), "[V1]\nWith many crowns")});
    int resets = 0;
    std::vector<std::pair<int, int>> changed;
    QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&model, &QAbstractItemModel::dataChanged,
                     [&](const QModelIndex& from, const QModelIndex& to) {
                         changed.emplace_back(from.row(), to.row());
                     });

    // New words, the same place in the list: that row alone, and the search
    // finds the new words.
    model.change_songs({with(make_song(2, "Be Thou My Vision"), "[V1]\nHigh King of Heaven")}, {});
    CHECK(resets == 0);
    CHECK(changed == std::vector<std::pair<int, int>>{{1, 1}});
    REQUIRE(found(model, "high king") == QStringList{"Be Thou My Vision"});
    CHECK(line_at(model, 0) == QStringLiteral("High King of Heaven"));
    model.setFilter({});
    resets = 0;
    changed.clear();

    // A new title moves the song: every row is told, and the view kept.
    model.change_songs({make_song(1, "Down to the River")}, {});
    CHECK(resets == 0);
    CHECK(changed == std::vector<std::pair<int, int>>{{0, 2}});
    CHECK(titles(model) == QStringList{"Be Thou My Vision", "Crown Him", "Down to the River"});
    changed.clear();

    // One added and one gone: those rows, and the view kept.
    model.change_songs({make_song(4, "All Hail the Power")}, {3});
    CHECK(resets == 0);
    CHECK(titles(model) == QStringList{"All Hail the Power", "Be Thou My Vision", "Down to the River"});
    auto ids = model.song_ids();
    std::ranges::sort(ids);
    CHECK(ids == std::vector<std::int64_t>{1, 2, 4});

    // Nothing changed: nothing said.
    changed.clear();
    model.change_songs({}, {});
    CHECK(resets == 0);
    CHECK(changed.empty());
}
