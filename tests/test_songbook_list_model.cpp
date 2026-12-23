#include <catch2/catch_test_macros.hpp>

#include "songbook_list_model.hpp"

#include <QSignalSpy>
#include <QVariantMap>

using seventhslide::app::SongbookListModel;

namespace {

QVariantMap book(const QString& name, const QString& entry = {}, const QString& tune = {})
{
    return {{QStringLiteral("name"), name},
            {QStringLiteral("entry"), entry},
            {QStringLiteral("tune"), tune}};
}

QStringList names(const SongbookListModel& model)
{
    QStringList out;
    for (int row = 0; row < model.count(); ++row) {
        out.push_back(model.data(model.index(row), SongbookListModel::NameRole).toString());
    }
    return out;
}

} // namespace

TEST_CASE("SongbookListModel loads a song's songbooks as the editor shows them", "[app][songbooks]")
{
    SongbookListModel model;
    model.load({book(QStringLiteral(" Hymnal "), QStringLiteral(" 45 "), QStringLiteral(" Slane ")),
                book(QStringLiteral("  ")),
                book(QString(), QStringLiteral("12"))});

    REQUIRE(model.count() == 2);
    CHECK(model.data(model.index(0), SongbookListModel::NameRole).toString() == QStringLiteral("Hymnal"));
    CHECK(model.data(model.index(0), SongbookListModel::EntryRole).toString() == QStringLiteral("45"));
    CHECK(model.data(model.index(0), SongbookListModel::TuneRole).toString() == QStringLiteral("Slane"));
    CHECK(model.data(model.index(1), SongbookListModel::EntryRole).toString() == QStringLiteral("12"));
    CHECK_FALSE(model.data(model.index(4), SongbookListModel::NameRole).isValid());
}

TEST_CASE("SongbookListModel edits a row a field at a time", "[app][songbooks]")
{
    SongbookListModel model;
    QSignalSpy count(&model, &SongbookListModel::countChanged);
    QSignalSpy changed(&model, &SongbookListModel::dataChanged);

    model.append();
    CHECK(model.empty_at(0));
    model.setField(0, QStringLiteral("name"), QStringLiteral(" Psalter "));
    model.setField(0, QStringLiteral("entry"), QStringLiteral("100"));
    model.setField(0, QStringLiteral("tune"), QStringLiteral("Old 100th"));
    CHECK_FALSE(model.empty_at(0));
    CHECK(changed.count() == 3);
    // The same text again, a field it has not got, a row it has not got: nothing.
    model.setField(0, QStringLiteral("name"), QStringLiteral("Psalter"));
    model.setField(0, QStringLiteral("key"), QStringLiteral("G"));
    model.setField(3, QStringLiteral("name"), QStringLiteral("X"));
    CHECK(changed.count() == 3);
    CHECK_FALSE(model.empty_at(3));

    // What Save stores leaves an empty row out.
    model.append();
    CHECK(count.count() == 2);
    CHECK(model.songbooks()
          == QVariantList{book(QStringLiteral("Psalter"), QStringLiteral("100"), QStringLiteral("Old 100th"))});
}

TEST_CASE("SongbookListModel removes rows", "[app][songbooks]")
{
    SongbookListModel model;
    model.load({book(QStringLiteral("A")), book(QStringLiteral("B")), book(QStringLiteral("C"))});

    model.remove(1);
    CHECK(names(model) == QStringList{QStringLiteral("A"), QStringLiteral("C")});
    model.remove(7);
    CHECK(model.count() == 2);
    model.load({});
    CHECK(model.count() == 0);
}

TEST_CASE("SongbookListModel drops a songbook left with nothing in it", "[app][songbooks]")
{
    SongbookListModel model;
    model.load({book(QStringLiteral("Hymnal"), QStringLiteral("45"))});

    // One added, picked and let go of with nothing typed goes.
    model.append();
    model.setPicked(1);
    model.letGo();
    CHECK(model.count() == 1);
    CHECK(model.picked() == -1);

    // An edit that ends with the row still empty takes it away; the one
    // picked below it moves up with its row.
    model.append();
    model.append();
    model.setField(2, QStringLiteral("name"), QStringLiteral("Psalter"));
    model.setPicked(2);
    model.removeIfEmpty(1);
    CHECK(names(model) == QStringList{QStringLiteral("Hymnal"), QStringLiteral("Psalter")});
    CHECK(model.picked() == 1);

    // Picking another lets go of an empty one above it: the row asked for
    // is then one up.
    model.setField(0, QStringLiteral("name"), QString());
    model.setField(0, QStringLiteral("entry"), QString());
    model.setPicked(0);
    model.pick(1);
    CHECK(names(model) == QStringList{QStringLiteral("Psalter")});
    CHECK(model.picked() == 0);
}
