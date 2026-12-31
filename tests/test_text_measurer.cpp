#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "font_fixtures.hpp"
#include "sparse_file_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/fonts/font_file.hpp>
#include <seventhslide/fonts/font_registry.hpp>
#include <seventhslide/layout/box_font.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/layout/qt_font_faces.hpp>
#include <seventhslide/layout/qt_text_measurer.hpp>
#include <seventhslide/layout/text_measurer.hpp>

#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>

#include <array>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using seventhslide::fonts::FontRegistry;
using namespace seventhslide::layout;

TEST_CASE("css_line_height_px is ceil(size * factor)", "[layout][metrics]")
{
    REQUIRE(css_line_height_px(48.0, 1.5) == 72);
    REQUIRE(css_line_height_px(10.0) == 12);
    REQUIRE(css_line_height_px(48.0) == 58);  // ceil(57.6)
    REQUIRE(css_line_height_px(11.0) == 14);  // ceil(13.2)
    REQUIRE(css_line_height_px(0.0) == 1);
    REQUIRE(css_line_height_px(-5.0) == 1);
    REQUIRE(css_line_height_px(40.0, FontStyle{}.line_height) == 48);
}

TEST_CASE("css_line_height_px of a size past any canvas is the most an int holds", "[layout][metrics]")
{
    // A stored font size and line height from another computer: no cast past
    // an int's range.
    CHECK(css_line_height_px(2e9, 3.0) == std::numeric_limits<int>::max());
    CHECK(css_line_height_px(std::numeric_limits<double>::infinity()) == std::numeric_limits<int>::max());
    CHECK(css_line_height_px(std::numeric_limits<double>::quiet_NaN()) == 1);
    CHECK(css_line_height_px(48.0, std::numeric_limits<double>::quiet_NaN()) == 58);
}

TEST_CASE("ApproxTextMeasurer uses half-em char width", "[layout][metrics]")
{
    ApproxTextMeasurer m;
    FontStyle style{.family = "Anything", .size_px = 40.0};
    REQUIRE(m.measure_width("", style) == 0.0);
    REQUIRE(m.measure_width("abcd", style) == Catch::Approx(4 * 20.0));
    // UTF-8 multi-byte: one code point
    REQUIRE(m.measure_width("é", style) == Catch::Approx(20.0));
}

TEST_CASE("ApproxTextMeasurer adds letter-spacing between code points", "[layout][metrics]")
{
    ApproxTextMeasurer m;
    FontStyle style{.family = "Anything", .size_px = 40.0, .letter_spacing = 2.0};
    REQUIRE(m.measure_width("a", style) == Catch::Approx(20.0));
    REQUIRE(m.measure_width("abcd", style) == Catch::Approx(4 * 20.0 + 3 * 2.0));
}

TEST_CASE("QtTextMeasurer measures real fonts", "[layout][metrics]")
{
    seventhslide::test::ensure_qt_application();

    seventhslide::test::ShippedFonts fonts;
    QtTextMeasurer measurer(fonts);

    const std::string family = "Liberation Sans";

    SECTION("each letter by its own width")
    {
        const FontStyle style{.family = family, .size_px = 48.0};
        CHECK(measurer.measure_width("", style) == 0.0);
        // Counted by the letter, as without a font, the two would be alike.
        CHECK(measurer.measure_width("iiii", style) * 2 < measurer.measure_width("WWWW", style));
    }

    SECTION("bold face is at least as wide as regular for typical glyphs")
    {
        FontStyle regular{.family = family, .size_px = 48.0, .bold = false};
        FontStyle bold{.family = family, .size_px = 48.0, .bold = true};
        const double w_reg = measurer.measure_width("Hamburg", regular);
        const double w_bold = measurer.measure_width("Hamburg", bold);
        REQUIRE(w_reg > 0.0);
        REQUIRE(w_bold > w_reg);
    }

    SECTION("a cached width is not reused at another letter spacing")
    {
        FontStyle plain{.family = family, .size_px = 48.0};
        FontStyle tracked = plain;
        tracked.letter_spacing = 20.0;
        const double w_plain = measurer.measure_width("Amazing grace", plain);
        const double w_tracked = measurer.measure_width("Amazing grace", tracked);
        REQUIRE(w_tracked > w_plain + 100.0);
        REQUIRE(measurer.measure_width("Amazing grace", plain) == w_plain);
    }

    SECTION("missing family falls back to approx")
    {
        FontStyle style{
            .family = "DefinitelyNotARealFontFamily_SeventhSlide_XYZ",
            .size_px = 20.0};
        // No fonts at all, not even a stand-in.
        FontRegistry none;
        QtTextMeasurer with_none(none);

        const double w = with_none.measure_width("abcd", style);
        REQUIRE(w == Catch::Approx(4 * 10.0));
    }
}

TEST_CASE("QtFontFaces applies requested weight on the resolved family", "[layout][fonts]")
{
    seventhslide::test::ensure_qt_application();
    using seventhslide::test::k_fixture_plain;
    using seventhslide::test::k_fixture_sans;
    using seventhslide::test::k_fixture_semibold;

    FontRegistry fonts;
    seventhslide::test::use_fixture_fonts(fonts);
    seventhslide::layout::QtFontFaces faces(fonts);

    const auto face = [&](std::string_view family, double size, bool bold) {
        return faces.resolve(
            FontStyle{.family = std::string(family), .size_px = size, .bold = bold});
    };
    const auto width = [](const QFont& font) {
        return QFontMetricsF(font).horizontalAdvance(QLatin1String("Hamburg"));
    };

    const auto regular = face(k_fixture_sans, 72.0, false);
    const auto bold = face(k_fixture_sans, 72.0, true);
    REQUIRE(regular.resolved);
    REQUIRE(bold.resolved);

    const QFontInfo regular_info(regular.font);
    const QFontInfo bold_info(bold.font);
    REQUIRE(regular_info.weight() < static_cast<int>(QFont::DemiBold));
    REQUIRE(bold_info.weight() >= static_cast<int>(QFont::DemiBold));
    REQUIRE_FALSE(bold.needs_synthetic_embolden());

    SECTION("named weight families stay heavier than Regular")
    {
        const auto semi = face(k_fixture_semibold, 48.0, false);
        const auto plain = face(k_fixture_sans, 48.0, false);
        REQUIRE(semi.resolved);
        REQUIRE(plain.resolved);
        const double semi_w = width(semi.font);
        const double reg_w = width(plain.font);
        INFO("semi_w=" << semi_w << " reg_w=" << reg_w
                       << " semi_weight=" << QFontInfo(semi.font).weight()
                       << " reg_weight=" << QFontInfo(plain.font).weight());
        REQUIRE(semi_w > reg_w * 1.02);
    }

    SECTION("Regular-only families still thicken bold in place")
    {
        const auto plain_bold = face(k_fixture_plain, 110.0, true);
        REQUIRE(plain_bold.resolved);
        // No heavier face exists anywhere, so bold is drawn by thickening the
        // Regular outline.
        REQUIRE(plain_bold.needs_synthetic_embolden());
    }
}

TEST_CASE("QtFontFaces adds each font file to Qt once", "[layout][fonts]")
{
    seventhslide::test::ensure_qt_application();
    // How many times Qt holds a file that names ``family``: the ids Qt hands
    // out are its places in a list, so every one is looked at.
    const auto added = [](std::string_view family) {
        const QString name = QString::fromUtf8(family);
        int n = 0;
        for (int id = 0; id < 4096; ++id) {
            n += QFontDatabase::applicationFontFamilies(id).contains(name) ? 1 : 0;
        }
        return n;
    };
    const auto plain = seventhslide::test::k_fixture_plain;
    const int before = added(plain);

    FontRegistry fonts;
    seventhslide::test::use_fixture_fonts(fonts);
    fonts.set_stand_in_family(std::string(plain));
    seventhslide::layout::QtFontFaces faces(fonts);
    // Its one Regular answers for all four styles, and for the families shown
    // in the stand-in.
    CHECK(faces.painted_family(plain) == std::string(plain));
    CHECK(faces.painted_family("No Such Family") == std::string(plain));
    CHECK(faces.painted_family("Nor This One") == std::string(plain));
    CHECK(faces.resolve({.family = std::string(plain), .size_px = 30.0, .bold = true}).resolved);
    CHECK(added(plain) == before + 1);

    faces.clear_cache();
    CHECK(added(plain) == before);
}

TEST_CASE("A library's font file larger than any font is not read", "[layout][fonts]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    const auto font = seventhslide::test::fixture_font("SSFixturePlain-Regular.ttf");
    // A file of its own: Qt may hold one it loaded open.
    const auto large = dir.path / "large.ttf";
    std::filesystem::copy_file(font, large);
    seventhslide::test::lengthen_unstored(
        large, static_cast<std::uint64_t>(seventhslide::fonts::k_max_font_file_bytes) + 1);
    const auto loads = [](const std::filesystem::path& file) {
        auto loaded = seventhslide::layout::QtFontFaces::load_file({.path = file});
        if (loaded.qt_font_id >= 0) {
            QFontDatabase::removeApplicationFont(loaded.qt_font_id);
        }
        return loaded.loaded;
    };
    CHECK(loads(font));
    CHECK_FALSE(loads(large));
}

TEST_CASE("A resolved font is never a copy of the last one", "[layout][fonts]")
{
    // Two threads measuring with one QFont's data would share its font engine.
    seventhslide::test::ensure_qt_application();
    FontRegistry fonts;
    seventhslide::test::use_fixture_fonts(fonts);
    const QtFontFaces faces(fonts);
    for (const double size : {1.0, 2.0, 48.0}) {
        const FontStyle style{.family = std::string(seventhslide::test::k_fixture_sans),
                              .size_px = size, .bold = true, .letter_spacing = 2.0};
        const auto first = faces.resolve(style).font;
        const double width = QFontMetricsF(first).horizontalAdvance(QStringLiteral("Hamburg"));
        const auto second = faces.resolve(style).font;
        CHECK_FALSE(second.isCopyOf(first));
        CHECK(second == first);
        CHECK(second.pixelSize() == static_cast<int>(size));
        CHECK(QFontMetricsF(second).horizontalAdvance(QStringLiteral("Hamburg")) == width);
    }
}

TEST_CASE("Fonts load on several threads while another removes some", "[layout][fonts]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::fonts::FontMatch font{
        .path = seventhslide::test::fixture_font("SSFixturePlain-Regular.ttf")};
    std::array<std::vector<int>, 3> kept;
    {
        std::vector<std::jthread> threads;
        for (auto& ids : kept) {
            threads.emplace_back([&] {
                for (int n = 0; n < 100; ++n) {
                    ids.push_back(QtFontFaces::load_file(font).qt_font_id);
                }
            });
        }
        // Removed on this thread alone: on macOS, removing on another waits for this one.
        for (int n = 0; n < 100; ++n) {
            CHECK(QFontDatabase::removeApplicationFont(QtFontFaces::load_file(font).qt_font_id));
        }
    }
    for (const auto& ids : kept) {
        for (const int id : ids) {
            CHECK(QFontDatabase::removeApplicationFont(id));
        }
    }
}

TEST_CASE("Text never takes a face of the family's name from the system", "[layout][fonts]")
{
    seventhslide::test::ensure_qt_application();
    using seventhslide::test::fixture_font;
    const auto shipped = std::filesystem::path{SEVENTHSLIDE_FIXTURES_DIR}.parent_path()
                         / "third_party" / "fonts" / "Open Sans";
    // The library has only Open Sans Regular. The system, as far as Qt can tell, has
    // the rest of the family, and a family the library has nothing of.
    const auto as_if_installed = [](const std::filesystem::path& file) {
        const int id = QFontDatabase::addApplicationFont(QString::fromStdString(file.string()));
        REQUIRE(id >= 0);
        return id;
    };
    const std::vector<int> installed{
        as_if_installed(shipped / "OpenSans-Bold.ttf"),
        as_if_installed(shipped / "OpenSans-Italic.ttf"),
        as_if_installed(shipped / "OpenSans-BoldItalic.ttf"),
        as_if_installed(fixture_font("SSFixturePlain-Regular.ttf")),
    };
    const auto system_styles = QFontDatabase::styles(QStringLiteral("Open Sans"));
    REQUIRE(system_styles.contains(QStringLiteral("Bold")));
    REQUIRE(system_styles.contains(QStringLiteral("Italic")));

    FontRegistry fonts;
    seventhslide::fonts::FontIndex library;
    library["open sans"] = {{.path = shipped / "OpenSans-Regular.ttf"}};
    fonts.set_library_fonts(library);
    fonts.set_stand_in_family("Open Sans");
    seventhslide::layout::QtFontFaces faces(fonts);
    const auto width = [](const QFont& font) {
        return QFontMetricsF(font).horizontalAdvance(QStringLiteral("Hamburgefonstiv"));
    };
    const auto ink = [](const QFont& font) {
        QImage image(400, 120, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::black);
        QPainter painter(&image);
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.drawText(QPointF(20, 80), QStringLiteral("Hillll"));
        painter.end();
        return image;
    };

    const std::string family = "Open Sans";
    const auto regular = faces.resolve({.family = family, .size_px = 40.0});

    const auto bold = faces.resolve({.family = family, .size_px = 40.0, .bold = true});
    CHECK(bold.resolved);
    CHECK(bold.needs_synthetic_embolden());
    CHECK(bold.font.weight() < QFont::DemiBold);
    CHECK(width(bold.font) == Catch::Approx(width(regular.font)));

    // Slanted from the file it has: Open Sans's own Italic has other widths.
    const auto italic = faces.resolve({.family = family, .size_px = 40.0, .italic = true});
    CHECK(italic.resolved);
    INFO("italic " << width(italic.font) << " regular " << width(regular.font));
    CHECK(width(italic.font) == Catch::Approx(width(regular.font)));
    CHECK(ink(italic.font) != ink(regular.font));

    const auto bold_italic =
        faces.resolve({.family = family, .size_px = 40.0, .bold = true, .italic = true});
    CHECK(width(bold_italic.font) == Catch::Approx(width(regular.font)));

    // A family only the system has is shown in the stand-in, by name.
    const auto other = faces.resolve(
        {.family = std::string(seventhslide::test::k_fixture_plain), .size_px = 40.0});
    CHECK(other.resolved);
    CHECK(other.font.family() == QStringLiteral("Open Sans"));

    faces.clear_cache();
    for (const int id : installed) {
        QFontDatabase::removeApplicationFont(id);
    }
}

TEST_CASE("A line's font is its type over its box's, with the box's spacing", "[layout][fonts]")
{
    seventhslide::canvas::TextBox box;
    box.font_family = "Georgia";
    box.font_size = 40;
    box.bold = true;
    box.line_height = 1.5;
    box.letter_spacing = 2.0;
    const auto plain = seventhslide::layout::make_font_style(box);
    CHECK(plain.family == "Georgia");
    CHECK(plain.size_px == 40.0);
    CHECK(plain.bold);
    CHECK_FALSE(plain.italic);
    CHECK(plain.line_height == 1.5);
    CHECK(plain.letter_spacing == 2.0);

    const seventhslide::canvas::LineType type{
        .family = "Arial", .size = 30, .bold = false, .italic = true};
    const auto typed = seventhslide::layout::make_font_style(box, type);
    CHECK(typed.family == "Arial");
    CHECK(typed.size_px == 30.0);
    CHECK_FALSE(typed.bold);
    CHECK(typed.italic);
    CHECK(typed.line_height == 1.5);
    CHECK(typed.letter_spacing == 2.0);

    // A box with no size still measures at a pixel.
    box.font_size = 0;
    CHECK(seventhslide::layout::make_font_style(box).size_px == 1.0);
}

TEST_CASE("Words are measured in their box's case", "[layout][metrics][case]")
{
    using seventhslide::canvas::TextCase;
    seventhslide::test::ensure_qt_application();
    seventhslide::test::ShippedFonts fonts;
    QtTextMeasurer measurer(fonts);

    const FontStyle typed{.family = "Liberation Sans", .size_px = 48.0};
    FontStyle upper = typed;
    upper.text_case = TextCase::Upper;
    FontStyle lower = typed;
    lower.text_case = TextCase::Lower;

    const double as_typed = measurer.measure_width("A mighty fortress", typed);
    CHECK(measurer.measure_width("A mighty fortress", upper) > as_typed);
    CHECK(measurer.measure_width("A mighty fortress", upper)
          == Catch::Approx(measurer.measure_width("A MIGHTY FORTRESS", typed)));
    CHECK(measurer.measure_width("A MIGHTY FORTRESS", lower)
          == Catch::Approx(measurer.measure_width("a mighty fortress", typed)));

    // A line's font takes its box's case; a chord's never does.
    seventhslide::canvas::TextBox box;
    box.text_case = TextCase::Upper;
    const auto font = seventhslide::layout::make_font_style(box);
    CHECK(font.text_case == TextCase::Upper);
    CHECK(seventhslide::layout::chord_font(font, {}).text_case == TextCase::None);
}
