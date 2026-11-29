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
        out.push_back(model.nameAt(row));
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
    CHECK(model.nameAt(0) == QStringLiteral("John Newton"));
    // A credit with no type is left out; a translation keeps its language.
    CHECK(credit_types(model, 0) == QStringList{QStringLiteral("words:"), QStringLiteral("translation:es")});
    CHECK(model.data(model.index(1), AuthorListModel::NameRole).toString() == QStringLiteral("Anon"));
    CHECK(model.data(model.index(0), AuthorListModel::CreditsRole).toList().size() == 2);
    CHECK(model.nameAt(5).isEmpty());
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
    CHECK(model.nameAt(0) == QStringLiteral("B"));
    model.remove(9);
    model.clear();
    CHECK(model.count() == 0);
}
