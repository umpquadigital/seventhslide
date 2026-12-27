#include <catch2/catch_test_macros.hpp>

#include "freeform_editor_models.hpp"
#include "freeform_model_test_helpers.hpp"
#include "freeform_test_helpers.hpp"
#include "row_signals.hpp"

#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/freeform/editor.hpp>

#include <QPersistentModelIndex>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <vector>

using seventhslide::app::CanvasObjectModel;
using seventhslide::app::FreeformFieldListModel;
using seventhslide::app::FreeformSlideListModel;
using seventhslide::freeform::make_document;
using seventhslide::test::cell;
using seventhslide::test::editor_of;
using seventhslide::test::role_values;
using seventhslide::test::RowSignals;

namespace {

/// A stage object as the canvas model holds it: an id and one value.
QVariantMap canvas_object(const QString& id, int value)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("value"), value}};
}

/// The canvas model's rows, as QML reads them.
QVariantList canvas_rows(const CanvasObjectModel& model)
{
    return role_values<QVariantList>(model, CanvasObjectModel::ObjectRole);
}

} // namespace

TEST_CASE("FreeformSlideListModel moves a slide's row when the slide moves", "[freeform][editor][models]")
{
    auto ed = editor_of(make_document("Deck", {"out-main"}));
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.insert_slide());

    FreeformSlideListModel model;
    model.reload(ed);
    const auto before = role_values(model, FreeformSlideListModel::ThumbUrlRole);
    REQUIRE(before.size() == 4);
    const QPersistentModelIndex held(model.index(0));

    RowSignals spy(model);
    REQUIRE(ed.reorder_slides(0, 3));
    model.reload(ed);

    CHECK(spy.resets == 0);
    CHECK(spy.removes == 0);
    CHECK(spy.inserts == 0);
    CHECK(spy.moves >= 1);
    CHECK(role_values(model, FreeformSlideListModel::ThumbUrlRole)
          == QStringList() << before[1] << before[2] << before[3] << before[0]);
    CHECK(role_values(model, FreeformSlideListModel::IndexRole) == QStringList{"0", "1", "2", "3"});
    // Its row followed it: a view keeps its thumbnail.
    REQUIRE(held.isValid());
    CHECK(model.data(held, FreeformSlideListModel::ThumbUrlRole).toString() == before[0]);
}

TEST_CASE("FreeformSlideListModel selection change does not rebuild rows", "[freeform][editor][models]")
{
    auto ed = editor_of(make_document("Deck", {"out-main"}));
    REQUIRE(ed.insert_slide());

    FreeformSlideListModel model;
    model.reload(ed);

    RowSignals spy(model);
    ed.select_slide(0);
    model.reload(ed);

    REQUIRE(spy.resets == 0);
    REQUIRE(spy.removes == 0);
    REQUIRE(spy.inserts == 0);
    REQUIRE(spy.moves == 0);
    REQUIRE(cell(model, 0, FreeformSlideListModel::SelectedRole).toBool());
    REQUIRE_FALSE(cell(model, 1, FreeformSlideListModel::SelectedRole).toBool());
}

TEST_CASE("FreeformSlideListModel exposes cue verse indicators", "[freeform][editor][models]")
{
    auto ed = editor_of(make_document("Deck", {"out-main"}));
    REQUIRE(ed.set_line_control(true));
    REQUIRE(ed.set_cue_verse("Verse", 1));

    FreeformSlideListModel model;
    model.reload(ed);
    REQUIRE(model.rowCount() == 2);
    REQUIRE(cell(model, 0, FreeformSlideListModel::KindRole).toString() == QStringLiteral("cue"));
    REQUIRE(cell(model, 0, FreeformSlideListModel::CueIndicatorRole).toString() == QStringLiteral("V1"));
}

TEST_CASE("FreeformSlideListModel gives a cue's words, and its chords only when it has none",
          "[freeform][editor][models]")
{
    auto doc = make_document("Deck", {"out-main"});
    doc.line_control = true;
    doc.cues = {seventhslide::freeform::Cue{.id = "c1", .text = "<b>Amazing</b> [G]grace"},
                seventhslide::freeform::Cue{.id = "c2", .text = "[E2] [F#m7] [A]"},
                seventhslide::freeform::Cue{.id = "c3", .text = ""}};
    seventhslide::freeform::normalize(doc);
    auto ed = editor_of(doc);

    FreeformSlideListModel model;
    model.reload(ed);
    REQUIRE(model.rowCount() == 4);
    std::vector<std::pair<QString, QString>> cues;
    for (int i = 0; i < 3; ++i) {
        REQUIRE(cell(model, i, FreeformSlideListModel::KindRole).toString() == QStringLiteral("cue"));
        cues.emplace_back(cell(model, i, FreeformSlideListModel::CueTextRole).toString().trimmed(),
                          cell(model, i, FreeformSlideListModel::CueChordsRole).toString());
    }
    CHECK(cues == std::vector<std::pair<QString, QString>>{
              {QStringLiteral("<b>Amazing</b> grace"), QString()},
              {QString(), QStringLiteral("E2  F\u266Fm7  A")},
              {QString(), QString()}});
}

TEST_CASE("FreeformSlideListModel thumb URLs follow visual keys", "[freeform][editor][models]")
{
    auto ed = editor_of(make_document("Deck", {"out-main"}));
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
    auto ed = editor_of(make_document("Deck", {"out-main"}));
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.insert_slide());
    REQUIRE(ed.set_line_control(true));

    FreeformSlideListModel model;
    model.reload(ed);
    REQUIRE(model.rowCount() == 6);

    ed.select_slide(1);
    model.reload(ed);

    RowSignals spy(model);
    REQUIRE(ed.delete_slide());
    model.reload(ed);

    REQUIRE(spy.resets == 0);
    REQUIRE(spy.removes == 1);
    REQUIRE(model.rowCount() == 5);

    // A cue gone: those after it keep their rows.
    const QPersistentModelIndex last =
        seventhslide::test::row_with(model, FreeformSlideListModel::CueIndexRole, 2);
    ed.select_cue(0);
    REQUIRE(ed.delete_cue());
    model.reload(ed);
    REQUIRE(last.isValid());
    CHECK(last.data(FreeformSlideListModel::CueIndexRole).toInt() == 1);
}

TEST_CASE("FreeformFieldListModel changes its rows without a reset", "[freeform][editor][models]")
{
    auto ed = editor_of(make_document("Deck", {"out-main"}));
    REQUIRE(ed.add_text());
    REQUIRE(ed.set_text(ed.selected_id(), "{title}\n{-subtitle}", false, false, false));

    FreeformFieldListModel model;
    model.reload(ed);
    REQUIRE(role_values(model, FreeformFieldListModel::NameRole) == QStringList{"title", "subtitle"});

    // Typing a value must not tear down the delegate holding the caret.
    RowSignals spy(model);
    REQUIRE(ed.set_field("title", "Sunday"));
    model.reload(ed);
    REQUIRE(spy.resets == 0);
    REQUIRE(spy.changes == 1);
    REQUIRE(cell(model, 0, FreeformFieldListModel::ValueRole).toString() == QStringLiteral("Sunday"));

    // A new field is a row inserted.
    REQUIRE(ed.add_field("speaker"));
    model.reload(ed);
    REQUIRE(spy.resets == 0);
    REQUIRE(spy.inserts == 1);
    REQUIRE(model.rowCount() == 3);
    REQUIRE(cell(model, 2, FreeformFieldListModel::NameRole).toString() == QStringLiteral("speaker"));

    // Using it in a text box, after the others, leaves the rows as they are.
    RowSignals used(model);
    REQUIRE(ed.set_text(ed.selected_id(), "{title}\n{-subtitle}\n{speaker}", false, false, false));
    model.reload(ed);
    CHECK(used.total() == 0);
    REQUIRE(model.rowCount() == 3);

    // A field renamed is a row gone and a row come, the rest left as they are.
    RowSignals renamed(model);
    REQUIRE(ed.rename_field("speaker", "host"));
    model.reload(ed);
    CHECK(renamed.resets == 0);
    CHECK(renamed.removes == 1);
    CHECK(renamed.inserts == 1);
    REQUIRE(model.rowCount() == 3);
    const auto names = role_values(model, FreeformFieldListModel::NameRole);
    CHECK(names.contains(QStringLiteral("host")));
    CHECK_FALSE(names.contains(QStringLiteral("speaker")));

    // A field that comes first once used moves: it goes and comes back
    // there, and the rows it passed are left as they are.
    REQUIRE(ed.add_field("date"));
    model.reload(ed);
    REQUIRE(cell(model, 3, FreeformFieldListModel::NameRole).toString() == QStringLiteral("date"));
    RowSignals moved(model);
    REQUIRE(ed.set_text(ed.selected_id(), "{date}\n{title}\n{-subtitle}\n{host}", false, false, false));
    model.reload(ed);
    CHECK(moved.removes == 1);
    CHECK(moved.inserts == 1);
    CHECK(moved.total() == 2);
    REQUIRE(model.rowCount() == 4);
    CHECK(cell(model, 0, FreeformFieldListModel::NameRole).toString() == QStringLiteral("date"));
    CHECK(cell(model, 1, FreeformFieldListModel::NameRole).toString() == QStringLiteral("title"));
}

TEST_CASE("CanvasObjectModel changes by row and moves a row that moved", "[freeform][editor][models]")
{
    const auto a = QStringLiteral("a");
    const auto b = QStringLiteral("b");
    const auto c = QStringLiteral("c");
    const auto d = QStringLiteral("d");
    CanvasObjectModel model;
    model.apply({canvas_object(a, 1), canvas_object(b, 1), canvas_object(c, 1)});
    REQUIRE(model.rowCount() == 3);

    // An edit of one object changes its row alone.
    RowSignals changed(model);
    const QVariantList edited{canvas_object(a, 1), canvas_object(b, 2), canvas_object(c, 1)};
    model.apply(edited);
    CHECK(changed.rows_untouched());
    CHECK(changed.changes == 1);
    CHECK(canvas_rows(model) == edited);

    // An object gone and one come are a row removed and a row inserted.
    RowSignals came(model);
    const QVariantList swapped{canvas_object(a, 1), canvas_object(b, 2), canvas_object(d, 1)};
    model.apply(swapped);
    CHECK(came.resets == 0);
    CHECK(came.removes == 1);
    CHECK(came.inserts == 1);
    CHECK(canvas_rows(model) == swapped);

    // A change of stacking order moves the row: the stage keeps its item.
    // (A row gone and come back, or rows re-read in place, would not.)
    const QPersistentModelIndex held_b(model.index(1));
    RowSignals moved(model);
    const QVariantList restacked{canvas_object(b, 2), canvas_object(a, 1), canvas_object(d, 1)};
    model.apply(restacked);
    CHECK(moved.moves == 1);
    CHECK(moved.total() == 1);
    REQUIRE(held_b.isValid());
    CHECK(held_b.row() == 0);
    CHECK(canvas_rows(model) == restacked);

    // Ids that repeat cannot be followed: the rows are reset.
    RowSignals repeated(model);
    const QVariantList twice{canvas_object(b, 2), canvas_object(b, 3)};
    model.apply(twice);
    CHECK(repeated.resets == 1);
    CHECK(canvas_rows(model) == twice);
}
