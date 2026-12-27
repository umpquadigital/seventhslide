// Themes, the theme designer and its text tools through the facade (ThemeController, SlideEditSession).

#include "canvas_test_helpers.hpp"
#include "fixture_files.hpp"
#include "font_controller.hpp"
#include "font_fixtures.hpp"
#include "font_store.hpp"
#include "pixel_compare.hpp"
#include "preview_job.hpp"
#include "row_values.hpp"
#include "scene_object_helpers.hpp"
#include "session_facade_fixture.hpp"
#include "text_edit_tools.hpp"

#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/theme/theme_elements.hpp>
#include <seventhslide/theme/theme_picks.hpp>

#include <QRect>
#include <QSignalSpy>
#include <QUrl>
#include <QUrlQuery>

#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

namespace CanvasAlignQml = seventhslide::app::CanvasAlignQml;
namespace CanvasDistributeQml = seventhslide::app::CanvasDistributeQml;
namespace CanvasFlipQml = seventhslide::app::CanvasFlipQml;
namespace CanvasOrderQml = seventhslide::app::CanvasOrderQml;

using namespace seventhslide::test::facade;
using seventhslide::app::finish_preview;
using seventhslide::freeform::Object;
using seventhslide::freeform::ObjectType;
using seventhslide::test::placed;
using seventhslide::test::values_of;

namespace {

/// A text theme on Main built from ``style``, open in the slide editor on
/// its song context.
QString open_text_theme(SessionFacade& facade, const nlohmann::json& style = {})
{
    const auto created = facade.library_show().themes()->create(
        QStringLiteral("Main"), QStringLiteral("song"), QStringLiteral("Test"),
        style.is_null() ? QVariantMap{} : seventhslide::app::to_qvariant(style).toMap());
    const QString id = created.value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(id.isEmpty());
    REQUIRE(facade.slideEdit()->openTheme(nullptr, QStringLiteral("Main"), QStringLiteral("song"), id));
    facade.slideEdit()->setContext(QStringLiteral("song"));
    return id;
}

/// A text box put on the stage, inserted with ``options``: its id.
QString insert_text(seventhslide::app::SlideObjectsSession& objects, const QVariantMap& options = {})
{
    REQUIRE(objects.insert(QStringLiteral("text"), options).isEmpty());
    const QString id = objects.selection().value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(id.isEmpty());
    return id;
}

}  // namespace

// The editor shows what C++ hands it; QML adds no defaults of its own, so
// what a control shows is what playback paints.
TEST_CASE("The editor shows each value as it paints", "[app][editor][defaults]")
{
    MemoryFacade facade;

    SECTION("a stored indicator that leaves its type empty")
    {
        // Paint puts an indicator's empty fields top-left at 30 px; the ribbon
        // used to say centred, 48 and a 1.15 line height.
        const nlohmann::json style = {
            {"elements",
             {{"canvas", {{"width", 1920}, {"height", 1080}}},
              {"song",
               nlohmann::json::array({{{"id", "te1"},
                                       {"type", "indicator"},
                                       {"font_family", ""},
                                       {"font_size", 0},
                                       {"font_color", ""},
                                       {"text_align", ""},
                                       {"vertical_align", ""},
                                       {"line_height", 0}}})}}}};
        open_text_theme(facade, style);
        const auto objects = facade.slideEdit()->objects()->canvasObjects();
        REQUIRE(objects.size() == 1);
        const auto el = objects.front().toMap();
        CHECK(el.value(QStringLiteral("align")).toString() == QStringLiteral("left"));
        CHECK(el.value(QStringLiteral("valign")).toString() == QStringLiteral("top"));
        CHECK(el.value(QStringLiteral("font_size")).toInt() == 30);
        CHECK(el.value(QStringLiteral("font_family")).toString() == QStringLiteral("Liberation Sans"));
        CHECK(el.value(QStringLiteral("font_color")).toString() == QStringLiteral("#ffffff"));
        CHECK(el.value(QStringLiteral("line_height")).toDouble() == Catch::Approx(0.8));
    }
    SECTION("an element's transition: unset is a cut at the default length")
    {
        const nlohmann::json style = {
            {"elements",
             {{"canvas", {{"width", 1920}, {"height", 1080}}},
              {"song",
               nlohmann::json::array(
                   {{{"id", "plain"}, {"type", "text"}},
                    {{"id", "fades"},
                     {"type", "text"},
                     {"transition", {{"type", "fade"}, {"duration_ms", 300}}}}})}}}};
        open_text_theme(facade, style);
        const auto objects = facade.slideEdit()->objects()->canvasObjects();
        REQUIRE(objects.size() == 2);
        for (const auto& o : objects) {
            const auto el = o.toMap();
            const bool fades = el.value(QStringLiteral("id")).toString() == QStringLiteral("fades");
            CHECK(el.value(QStringLiteral("transition_type")).toString()
                  == (fades ? QStringLiteral("fade") : QStringLiteral("cut")));
            CHECK(el.value(QStringLiteral("transition_ms")).toInt() == (fades ? 300 : 500));
        }
    }
    SECTION("nothing selected shows a new object's values")
    {
        open_text_theme(facade);
        facade.slideEdit()->objects()->clearSelection();
        const auto theme_new = facade.slideEdit()->objects()->selection();
        CHECK(theme_new.value(QStringLiteral("font_size")).toInt() == 48);
        CHECK(theme_new.value(QStringLiteral("align")).toString() == QStringLiteral("center"));
        CHECK(theme_new.value(QStringLiteral("width")).toDouble() == 100);
    }
    SECTION("a slide turned to a colour keeps its colour, or starts on black")
    {
        auto* edit = facade.slideEdit();
        const auto id = facade.freeformLibrary()->createFreeform(QStringLiteral("Colour"));
        REQUIRE(edit->openFreeform(id));
        auto* slides = edit->slides();
        const auto colour = [slides] { return slides->background().value(QStringLiteral("color")).toString(); };
        CHECK(colour().isEmpty());
        REQUIRE(slides->setBackground(QStringLiteral("color"), QString()).isEmpty());
        CHECK(colour() == QStringLiteral("#000000"));
        REQUIRE(slides->setBackground(QStringLiteral("color"), QStringLiteral("#123456")).isEmpty());
        REQUIRE(slides->setBackground(QStringLiteral("color"), QString()).isEmpty());
        CHECK(colour() == QStringLiteral("#123456"));
    }
    SECTION("a theme's settings, each unset one at its default")
    {
        auto* themes = facade.library_show().themes();
        const auto unset = themes->style_settings(nlohmann::json::object());
        CHECK(unset.value(QStringLiteral("show_title_slides")).toBool());
        CHECK(unset.value(QStringLiteral("background_type")).toString()
              == QStringLiteral("transparent"));
        CHECK(unset.value(QStringLiteral("balance_wrapped_strength")).toInt() == 100);
        CHECK_FALSE(unset.value(QStringLiteral("bg_enable_fade")).toBool());
        CHECK(unset.value(QStringLiteral("bg_fade_duration")).toInt() == 500);
        const auto set = themes->style_settings(
            {{"show_title_slides", false}, {"bg_enable_fade", true}, {"bg_fade_duration", 0}});
        CHECK_FALSE(set.value(QStringLiteral("show_title_slides")).toBool());
        CHECK(set.value(QStringLiteral("bg_enable_fade")).toBool());
        CHECK(set.value(QStringLiteral("bg_fade_duration")).toInt() == 0);
    }
}

TEST_CASE("A theme edit or a font reload builds the Freeform tiles once and counts once", "[app][theme]")
{
    MemoryFacade facade;
    auto* themes = facade.library_show().themes();
    const auto first = themes->list(QStringLiteral("Main"), QStringLiteral("song")).value(0).toMap();
    const auto tid = first.value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(tid.isEmpty());
    const auto once = [&](const auto& event) {
        QSignalSpy changed(themes, &seventhslide::app::ThemeController::libraryChanged);
        const auto builds = facade.freeformLibrary()->browser_builds();
        const int revision = themes->libraryRevision();
        event();
        CHECK(changed.count() == 1);
        CHECK(facade.freeformLibrary()->browser_builds() == builds + 1);
        CHECK(themes->libraryRevision() == revision + 1);
    };
    once([&] {
        REQUIRE(themes->setDefault(QStringLiteral("Main"), QStringLiteral("song"), QStringLiteral("theme"), tid)
                    .isEmpty());
    });
    once([&] { emit facade.fonts()->fontsReloaded(); });
}

TEST_CASE("An output's themes are listed by name: case and accents aside, numbers by value", "[app]")
{
    MemoryFacade facade;
    auto* themes = facade.library_show().themes();
    const QString output = QStringLiteral("Main");
    const QString kind = QStringLiteral("song");
    const QStringList made{QStringLiteral("Zion"), QStringLiteral("Theme 10"), QStringLiteral("Theme 2"),
                           QStringLiteral("\u00c9clat"), QStringLiteral("alpha")};
    for (const auto& name : made) {
        REQUIRE_FALSE(themes->create(output, kind, name).contains(QStringLiteral("error")));
    }

    CHECK(values_of(themes->list(output, kind), "name")
          == QStringList{QStringLiteral("alpha"), QStringLiteral("Base"), QStringLiteral("\u00c9clat"),
                         QStringLiteral("Theme 2"), QStringLiteral("Theme 10"), QStringLiteral("Zion")});
}

TEST_CASE("A theme made and edited through the controller reads back, and moves the library's revision",
          "[app]")
{
    MemoryFacade facade;
    auto* themes = facade.library_show().themes();

    const auto texts = themes->list(QStringLiteral("Main"), QStringLiteral("song"));
    const auto bgs = themes->list(QStringLiteral("Main"), QStringLiteral("bg"));
    REQUIRE(texts.size() >= 1);
    REQUIRE(bgs.size() >= 1);
    // A list names its themes without their designs; one theme's row is the
    // same, and theme_map has the design.
    const auto first = texts.front().toMap();
    CHECK_FALSE(first.contains(QStringLiteral("style")));
    const QString first_id = first.value(QStringLiteral("id")).toString();
    CHECK(themes->themeRow(QStringLiteral("Main"), QStringLiteral("song"), first_id) == first);
    CHECK(themes->themeRow(QStringLiteral("Main"), QStringLiteral("song"), QStringLiteral("no-such-theme"))
              .isEmpty());
    CHECK(themes->theme_map(QStringLiteral("Main"), QStringLiteral("song"), first_id)
              .contains(QStringLiteral("style")));

    const int lib_rev0 = themes->libraryRevision();

    const auto created =
        themes->create(QStringLiteral("Main"), QStringLiteral("song"), QStringLiteral("Stage"));
    REQUIRE_FALSE(created.contains(QStringLiteral("error")));
    const auto tid = created.value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(tid.isEmpty());
    REQUIRE(themes->libraryRevision() > lib_rev0);

    auto style = seventhslide::app::to_json(created.value(QStringLiteral("style")));
    style["follow_lines"] = 3;
    style["show_title_slides"] = false;
    const int lib_rev1 = themes->libraryRevision();
    const QString err = themes->update_theme(QStringLiteral("Main"), QStringLiteral("song"), tid,
                                             QStringLiteral("Stage Bold"), style, QStringLiteral("foldback"));
    REQUIRE(err.isEmpty());
    REQUIRE(themes->libraryRevision() > lib_rev1);

    const auto loaded = themes->theme_map(QStringLiteral("Main"), QStringLiteral("song"), tid);
    REQUIRE(loaded.value(QStringLiteral("name")).toString() == QStringLiteral("Stage Bold"));
    REQUIRE(loaded.value(QStringLiteral("style"))
                .toMap()
                .value(QStringLiteral("follow_lines"))
                .toInt()
            == 3);
    CHECK_FALSE(loaded.value(QStringLiteral("style"))
                    .toMap()
                    .value(QStringLiteral("show_title_slides"), true)
                    .toBool());
}

// The QML asks which choices a theme map and a gallery card offer: they are
// the same rules the stored picks are read by.
TEST_CASE("ThemeController offers each scope's theme choices", "[app][theme_map]")
{
    MemoryFacade facade;
    auto* themes = facade.library_show().themes();

    const auto names = [](const QVariantList& groups) {
        QStringList out;
        for (const auto& group : groups) {
            for (const auto& slot : group.toMap().value(QStringLiteral("slots")).toList()) {
                const auto map = slot.toMap();
                out << map.value(QStringLiteral("category")).toString() + QLatin1Char('.')
                           + map.value(QStringLiteral("field")).toString() + QLatin1Char('@')
                           + map.value(QStringLiteral("kind")).toString();
            }
        }
        return out;
    };
    const auto service = themes->pickSlots(QStringLiteral("service"));
    REQUIRE(service.size() == 3);
    CHECK(names(service)
          == QStringList{QStringLiteral("song.theme@song"), QStringLiteral("song.bg@bg"),
                         QStringLiteral("bible.theme@bible"), QStringLiteral("bible.bg@bg"),
                         QStringLiteral("media.theme@media")});
    CHECK(service.at(2).toMap().value(QStringLiteral("slots")).toList().front().toMap()
              .value(QStringLiteral("label")) == QStringLiteral("Theme"));
    CHECK(names(themes->pickSlots(QStringLiteral("song")))
          == QStringList{QStringLiteral("song.theme@song"), QStringLiteral("song.bg@bg")});
    CHECK(names(themes->pickSlots(QStringLiteral("video")))
          == QStringList{QStringLiteral("media.theme@media")});
    CHECK(names(themes->pickSlots(QStringLiteral("divider")))
          == QStringList{QStringLiteral("song.bg@bg")});
    CHECK(themes->pickSlots(QStringLiteral("freeform")).isEmpty());
    CHECK(themes->pickSlots(QStringLiteral("nonsense")).isEmpty());

    const auto categories = [themes](const QString& kind) {
        return values_of(themes->defaultSlots(kind), "category");
    };
    // A text theme can be its own category's default; a background any that
    // takes one.
    CHECK(categories(QStringLiteral("song")) == QStringList{QStringLiteral("song")});
    CHECK(categories(QStringLiteral("bible")) == QStringList{QStringLiteral("bible")});
    CHECK(categories(QStringLiteral("media")) == QStringList{QStringLiteral("media")});
    CHECK(themes->defaultSlots(QStringLiteral("text")).isEmpty());
    CHECK(categories(QStringLiteral("bg")) == QStringList{QStringLiteral("song"), QStringLiteral("bible")});
}

TEST_CASE("A theme list gives each theme's tags by the tag rule, however they are stored",
          "[app][theme]")
{
    MemoryFacade facade;
    auto main = make_main();
    main.song_themes = {{.id = "t1", .name = "Evening", .tags = {" Live", "live", "", "STAGE"}}};
    facade.set_outputs({main});

    const auto themes =
        facade.library_show().themes()->list(QStringLiteral("Main"), QStringLiteral("song"));
    REQUIRE(themes.size() == 1);
    CHECK(themes.front().toMap().value(QStringLiteral("tags")).toStringList()
          == QStringList{QStringLiteral("live"), QStringLiteral("stage")});
}

TEST_CASE("An edited background theme shows in its next preview", "[app]")
{
    MemoryFacade facade;
    auto* themes = facade.library_show().themes();

    const auto tid = make_bg(facade, "Cached", "#112233");

    const QString id = QStringLiteral("theme/Main/bg/") + tid + QStringLiteral("?r=0");
    const QSize size(160, 90);
    const QImage first = finish_preview(themes->prepare_preview(id, size));
    REQUIRE_FALSE(first.isNull());
    // The fill alone: Freeform's editor lays it under a slide's own objects.
    CHECK(first == seventhslide::test::solid_image(size, QColor(QStringLiteral("#112233")), first.format()));

    const auto stored = themes->theme_map(QStringLiteral("Main"), QStringLiteral("bg"), tid);
    auto style = seventhslide::app::to_json(stored.value(QStringLiteral("style")));
    style["background_color"] = "#ff00aa";
    REQUIRE(themes->update_theme(QStringLiteral("Main"), QStringLiteral("bg"), tid,
                                 QStringLiteral("Cached"), style, QString())
                .isEmpty());

    const QImage after = finish_preview(themes->prepare_preview(
        QStringLiteral("theme/Main/bg/") + tid + QStringLiteral("?r=1"), size));
    REQUIRE_FALSE(after.isNull());
    REQUIRE(after.size() == first.size());
    CHECK(after.pixelColor(80, 45) == QColor(QStringLiteral("#ff00aa")));
}

TEST_CASE("A background theme's video shows as a still in its thumb and in the editor", "[app][theme]")
{
    MediaFacade facade;
    auto* themes = facade.library_show().themes();
    seventhslide::test::copy_video("solid_3366cc_64x36.mp4",
                                   facade.media_root() / "theme_backgrounds" / "loop.mp4");
    const auto tid = make_bg(facade, "Loop", "#000000");
    REQUIRE(themes->update_theme(QStringLiteral("Main"), QStringLiteral("bg"), tid, QStringLiteral("Loop"),
                                 {{"background_type", "video"},
                                  {"background_video", "/static/theme_backgrounds/loop.mp4"}},
                                 QString())
                .isEmpty());
    const auto shown = [&](const QString& id) {
        const QImage img = finish_preview(themes->prepare_preview(id, QSize(160, 90)));
        REQUIRE_FALSE(img.isNull());
        return img.pixel(80, 45);
    };
    CHECK(seventhslide::test::nearly_rgb(shown(QStringLiteral("theme/Main/bg/") + tid), 0x33, 0x66, 0xcc, 8));
    REQUIRE(facade.slideEdit()->openTheme(nullptr, QStringLiteral("Main"), QStringLiteral("bg"), tid));
    CHECK(seventhslide::test::nearly_rgb(shown(QStringLiteral("draft")), 0x33, 0x66, 0xcc, 8));
}

TEST_CASE("ThemeController writes the URL of each theme picture it paints", "[app][theme]")
{
    MemoryFacade facade;
    auto* themes = facade.library_show().themes();
    const auto created =
        themes->create(QStringLiteral("Main"), QStringLiteral("bg"), QStringLiteral("Named"));
    const QString tid = created.value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(tid.isEmpty());
    const QString prefix = QStringLiteral("image://themethumb/");
    const QString show = QStringLiteral("&show=library");
    const QString rev = QString::number(themes->libraryRevision());

    const QString thumb = themes->themeThumbUrl(QStringLiteral("Main"), QStringLiteral("bg"), tid);
    CHECK(thumb == prefix + QStringLiteral("theme/Main/bg/") + tid + QStringLiteral("?r=") + rev + show);
    CHECK_FALSE(finish_preview(themes->prepare_preview(thumb.mid(prefix.size()), QSize(160, 90)))
                    .isNull());
    CHECK(themes->themeThumbUrl(QStringLiteral("Main Hall/2"), QStringLiteral("bg"), tid)
              .startsWith(prefix + QStringLiteral("theme/Main%20Hall%2F2/bg/")));
    CHECK(themes->themeThumbUrl({}, QStringLiteral("bg"), tid).isEmpty());
    CHECK(themes->themeThumbUrl(QStringLiteral("Main"), QStringLiteral("bg"), {}).isEmpty());

    const QString stage = QStringLiteral("image://themepreview/");
    CHECK(themes->draftUrl()
          == stage + QStringLiteral("draft?r=") + QString::number(themes->draftRevision()) + show);
    CHECK(themes->draftUrl(0, QStringLiteral("lifted"))
          == stage + QStringLiteral("draft?layer=lifted&r=") + QString::number(themes->liftRevision())
                 + show);

    CHECK(themes->gridUrl() == stage + QStringLiteral("grid"));
}

// The song editor's Changes cards: each theme change as the outputs will
// play it, its Previous and Above settled, painted as the output shows it.
TEST_CASE("ThemeController shows each theme change of a song as it plays", "[app][theme_map]")
{
    MemoryFacade facade;
    auto* themes = facade.library_show().themes();
    const QString main = QStringLiteral("Main");
    const QString main_id = QString::fromStdString(facade.library_show().session().outputs().front().id);

    const auto make_text = [&](const char* name) {
        const auto made = themes->create(main, QStringLiteral("song"), QString::fromUtf8(name));
        REQUIRE_FALSE(made.contains(QStringLiteral("error")));
        return made.value(QStringLiteral("id")).toString();
    };
    const QString red = make_bg(facade, "Red", "#ff0000");
    const QString blue = make_bg(facade, "Blue", "#0000ff");
    const QString hymn = make_text("Hymn");
    const QString large = make_text("Large");
    REQUIRE(themes->setDefault(main, QStringLiteral("song"), QStringLiteral("bg"), red).isEmpty());

    const auto chip = [&](const QVariantMap& picks) {
        return QVariantMap{{main_id, QVariantMap{{QStringLiteral("song"), picks}}}};
    };
    const QVariantMap chips{
        {QStringLiteral("TH1"), chip({{QStringLiteral("theme"), hymn}, {QStringLiteral("bg"), blue}})},
        // Its background is the change before's (Previous).
        {QStringLiteral("TH2"), chip({{QStringLiteral("theme"), large}})},
        // Its text the change before's, its background the next tier's (Above).
        {QStringLiteral("TH3"), chip({{QStringLiteral("bg"),
                                       QString::fromUtf8(seventhslide::theme::k_inherit_above)}})},
    };
    const QStringList order{QStringLiteral("V1"), QStringLiteral("TH1"), QStringLiteral("V1"),
                            QStringLiteral("TH2"), QStringLiteral("C1"), QStringLiteral("TH3"),
                            QStringLiteral("C1")};
    const QStringList looks = themes->songChangeLooks(main, chips, order);
    REQUIRE(looks.size() == 3);
    const auto ids = [](const QString& look) {
        const QUrlQuery query{QUrl(look)};
        return std::pair{query.queryItemValue(QStringLiteral("theme")),
                         query.queryItemValue(QStringLiteral("bg"))};
    };
    CHECK(ids(looks.at(0)) == std::pair{hymn, blue});
    CHECK(ids(looks.at(1)) == std::pair{large, blue});
    CHECK(ids(looks.at(2)) == std::pair{large, red});

    // Painted as the output shows it: the background's fill, no checkerboard.
    const QString prefix = QStringLiteral("image://themethumb/");
    const auto corner = [&](int i) {
        const QString& url = looks.at(i);
        REQUIRE(url.startsWith(prefix + QStringLiteral("look/Main/song?")));
        const QImage img = finish_preview(
            themes->prepare_preview(url.mid(prefix.size()), QSize(160, 90)));
        REQUIRE(img.size() == QSize(160, 90));
        return QColor(img.pixel(1, 1));
    };
    CHECK(corner(0) == QColor(Qt::blue));
    CHECK(corner(2) == QColor(Qt::red));

    // A change picking nothing at all takes the stock design on the default fill.
    const QStringList bare = themes->songChangeLooks(
        main, {}, {QStringLiteral("TH1"), QStringLiteral("V1")});
    REQUIRE(bare.size() == 1);
    CHECK(ids(bare.at(0)).second == red);
    // With no background anywhere, the output's default fill, opaque: the
    // same picture painted now and loaded from the disk cache's JPEG.
    const QImage unfilled =
        finish_preview(
            themes->prepare_preview(QStringLiteral("look/Main/song?theme=&bg=&r=1"), QSize(160, 90)));
    REQUIRE(unfilled.size() == QSize(160, 90));
    CHECK(unfilled.pixelColor(1, 1) == QColor(Qt::black));

    // Ten and more are all there, in order, a chip with nothing after it too.
    QStringList many;
    for (int n = 1; n <= 12; ++n)
        many << QStringLiteral("TH%1").arg(n);
    CHECK(themes->songChangeLooks(main, chips, many).size() == 12);

    CHECK(themes->songChangeLooks(main, chips, {QStringLiteral("V1")}).isEmpty());
    CHECK(themes->songChangeLooks(QStringLiteral("Nowhere"), chips, order).isEmpty());
}

TEST_CASE("SessionFacade text theme preview ignores partner background", "[app]")
{
    MemoryFacade facade;
    auto* themes = facade.library_show().themes();

    const auto bg_id = make_bg(facade, "Magenta", "#ff00aa");
    REQUIRE(themes->setDefault(QStringLiteral("Main"), QStringLiteral("song"), QStringLiteral("bg"), bg_id)
                .isEmpty());

    const auto text_created =
        themes->create(QStringLiteral("Main"), QStringLiteral("song"), QStringLiteral("Lyrics"));
    REQUIRE_FALSE(text_created.contains(QStringLiteral("error")));
    const auto text_id = text_created.value(QStringLiteral("id")).toString();

    const QSize size(160, 90);
    const QImage thumb = finish_preview(themes->prepare_preview(
        QStringLiteral("theme/Main/song/") + text_id + QStringLiteral("?r=0"), size));
    REQUIRE_FALSE(thumb.isNull());
    REQUIRE(thumb.size() == size);

    QImage grid(size, QImage::Format_ARGB32_Premultiplied);
    {
        QPainter p(&grid);
        seventhslide::render::paint_transparency_checkerboard(
            p, QRectF(0, 0, size.width(), size.height()));
    }
    REQUIRE(thumb.pixel(0, 0) == grid.pixel(0, 0));
    REQUIRE(thumb.pixel(8, 0) == grid.pixel(8, 0));
    REQUIRE(thumb.pixel(0, 0) != thumb.pixel(8, 0));

    auto design = seventhslide::theme::default_elements();
    auto& lyrics = seventhslide::test::element_in(design.song, "te_lyrics").object;
    lyrics.font_size = 40;
    lyrics.z = 10;
    const nlohmann::json draft_style = {{"elements", design.to_json()}};
    themes->update_draft_preview(QStringLiteral("Main"), QStringLiteral("song"), QStringLiteral("song"),
                                 draft_style);
    const QImage draft = finish_preview(themes->prepare_preview(QStringLiteral("draft"), size));
    REQUIRE_FALSE(draft.isNull());
    // A song theme shows its own contexts only: another kind's, or none, is
    // the song design, which is up already.
    const int drawn = themes->draftRevision();
    for (const auto& context : {QStringLiteral("bible"), QString()}) {
        themes->update_draft_preview(QStringLiteral("Main"), QStringLiteral("song"), context, draft_style);
        CHECK(themes->draftRevision() == drawn);
    }
    // Designer stage paints the checkerboard in QML at display size.
    REQUIRE(qAlpha(draft.pixel(0, 0)) == 0);
    REQUIRE(qAlpha(draft.pixel(8, 0)) == 0);

    // The sample lyrics are in the frame the stage paints, at the draft's
    // type, and painted into it: the stage draws no words of its own.
    const auto& frame = themes->draft_frame();
    REQUIRE(frame.text.has_value());
    REQUIRE(frame.text->box.font_size == 40);
    REQUIRE(frame.text->z == 10);
    REQUIRE(seventhslide::model::plain_text(frame.text->lines.at(0).runs).find("heavens")
            != std::string::npos);
    const auto& box = frame.text->box;
    const QImage stage =
        finish_preview(themes->prepare_preview(QStringLiteral("draft"), QSize(960, 540)));
    CHECK(seventhslide::test::count_pixels_in(
              stage, QRect(box.x / 2, box.y / 2, box.width / 2, box.height / 2),
              [](QRgb px) { return qAlpha(px) > 100; })
          > 0);

    for (const auto& [kind, mode] : {std::pair{"bible", seventhslide::scene::SceneMode::Bible},
                                     std::pair{"media", seventhslide::scene::SceneMode::Image}}) {
        themes->update_draft_preview(QStringLiteral("Main"), QString::fromLatin1(kind), {}, {});
        CHECK(themes->draft_frame().mode == mode);
    }
}

TEST_CASE("SessionFacade theme preview grid uses a fixed cell size", "[app]")
{
    SessionFacade facade;
    const QSize size(160, 90);
    const QImage grid = finish_preview(
        facade.library_show().themes()->prepare_preview(QStringLiteral("grid"), size));
    REQUIRE_FALSE(grid.isNull());
    REQUIRE(grid.size() == size);

    QImage expected(size, QImage::Format_ARGB32_Premultiplied);
    {
        QPainter p(&expected);
        seventhslide::render::paint_transparency_checkerboard(
            p, QRectF(0, 0, size.width(), size.height()), 24);
    }
    CHECK(grid == expected);
    // Not at the size the painter picks for a picture this small.
    CHECK(grid.pixel(8, 0) == grid.pixel(0, 0));
}

TEST_CASE("apply_text_edit_line_height uses CSS pixel line boxes", "[app][text]")
{
    QFont face;
    face.setPixelSize(48);

    QTextDocument doc;
    doc.setDefaultFont(face);
    doc.setHtml(QStringLiteral("<p><span style=\"font-size:48px\">Hello<br/>World</span></p>"));
    REQUIRE(doc.begin().blockFormat().topMargin() > 0.0);

    seventhslide::app::apply_text_edit_line_height(&doc, 1.15, 48.0);
    REQUIRE(doc.documentMargin() == Catch::Approx(0.0));
    const auto fmt = doc.begin().blockFormat();
    REQUIRE(fmt.lineHeightType() == QTextBlockFormat::FixedHeight);
    REQUIRE(fmt.lineHeight()
            == Catch::Approx(seventhslide::layout::css_line_height_px(48.0, 1.15)));
    REQUIRE(fmt.topMargin() == Catch::Approx(0.0));
    REQUIRE(fmt.bottomMargin() == Catch::Approx(0.0));

    QTextDocument mixed;
    mixed.setDefaultFont(face);
    mixed.setHtml(QStringLiteral(
        "<div><span style=\"font-size:48px\">Active</span></div>"
        "<div><span style=\"font-size:32px\">Upcoming</span></div>"));
    seventhslide::app::apply_text_edit_line_height(&mixed, 1.15, 48.0);
    REQUIRE(mixed.begin().blockFormat().lineHeight()
            == Catch::Approx(seventhslide::layout::css_line_height_px(48.0, 1.15)));
    REQUIRE(mixed.begin().next().blockFormat().lineHeight()
            == Catch::Approx(seventhslide::layout::css_line_height_px(32.0, 1.15)));
}

// A theme and a Freeform deck are kept on their output's canvas; the designer
// edits what is stored. When the output changes canvas, both are carried over
// once, with the outputs, and the result says so.
TEST_CASE("Changing an output's canvas carries its themes and Freeform decks over once",
          "[app][theme][freeform][canvas]")
{
    MemoryFacade facade;
    auto* themes = facade.library_show().themes();
    const QString main = QStringLiteral("Main");
    const QString text = QStringLiteral("song");
    const auto& output = facade.library_show().session().outputs().at(0);
    const std::string output_id = output.id;
    const auto tid = QString::fromStdString(output.song_themes.at(0).id);

    const auto lyrics_of = [](const QVariantMap& theme) {
        const auto style = seventhslide::app::to_json(theme.value(QStringLiteral("style")));
        for (const auto& el : style.at("elements").at("song")) {
            if (el.value("binding", "") == "lyrics") {
                return el;
            }
        }
        return nlohmann::json::object();
    };
    const auto stored_canvas = [&facade, &tid] {
        for (const auto& t : facade.library_show().session().outputs().at(0).song_themes) {
            if (t.id == tid.toStdString()) {
                return seventhslide::theme::ElementSet::from_json(t.style.at("elements")).canvas;
            }
        }
        return seventhslide::geom::CanvasSize{};
    };

    // A Freeform item with a deck on Main: a text box and a square.
    auto doc = seventhslide::freeform::make_document("Deck", {output_id});
    auto box = placed<Object>(ObjectType::Text, 320, 340, 1280, 400, "o_text");
    box.font_size = 48;
    doc.decks[0].slides[0].objects = {
        box, placed<Object>(ObjectType::Shape, 760, 340, 400, 400, "o_square")};
    const qint64 item = facade.freeformLibrary()->createFreeform(QStringLiteral("Deck"));
    REQUIRE(item >= 0);
    REQUIRE(facade.freeformLibrary()->commit_freeform_document(item, doc).isEmpty());
    const auto stored_deck = [&facade, item, &output_id] {
        auto loaded = facade.freeformLibrary()->load_freeform_document(item);
        REQUIRE(loaded.has_value());
        const auto* d = seventhslide::freeform::find_deck(*loaded, output_id);
        REQUIRE(d != nullptr);
        return *d;
    };

    // The designer is handed the stored design, as is.
    auto lyrics = lyrics_of(themes->theme_map(main, text, tid));
    REQUIRE(lyrics.at("x").get<double>() == Catch::Approx(320));
    REQUIRE(lyrics.at("font_size") == 48);

    QSignalSpy fitted(facade.library_show().outputSettings(),
                      &seventhslide::app::OutputSettingsController::canvasFitted);
    const auto resize = [&](int w, int h) {
        const auto result = facade.library_show().outputSettings()->updateOutputSettings(
            main, {{QStringLiteral("name"), main},
                   {QStringLiteral("canvasWidth"), w},
                   {QStringLiteral("canvasHeight"), h}});
        REQUIRE(result.value(QStringLiteral("error")).toString().isEmpty());
        return result.value(QStringLiteral("fitted")).toString();
    };

    // On its side: the theme and the deck are carried over, and said so.
    CHECK(resize(1080, 1920)
          == QStringLiteral("3 themes and 1 Freeform item were fitted to 1080 × 1920"));
    CHECK(fitted.count() == 1);
    REQUIRE(stored_canvas() == seventhslide::geom::CanvasSize{1080, 1920});
    lyrics = lyrics_of(themes->theme_map(main, text, tid));
    CHECK(lyrics.at("x").get<double>() == Catch::Approx(180));
    CHECK(lyrics.at("w").get<double>() == Catch::Approx(720));
    CHECK(lyrics.at("font_size") == 48);
    auto on_side = stored_deck();
    REQUIRE(on_side.canvas == seventhslide::geom::CanvasSize{1080, 1920});
    CHECK(on_side.slides[0].objects[0].x == Catch::Approx(180));
    CHECK(on_side.slides[0].objects[0].font_size == 48);
    CHECK(on_side.slides[0].objects[1].w == Catch::Approx(400));
    CHECK(on_side.slides[0].objects[1].h == Catch::Approx(400));

    // Saving what the designer shows keeps it there.
    const auto theme = themes->theme_map(main, text, tid);
    REQUIRE(themes->update_theme(main, text, tid, theme.value(QStringLiteral("name")).toString(),
                                 seventhslide::app::to_json(theme.value(QStringLiteral("style"))), QString())
                .isEmpty());
    REQUIRE(stored_canvas() == seventhslide::geom::CanvasSize{1080, 1920});
    CHECK(lyrics_of(themes->theme_map(main, text, tid)).at("font_size") == 48);

    // And back: the originals, within a pixel.
    CHECK(resize(1920, 1080)
          == QStringLiteral("3 themes and 1 Freeform item were fitted to 1920 × 1080"));
    lyrics = lyrics_of(themes->theme_map(main, text, tid));
    CHECK(lyrics.at("x").get<double>() == Catch::Approx(320).margin(1));
    CHECK(lyrics.at("w").get<double>() == Catch::Approx(1280).margin(1));
    CHECK(lyrics.at("font_size") == 48);
    auto back = stored_deck();
    REQUIRE(back.canvas == seventhslide::geom::CanvasSize{1920, 1080});
    CHECK(back.slides[0].objects[0].x == Catch::Approx(320).margin(1));
    CHECK(back.slides[0].objects[1].x == Catch::Approx(760).margin(1));
    CHECK(back.slides[0].objects[1].y == Catch::Approx(340).margin(1));
    CHECK(back.slides[0].objects[1].w == Catch::Approx(400).margin(1));

    // Twice the size: everything doubled.
    add_library_freeform(facade, "Second", 1);
    CHECK(resize(3840, 2160)
          == QStringLiteral("3 themes and 2 Freeform items were fitted to 3840 × 2160"));
    lyrics = lyrics_of(themes->theme_map(main, text, tid));
    CHECK(lyrics.at("x").get<double>() == Catch::Approx(640));
    CHECK(lyrics.at("font_size") == 96);
    CHECK(stored_deck().slides[0].objects[0].font_size == 96);

    // A rename alone moves nothing and says nothing.
    const auto renamed = facade.library_show().outputSettings()->updateOutputSettings(
        main, {{QStringLiteral("name"), QStringLiteral("Hall")}});
    CHECK(renamed.value(QStringLiteral("name")).toString() == QStringLiteral("Hall"));
    CHECK_FALSE(renamed.contains(QStringLiteral("fitted")));
    CHECK(fitted.count() == 3);
}

TEST_CASE("An output change that cannot be saved leaves the output, its themes and its decks as they were",
          "[app][theme][freeform][canvas]")
{
    MemoryFacade facade;
    const QString main = QStringLiteral("Main");
    const std::string output_id = facade.library_show().session().outputs().at(0).id;
    auto doc = seventhslide::freeform::make_document("Deck", {output_id});
    doc.decks[0].slides[0].objects = {
        placed<Object>(ObjectType::Shape, 760, 0, 400, 400, "o_square")};
    const qint64 item = facade.freeformLibrary()->createFreeform(QStringLiteral("Deck"));
    REQUIRE(item >= 0);
    REQUIRE(facade.freeformLibrary()->commit_freeform_document(item, doc).isEmpty());
    const auto stored_deck = [&] {
        auto loaded = facade.freeformLibrary()->load_freeform_document(item);
        REQUIRE(loaded.has_value());
        return *seventhslide::freeform::find_deck(*loaded, output_id);
    };
    const auto outputs_now = [&] {
        nlohmann::json all = nlohmann::json::array();
        for (const auto& oc : facade.library_show().session().outputs()) {
            all.push_back(oc.to_persist_dict());
        }
        return all;
    };
    const auto outputs_before = outputs_now();
    const auto deck_before = stored_deck();

    // The library will not take the outputs (the disk is full).
    for (const auto* change : {"INSERT", "UPDATE"}) {
        facade.open_library().database()->exec(std::string("CREATE TEMP TRIGGER refuse_") + change + " BEFORE " + change
                                               + " ON outputs BEGIN SELECT RAISE(ABORT, 'the disk is full'); END");
    }
    const auto result = facade.library_show().outputSettings()->updateOutputSettings(
        main, {{QStringLiteral("name"), QStringLiteral("Hall")},
               {QStringLiteral("canvasWidth"), 1080},
               {QStringLiteral("canvasHeight"), 1920}});
    CHECK_FALSE(result.value(QStringLiteral("error")).toString().isEmpty());
    CHECK(outputs_now() == outputs_before);
    CHECK(stored_deck() == deck_before);
}

TEST_CASE("Theme designer selection signals only while a theme is open", "[app][theme][editor]")
{
    MemoryFacade facade;
    facade.set_outputs({make_main()});
    auto* te = facade.slideEdit();
    auto* objects = te->objects();
    QSignalSpy doc(te, &seventhslide::app::SlideEditSession::documentChanged);
    QSignalSpy sel(objects, &seventhslide::app::SlideObjectsSession::selectionChanged);
    const auto signals_since = [&]() {
        const auto out = std::pair{static_cast<int>(doc.count()), static_cast<int>(sel.count())};
        doc.clear();
        sel.clear();
        return out;
    };

    // Closed: nothing to select, and nothing announced.
    REQUIRE_FALSE(te->active());
    objects->selectObject(QStringLiteral("x"));
    objects->selectIds({QStringLiteral("x")});
    objects->selectAll();
    objects->clearSelection();
    CHECK(signals_since() == std::pair{0, 0});

    open_text_theme(facade);
    const QString id = insert_text(*objects);
    signals_since();

    objects->clearSelection();
    CHECK(signals_since() == std::pair{0, 1});
    CHECK(objects->selectedIds().isEmpty());
    objects->selectIds({id});
    CHECK(signals_since() == std::pair{0, 1});
    CHECK(objects->selectedIds() == QStringList{id});
    // A context change swaps the element list too.
    te->setContext(QStringLiteral("titles"));
    CHECK(signals_since() == std::pair{1, 1});
}

TEST_CASE("An arrange choice outside its enum is refused", "[app][theme][editor]")
{
    MemoryFacade facade;
    facade.set_outputs({make_main()});
    // What QML could pass as a bare number.
    const auto align = static_cast<CanvasAlignQml::Align>(99);
    const auto dist = static_cast<CanvasDistributeQml::Distribute>(99);
    const auto axis = static_cast<CanvasFlipQml::Axis>(99);
    const auto order = static_cast<CanvasOrderQml::Order>(99);
    using seventhslide::app::SlideObjectsSession;
    const QStringList expected{SlideObjectsSession::tr("That is not a way to align objects."),
                               SlideObjectsSession::tr("That is not a way to space objects out."),
                               SlideObjectsSession::tr("That is not a way to flip an object."),
                               SlideObjectsSession::tr("That is not a way to order objects.")};
    open_text_theme(facade);
    auto* objects = facade.slideEdit()->objects();
    CHECK(QStringList{objects->align(align), objects->distribute(dist), objects->flip(axis),
                      objects->reorderSelected(order)}
          == expected);
}

TEST_CASE("A text theme's elements copy and paste through the same canvas commands",
          "[app][theme][clipboard]")
{
    MemoryFacade facade;
    facade.set_outputs({make_main()});
    auto* edit = facade.slideEdit();
    auto* objects = edit->objects();
    open_text_theme(facade);
    const auto had = objects->canvasObjects().size();
    REQUIRE(objects->insert(QStringLiteral("text")).isEmpty());
    REQUIRE(objects->canvasObjects().size() == had + 1);
    QSignalSpy clips(objects, &seventhslide::app::SlideObjectsSession::clipboardChanged);
    REQUIRE(objects->copySelected().isEmpty());
    CHECK(clips.size() == 1);
    REQUIRE(objects->canPaste());
    REQUIRE(objects->paste().isEmpty());
    CHECK(objects->canvasObjects().size() == had + 2);
    CHECK(objects->selectedIds().size() == 1);
    CHECK(edit->dirty());
    REQUIRE(edit->undo().isEmpty());
    CHECK(objects->canvasObjects().size() == had + 1);
    CHECK(edit->active());
    edit->cancel();
    CHECK_FALSE(edit->active());
    CHECK_FALSE(edit->dirty());

    // The theme's clipboard is not the Freeform editor's.
    REQUIRE(edit->openFreeform(facade.freeformLibrary()->createFreeform(QStringLiteral("Card"))));
    CHECK_FALSE(objects->canPaste());
    CHECK(objects->paste() == QStringLiteral("nothing to paste"));
}

TEST_CASE("The box being typed into stays out of the draft through the edits made meanwhile",
          "[app][theme][paint_order]")
{
    // QML draws the box being typed into over the stage. An edit made while
    // typing (a size, bold) paints the draft again, which must still leave it
    // out, or its words show twice.
    MemoryFacade facade;
    facade.set_outputs({make_main()});
    auto* edit = facade.slideEdit();
    open_text_theme(facade);
    auto* objects = edit->objects();
    const QString id = insert_text(*objects, {{QStringLiteral("binding"), QStringLiteral("static")}});
    REQUIRE(objects->setText(id, QStringLiteral("Welcome"), false, false, false).isEmpty());
    const auto in_draft = [&] {
        for (const auto& so : facade.library_show().themes()->draft_frame().objects) {
            if (QString::fromStdString(so.id) == id) {
                return true;
            }
        }
        return false;
    };
    REQUIRE(in_draft());

    edit->theme()->refreshDraft(id);
    CHECK_FALSE(in_draft());
    REQUIRE(objects->setSelectedProperty(QStringLiteral("font_size"), 50).isEmpty());
    CHECK_FALSE(in_draft());

    // Typing done: the raster paints it again.
    edit->theme()->refreshDraft({});
    CHECK(in_draft());
}

TEST_CASE("A drag on a theme's stage shows the draft as it goes and edits nothing",
          "[app][theme][paint_order]")
{
    MemoryFacade facade;
    facade.set_outputs({make_main()});
    auto* edit = facade.slideEdit();
    open_text_theme(facade);
    auto* objects = edit->objects();
    const QString id = insert_text(*objects, {{QStringLiteral("binding"), QStringLiteral("static")}});
    REQUIRE(objects->setText(id, QStringLiteral("Welcome"), false, false, false).isEmpty());
    const auto at = [&](double x) { return seventhslide::test::geometry(id, x, 300, 400, 200); };
    REQUIRE(objects->setGeometries(at(100)).isEmpty());
    auto* themes = facade.library_show().themes();

    // A move lifts the box out of the draft until it is dropped.
    edit->theme()->liftDraft({id});
    CHECK(themes->draftLifted());
    edit->theme()->dropLift();
    CHECK_FALSE(themes->draftLifted());

    // Any other drag paints the draft where it is going, which ends a lift;
    // the theme is left as it was until the drag lands.
    const auto before = themes->draft_frame();
    const int drawn = themes->draftRevision();
    edit->theme()->liftDraft({id});
    edit->theme()->previewGeometries(at(140));
    CHECK_FALSE(themes->draft_frame() == before);
    CHECK(themes->draftRevision() > drawn);
    CHECK_FALSE(themes->draftLifted());
    edit->theme()->refreshDraft({});
    CHECK(themes->draft_frame() == before);

    // A box reaching past the canvas stays in the draft: painting clips a
    // lifted layer, so the part outside would show only on the drop.
    REQUIRE(objects->setGeometries(at(-50)).isEmpty());
    edit->theme()->liftDraft({id});
    CHECK_FALSE(themes->draftLifted());
}

TEST_CASE("A theme thumb kept on disk is drawn again once a font it names comes, and not for "
          "another font",
          "[app][themes][thumbs][fonts]")
{
    InOwnFolder<DiskFacade> facade;
    REQUIRE_FALSE(facade.media_root().empty());
    facade.fonts()->set_may_reload([] { return true; });
    const std::string wide(seventhslide::test::k_fixture_wide);
    const auto stand_in = facade.previews().fonts().find(wide, false, false);
    REQUIRE(stand_in.has_value());
    REQUIRE(stand_in->source == seventhslide::fonts::FontSource::StandIn);

    auto* themes = facade.library_show().themes();
    // A box of words in a font the library has not got.
    const nlohmann::json style = {
        {"elements",
         {{"canvas", {{"width", 1920}, {"height", 1080}}},
          {"song", nlohmann::json::array({{{"id", "te1"},
                                           {"type", "text"},
                                           {"text", "WIDE"},
                                           {"font_family", wide},
                                           {"font_size", 300},
                                           {"x", 60},
                                           {"y", 90},
                                           {"w", 1800},
                                           {"h", 900}}})}}}};
    const auto created = themes->create(QStringLiteral("Main"), QStringLiteral("song"),
                                        QStringLiteral("Wide"),
                                        seventhslide::app::to_qvariant(style).toMap());
    const QString id = created.value(QStringLiteral("id")).toString();
    REQUIRE_FALSE(id.isEmpty());
    const QString url = QStringLiteral("theme/Main/song/") + id;
    const auto thumb = [&] {
        QImage drawn = seventhslide::app::finish_preview(themes->prepare_preview(url, QSize(320, 180)));
        REQUIRE_FALSE(drawn.isNull());
        return drawn;
    };
    const auto kept = [&] {
        std::size_t count = 0;
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(facade.media_root() / "thumbs" / "themes",
                                                              ec),
             end;
             !ec && it != end; it.increment(ec)) {
            count += it->path().extension() == ".jpg" ? 1 : 0;
        }
        return count;
    };
    seventhslide::app::FontStore store(*facade.open_library().database(), facade.media_root());
    const auto add = [&](const char* file) {
        REQUIRE(store.import_file(seventhslide::test::fixture_font(file)).error.empty());
        facade.fonts()->library_fonts_changed();
    };

    // Drawn in the stand-in, and kept.
    const QImage without = thumb();
    const auto first = kept();
    REQUIRE(first > 0);

    // Another font: read back as it was.
    add("SSFixturePlain-Regular.ttf");
    CHECK(thumb() == without);
    CHECK(kept() == first);

    // Its own: drawn again, in it, and kept beside the other.
    add("SSFixtureWide-Regular.ttf");
    CHECK(thumb() != without);
    CHECK(kept() == first + 1);
}
