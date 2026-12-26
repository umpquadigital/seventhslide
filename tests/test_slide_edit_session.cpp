// The slide editor's session through the facade (SlideEditSession): one
// object for a Freeform item or a theme, split into what the window reads.

#include "session_facade_fixture.hpp"
#include "refusals.hpp"
#include "slide_edit_session.hpp"
#include "test_qml.hpp"
#include "timers_controller.hpp"

#include <seventhslide/db/timer_repository.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/render/scene_presenter.hpp>
#include <seventhslide/theme/theme_library.hpp>

#include <QColor>
#include <QMetaObject>
#include <QMetaProperty>
#include <QSignalSpy>
#include <QVariantMap>

#include <utility>
#include <vector>

using namespace seventhslide::test::facade;
using seventhslide::app::SlideEditSession;

namespace {

/// Every property a QML binding reads must notify through one of the
/// session's signals, or a constant child whose own ``changed`` follows them.
void require_properties_notify(const QObject* object, const QByteArrayList& notifiers)
{
    const QMetaObject* meta = object->metaObject();
    for (int i = meta->propertyOffset(); i < meta->propertyCount(); ++i) {
        const QMetaProperty prop = meta->property(i);
        INFO(prop.name());
        if (prop.isConstant()) {
            continue;
        }
        REQUIRE(prop.hasNotifySignal());
        REQUIRE(notifiers.contains(prop.notifySignal().name()));
    }
}

/// Play the Build preview of the slide open in ``edit`` and give the colour
/// at the middle of what it draws.
QColor build_preview_centre(SlideEditSession* edit)
{
    edit->animations()->play();
    auto* presenter = edit->animations()->presenter();
    presenter->settle();
    const QImage picture = presenter->surface(QSize(160, 90), QColor(Qt::black));
    edit->animations()->stop();
    REQUIRE_FALSE(picture.isNull());
    return picture.pixelColor(picture.width() / 2, picture.height() / 2);
}

/// Make a theme of ``kind`` on Main and open it in the slide editor: its id.
QString open_new_theme(SessionFacade& facade, const QString& kind,
                       const QString& name = QStringLiteral("Base"))
{
    const auto created = facade.library_show().themes()->create(QStringLiteral("Main"), kind, name);
    const QString id = created.value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(id.isEmpty());
    REQUIRE(facade.slideEdit()->openTheme(nullptr, QStringLiteral("Main"), kind, id));
    return id;
}

/// Open a new Freeform item in ``edit`` whose slide's background is the
/// library picture ``name`` (in its images folder).
void open_with_background(SessionFacade& facade, SlideEditSession* edit, const std::string& name)
{
    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Card"));
    REQUIRE(id > 0);
    auto doc = facade.freeformLibrary()->load_freeform_document(id);
    REQUIRE(doc.has_value());
    auto& background = doc->decks.front().slides.front().background;
    background.kind = seventhslide::freeform::SlideBackgroundKind::Image;
    background.image = name;
    REQUIRE(facade.freeformLibrary()->commit_freeform_document(id, *doc).isEmpty());
    REQUIRE(edit->openFreeform(id));
}

/// Write a picture of ``colour`` as ``name`` in the open library's images.
void write_picture(SessionFacade& facade, const std::string& name, Qt::GlobalColor colour)
{
    QImage picture(64, 36, QImage::Format_RGB32);
    picture.fill(colour);
    const auto images = facade.media_root() / "images";
    std::filesystem::create_directories(images);
    REQUIRE(picture.save(QString::fromStdString((images / name).string())));
}

/// The id of the open text theme's lyrics box, selected.
QString select_lyrics(SlideEditSession* edit)
{
    for (const auto& v : edit->objects()->canvasObjects()) {
        const auto m = v.toMap();
        if (m.value(QStringLiteral("binding")).toString() == QStringLiteral("lyrics")) {
            const QString id = m.value(QStringLiteral("id")).toString();
            edit->objects()->selectObject(id);
            return id;
        }
    }
    FAIL("the theme has no lyrics box");
    return {};
}

/// ``id``'s left edge on the open theme's stage.
double element_x(SlideEditSession* edit, const QString& id)
{
    for (const auto& v : edit->objects()->canvasObjects()) {
        const auto m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == id) {
            return m.value(QStringLiteral("x")).toDouble();
        }
    }
    FAIL("no such element");
    return 0;
}

QString setting(SlideEditSession* edit, const char* key)
{
    return edit->theme()->settings().value(QString::fromUtf8(key)).toString();
}

int song_transition_ms(SlideEditSession* edit)
{
    return edit->theme()
        ->settings()
        .value(QStringLiteral("transitions"))
        .toMap()
        .value(QStringLiteral("song"))
        .toMap()
        .value(QStringLiteral("ms"))
        .toInt();
}

/// Undo then Redo the last ``edits`` edits: they are back as they were made.
void undo_redo(SlideEditSession* edit, int edits = 1)
{
    for (int i = 0; i < edits; ++i) {
        REQUIRE(edit->undo().isEmpty());
    }
    for (int i = 0; i < edits; ++i) {
        REQUIRE(edit->redo().isEmpty());
    }
}

/// A theme as the library keeps it once saved: everything but its id and
/// when it was made.
struct SavedTheme {
    std::string style;
    std::string name;
    std::vector<std::string> tags;

    bool operator==(const SavedTheme&) const = default;
};

/// Make a theme of ``kind`` on Main in a library of its own, open it, run
/// ``edits`` on it, save it and give what was saved.
template <class Edits>
SavedTheme save_edited_theme(const QString& kind, Edits&& edits)
{
    MemoryFacade facade;
    const QString id = open_new_theme(facade, kind);
    auto* edit = facade.slideEdit();
    edits(edit);
    REQUIRE(edit->save().isEmpty());
    const auto* oc = seventhslide::model::find_output_by_name(facade.library_show().session().outputs(), "Main");
    REQUIRE(oc != nullptr);
    const auto parsed = seventhslide::theme::parse_theme_kind(kind.toStdString());
    REQUIRE(parsed.has_value());
    const auto* saved = seventhslide::theme::find_theme(*oc, *parsed, id.toStdString());
    REQUIRE(saved != nullptr);
    return {saved->style.dump(), saved->name, saved->tags};
}

}  // namespace

TEST_CASE("SessionFacade exposes the slide editor as session.slideEdit, split for QML",
          "[app][slide-edit][qml]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    auto* edit = qvariant_cast<SlideEditSession*>(facade.property("slideEdit"));
    REQUIRE(edit != nullptr);
    REQUIRE(edit == facade.slideEdit());
    REQUIRE(edit->parent() == &facade);
    require_properties_notify(edit, {"documentChanged"});
    // canvasObjectsChanged follows each documentChanged, once the list is rebuilt.
    require_properties_notify(edit->objects(), {"documentChanged", "selectionChanged",
                                                "clipboardChanged", "canvasObjectsChanged",
                                                "clockTimersChanged"});
    for (const QObject* child : {static_cast<QObject*>(edit->slides()),
                                 static_cast<QObject*>(edit->cues()),
                                 static_cast<QObject*>(edit->fields()),
                                 static_cast<QObject*>(edit->theme())}) {
        REQUIRE(child->parent() == edit);
        require_properties_notify(child, {"changed"});
    }
    CHECK(edit->property("mode").toString().isEmpty());
    CHECK_FALSE(edit->property("active").toBool());
}

TEST_CASE("The slide editor opens a Freeform item and its parts read the document",
          "[app][slide-edit][freeform]")
{
    MemoryFacade facade;
    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Welcome"));
    REQUIRE(id > 0);
    auto* edit = facade.slideEdit();
    QSignalSpy documents(edit, &SlideEditSession::documentChanged);

    REQUIRE(edit->openFreeform(id));
    CHECK(documents.count() == 1);
    CHECK(edit->property("mode").toString() == QStringLiteral("freeform"));
    CHECK(edit->property("name").toString() == QStringLiteral("Welcome"));
    CHECK(edit->property("output").toString() == QStringLiteral("Main"));
    CHECK(edit->property("canvasWidth").toInt() == 1920);
    CHECK_FALSE(edit->property("dirty").toBool());
    CHECK(edit->slides()->property("count").toInt() == 1);
    CHECK(edit->slides()->list()->rowCount() == 1);
    CHECK_FALSE(edit->cues()->property("lineControl").toBool());

    // Nothing selected: a new object's values, by the property tables' names.
    const auto idle = edit->objects()->selection();
    CHECK(idle.value(QStringLiteral("font_size")).toInt() == 48);
    CHECK(idle.value(QStringLiteral("fill")).toString() == QStringLiteral("#ffffff"));
    CHECK(idle.value(QStringLiteral("id")).toString().isEmpty());

    SECTION("inserting a text box selects it and the canvas shows it")
    {
        REQUIRE(edit->objects()->insert(QStringLiteral("text")).isEmpty());
        CHECK(edit->property("dirty").toBool());
        CHECK_FALSE(edit->objects()->selectedIds().isEmpty());
        CHECK(edit->objects()->selectedType() == QStringLiteral("text"));
        const auto objects = edit->objects()->canvasObjects();
        REQUIRE(objects.size() == 1);
        const auto first = objects.front().toMap();
        CHECK(first.value(QStringLiteral("type")).toString() == QStringLiteral("text"));
        CHECK(first.value(QStringLiteral("id")).toString()
              == edit->objects()->selection().value(QStringLiteral("id")).toString());
        // A property written by the ribbon's name reads back by it.
        REQUIRE(edit->objects()->setSelectedProperty(QStringLiteral("font_size"), 72).isEmpty());
        CHECK(edit->objects()->selection().value(QStringLiteral("font_size")).toInt() == 72);
        REQUIRE(edit->objects()
                    ->setText(first.value(QStringLiteral("id")).toString(), QStringLiteral("Hi"),
                              true, false, false)
                    .isEmpty());
        const auto sel = edit->objects()->selection();
        CHECK(sel.value(QStringLiteral("text")).toString() == QStringLiteral("Hi"));
        CHECK(sel.value(QStringLiteral("bold")).toBool());
        REQUIRE(edit->undo().isEmpty());
        CHECK(edit->objects()->selection().value(QStringLiteral("text")).toString().isEmpty());
    }
    SECTION("a new shape is visible: it has its fill and outline, neither see-through")
    {
        REQUIRE(edit->objects()->insert(QStringLiteral("shape"),
                                         {{QStringLiteral("shapeKind"), QStringLiteral("star")}})
                    .isEmpty());
        const auto sel = edit->objects()->selection();
        CHECK(sel.value(QStringLiteral("shape_kind")).toString() == QStringLiteral("star"));
        const QColor fill(sel.value(QStringLiteral("fill")).toString());
        const QColor stroke(sel.value(QStringLiteral("stroke")).toString());
        REQUIRE(fill.isValid());
        REQUIRE(stroke.isValid());
        CHECK(fill.alpha() == 255);
        CHECK(stroke.alpha() == 255);
    }
    SECTION("slides: insert, background, select")
    {
        REQUIRE(edit->slides()->insert().isEmpty());
        CHECK(edit->slides()->property("count").toInt() == 2);
        CHECK(edit->slides()->property("index").toInt() == 1);
        REQUIRE(edit->slides()->setBackground(QStringLiteral("color"), QStringLiteral("#102030")).isEmpty());
        const auto bg = edit->slides()->background();
        CHECK(bg.value(QStringLiteral("kind")).toString() == QStringLiteral("color"));
        CHECK(bg.value(QStringLiteral("color")).toString() == QStringLiteral("#102030"));
        edit->slides()->select(0);
        CHECK(edit->slides()->property("index").toInt() == 0);
        CHECK(edit->slides()->background().value(QStringLiteral("kind")).toString()
              == QStringLiteral("none"));
        // Speaker notes go with the slide.
        REQUIRE(edit->slides()->setNotes(QStringLiteral("Pause here.")).isEmpty());
        CHECK(edit->slides()->property("notes").toString() == QStringLiteral("Pause here."));
        edit->slides()->select(1);
        CHECK(edit->slides()->property("notes").toString().isEmpty());
        edit->slides()->select(0);
        CHECK(edit->slides()->property("notes").toString() == QStringLiteral("Pause here."));
    }
    SECTION("fields and cues")
    {
        REQUIRE(edit->fields()->add(QStringLiteral("speaker")).isEmpty());
        REQUIRE(edit->fields()->set(QStringLiteral("speaker"), QStringLiteral("Dan")).isEmpty());
        REQUIRE(edit->freeform_editor().field_rows().size() == 1);
        CHECK(edit->freeform_editor().field_rows().front().name == "speaker");
        CHECK(edit->fields()->usage(QStringLiteral("speaker")) == 0);
        CHECK(edit->fields()->sanitize(QStringLiteral("Sermon Title")) == QStringLiteral("sermon_title"));
        REQUIRE(edit->cues()->setLineControl(true).isEmpty());
        CHECK(edit->cues()->property("lineControl").toBool());
        REQUIRE(edit->cues()->insert(QStringLiteral("Amazing grace")).isEmpty());
        CHECK(edit->cues()->current().value(QStringLiteral("text")).toString()
              == QStringLiteral("Amazing grace"));
        CHECK(edit->slides()->list()->rowCount() >= 2);  // the cue row and its slide
    }
    SECTION("save writes the item and closes; cancel just closes")
    {
        REQUIRE(edit->objects()->insert(QStringLiteral("text")).isEmpty());
        REQUIRE(edit->save().isEmpty());
        CHECK_FALSE(edit->property("active").toBool());
        REQUIRE(edit->openFreeform(id));
        CHECK(edit->objects()->canvasObjects().size() == 1);
        edit->cancel();
        CHECK(edit->property("mode").toString().isEmpty());
    }
}

TEST_CASE("Nothing of the item last open is read once a theme is, or nothing", "[app][slide-edit]")
{
    MemoryFacade facade;
    auto* edit = facade.slideEdit();
    REQUIRE(edit->openFreeform(facade.freeformLibrary()->createFreeform(QStringLiteral("Card"))));
    REQUIRE(edit->slides()->insert().isEmpty());
    REQUIRE(edit->slides()->setNotes(QStringLiteral("Pause here.")).isEmpty());
    REQUIRE(edit->slides()->setBackground(QStringLiteral("color"), QStringLiteral("#102030")).isEmpty());
    REQUIRE(edit->objects()->insert(QStringLiteral("text")).isEmpty());
    REQUIRE(edit->fields()->add(QStringLiteral("field-1")).isEmpty());
    REQUIRE(edit->objects()->setText(edit->objects()->selectedIds().front(), QStringLiteral("{field-1}"),
                                     false, false, false).isEmpty());
    REQUIRE(edit->cues()->setLineControl(true).isEmpty());
    // A second line for the second slide, so either of its two can go.
    edit->slides()->select(1);
    REQUIRE(edit->cues()->insert(QStringLiteral("Amazing grace")).isEmpty());
    const int line = edit->cues()->index();
    REQUIRE(edit->objects()->insert(QStringLiteral("text")).isEmpty());
    const QString box = edit->objects()->selectedIds().front();
    REQUIRE(edit->cues()->setLinked(true).isEmpty());
    REQUIRE(edit->animations()->add(QStringLiteral("fade")).isEmpty());
    REQUIRE(edit->objects()->insert(QStringLiteral("shape")).isEmpty());
    REQUIRE(edit->undo().isEmpty());
    edit->cues()->select(line);
    edit->objects()->selectObject(box);

    // Everything looked for below is there to begin with.
    REQUIRE(edit->slides()->count() == 2);
    REQUIRE(edit->slides()->index() == 1);
    REQUIRE(edit->slides()->selectedCount() == 1);
    REQUIRE_FALSE(edit->slides()->currentId().isEmpty());
    REQUIRE(edit->slides()->notes() == QStringLiteral("Pause here."));
    REQUIRE_FALSE(edit->slides()->deckOutputs().isEmpty());
    REQUIRE(edit->slides()->background().value(QStringLiteral("kind")).toString() == QStringLiteral("color"));
    REQUIRE(edit->cues()->lineControl());
    REQUIRE(edit->cues()->canDelete());
    REQUIRE(edit->cues()->current().value(QStringLiteral("text")).toString() == QStringLiteral("Amazing grace"));
    REQUIRE_FALSE(edit->cues()->linkedEditInfo().isEmpty());
    REQUIRE(edit->animations()->list().size() == 1);
    REQUIRE(edit->fields()->usage(QStringLiteral("field-1")) == 1);
    REQUIRE(edit->fields()->freshName() != QStringLiteral("field-1"));
    REQUIRE(edit->objects()->canvasObjects().size() == 2);
    REQUIRE(edit->objects()->chordRoom() > 0);
    REQUIRE(edit->dirty());
    REQUIRE(edit->canUndo());
    REQUIRE(edit->canRedo());

    const auto check_no_item = [edit] {
        CHECK(edit->slides()->count() == 0);
        CHECK(edit->slides()->index() == 0);
        CHECK(edit->slides()->selectedCount() == 0);
        CHECK(edit->slides()->currentId().isEmpty());
        CHECK(edit->slides()->notes().isEmpty());
        CHECK(edit->slides()->deckOutputs().isEmpty());
        CHECK(edit->slides()->background().value(QStringLiteral("kind")).toString() == QStringLiteral("inherit"));
        CHECK_FALSE(edit->cues()->lineControl());
        CHECK(edit->cues()->index() == -1);
        CHECK_FALSE(edit->cues()->canDelete());
        CHECK(edit->cues()->current().value(QStringLiteral("text")).toString().isEmpty());
        CHECK(edit->cues()->linkedEditInfo().isEmpty());
        CHECK(edit->animations()->list().isEmpty());
        CHECK(edit->fields()->usage(QStringLiteral("field-1")) == 0);
        CHECK(edit->fields()->freshName() == QStringLiteral("field-1"));
        CHECK_FALSE(edit->dirty());
        CHECK_FALSE(edit->canUndo());
        CHECK_FALSE(edit->canRedo());
    };
    SECTION("a text theme")
    {
        open_new_theme(facade, QStringLiteral("song"));
        check_no_item();
    }
    SECTION("a background theme")
    {
        open_new_theme(facade, QStringLiteral("bg"));
        check_no_item();
        CHECK(edit->objects()->canvasObjects().isEmpty());
        CHECK(edit->objects()->chordRoom() == 0);
    }
    SECTION("nothing")
    {
        edit->cancel();
        check_no_item();
        CHECK(edit->objects()->canvasObjects().isEmpty());
        CHECK(edit->objects()->chordRoom() == 0);
        auto* theme = edit->theme();
        const QString refused = seventhslide::app::refusal::nothing_open();
        CHECK(theme->setTags({QStringLiteral("Easter")}) == refused);
        CHECK(theme->setSetting(QStringLiteral("verse_gap"), 30) == refused);
        CHECK(theme->setSlideBreaks(QStringLiteral("fit")) == refused);
        CHECK(theme->setContextTransition(QStringLiteral("fade"), 300) == refused);
    }
}

// QML hears documentChanged before any C++ slot, so a binding on ``revision``
// reads it as the signal goes: it must be counted by then.
TEST_CASE("A QML binding on the slide editor's revision reads the new count",
          "[app][slide-edit][qml]")
{
    MemoryFacade facade;
    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Welcome"));
    REQUIRE(id > 0);
    auto* edit = facade.slideEdit();
    seventhslide::test::QmlScene scene;
    QObject* reader = scene.create(R"QML(
import QtQml
QtObject {
    required property QtObject edit
    readonly property int seen: edit.revision
}
)QML",
                                   {}, QVariantMap{{QStringLiteral("edit"), QVariant::fromValue(edit)}});
    REQUIRE(reader != nullptr);
    CHECK(reader->property("seen").toInt() == edit->revision());

    // Opening, through the objects.
    REQUIRE(edit->openFreeform(id));
    REQUIRE(edit->revision() > 0);
    CHECK(reader->property("seen").toInt() == edit->revision());
    // An edit inside a gesture, which says so itself; the gesture's end
    // adds nothing.
    const int before = edit->revision();
    edit->objects()->beginGesture();
    REQUIRE(edit->objects()->insert(QStringLiteral("text")).isEmpty());
    REQUIRE(edit->revision() == before + 1);
    CHECK(reader->property("seen").toInt() == edit->revision());
    edit->objects()->endGesture();
    REQUIRE(edit->revision() == before + 1);
}

TEST_CASE("The slide editor opens a text theme: its elements, contexts, settings and tags",
          "[app][slide-edit][theme]")
{
    MemoryFacade facade;
    const QString theme_id = open_new_theme(facade, QStringLiteral("song"));
    auto* edit = facade.slideEdit();
    CHECK(edit->property("mode").toString() == QStringLiteral("text"));
    CHECK(edit->property("name").toString() == QStringLiteral("Base"));
    CHECK(edit->property("context").toString() == QStringLiteral("song"));
    // A song theme's own contexts: the song and its title slides.
    CHECK(edit->property("contexts").toStringList()
          == QStringList{QStringLiteral("song"), QStringLiteral("titles")});
    CHECK(edit->theme()->property("kind").toString() == QStringLiteral("song"));
    CHECK_FALSE(edit->property("dirty").toBool());
    // The stock design: a lyrics box among the song context's elements.
    const auto song = edit->objects()->canvasObjects();
    REQUIRE_FALSE(song.isEmpty());
    bool lyrics = false;
    for (const auto& v : song) {
        lyrics = lyrics || v.toMap().value(QStringLiteral("binding")).toString() == QStringLiteral("lyrics");
    }
    CHECK(lyrics);
    // Insert offers no second lyrics box for this context.
    bool offers_lyrics = false;
    for (const auto& v : edit->theme()->insertKinds()) {
        offers_lyrics = offers_lyrics || v.toMap().value(QStringLiteral("id")).toString() == QStringLiteral("lyrics");
    }
    CHECK_FALSE(offers_lyrics);

    // Another kind's context is not there to switch to.
    edit->setContext(QStringLiteral("bible"));
    CHECK(edit->property("context").toString() == QStringLiteral("song"));
    edit->setContext(QStringLiteral("titles"));
    CHECK(edit->property("context").toString() == QStringLiteral("titles"));
    const auto titles = edit->objects()->canvasObjects();

    SECTION("a theme-wide setting and the tags mark it dirty and save with it")
    {
        edit->theme()->setSetting(QStringLiteral("verse_gap"), 30);
        CHECK(edit->property("dirty").toBool());
        CHECK(edit->theme()->settings().value(QStringLiteral("verse_gap")).toInt() == 30);
        edit->theme()->setTags({QStringLiteral("Christmas"), QStringLiteral(" advent ")});
        CHECK(edit->theme()->tags().size() == 2);
        REQUIRE(edit->objects()->insert(QStringLiteral("text")).isEmpty());
        REQUIRE(edit->save().isEmpty());
        CHECK_FALSE(edit->property("active").toBool());
        const auto saved = facade.library_show().themes()->theme_map(QStringLiteral("Main"), QStringLiteral("song"), theme_id);
        CHECK(saved.value(QStringLiteral("style")).toMap().value(QStringLiteral("verse_gap")).toInt() == 30);
        CHECK(saved.value(QStringLiteral("tags")).toStringList().size() == 2);
        // The element went in with the rest of the design.
        REQUIRE(edit->openTheme(nullptr, QStringLiteral("Main"), QStringLiteral("song"), theme_id));
        edit->setContext(QStringLiteral("titles"));
        CHECK(edit->objects()->canvasObjects().size() == titles.size() + 1);
    }
    SECTION("a Bible theme opens on its passage and keeps only Bible settings")
    {
        const QString bible_id =
            open_new_theme(facade, QStringLiteral("bible"), QStringLiteral("Scripture"));
        CHECK(edit->property("context").toString() == QStringLiteral("bible"));
        CHECK(edit->property("contexts").toStringList() == QStringList{QStringLiteral("bible")});
        CHECK(edit->theme()->property("kind").toString() == QStringLiteral("bible"));
        edit->theme()->setSetting(QStringLiteral("bible_fluid_verses"), true);
        edit->theme()->setSetting(QStringLiteral("verse_gap"), 30);
        REQUIRE(edit->save().isEmpty());
        const auto style = facade.library_show().themes()
                               ->theme_map(QStringLiteral("Main"), QStringLiteral("bible"), bible_id)
                               .value(QStringLiteral("style"))
                               .toMap();
        CHECK(style.value(QStringLiteral("bible_fluid_verses")).toBool());
        // A song's setting is not a Bible theme's to keep.
        CHECK_FALSE(style.contains(QStringLiteral("verse_gap")));
        CHECK_FALSE(style.value(QStringLiteral("elements")).toMap().contains(QStringLiteral("song")));
    }
    SECTION("a media theme opens on the picture area")
    {
        open_new_theme(facade, QStringLiteral("media"), QStringLiteral("Screens"));
        CHECK(edit->property("context").toString() == QStringLiteral("image"));
        CHECK(edit->property("contexts").toStringList()
              == QStringList{QStringLiteral("image"), QStringLiteral("video"), QStringLiteral("web"),
                             QStringLiteral("live")});
    }
    SECTION("a background theme has one context and no elements")
    {
        open_new_theme(facade, QStringLiteral("bg"), QStringLiteral("Dark"));
        CHECK(edit->property("mode").toString() == QStringLiteral("bg"));
        CHECK(edit->property("contexts").toStringList() == QStringList{QStringLiteral("bg")});
        CHECK(edit->objects()->canvasObjects().isEmpty());
        edit->theme()->setSetting(QStringLiteral("background_color"), QStringLiteral("#d3d3d3"));
        CHECK(edit->theme()->settings().value(QStringLiteral("background_color")).toString()
              == QStringLiteral("#d3d3d3"));
        REQUIRE(edit->save().isEmpty());
    }
}

TEST_CASE("The Build preview draws pictures from the library open now",
          "[app][slide-edit][builds]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    REQUIRE(facade.libraries()->createLibrary(QStringLiteral("Other")).isEmpty());
    auto* edit = facade.slideEdit();
    // Each library has a picture of the same name, of its own colour, on a
    // Freeform item's slide, which the editor opens.
    write_picture(facade, "pic.png", Qt::red);
    open_with_background(facade, edit, "pic.png");
    CHECK(build_preview_centre(edit).red() > 200);

    REQUIRE(facade.libraries()->switchLibrary(QStringLiteral("other")).isEmpty());
    write_picture(facade, "pic.png", Qt::blue);
    open_with_background(facade, edit, "pic.png");
    const auto colour = build_preview_centre(edit);
    CHECK(colour.blue() > 200);
    CHECK(colour.red() < 60);
}

TEST_CASE("The Build preview draws a picture that arrives after it played without it",
          "[app][slide-edit][builds]")
{
    const seventhslide::test::TempDir dir;
    LibrariesFacade facade(dir.path / "data");
    auto* edit = facade.slideEdit();
    open_with_background(facade, edit, "late.png");
    // Not here yet: the slide plays without it.
    CHECK(build_preview_centre(edit).red() < 60);

    // It comes by sync, and the next play draws it.
    write_picture(facade, "late.png", Qt::red);
    facade.media_arrived({"images/late.png"});
    CHECK(build_preview_centre(edit).red() > 200);
}

TEST_CASE("A theme's text box keeps the words it is given, however they read",
          "[app][slide-edit][theme]")
{
    MemoryFacade facade;
    open_new_theme(facade, QStringLiteral("song"));
    auto* edit = facade.slideEdit();
    REQUIRE(edit->objects()->insert(QStringLiteral("text")).isEmpty());
    const QString id = edit->objects()->selection().value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(id.isEmpty());

    const QString words = QStringLiteral("Mind the white-space, <b>present</b>");
    REQUIRE(edit->objects()->setText(id, words, false, false, false).isEmpty());
    CHECK(edit->objects()->selection().value(QStringLiteral("text")).toString() == words);
    REQUIRE(edit->objects()->setText(id, QStringLiteral("Hello\nworld"), false, false, false).isEmpty());
    CHECK(edit->objects()->selection().value(QStringLiteral("text")).toString()
          == QStringLiteral("Hello\nworld"));
}

TEST_CASE("Typing and a transition reach the open canvas and leave the selection as it was",
          "[app][slide-edit]")
{
    MemoryFacade facade;
    auto* edit = facade.slideEdit();
    auto* objects = edit->objects();

    SECTION("a Freeform item")
    {
        const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Card"));
        REQUIRE(edit->openFreeform(id));
    }
    SECTION("a text theme")
    {
        open_new_theme(facade, QStringLiteral("song"));
    }
    REQUIRE(objects->insert(QStringLiteral("text")).isEmpty());
    const auto box = objects->selection().value(QStringLiteral("id")).toString();
    REQUIRE(objects->insert(QStringLiteral("shape")).isEmpty());
    const auto shape = objects->selection().value(QStringLiteral("id")).toString();

    REQUIRE(objects->setText(box, QStringLiteral("Hello"), true, false, false).isEmpty());
    CHECK(objects->selectedIds() == QStringList{shape});
    CHECK(objects->selectedType() == QStringLiteral("shape"));
    REQUIRE(objects->setTransition(QStringLiteral("fade"), 300).isEmpty());
    CHECK(objects->selection().value(QStringLiteral("transition_type")).toString()
          == QStringLiteral("fade"));
    CHECK(objects->selection().value(QStringLiteral("transition_ms")).toInt() == 300);

    objects->selectObject(box, false);
    CHECK(objects->selection().value(QStringLiteral("text")).toString() == QStringLiteral("Hello"));
    CHECK(objects->selection().value(QStringLiteral("bold")).toBool());
    CHECK(objects->selectedType() == QStringLiteral("text"));
}

TEST_CASE("A background theme has no canvas to type into", "[app][slide-edit][theme]")
{
    MemoryFacade facade;
    open_new_theme(facade, QStringLiteral("bg"), QStringLiteral("Dark"));
    auto* edit = facade.slideEdit();

    CHECK(edit->objects()->setText(QStringLiteral("o1"), QStringLiteral("Hi"), false, false, false)
          == seventhslide::app::refusal::nothing_open());
    CHECK(edit->objects()->setTransition(QStringLiteral("fade"), 300)
          == seventhslide::app::refusal::nothing_open());
    CHECK(edit->objects()->selectedType().isEmpty());
}

TEST_CASE("A Freeform box gone, or styled whole, keeps the editor's own words", "[app][slide-edit]")
{
    MemoryFacade facade;
    auto* edit = facade.slideEdit();
    REQUIRE(edit->openFreeform(facade.freeformLibrary()->createFreeform(QStringLiteral("Card"))));

    CHECK(edit->objects()->setText(QStringLiteral("gone"), QStringLiteral("Hi"), false, false, false)
          == QStringLiteral("That object is no longer on the slide."));
    REQUIRE(edit->objects()->insert(QStringLiteral("text")).isEmpty());
    const int revision = edit->revision();
    CHECK(edit->objects()->applyTextAttrs({{QStringLiteral("bold"), true}})
          == QStringLiteral("Only a theme's text box takes a style for the whole box."));
    CHECK(edit->revision() == revision);
    CHECK_FALSE(edit->objects()->selection().value(QStringLiteral("bold")).toBool());
}

TEST_CASE("A text theme's settings, transitions, name and tags undo in turn with its element edits",
          "[app][slide-edit][theme][undo]")
{
    MemoryFacade facade;
    open_new_theme(facade, QStringLiteral("song"));
    auto* edit = facade.slideEdit();
    CHECK_FALSE(edit->canUndo());

    const QString lyrics = select_lyrics(edit);
    const double x = element_x(edit, lyrics);
    const QString colour = setting(edit, "background_color");
    REQUIRE(colour != QStringLiteral("#123456"));
    REQUIRE(x != 123);
    REQUIRE(edit->objects()->setSelectedProperty(QStringLiteral("x"), 123).isEmpty());
    edit->theme()->setSetting(QStringLiteral("background_color"), QStringLiteral("#123456"));
    REQUIRE(setting(edit, "background_color") == QStringLiteral("#123456"));

    // Undo takes back the colour, and only the colour.
    REQUIRE(edit->undo().isEmpty());
    CHECK(setting(edit, "background_color") == colour);
    CHECK(element_x(edit, lyrics) == 123);
    REQUIRE(edit->undo().isEmpty());
    CHECK(element_x(edit, lyrics) == x);
    CHECK_FALSE(edit->canUndo());
    CHECK_FALSE(edit->property("dirty").toBool());
    REQUIRE(edit->redo().isEmpty());
    CHECK(element_x(edit, lyrics) == 123);
    CHECK(setting(edit, "background_color") == colour);
    REQUIRE(edit->redo().isEmpty());
    CHECK(setting(edit, "background_color") == QStringLiteral("#123456"));
    CHECK_FALSE(edit->canRedo());

    SECTION("the context's transition")
    {
        const int ms = song_transition_ms(edit);
        edit->theme()->setContextTransition(QStringLiteral("fade"), ms + 300);
        REQUIRE(song_transition_ms(edit) == ms + 300);
        REQUIRE(edit->undo().isEmpty());
        CHECK(song_transition_ms(edit) == ms);
        CHECK(setting(edit, "background_color") == QStringLiteral("#123456"));
    }
    SECTION("the name")
    {
        REQUIRE(edit->setName(QStringLiteral("Evening")).isEmpty());
        REQUIRE(edit->property("name").toString() == QStringLiteral("Evening"));
        REQUIRE(edit->undo().isEmpty());
        CHECK(edit->property("name").toString() == QStringLiteral("Base"));
        REQUIRE(edit->redo().isEmpty());
        CHECK(edit->property("name").toString() == QStringLiteral("Evening"));
    }
    SECTION("the tags")
    {
        edit->theme()->setTags({QStringLiteral("Advent")});
        REQUIRE(edit->theme()->tags() == QStringList{QStringLiteral("advent")});
        REQUIRE(edit->undo().isEmpty());
        CHECK(edit->theme()->tags().isEmpty());
        CHECK(setting(edit, "background_color") == QStringLiteral("#123456"));
    }
}

TEST_CASE("A background theme's settings undo and redo", "[app][slide-edit][theme][undo]")
{
    MemoryFacade facade;
    open_new_theme(facade, QStringLiteral("bg"), QStringLiteral("Dark"));
    auto* edit = facade.slideEdit();
    CHECK_FALSE(edit->canUndo());
    const QString colour = setting(edit, "background_color");
    REQUIRE(colour != QStringLiteral("#d3d3d3"));

    edit->theme()->setSetting(QStringLiteral("background_color"), QStringLiteral("#d3d3d3"));
    CHECK(edit->canUndo());
    CHECK(edit->property("dirty").toBool());
    REQUIRE(edit->undo().isEmpty());
    CHECK(setting(edit, "background_color") == colour);
    CHECK(edit->canRedo());
    CHECK_FALSE(edit->property("dirty").toBool());
    REQUIRE(edit->redo().isEmpty());
    CHECK(setting(edit, "background_color") == QStringLiteral("#d3d3d3"));

    // A picture taken out of the theme comes back with Undo.
    edit->theme()->setSetting(QStringLiteral("background_type"), QStringLiteral("image"));
    edit->theme()->setSetting(QStringLiteral("background_image"), QStringLiteral("dawn.png"));
    REQUIRE(setting(edit, "background_image") == QStringLiteral("dawn.png"));
    REQUIRE(edit->theme()->clearAsset(QStringLiteral("bg")).isEmpty());
    REQUIRE(setting(edit, "background_image").isEmpty());
    REQUIRE(edit->undo().isEmpty());
    CHECK(setting(edit, "background_image") == QStringLiteral("dawn.png"));
    CHECK(edit->objects()->canvasObjects().isEmpty());
}

TEST_CASE("A theme's edits undo in the order they were made across its contexts",
          "[app][slide-edit][theme][undo]")
{
    MemoryFacade facade;
    open_new_theme(facade, QStringLiteral("song"));
    auto* edit = facade.slideEdit();
    const QString colour = setting(edit, "background_color");
    REQUIRE(colour != QStringLiteral("#123456"));

    // A box moved on the song, a setting changed on the titles, a box
    // moved there.
    const QString lyrics = select_lyrics(edit);
    const double lyrics_x = element_x(edit, lyrics);
    REQUIRE(lyrics_x != 123);
    REQUIRE(edit->objects()->setSelectedProperty(QStringLiteral("x"), 123).isEmpty());
    edit->setContext(QStringLiteral("titles"));
    edit->theme()->setSetting(QStringLiteral("background_color"), QStringLiteral("#123456"));
    const auto titles = edit->objects()->canvasObjects();
    REQUIRE_FALSE(titles.isEmpty());
    const QString title = titles.front().toMap().value(QStringLiteral("id")).toString();
    const double title_x = element_x(edit, title);
    REQUIRE(title_x != 77);
    edit->objects()->selectObject(title);
    REQUIRE(edit->objects()->setSelectedProperty(QStringLiteral("x"), 77).isEmpty());

    REQUIRE(edit->undo().isEmpty());
    CHECK(element_x(edit, title) == title_x);
    CHECK(setting(edit, "background_color") == QStringLiteral("#123456"));
    REQUIRE(edit->undo().isEmpty());
    CHECK(setting(edit, "background_color") == colour);
    edit->setContext(QStringLiteral("song"));
    CHECK(element_x(edit, lyrics) == 123);
    REQUIRE(edit->undo().isEmpty());
    CHECK(element_x(edit, lyrics) == lyrics_x);
    CHECK_FALSE(edit->canUndo());
    CHECK_FALSE(edit->property("dirty").toBool());

    for (int i = 0; i < 3; ++i) {
        REQUIRE(edit->redo().isEmpty());
    }
    CHECK(element_x(edit, lyrics) == 123);
    CHECK(setting(edit, "background_color") == QStringLiteral("#123456"));
    edit->setContext(QStringLiteral("titles"));
    CHECK(element_x(edit, title) == 77);
    CHECK(edit->property("dirty").toBool());
}

TEST_CASE("A theme edited, undone and redone saves exactly as the same edits made directly",
          "[app][slide-edit][theme][undo]")
{
    SECTION("a text theme")
    {
        const auto edits = [](SlideEditSession* edit, bool with_undo) {
            select_lyrics(edit);
            REQUIRE(edit->objects()->setSelectedProperty(QStringLiteral("x"), 123).isEmpty());
            if (with_undo) {
                undo_redo(edit);
                // An edit undone and then replaced by another is gone.
                edit->theme()->setSetting(QStringLiteral("background_color"), QStringLiteral("#ff0000"));
                REQUIRE(edit->undo().isEmpty());
            }
            edit->theme()->setSetting(QStringLiteral("background_color"), QStringLiteral("#123456"));
            edit->theme()->setContextTransition(QStringLiteral("fade"), 700);
            if (with_undo) {
                undo_redo(edit, 2);
            }
            REQUIRE(edit->objects()->insert(QStringLiteral("text")).isEmpty());
            if (with_undo) {
                undo_redo(edit);
            }
            REQUIRE(edit->setName(QStringLiteral("Evening")).isEmpty());
            edit->theme()->setTags({QStringLiteral("Advent"), QStringLiteral("Christmas")});
            edit->theme()->setSetting(QStringLiteral("verse_gap"), 30);
            if (with_undo) {
                undo_redo(edit, 3);
            }
        };
        const auto direct = save_edited_theme(QStringLiteral("song"),
                                              [&](SlideEditSession* e) { edits(e, false); });
        const auto undone = save_edited_theme(QStringLiteral("song"),
                                              [&](SlideEditSession* e) { edits(e, true); });
        CHECK(direct.name == "Evening");
        CHECK(undone.style == direct.style);
        CHECK(undone == direct);
    }
    SECTION("a background theme")
    {
        const auto edits = [](SlideEditSession* edit, bool with_undo) {
            edit->theme()->setSetting(QStringLiteral("background_type"), QStringLiteral("color"));
            edit->theme()->setSetting(QStringLiteral("background_color"), QStringLiteral("#203040"));
            if (with_undo) {
                undo_redo(edit, 2);
            }
            REQUIRE(edit->setName(QStringLiteral("Night")).isEmpty());
            if (with_undo) {
                undo_redo(edit);
            }
            edit->theme()->setTags({QStringLiteral("Evening")});
            edit->theme()->setSetting(QStringLiteral("bg_fade_duration"), 900);
            if (with_undo) {
                undo_redo(edit);
            }
        };
        const auto direct =
            save_edited_theme(QStringLiteral("bg"), [&](SlideEditSession* e) { edits(e, false); });
        const auto undone =
            save_edited_theme(QStringLiteral("bg"), [&](SlideEditSession* e) { edits(e, true); });
        CHECK(direct.name == "Night");
        CHECK(undone.style == direct.style);
        CHECK(undone == direct);
    }
}

TEST_CASE("A clock is offered every timer by name, and follows one in one step", "[app][slide-edit][timers]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    const auto first = facade.library()->createService(QStringLiteral("Sabbath"));
    const auto second = facade.library()->createService(QStringLiteral("Vespers"));
    seventhslide::db::TimerRepository timers(*facade.open_library().database());
    std::vector<seventhslide::model::Timer> made{{.service_id = first, .name = "Sermon"},
                                                 {.service_id = second, .name = "sermon"},
                                                 {.name = "Sermon"},
                                                 {.name = "Break"}};
    for (auto& timer : made) {
        (void)timers.create(timer);
    }
    facade.timers()->refresh();

    auto* edit = facade.slideEdit();
    REQUIRE(edit->openFreeform(facade.freeformLibrary()->createFreeform(QStringLiteral("Card"))));
    auto* objects = edit->objects();
    REQUIRE(objects->insert(QStringLiteral("clock")).isEmpty());
    REQUIRE(objects->setSelectedProperty(QStringLiteral("clock_mode"), QStringLiteral("timer")).isEmpty());
    const auto offered = [&] {
        QStringList out;
        for (const auto& timer : objects->clockTimers()) {
            out << timer.toMap().value(QStringLiteral("value")).toString();
        }
        return out;
    };
    const auto all = offered();
    // One name, however many services have a timer called that.
    CHECK(all.size() == 4);
    CHECK(all.front() == QStringLiteral("service_start"));
    CHECK(all.contains(QStringLiteral("library/Sermon")));
    CHECK(all.contains(QStringLiteral("library/Break")));
    CHECK(all.filter(QStringLiteral("service/"), Qt::CaseInsensitive).size() == 1);

    QSignalSpy changed(objects, &seventhslide::app::SlideObjectsSession::clockTimersChanged);
    REQUIRE(objects->followTimer(QStringLiteral("library/Break")).isEmpty());
    CHECK(changed.count() >= 1);
    CHECK(objects->clockTimer() == QStringLiteral("library/Break"));
    REQUIRE(edit->undo().isEmpty());
    CHECK(objects->clockTimer() == QStringLiteral("service_start"));
    CHECK(objects->selection().value(QStringLiteral("clock_timer_name")).toString().isEmpty());
    REQUIRE(edit->redo().isEmpty());
    CHECK(objects->clockTimer() == QStringLiteral("library/Break"));

    // One called something else since is still said, not silently another.
    REQUIRE(objects->followTimer(QStringLiteral("service/Welcome")).isEmpty());
    CHECK(offered().size() == 5);
    CHECK(offered().contains(QStringLiteral("service/Welcome")));
    CHECK(objects->clockText(objects->selectedIds().front()) == QStringLiteral("5:00"));
    CHECK(objects->clockText(QStringLiteral("no-such-object")).isEmpty());
}

TEST_CASE("The slide editor's ribbon takes its effects and limits from the session",
          "[app][slide-edit][freeform]")
{
    seventhslide::test::ensure_qt_application();
    using seventhslide::app::SlideAnimationsSession;
    using seventhslide::app::SlideCuesSession;
    const auto range = [](const QVariantMap& ranges, const char* name) {
        const QVariantMap r = ranges.value(QLatin1String(name)).toMap();
        return std::pair{r.value(QStringLiteral("min")).toInt(), r.value(QStringLiteral("max")).toInt()};
    };

    const QVariantList effects = SlideAnimationsSession::effects();
    REQUIRE(effects.size() == 14);
    const auto effect = [&effects](int i, const char* key) {
        return effects.at(i).toMap().value(QLatin1String(key));
    };
    CHECK(effect(0, "value").toString() == QStringLiteral("appear"));
    CHECK(effect(0, "kind").toString() == QStringLiteral("entrance"));
    CHECK(effect(2, "label").toString() == QStringLiteral("Fly in"));
    CHECK(effect(2, "sided").toBool());
    CHECK_FALSE(effect(1, "sided").toBool());
    CHECK(effect(6, "kind").toString() == QStringLiteral("emphasis"));
    CHECK(effect(13, "value").toString() == QStringLiteral("float_out"));
    CHECK(effect(13, "kind").toString() == QStringLiteral("exit"));
    CHECK(effect(11, "sided").toBool());
    CHECK(range(SlideAnimationsSession::ranges(), "duration_ms") == std::pair{0, 60'000});
    CHECK(range(SlideAnimationsSession::ranges(), "delay_ms") == std::pair{0, 60'000});

    CHECK(range(SlideCuesSession::ranges(), "verse_number") == std::pair{1, 99});
    CHECK(range(SlideCuesSession::ranges(), "chapter") == std::pair{1, 150});
    CHECK(range(SlideCuesSession::ranges(), "verse") == std::pair{1, 176});

    // An animation says whether it comes from a side; the font size field
    // reads the selection's range.
    MemoryFacade facade;
    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Welcome"));
    auto* edit = facade.slideEdit();
    REQUIRE(edit->openFreeform(id));
    REQUIRE(edit->objects()->insert(QStringLiteral("text")).isEmpty());
    CHECK(range(edit->objects()->ranges(), "font_size") == std::pair{8, 4320});
    REQUIRE(edit->animations()->add(QStringLiteral("wipe")).isEmpty());
    REQUIRE(edit->animations()->add(QStringLiteral("zoom")).isEmpty());
    const QVariantList list = edit->animations()->list();
    REQUIRE(list.size() == 2);
    CHECK(list.at(0).toMap().value(QStringLiteral("sided")).toBool());
    CHECK_FALSE(list.at(1).toMap().value(QStringLiteral("sided")).toBool());
}

TEST_CASE("The Fields window's new names and tokens come from the session",
          "[app][slide-edit][freeform]")
{
    MemoryFacade facade;
    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Welcome"));
    auto* edit = facade.slideEdit();
    REQUIRE(edit->openFreeform(id));
    auto* fields = edit->fields();
    CHECK(fields->freshName() == QStringLiteral("field-1"));
    REQUIRE(fields->add(QStringLiteral("field-1")).isEmpty());
    CHECK(fields->freshName() == QStringLiteral("field-2"));
    CHECK(fields->tokenFor(QStringLiteral("title")) == QStringLiteral("{title}"));
    CHECK(fields->tokenFor(QStringLiteral("title"), true) == QStringLiteral("{-title}"));
    const auto verses = fields->verseTokens();
    REQUIRE(verses.size() == 8);
    CHECK(verses.front().toMap().value(QStringLiteral("name")).toString()
          == QStringLiteral("current-verse"));
    CHECK(verses.front().toMap().value(QStringLiteral("example")).toString()
          == QStringLiteral("Verse 1"));
}

TEST_CASE("A background theme copy that fails at once is reported to the caller alone",
          "[app][slide-edit][freeform]")
{
    const seventhslide::test::TempDir dir;
    DiskFacade facade(dir.path);
    const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Welcome"));
    auto* edit = facade.slideEdit();
    REQUIRE(edit->openFreeform(id));
    QSignalSpy errors(edit, &SlideEditSession::errorOccurred);

    CHECK_FALSE(edit->slides()->copyBackgroundTheme(QStringLiteral("no-such-theme")).isEmpty());
    // A theme whose picture is not on this computer.
    const auto gone = facade.library_show().themes()->create(
        QStringLiteral("Main"), QStringLiteral("bg"), QStringLiteral("Gone"),
        {{QStringLiteral("background_type"), QStringLiteral("image")},
         {QStringLiteral("background_image"),
          QStringLiteral("/static/theme_backgrounds/gone.png")}});
    const auto why =
        edit->slides()->copyBackgroundTheme(gone.value(QStringLiteral("id")).toString());
    CHECK(why == QStringLiteral("The background theme's file could not be found"));
    CHECK(errors.count() == 0);
}
