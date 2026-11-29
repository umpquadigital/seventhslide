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
    CHECK(model.isEmptyAt(0));
    model.setField(0, QStringLiteral("name"), QStringLiteral(" Psalter "));
    model.setField(0, QStringLiteral("entry"), QStringLiteral("100"));
    model.setField(0, QStringLiteral("tune"), QStringLiteral("Old 100th"));
    CHECK_FALSE(model.isEmptyAt(0));
    CHECK(changed.count() == 3);
    // The same text again, a field it has not got, a row it has not got: nothing.
    model.setField(0, QStringLiteral("name"), QStringLiteral("Psalter"));
    model.setField(0, QStringLiteral("key"), QStringLiteral("G"));
    model.setField(3, QStringLiteral("name"), QStringLiteral("X"));
    CHECK(changed.count() == 3);
    CHECK_FALSE(model.isEmptyAt(3));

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
    model.clear();
    CHECK(model.count() == 0);
}
