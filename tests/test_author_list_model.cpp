#include <catch2/catch_test_macros.hpp>

#include "author_list_model.hpp"

#include <QSignalSpy>
#include <QVariantMap>

using seventhslide::app::AuthorListModel;

namespace {

QVariantMap credit(const QString& type, const QString& lang = {})
{
    return {{QStringLiteral("type"), type}, {QStringLiteral("lang"), lang}};
}

QVariantMap author(const QString& name, const QVariantList& roles = {})
{
    return {{QStringLiteral("name"), name}, {QStringLiteral("roles"), roles}};
}

QStringList credit_types(const AuthorListModel& model, int row)
{
    QStringList out;
    for (const auto& c : model.credits_at(row)) {
        const auto m = c.toMap();
        out.push_back(m.value(QStringLiteral("type")).toString() + QLatin1Char(':')
                      + m.value(QStringLiteral("lang")).toString());
    }
    return out;
}

QStringList names(const AuthorListModel& model)
{
    QStringList out;
    for (int row = 0; row < model.count(); ++row) {
        out.push_back(model.name_at(row));
    }
    return out;
}

} // namespace

TEST_CASE("AuthorListModel loads a song's authors as the editor shows them", "[app][authors]")
{
    AuthorListModel model;
    model.load({author(QStringLiteral("  John Newton "),
                       {credit(QStringLiteral("words")), QVariantMap{{QStringLiteral("lang"), QStringLiteral("x")}},
                        credit(QStringLiteral("translation"), QStringLiteral("es"))}),
                author(QStringLiteral("   ")),
                author(QStringLiteral("Anon"))});

    REQUIRE(model.count() == 2);
    CHECK(model.name_at(0) == QStringLiteral("John Newton"));
    // A credit with no type is left out; a translation keeps its language.
    CHECK(credit_types(model, 0) == QStringList{QStringLiteral("words:"), QStringLiteral("translation:es")});
    CHECK(model.data(model.index(1), AuthorListModel::NameRole).toString() == QStringLiteral("Anon"));
    CHECK(model.data(model.index(0), AuthorListModel::CreditsRole).toList().size() == 2);
    CHECK(model.name_at(5).isEmpty());
    CHECK(model.credits_at(-1).isEmpty());
}

TEST_CASE("AuthorListModel credits toggle as a set", "[app][authors]")
{
    AuthorListModel model;
    model.load({author(QStringLiteral("A"))});
    QSignalSpy changed(&model, &AuthorListModel::dataChanged);

    model.toggleCredit(0, QStringLiteral("music"));
    model.toggleCredit(0, QStringLiteral("words"));
    model.toggleCredit(0, QStringLiteral("other"));
    CHECK(credit_types(model, 0)
          == QStringList{QStringLiteral("music:"), QStringLiteral("words:"), QStringLiteral("other:")});
    model.toggleCredit(0, QStringLiteral("music"));
    model.toggleCredit(0, QStringLiteral("other"));
    CHECK(credit_types(model, 0) == QStringList{QStringLiteral("words:")});
    CHECK(changed.count() == 5);
    model.toggleCredit(3, QStringLiteral("words"));
    CHECK(changed.count() == 5);
}

TEST_CASE("AuthorListModel moves an author up and down the credits", "[app][authors]")
{
    AuthorListModel model;
    model.load({author(QStringLiteral("A"), {credit(QStringLiteral("words"))}), author(QStringLiteral("B")),
                author(QStringLiteral("C"))});
    QSignalSpy moved(&model, &AuthorListModel::rowsMoved);

    model.move(0, 2);
    CHECK(names(model) == QStringList{QStringLiteral("B"), QStringLiteral("C"), QStringLiteral("A")});
    CHECK(credit_types(model, 2) == QStringList{QStringLiteral("words:")});
    // Down past more than one row: a view is told the row goes before the
    // row after where it lands (Qt's rule for a move down).
    REQUIRE(moved.count() == 1);
    CHECK(moved.at(0).at(1).toInt() == 0);
    CHECK(moved.at(0).at(4).toInt() == 3);
    model.move(2, 1);
    CHECK(names(model) == QStringList{QStringLiteral("B"), QStringLiteral("A"), QStringLiteral("C")});
    CHECK(moved.count() == 2);

    // Nowhere to go: nothing moves.
    model.move(1, 1);
    model.move(0, 3);
    model.move(-1, 0);
    CHECK(moved.count() == 2);
}

TEST_CASE("AuthorListModel saves named rows only", "[app][authors]")
{
    AuthorListModel model;
    QSignalSpy count(&model, &AuthorListModel::countChanged);
    model.append(QString());
    model.append(QStringLiteral("B"));
    model.setName(0, QStringLiteral(" A "));
    model.toggleCredit(1, QStringLiteral("arrangement"));
    model.append(QStringLiteral("  "));
    CHECK(count.count() == 3);

    const auto saved = model.authors();
    REQUIRE(saved.size() == 2);
    CHECK(saved[0].toMap().value(QStringLiteral("name")).toString() == QStringLiteral("A"));
    CHECK(saved[1].toMap().value(QStringLiteral("roles")).toList().size() == 1);

    model.remove(0);
    CHECK(model.name_at(0) == QStringLiteral("B"));
    model.remove(9);
    model.load({});
    CHECK(model.count() == 0);
}

TEST_CASE("AuthorListModel keeps the author picked, and an unnamed one let go of goes", "[app][authors]")
{
    AuthorListModel model;
    model.load({author(QStringLiteral("Isaac Watts")), author(QStringLiteral("John Newton")),
                author(QStringLiteral("Fanny Crosby"))});
    QSignalSpy picks(&model, &AuthorListModel::pickedChanged);
    CHECK(model.picked() == -1);

    // An author added and left without a name goes when another is picked;
    // the one picked below it moves up with its row.
    model.append(QStringLiteral(" "));
    model.setPicked(3);
    model.pick(1);
    CHECK(model.picked() == 1);
    CHECK(model.count() == 3);
    model.append(QString());
    model.pick(3);
    model.pick(0);
    CHECK(names(model) == QStringList{QStringLiteral("Isaac Watts"), QStringLiteral("John Newton"),
                                      QStringLiteral("Fanny Crosby")});
    CHECK(model.picked() == 0);

    // A named one let go of stays.
    model.letGo();
    CHECK(model.picked() == -1);
    CHECK(model.count() == 3);
    model.removeIfEmpty(1);
    CHECK(model.count() == 3);

    // The pick follows its row as rows go and move, and goes with its row.
    model.pick(2);
    model.remove(0);
    CHECK(model.picked() == 1);
    model.move(1, 0);
    CHECK(model.picked() == 0);
    CHECK(model.name_at(0) == QStringLiteral("Fanny Crosby"));
    model.append(QStringLiteral("Charles Wesley"));
    model.move(2, 0);
    CHECK(model.picked() == 1);
    model.remove(1);
    CHECK(model.picked() == -1);

    // A row it has not got picks nothing; loaded rows are none picked.
    model.pick(5);
    CHECK(model.picked() == -1);
    model.setPicked(0);
    model.load({author(QStringLiteral("Isaac Watts"))});
    CHECK(model.picked() == -1);
    CHECK_FALSE(picks.isEmpty());
}

TEST_CASE("AuthorListModel's pick: the row picked again, rows below and above it", "[app][authors]")
{
    AuthorListModel model;
    model.load({author(QStringLiteral("A")), author(QStringLiteral("B")), author(QStringLiteral("C"))});
    QSignalSpy picks(&model, &AuthorListModel::pickedChanged);

    model.pick(1);
    model.pick(1);
    CHECK(picks.count() == 1);
    // Out of range: nothing.
    model.setPicked(7);
    CHECK(model.picked() == 1);
    model.removeIfEmpty(7);
    CHECK(model.count() == 3);

    // An empty row below the pick goes with no shift.
    model.append(QStringLiteral("  "));
    model.removeIfEmpty(3);
    CHECK(model.count() == 3);
    CHECK(model.picked() == 1);
    // A row below the pick going leaves it; one above moves it up.
    model.remove(2);
    CHECK(model.picked() == 1);
    model.remove(0);
    CHECK(model.picked() == 0);
    CHECK(model.name_at(0) == QStringLiteral("B"));

    // Letting go with nothing picked does nothing.
    model.letGo();
    const auto before = picks.count();
    model.letGo();
    CHECK(picks.count() == before);
}

TEST_CASE("AuthorListModel's revision goes up with every change to its rows", "[app][authors]")
{
    AuthorListModel model;
    QSignalSpy revised(&model, &AuthorListModel::revisionChanged);
    int last = model.revision();
    const auto went_up = [&] {
        const bool up = model.revision() > last;
        last = model.revision();
        return up;
    };

    model.load({author(QStringLiteral("A")), author(QStringLiteral("B"))});
    CHECK(went_up());
    model.setName(0, QStringLiteral("Ada"));
    CHECK(went_up());
    model.toggleCredit(1, QStringLiteral("music"));
    CHECK(went_up());
    model.move(0, 1);
    CHECK(went_up());
    model.append(QString());
    CHECK(went_up());
    model.remove(2);
    CHECK(went_up());
    // Picking a row changes none.
    model.setPicked(0);
    CHECK_FALSE(went_up());
    CHECK(revised.count() == 6);
}

TEST_CASE("AuthorListModel tells of the pick after the rows it follows", "[app][authors]")
{
    AuthorListModel model;
    model.load({author(QStringLiteral("A")), author(QStringLiteral("B")), author(QStringLiteral("C"))});
    model.setPicked(2);
    // A view scrolls to the pick at once, so it has to know the rows by then.
    QStringList told;
    QObject::connect(&model, &AuthorListModel::rowsMoved, [&] { told.push_back(QStringLiteral("moved")); });
    QObject::connect(&model, &AuthorListModel::rowsRemoved, [&] { told.push_back(QStringLiteral("removed")); });
    QObject::connect(&model, &AuthorListModel::pickedChanged,
                     [&] { told.push_back(QStringLiteral("picked %1").arg(model.picked())); });

    model.move(0, 2);
    model.remove(0);
    CHECK(told == QStringList{QStringLiteral("moved"), QStringLiteral("picked 1"), QStringLiteral("removed"),
                              QStringLiteral("picked 0")});
}
