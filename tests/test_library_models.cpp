#include <catch2/catch_test_macros.hpp>

#include "library_models.hpp"
#include "list_model_replace.hpp"
#include "mixer_channel_model.hpp"
#include "row_signals.hpp"

#include <seventhslide/model/library.hpp>

#include <QAbstractItemModelTester>
#include <QAbstractListModel>
#include <QPersistentModelIndex>
#include <QString>
#include <QVariant>

#include <random>
#include <utility>
#include <vector>

using seventhslide::app::BibleVerseListModel;
using seventhslide::app::MediaBrowserEntry;
using seventhslide::app::MediaBrowserModel;
using seventhslide::app::MixerChannelModel;
using seventhslide::app::Reordered;
using seventhslide::app::RowSteps;
using seventhslide::test::cell;
using seventhslide::test::RowSignals;

namespace {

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

MediaBrowserEntry make_file(std::int64_t id, std::string filename, std::string name)
{
    return {.kind = MediaBrowserEntry::Kind::File, .id = id, .name = std::move(name),
            .filename = std::move(filename)};
}

} // namespace

TEST_CASE("MediaBrowserModel rename does not reset the model", "[app][library-models]")
{
    MediaBrowserModel model;
    RowSignals seen(model);

    model.set_entries({make_file(1, "a.jpg", "Alpha"), make_file(2, "b.jpg", "Beta")});
    REQUIRE(seen.resets == 1);

    model.set_entries({make_file(1, "a.jpg", "Alpha renamed"), make_file(2, "b.jpg", "Beta")});
    REQUIRE(seen.resets == 1);
    REQUIRE(seen.changes >= 1);
    REQUIRE(cell(model, 0, MediaBrowserModel::NameRole).toString() == QStringLiteral("Alpha renamed"));

    // Another folder, or a search, starts over though a row is in both.
    model.set_entries({make_file(1, "a.jpg", "Alpha renamed")}, QStringLiteral("7/"));
    REQUIRE(seen.resets == 2);
    model.set_entries({make_file(1, "a.jpg", "Alpha renamed"), make_file(4, "1.jpg", "Second")},
                      QStringLiteral("7/"));
    REQUIRE(seen.resets == 2);
    model.set_entries({make_file(1, "a.jpg", "Alpha renamed")}, QStringLiteral("7/alp"));
    REQUIRE(seen.resets == 3);
}

TEST_CASE("A MediaBrowserModel row put in another place moves there", "[app][library-models]")
{
    MediaBrowserModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
    model.set_entries({make_file(1, "a.jpg", "Alpha"), make_file(2, "b.jpg", "Beta"),
                       make_file(3, "c.jpg", "Gamma"), make_file(4, "d.jpg", "Delta")},
                      QStringLiteral("7/"));
    RowSignals seen(model);
    const QPersistentModelIndex gamma = model.index(2);

    // Gamma put first: it moves, and no row reads otherwise.
    model.set_entries({make_file(3, "c.jpg", "Gamma"), make_file(1, "a.jpg", "Alpha"),
                       make_file(2, "b.jpg", "Beta"), make_file(4, "d.jpg", "Delta")},
                      QStringLiteral("7/"));
    CHECK(seen.moves == 1);
    CHECK(seen.total() == 1);
    CHECK(gamma.row() == 0);
    const QVariantList ids = model.entryIds(QStringLiteral("file"));
    CHECK(ids == QVariantList{qint64{3}, qint64{1}, qint64{2}, qint64{4}});
}

TEST_CASE("kept_rows keeps as many rows as hold their order", "[app][library-models]")
{
    using seventhslide::app::kept_rows;
    using Marks = std::vector<char>;

    // Rows come and gone around those that stay.
    auto rows = kept_rows<int>({1, 2, 3}, {0, 1, 3, 4});
    REQUIRE(rows.has_value());
    CHECK(rows->before == Marks{1, 0, 1});
    CHECK(rows->after == Marks{0, 1, 1, 0});

    // The row that moved goes, not the many it moved past.
    rows = kept_rows<int>({1, 2, 3, 4, 5}, {2, 3, 4, 5, 1, 6});
    REQUIRE(rows.has_value());
    CHECK(rows->before == Marks{0, 1, 1, 1, 1});
    CHECK(rows->after == Marks{1, 1, 1, 1, 0, 0});

    // Nothing in common, or keys that repeat: not the same list.
    CHECK_FALSE(kept_rows<int>({1, 2}, {3, 4}).has_value());
    CHECK_FALSE(kept_rows<int>({}, {1}).has_value());
    CHECK_FALSE(kept_rows<int>({1}, {}).has_value());
    CHECK_FALSE(kept_rows<int>({1, 1, 2}, {1, 2}).has_value());
    CHECK_FALSE(kept_rows<int>({1, 2}, {1, 2, 2}).has_value());
}

TEST_CASE("Rows carried keep their items: a move, not a row gone and come back", "[app][library-models]")
{
    PairModel model;
    model.replace({{1, 0}, {2, 0}, {3, 0}, {4, 0}}, Reordered::Carried);

    // One row moved to the end: one move, the others stay, and the moved
    // row's index follows it.
    const QPersistentModelIndex first(model.index(0));
    RowSignals moved(model);
    model.replace({{2, 0}, {3, 0}, {4, 0}, {1, 0}}, Reordered::Carried);
    CHECK(moved.moves == 1);
    CHECK(moved.total() == 1);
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

TEST_CASE("Rows carried are always the rows given", "[app][library-models]")
{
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
        // Now and then a key that repeats, which the next step must not follow.
        if (below(5) == 0) {
            next.push_back(next[below(next.size())]);
        }
        shuffled(next);
        model.replace(next, Reordered::Carried);
        REQUIRE(model.rows() == next);
    }
}

TEST_CASE("The library's lists change by the rows that came and went", "[app][library-models]")
{
    SECTION("a verse list stays while its chapter does")
    {
        const auto verse = [](int chapter, int number) {
            return seventhslide::model::BibleVerse{.bible_id = 1, .book = "John", .chapter = chapter,
                                                   .verse_num = number};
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
