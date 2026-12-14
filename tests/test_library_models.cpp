#include <catch2/catch_test_macros.hpp>

#include "library_models.hpp"
#include "list_model_replace.hpp"
#include "mixer_channel_model.hpp"
#include "test_qt_app.hpp"

#include <seventhslide/model/library.hpp>

#include <QAbstractItemModel>
#include <QAbstractItemModelTester>
#include <QAbstractListModel>
#include <QObject>
#include <QPersistentModelIndex>
#include <QString>
#include <QVariant>

#include <algorithm>
#include <random>
#include <utility>
#include <vector>

using seventhslide::app::BibleListModel;
using seventhslide::app::BibleVerseListModel;
using seventhslide::app::ImageListModel;
using seventhslide::app::MediaBrowserEntry;
using seventhslide::app::MediaBrowserModel;
using seventhslide::app::MixerChannelModel;
using seventhslide::app::Reordered;
using seventhslide::app::RowSteps;
using seventhslide::model::Bible;

namespace {

/// Every signal a list model tells a view its rows changed by, counted
/// while this lives.
struct RowSignals {
    explicit RowSignals(QAbstractItemModel& model)
    {
        QObject::connect(&model, &QAbstractItemModel::modelReset, &context, [this] { ++resets; });
        QObject::connect(&model, &QAbstractItemModel::rowsRemoved, &context, [this] { ++removes; });
        QObject::connect(&model, &QAbstractItemModel::rowsInserted, &context, [this] { ++inserts; });
        QObject::connect(&model, &QAbstractItemModel::rowsMoved, &context, [this] { ++moves; });
        QObject::connect(&model, &QAbstractItemModel::dataChanged, &context, [this] { ++changes; });
    }
    /// The connections end with it.
    QObject context;
    int resets = 0;
    int removes = 0;
    int inserts = 0;
    int moves = 0;
    int changes = 0;
};

/// A list of (key, value) rows that changes by ``RowSteps::replace``.
class PairModel : public QAbstractListModel {
public:
    using Row = std::pair<int, int>;

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() ? 0 : static_cast<int>(rows_.size());
    }
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || role != Qt::DisplayRole) {
            return {};
        }
        return rows_[static_cast<std::size_t>(index.row())].second;
    }
    void replace(std::vector<Row> next, Reordered reordered)
    {
        RowSteps::replace(*this, rows_, std::move(next), &Row::first, reordered);
    }
    [[nodiscard]] const std::vector<Row>& rows() const noexcept { return rows_; }

private:
    friend struct seventhslide::app::RowSteps;
    std::vector<Row> rows_;
};

Bible make_bible(std::int64_t id, std::string name)
{
    Bible b;
    b.id = id;
    b.name = std::move(name);
    return b;
}

MediaBrowserEntry make_file(std::int64_t id, std::string filename, std::string name)
{
    MediaBrowserEntry e;
    e.kind = MediaBrowserEntry::Kind::File;
    e.id = id;
    e.filename = std::move(filename);
    e.name = std::move(name);
    return e;
}

} // namespace

TEST_CASE("BibleListModel rename does not reset the model", "[app][library-models]")
{
    seventhslide::test::ensure_qt_application();
    BibleListModel model;
    int resets = 0;
    QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resets; });

    model.set_bibles({make_bible(10, "KJV"), make_bible(11, "ESV")});
    REQUIRE(resets == 1);

    model.set_bibles({make_bible(10, "Authorized"), make_bible(11, "ESV")});
    REQUIRE(resets == 1);
    REQUIRE(model.data(model.index(0), BibleListModel::NameRole).toString()
            == QStringLiteral("Authorized"));

    // One added is a row inserted.
    int inserts = 0;
    QObject::connect(&model, &QAbstractItemModel::rowsInserted, [&] { ++inserts; });
    model.set_bibles({make_bible(10, "Authorized"), make_bible(11, "ESV"),
                      make_bible(12, "NIV")});
    REQUIRE(resets == 1);
    REQUIRE(inserts == 1);
}

TEST_CASE("MediaBrowserModel rename does not reset the model", "[app][library-models]")
{
    seventhslide::test::ensure_qt_application();
    MediaBrowserModel model;
    int resets = 0;
    int changes = 0;
    QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&model, &QAbstractItemModel::dataChanged, [&] { ++changes; });

    model.set_entries({make_file(1, "a.jpg", "Alpha"), make_file(2, "b.jpg", "Beta")});
    REQUIRE(resets == 1);

    model.set_entries({make_file(1, "a.jpg", "Alpha renamed"), make_file(2, "b.jpg", "Beta")});
    REQUIRE(resets == 1);
    REQUIRE(changes >= 1);
    REQUIRE(model.data(model.index(0), MediaBrowserModel::NameRole).toString()
            == QStringLiteral("Alpha renamed"));

    // One gone, and one come: those rows alone.
    int inserted = 0;
    int removed = 0;
    QObject::connect(&model, &QAbstractItemModel::rowsInserted, [&] { ++inserted; });
    QObject::connect(&model, &QAbstractItemModel::rowsRemoved, [&] { ++removed; });
    model.set_entries({make_file(1, "a.jpg", "Alpha renamed")});
    REQUIRE(resets == 1);
    REQUIRE(removed == 1);
    model.set_entries({make_file(3, "0.jpg", "First"), make_file(1, "a.jpg", "Alpha renamed")});
    REQUIRE(resets == 1);
    REQUIRE(inserted == 1);
    REQUIRE(model.data(model.index(0), MediaBrowserModel::NameRole).toString() == QStringLiteral("First"));

    // Another folder, or a search, starts over though a row is in both.
    model.set_entries({make_file(3, "0.jpg", "First")}, QStringLiteral("7/"));
    REQUIRE(resets == 2);
    model.set_entries({make_file(3, "0.jpg", "First"), make_file(4, "1.jpg", "Second")}, QStringLiteral("7/"));
    REQUIRE(resets == 2);
    model.set_entries({make_file(3, "0.jpg", "First")}, QStringLiteral("7/fir"));
    REQUIRE(resets == 3);
}

TEST_CASE("A MediaBrowserModel row put in another place moves there", "[app][library-models]")
{
    seventhslide::test::ensure_qt_application();
    MediaBrowserModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
    model.set_entries({make_file(1, "a.jpg", "Alpha"), make_file(2, "b.jpg", "Beta"),
                       make_file(3, "c.jpg", "Gamma"), make_file(4, "d.jpg", "Delta")},
                      QStringLiteral("7/"));
    int resets = 0;
    int moves = 0;
    int others = 0;
    int changes = 0;
    QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resets; });
    QObject::connect(&model, &QAbstractItemModel::rowsMoved, [&] { ++moves; });
    QObject::connect(&model, &QAbstractItemModel::rowsInserted, [&] { ++others; });
    QObject::connect(&model, &QAbstractItemModel::rowsRemoved, [&] { ++others; });
    QObject::connect(&model, &QAbstractItemModel::dataChanged, [&] { ++changes; });
    const QPersistentModelIndex gamma = model.index(2);

    // Gamma put first: it moves, and no row reads otherwise.
    model.set_entries({make_file(3, "c.jpg", "Gamma"), make_file(1, "a.jpg", "Alpha"),
                       make_file(2, "b.jpg", "Beta"), make_file(4, "d.jpg", "Delta")},
                      QStringLiteral("7/"));
    CHECK(resets == 0);
    CHECK(moves == 1);
    CHECK(others == 0);
    CHECK(changes == 0);
    CHECK(gamma.row() == 0);
    const QVariantList ids = model.entryIds(QStringLiteral("file"));
    CHECK(ids == QVariantList{qint64{3}, qint64{1}, qint64{2}, qint64{4}});
}

TEST_CASE("kept_rows keeps as many rows as hold their order", "[app][library-models]")
{
    using Keys = std::vector<int>;
    const auto kept = [](const Keys& before, const Keys& after) {
        return seventhslide::app::kept_rows(before, after);
    };
    const auto marks = [](std::initializer_list<int> list) {
        std::vector<char> out;
        for (const int mark : list) {
            out.push_back(static_cast<char>(mark));
        }
        return out;
    };

    // Rows come and gone around those that stay.
    auto rows = kept({1, 2, 3}, {0, 1, 3, 4});
    REQUIRE(rows.has_value());
    CHECK(rows->before == marks({1, 0, 1}));
    CHECK(rows->after == marks({0, 1, 1, 0}));

    // The row that moved goes, not the many it moved past.
    rows = kept({1, 2, 3, 4, 5}, {2, 3, 4, 5, 1, 6});
    REQUIRE(rows.has_value());
    CHECK(rows->before == marks({0, 1, 1, 1, 1}));
    CHECK(rows->after == marks({1, 1, 1, 1, 0, 0}));

    // Nothing in common, or keys that repeat: not the same list.
    CHECK_FALSE(kept({1, 2}, {3, 4}).has_value());
    CHECK_FALSE(kept({}, {1}).has_value());
    CHECK_FALSE(kept({1}, {}).has_value());
    CHECK_FALSE(kept({1, 1, 2}, {1, 2}).has_value());
    CHECK_FALSE(kept({1, 2}, {1, 2, 2}).has_value());
}

TEST_CASE("MediaBrowserModel freeform-shaped entries keep id and thumb", "[app][library-models]")
{
    seventhslide::test::ensure_qt_application();
    MediaBrowserModel model;
    MediaBrowserEntry e;
    e.kind = MediaBrowserEntry::Kind::File;
    e.id = 42;
    e.name = "Welcome";
    e.thumb_url = "image://freeformthumb/42?k=abc&t=1";
    model.set_entries({e});
    REQUIRE(model.rowCount() == 1);
    REQUIRE(model.data(model.index(0), MediaBrowserModel::IdRole).toLongLong() == 42);
    REQUIRE(model.data(model.index(0), MediaBrowserModel::FilenameRole).toString().isEmpty());
    REQUIRE(model.data(model.index(0), MediaBrowserModel::ThumbUrlRole).toString()
                .startsWith(QStringLiteral("image://freeformthumb/42")));
    REQUIRE(model.entryIds(QStringLiteral("file")).size() == 1);
}

TEST_CASE("Rows carried keep their items: a move, not a row gone and come back", "[app][library-models]")
{
    seventhslide::test::ensure_qt_application();
    PairModel model;
    model.replace({{1, 0}, {2, 0}, {3, 0}, {4, 0}}, Reordered::Carried);

    // One row moved to the end: one move, the others stay, and the moved
    // row's index follows it.
    const QPersistentModelIndex first(model.index(0));
    RowSignals moved(model);
    model.replace({{2, 0}, {3, 0}, {4, 0}, {1, 0}}, Reordered::Carried);
    CHECK(moved.resets == 0);
    CHECK(moved.removes == 0);
    CHECK(moved.inserts == 0);
    CHECK(moved.moves == 1);
    CHECK(moved.changes == 0);
    REQUIRE(first.isValid());
    CHECK(first.row() == 3);

    // A row gone, one come, one moved and one changed, all at once.
    RowSignals mixed(model);
    const std::vector<PairModel::Row> next{{5, 0}, {4, 1}, {2, 0}, {1, 0}};
    model.replace(next, Reordered::Carried);
    CHECK(mixed.resets == 0);
    CHECK(mixed.removes == 1);
    CHECK(mixed.inserts == 1);
    CHECK(mixed.moves == 1);
    CHECK(mixed.changes == 1);
    CHECK(model.rows() == next);

    // Keys that repeat, or nothing in common, are another list.
    RowSignals repeated(model);
    model.replace({{1, 0}, {1, 1}, {2, 0}, {4, 1}}, Reordered::Carried);
    CHECK(repeated.resets == 1);
    RowSignals other(model);
    model.replace({{7, 0}, {8, 0}}, Reordered::Carried);
    CHECK(other.resets == 1);
}

TEST_CASE("Rows carried are always the rows given, by the fewest moves", "[app][library-models]")
{
    seventhslide::test::ensure_qt_application();
    PairModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
    // mt19937's numbers are the same everywhere; the library's distributions
    // and shuffle are not, so the steps are drawn from the numbers alone.
    std::mt19937 rng(20261207);
    const auto below = [&rng](std::size_t n) { return static_cast<std::size_t>(rng() % n); };
    const auto shuffled = [&below](auto& list) {
        for (std::size_t i = list.size(); i > 1; --i) {
            std::swap(list[i - 1], list[below(i)]);
        }
    };
    std::vector<int> keys{1, 2, 3, 4, 5, 6, 7, 8};
    for (int step = 0; step < 400; ++step) {
        // Some rows gone, the rest in another order, a few new.
        shuffled(keys);
        std::vector<PairModel::Row> next;
        const auto kept = 1 + below(keys.size());
        for (std::size_t i = 0; i < kept; ++i) {
            next.emplace_back(keys[i], static_cast<int>(below(3)));
        }
        const auto extras = static_cast<int>(below(3));
        for (int extra = 0; extra < extras; ++extra) {
            next.emplace_back(100 + step * 3 + extra, 0);
        }
        shuffled(next);
        // At most one move for each row that both hold.
        int both = 0;
        for (const auto& row : next) {
            both += std::ranges::any_of(model.rows(), [&](const auto& held) { return held.first == row.first; })
                        ? 1
                        : 0;
        }
        RowSignals signals_seen(model);
        model.replace(next, Reordered::Carried);
        REQUIRE(model.rows() == next);
        CHECK(signals_seen.moves <= both);
    }
}

TEST_CASE("The library's lists change by the rows that came and went", "[app][library-models]")
{
    seventhslide::test::ensure_qt_application();

    SECTION("an image added and one gone")
    {
        const auto image = [](std::string name) {
            seventhslide::model::MediaFile file;
            file.filename = std::move(name);
            return file;
        };
        ImageListModel model;
        model.set_images({image("a.png"), image("b.png")});
        RowSignals seen(model);
        model.set_images({image("b.png"), image("c.png")});
        CHECK(seen.resets == 0);
        CHECK(seen.removes == 1);
        CHECK(seen.inserts == 1);
        CHECK(model.rowCount() == 2);
    }

    SECTION("a verse list stays while its chapter does")
    {
        const auto verse = [](int chapter, int number) {
            seventhslide::model::BibleVerse v;
            v.bible_id = 1;
            v.book = "John";
            v.chapter = chapter;
            v.verse_num = number;
            return v;
        };
        BibleVerseListModel model;
        model.set_verses({verse(3, 1), verse(3, 2), verse(3, 3)});
        RowSignals same(model);
        model.set_verses({verse(3, 1), verse(3, 2), verse(3, 3)});
        CHECK(same.resets == 0);
        // Another chapter, however long, is another list.
        RowSignals other(model);
        model.set_verses({verse(4, 1), verse(4, 2), verse(4, 3)});
        CHECK(other.resets == 1);
    }

    SECTION("a mixer channel added")
    {
        const auto channel = [](std::string id) {
            MixerChannelModel::Row row;
            row.id = std::move(id);
            return row;
        };
        MixerChannelModel model;
        model.set_rows({channel("main"), channel("stage")});
        RowSignals seen(model);
        model.set_rows({channel("main"), channel("cue"), channel("stage")});
        CHECK(seen.resets == 0);
        CHECK(seen.inserts == 1);
        CHECK(model.rowCount() == 3);
    }
}
