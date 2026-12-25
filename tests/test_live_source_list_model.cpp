// The Live tab's rows: each new list of sources taken in by key, so a row
// that stays keeps its place and its delegate.

#include "test_qt_app.hpp"

#include <catch2/catch_test_macros.hpp>

#include "live_source_list_model.hpp"
#include "row_signals.hpp"

#include <QAbstractItemModelTester>
#include <QPersistentModelIndex>
#include <QString>
#include <QStringList>

#include <vector>

namespace {

using seventhslide::app::LiveSourceListModel;
using Row = LiveSourceListModel::Row;
using seventhslide::test::RowSignals;

Row source(const QString& name, const QString& detail = {})
{
    return Row{.key = QStringLiteral("device:") + name,
               .kind = QStringLiteral("device"),
               .kind_label = QStringLiteral("Capture"),
               .name = name,
               .url = {},
               .detail = detail,
               .signal = {}};
}

QStringList names(const LiveSourceListModel& model)
{
    QStringList out;
    for (int i = 0; i < model.rowCount(); ++i) {
        out.push_back(model.data(model.index(i), LiveSourceListModel::NameRole).toString());
    }
    return out;
}

}  // namespace

TEST_CASE("The Live tab's rows: sources come, move, change and go", "[app][live_rows]")
{
    seventhslide::test::ensure_qt_application();
    LiveSourceListModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);

    model.set_rows({source(QStringLiteral("A")), source(QStringLiteral("B"))});
    CHECK(names(model) == QStringList{QStringLiteral("A"), QStringLiteral("B")});

    SECTION("a new source is inserted where it comes")
    {
        RowSignals seen(model);
        model.set_rows({source(QStringLiteral("A")), source(QStringLiteral("C")),
                        source(QStringLiteral("B"))});
        CHECK(names(model) == QStringList{QStringLiteral("A"), QStringLiteral("C"), QStringLiteral("B")});
        CHECK(seen.inserts == 1);
        CHECK(seen.removes == 0);
        CHECK(seen.resets == 0);
    }
    SECTION("a source that moves keeps its row")
    {
        const QPersistentModelIndex b(model.index(1));
        RowSignals seen(model);
        model.set_rows({source(QStringLiteral("B")), source(QStringLiteral("A"))});
        CHECK(names(model) == QStringList{QStringLiteral("B"), QStringLiteral("A")});
        CHECK(seen.moves == 1);
        CHECK(seen.inserts == 0);
        CHECK(seen.removes == 0);
        CHECK(b.row() == 0);
    }
    SECTION("a source that changes is refreshed in place")
    {
        const QPersistentModelIndex b(model.index(1));
        RowSignals seen(model);
        model.set_rows({source(QStringLiteral("A")), source(QStringLiteral("B"), QStringLiteral("1080p"))});
        CHECK(seen.changes == 1);
        CHECK(seen.inserts == 0);
        CHECK(seen.removes == 0);
        CHECK(b.row() == 1);
        CHECK(model.data(b, LiveSourceListModel::DetailRole).toString() == QStringLiteral("1080p"));
    }
    SECTION("a source that goes is removed")
    {
        RowSignals seen(model);
        model.set_rows({source(QStringLiteral("B"))});
        CHECK(names(model) == QStringList{QStringLiteral("B")});
        CHECK(seen.removes == 1);
        model.set_rows({});
        CHECK(model.rowCount() == 0);
    }
    SECTION("a list with none of its rows is another list")
    {
        RowSignals seen(model);
        model.set_rows({source(QStringLiteral("C"))});
        CHECK(names(model) == QStringList{QStringLiteral("C")});
        CHECK(seen.resets == 1);
    }
    SECTION("the same list again changes nothing")
    {
        RowSignals seen(model);
        model.set_rows({source(QStringLiteral("A")), source(QStringLiteral("B"))});
        CHECK(seen.rows_untouched());
        CHECK(seen.changes == 0);
    }
}

// Should a system list two sources under one name, both are "device:USB Video".
TEST_CASE("The Live tab's rows: two sources with one key each have a row", "[app][live_rows]")
{
    seventhslide::test::ensure_qt_application();
    LiveSourceListModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
    const Row usb = source(QStringLiteral("USB Video"));

    model.set_rows({usb, usb, source(QStringLiteral("B"))});
    CHECK(names(model)
          == QStringList{QStringLiteral("USB Video"), QStringLiteral("USB Video"), QStringLiteral("B")});

    SECTION("one unplugged leaves one row")
    {
        RowSignals seen(model);
        model.set_rows({usb, source(QStringLiteral("B"))});
        CHECK(seen.removes == 1);
        CHECK(seen.resets == 0);
        CHECK(names(model) == QStringList{QStringLiteral("USB Video"), QStringLiteral("B")});
    }
    SECTION("one unplugged, with nothing after it, leaves one row")
    {
        model.set_rows({usb});
        CHECK(names(model) == QStringList{QStringLiteral("USB Video")});
    }
    SECTION("both unplugged leaves none")
    {
        model.set_rows({source(QStringLiteral("B"))});
        CHECK(names(model) == QStringList{QStringLiteral("B")});
    }
    SECTION("the same list again changes nothing")
    {
        RowSignals seen(model);
        model.set_rows({usb, usb, source(QStringLiteral("B"))});
        CHECK(seen.rows_untouched());
        CHECK(seen.changes == 0);
    }
}
