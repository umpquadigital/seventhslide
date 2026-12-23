#include <catch2/catch_test_macros.hpp>

#include "freeform_editor_models.hpp"
#include "freeform_model_test_helpers.hpp"
#include "test_qt_app.hpp"

#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/freeform/editor.hpp>

#include <QAbstractItemModel>
#include <QAbstractItemModelTester>
#include <QPersistentModelIndex>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <random>
#include <vector>

using seventhslide::app::CanvasObjectModel;
using seventhslide::app::FreeformFieldListModel;
using seventhslide::app::FreeformSlideListModel;
using seventhslide::freeform::Editor;
using seventhslide::freeform::make_document;

namespace {

struct ModelSignals {
    int resets = 0;
    int removes = 0;
    int inserts = 0;
    int moves = 0;
    int changes = 0;

    explicit ModelSignals(QAbstractItemModel& model)
    {
        QObject::connect(&model, &QAbstractItemModel::modelReset, [&] { ++resets; });
        QObject::connect(&model, &QAbstractItemModel::rowsRemoved, [&] { ++removes; });
        QObject::connect(&model, &QAbstractItemModel::rowsInserted, [&] { ++inserts; });
        QObject::connect(&model, &QAbstractItemModel::rowsMoved, [&] { ++moves; });
        QObject::connect(&model, &QAbstractItemModel::dataChanged, [&] { ++changes; });
    }
};

QStringList slide_ids(const FreeformSlideListModel& model)
{
    QStringList ids;
    for (int i = 0; i < model.rowCount(); ++i) {
        const auto idx = model.index(i);
        if (model.data(idx, FreeformSlideListModel::KindRole).toString() != QStringLiteral("slide")) {
            continue;
        }
        ids.push_back(model.data(idx, FreeformSlideListModel::SlideIdRole).toString());
    }
    return ids;
}

QStringList labels(const FreeformSlideListModel& model)
{
    QStringList out;
    for (int i = 0; i < model.rowCount(); ++i) {
        const auto idx = model.index(i);
        if (model.data(idx, FreeformSlideListModel::KindRole).toString() != QStringLiteral("slide")) {
            continue;
        }
        out.push_back(model.data(idx, FreeformSlideListModel::LabelRole).toString());
    }
    return out;
}

/// A stage object as the canvas model holds it: an id and one value.
QVariantMap canvas_object(const QString& id, int value)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("value"), value}};
}

/// The canvas model's rows, as QML reads them.
QVariantList canvas_rows(const CanvasObjectModel& model)
{
    QVariantList rows;
    for (int i = 0; i < model.rowCount(); ++i) {
        rows.push_back(model.data(model.index(i), CanvasObjectModel::ObjectRole));
    }
    return rows;
}

} // namespace

TEST_CASE("FreeformSlideListModel delete emits remove instead of reset", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    Editor ed;
    ed.load(make_document("Deck", {"out-main"}), "out-main");
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.slide_count() == 4);

    FreeformSlideListModel model;
    model.reload(ed);
    const auto before = slide_ids(model);
    REQUIRE(before.size() == 4);

    ed.select_slide(1);
    model.reload(ed);

    ModelSignals spy(model);
    REQUIRE(ed.delete_slide());
    model.reload(ed);

    REQUIRE(spy.resets == 0);
    REQUIRE(spy.removes == 1);
    REQUIRE(spy.inserts == 0);
    REQUIRE(model.rowCount() == 3);
    REQUIRE(slide_ids(model) == QStringList() << before[0] << before[2] << before[3]);
    REQUIRE(labels(model) == QStringList() << QStringLiteral("1") << QStringLiteral("2")
                                          << QStringLiteral("3"));
}

TEST_CASE("FreeformSlideListModel insert emits insert instead of reset", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    Editor ed;
    ed.load(make_document("Deck", {"out-main"}), "out-main");
    REQUIRE(ed.insert_slide());

    FreeformSlideListModel model;
    model.reload(ed);
    REQUIRE(model.rowCount() == 2);

    ModelSignals spy(model);
    REQUIRE(ed.insert_slide());
    model.reload(ed);

    REQUIRE(spy.resets == 0);
    REQUIRE(spy.inserts == 1);
    REQUIRE(spy.removes == 0);
    REQUIRE(model.rowCount() == 3);
    REQUIRE(labels(model) == QStringList() << QStringLiteral("1") << QStringLiteral("2")
                                          << QStringLiteral("3"));
}

TEST_CASE("FreeformSlideListModel moves a slide's row when the slide moves", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    Editor ed;
    ed.load(make_document("Deck", {"out-main"}), "out-main");
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.insert_slide());

    FreeformSlideListModel model;
    model.reload(ed);
    const auto before = slide_ids(model);
    REQUIRE(before.size() == 4);
    int first_row = -1;
    for (int i = 0; i < model.rowCount(); ++i) {
        if (model.data(model.index(i), FreeformSlideListModel::SlideIdRole).toString() == before[0]) {
            first_row = i;
            break;
        }
    }
    REQUIRE(first_row >= 0);
    const QPersistentModelIndex held(model.index(first_row));

    ModelSignals spy(model);
    REQUIRE(ed.reorder_slides(0, 3));
    model.reload(ed);

    CHECK(spy.resets == 0);
    CHECK(spy.removes == 0);
    CHECK(spy.inserts == 0);
    CHECK(spy.moves >= 1);
    CHECK(slide_ids(model) == QStringList() << before[1] << before[2] << before[3] << before[0]);
    // Its row followed it: a view keeps its thumbnail.
    REQUIRE(held.isValid());
    CHECK(model.data(held, FreeformSlideListModel::SlideIdRole).toString() == before[0]);
}

TEST_CASE("FreeformSlideListModel selection change does not rebuild rows", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    Editor ed;
    ed.load(make_document("Deck", {"out-main"}), "out-main");
    REQUIRE(ed.insert_slide());

    FreeformSlideListModel model;
    model.reload(ed);

    ModelSignals spy(model);
    ed.select_slide(0);
    model.reload(ed);

    REQUIRE(spy.resets == 0);
    REQUIRE(spy.removes == 0);
    REQUIRE(spy.inserts == 0);
    REQUIRE(spy.moves == 0);
    REQUIRE(model.data(model.index(0), FreeformSlideListModel::SelectedRole).toBool());
    REQUIRE_FALSE(model.data(model.index(1), FreeformSlideListModel::SelectedRole).toBool());
}

TEST_CASE("FreeformSlideListModel exposes cue verse indicators", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    Editor ed;
    ed.load(make_document("Deck", {"out-main"}), "out-main");
    REQUIRE(ed.set_line_control(true));
    REQUIRE(ed.set_cue_verse("Verse", 1));

    FreeformSlideListModel model;
    model.reload(ed);
    bool found = false;
    for (int i = 0; i < model.rowCount(); ++i) {
        const auto idx = model.index(i);
        if (model.data(idx, FreeformSlideListModel::KindRole).toString() != QStringLiteral("cue"))
            continue;
        REQUIRE(model.data(idx, FreeformSlideListModel::CueIndicatorRole).toString()
                == QStringLiteral("V1"));
        found = true;
    }
    REQUIRE(found);
}

TEST_CASE("FreeformSlideListModel gives a cue's words as its row shows them, under its chords",
          "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    auto doc = make_document("Deck", {"out-main"});
    doc.line_control = true;
    // Tags read and every entity decoded; a '<' that opens no tag is text.
    doc.cues = {seventhslide::freeform::Cue{
        .id = "c1", .text = "<b>Tom</b> &amp; 1 < 2 &gt; [G]s&lt;e"}};
    seventhslide::freeform::normalize(doc);
    Editor ed;
    ed.load(doc, "out-main");

    FreeformSlideListModel model;
    model.reload(ed);
    bool found = false;
    for (int i = 0; i < model.rowCount(); ++i) {
        const auto idx = model.index(i);
        if (model.data(idx, FreeformSlideListModel::KindRole).toString() != QStringLiteral("cue"))
            continue;
        const QString plain = model.data(idx, FreeformSlideListModel::CuePlainRole).toString();
        CHECK(plain == QStringLiteral("Tom & 1 < 2 > s<e"));
        const QVariantList chords =
            model.data(idx, FreeformSlideListModel::CueChordsRole).toList();
        REQUIRE(chords.size() == 1);
        const int at = chords.front().toMap().value(QStringLiteral("at")).toInt();
        CHECK(plain.mid(at) == QStringLiteral("s<e"));
        found = true;
    }
    REQUIRE(found);
}

TEST_CASE("FreeformSlideListModel thumb URLs follow visual keys", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    Editor ed;
    ed.load(make_document("Deck", {"out-main"}), "out-main");
    REQUIRE(ed.add_text());
    REQUIRE(ed.set_text(ed.selected_id(), "Hello", false, false, false));
    REQUIRE(ed.insert_slide());
    ed.select_slide(1);
    REQUIRE(ed.add_text());
    REQUIRE(ed.set_text(ed.selected_id(), "Other", false, false, false));

    FreeformSlideListModel model;
    model.reload(ed);
    const auto url0 = seventhslide::test::slide_thumb_url(model, 0);
    const auto url1 = seventhslide::test::slide_thumb_url(model, 1);
    REQUIRE(url0.contains(QStringLiteral("image://freeformpreview/")));
    REQUIRE(url0.contains(QStringLiteral("v=")));
    REQUIRE(url1.contains(QStringLiteral("v=")));
    REQUIRE(url0 != url1);

    REQUIRE(ed.set_line_control(true));
    model.reload(ed);
    REQUIRE(seventhslide::test::slide_thumb_url(model, 0) == url0);
    REQUIRE(seventhslide::test::slide_thumb_url(model, 1) == url1);

    ed.select_cue(0);
    REQUIRE(ed.rename_cue("Intro"));
    model.reload(ed);
    REQUIRE(seventhslide::test::slide_thumb_url(model, 0) == url0);
    REQUIRE(seventhslide::test::slide_thumb_url(model, 1) == url1);

    ed.select_slide(0);
    const auto* slide = ed.current_slide();
    REQUIRE(slide);
    REQUIRE_FALSE(slide->objects.empty());
    REQUIRE(ed.set_geometry(slide->objects[0].id, 40, 50, 400, 200, 0));
    model.reload(ed);
    REQUIRE(seventhslide::test::slide_thumb_url(model, 0) != url0);
    REQUIRE(seventhslide::test::slide_thumb_url(model, 1) == url1);
}

TEST_CASE("FreeformSlideListModel line-control delete keeps cue identities", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    Editor ed;
    ed.load(make_document("Deck", {"out-main"}), "out-main");
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.set_line_control(true));

    FreeformSlideListModel model;
    model.reload(ed);
    REQUIRE(model.rowCount() == 6);

    ed.select_slide(1);
    model.reload(ed);

    ModelSignals spy(model);
    REQUIRE(ed.delete_slide());
    model.reload(ed);

    REQUIRE(spy.resets == 0);
    REQUIRE(spy.removes == 1);
    REQUIRE(model.rowCount() == 5);
}

TEST_CASE("FreeformFieldListModel changes its rows without a reset", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    Editor ed;
    ed.load(make_document("Deck", {"out-main"}), "out-main");
    REQUIRE(ed.add_text());
    REQUIRE(ed.set_text(ed.selected_id(), "{title}\n{-subtitle}", false, false, false));

    FreeformFieldListModel model;
    model.reload(ed);
    REQUIRE(model.rowCount() == 2);
    REQUIRE(model.data(model.index(0), FreeformFieldListModel::TokenRole).toString()
            == QStringLiteral("{title}"));
    REQUIRE(model.data(model.index(1), FreeformFieldListModel::TokenRole).toString()
            == QStringLiteral("{-subtitle}"));

    // Typing a value must not tear down the delegate holding the caret.
    ModelSignals spy(model);
    REQUIRE(ed.set_field("title", "Sunday"));
    model.reload(ed);
    REQUIRE(spy.resets == 0);
    REQUIRE(spy.changes == 1);
    REQUIRE(model.data(model.index(0), FreeformFieldListModel::ValueRole).toString()
            == QStringLiteral("Sunday"));

    // A new field is a row inserted.
    REQUIRE(ed.add_field("speaker"));
    model.reload(ed);
    REQUIRE(spy.resets == 0);
    REQUIRE(spy.inserts == 1);
    REQUIRE(model.rowCount() == 3);
    REQUIRE(model.data(model.index(2), FreeformFieldListModel::UnusedRole).toBool());

    // Using it in a text box changes that row alone.
    ModelSignals used(model);
    REQUIRE(ed.set_text(ed.selected_id(), "{title}\n{-subtitle}\n{speaker}", false, false, false));
    model.reload(ed);
    CHECK(used.resets == 0);
    CHECK(used.inserts == 0);
    CHECK(used.removes == 0);
    CHECK(used.changes == 1);
    REQUIRE(model.rowCount() == 3);
    CHECK_FALSE(model.data(model.index(2), FreeformFieldListModel::UnusedRole).toBool());

    // A field renamed is a row gone and a row come, the rest left as they are.
    ModelSignals renamed(model);
    REQUIRE(ed.rename_field("speaker", "host"));
    model.reload(ed);
    CHECK(renamed.resets == 0);
    CHECK(renamed.removes == 1);
    CHECK(renamed.inserts == 1);
    REQUIRE(model.rowCount() == 3);
    QStringList names;
    for (int row = 0; row < model.rowCount(); ++row) {
        names.push_back(model.data(model.index(row), FreeformFieldListModel::NameRole).toString());
    }
    CHECK(names.contains(QStringLiteral("host")));
    CHECK_FALSE(names.contains(QStringLiteral("speaker")));

    // A field that comes first once used moves: it goes and comes back
    // there, and the rows it passed are left as they are.
    REQUIRE(ed.add_field("date"));
    model.reload(ed);
    REQUIRE(model.data(model.index(3), FreeformFieldListModel::NameRole).toString()
            == QStringLiteral("date"));
    ModelSignals moved(model);
    REQUIRE(ed.set_text(ed.selected_id(), "{date}\n{title}\n{-subtitle}\n{host}", false, false, false));
    model.reload(ed);
    CHECK(moved.resets == 0);
    CHECK(moved.removes == 1);
    CHECK(moved.inserts == 1);
    CHECK(moved.changes == 0);
    REQUIRE(model.rowCount() == 4);
    CHECK(model.data(model.index(0), FreeformFieldListModel::NameRole).toString()
          == QStringLiteral("date"));
    CHECK_FALSE(model.data(model.index(0), FreeformFieldListModel::UnusedRole).toBool());
    CHECK(model.data(model.index(1), FreeformFieldListModel::NameRole).toString()
          == QStringLiteral("title"));
}

TEST_CASE("CanvasObjectModel changes by row and moves a row that moved", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    const auto a = QStringLiteral("a");
    const auto b = QStringLiteral("b");
    const auto c = QStringLiteral("c");
    const auto d = QStringLiteral("d");
    CanvasObjectModel model;
    model.apply({canvas_object(a, 1), canvas_object(b, 1), canvas_object(c, 1)});
    REQUIRE(model.rowCount() == 3);

    // An edit of one object changes its row alone.
    ModelSignals changed(model);
    const QVariantList edited{canvas_object(a, 1), canvas_object(b, 2), canvas_object(c, 1)};
    model.apply(edited);
    CHECK(changed.resets == 0);
    CHECK(changed.removes == 0);
    CHECK(changed.inserts == 0);
    CHECK(changed.moves == 0);
    CHECK(changed.changes == 1);
    CHECK(canvas_rows(model) == edited);

    // An object gone and one come are a row removed and a row inserted.
    ModelSignals came(model);
    const QVariantList swapped{canvas_object(a, 1), canvas_object(b, 2), canvas_object(d, 1)};
    model.apply(swapped);
    CHECK(came.resets == 0);
    CHECK(came.removes == 1);
    CHECK(came.inserts == 1);
    CHECK(canvas_rows(model) == swapped);

    // A change of stacking order moves the row: the stage keeps its item.
    // (A row gone and come back, or rows re-read in place, would not.)
    const QPersistentModelIndex held_b(model.index(1));
    ModelSignals moved(model);
    const QVariantList restacked{canvas_object(b, 2), canvas_object(a, 1), canvas_object(d, 1)};
    model.apply(restacked);
    CHECK(moved.resets == 0);
    CHECK(moved.removes == 0);
    CHECK(moved.inserts == 0);
    CHECK(moved.moves == 1);
    CHECK(moved.changes == 0);
    REQUIRE(held_b.isValid());
    CHECK(held_b.row() == 0);
    CHECK(canvas_rows(model) == restacked);

    // Ids that repeat cannot be followed: the rows are reset.
    ModelSignals repeated(model);
    const QVariantList twice{canvas_object(b, 2), canvas_object(b, 3)};
    model.apply(twice);
    CHECK(repeated.resets == 1);
    CHECK(canvas_rows(model) == twice);
}

TEST_CASE("CanvasObjectModel keeps no row of an id that repeated before", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    const auto a = QStringLiteral("a");
    const auto b = QStringLiteral("b");

    SECTION("the id once")
    {
        CanvasObjectModel model;
        model.apply({canvas_object(a, 1), canvas_object(a, 2)});
        REQUIRE(model.rowCount() == 2);
        const QVariantList once{canvas_object(a, 3)};
        model.apply(once);
        CHECK(canvas_rows(model) == once);
    }

    SECTION("the id once among others")
    {
        CanvasObjectModel model;
        model.apply({canvas_object(a, 1), canvas_object(a, 2)});
        const QVariantList next{canvas_object(a, 3), canvas_object(b, 1)};
        model.apply(next);
        CHECK(canvas_rows(model) == next);

        // Followed by id again from there: an edit is one row changed.
        ModelSignals spy(model);
        const QVariantList edited{canvas_object(a, 4), canvas_object(b, 1)};
        model.apply(edited);
        CHECK(spy.resets == 0);
        CHECK(spy.changes == 1);
        CHECK(canvas_rows(model) == edited);
    }
}

TEST_CASE("CanvasObjectModel rows are always the objects it was given", "[freeform][editor][models]")
{
    seventhslide::test::ensure_qt_application();
    CanvasObjectModel model;
    QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
    const QStringList ids{QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c"),
                          QStringLiteral("d"), QStringLiteral("e"), QStringLiteral("f")};
    std::mt19937 random(20261206);
    for (int step = 0; step < 400; ++step) {
        // Mostly ids that do not repeat, in another order and with some gone
        // or come; now and then one that repeats.
        std::vector<QString> picked(ids.begin(), ids.end());
        std::shuffle(picked.begin(), picked.end(), random);
        picked.resize(std::uniform_int_distribution<std::size_t>(0, picked.size())(random));
        if (!picked.empty() && std::uniform_int_distribution<int>(0, 4)(random) == 0) {
            picked.push_back(picked[std::uniform_int_distribution<std::size_t>(
                0, picked.size() - 1)(random)]);
            std::shuffle(picked.begin(), picked.end(), random);
        }
        QVariantList next;
        for (const auto& id : picked) {
            next.push_back(canvas_object(id, std::uniform_int_distribution<int>(0, 2)(random)));
        }
        INFO("step " << step);
        model.apply(next);
        REQUIRE(canvas_rows(model) == next);
    }
}
