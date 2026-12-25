#pragma once

// What tests paint: a sans family any machine has, a frame with nothing on it,
// a line of words, a Push of a big word and a full slide in a shipped font.

#include "scene_object_helpers.hpp"

#include <seventhslide/layout/background_fill.hpp>
#include <seventhslide/layout/overlay_layout.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/scene/scene_frame.hpp>
#include <seventhslide/scene/text_metrics.hpp>

#include <QFontDatabase>
#include <QLatin1StringView>
#include <QSize>
#include <QStringList>

#include <initializer_list>
#include <string>
#include <utility>

namespace seventhslide::test {

/// A sans family this machine has. Naming one it lacks (DejaVu Sans on a Mac)
/// makes Qt search every installed font for an alias the first time it is
/// asked: about 850 ms on macOS, spent on the compositor thread inside the
/// first composite, by which time a wall-clock fade is already over.
[[nodiscard]] inline const std::string& sans_family()
{
    static const std::string family = [] {
        const QStringList installed = QFontDatabase::families();
        for (const char* name : {"DejaVu Sans", "Helvetica", "Arial"}) {
            if (installed.contains(QLatin1StringView(name))) {
                return std::string(name);
            }
        }
        return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family().toStdString();
    }();
    return family;
}

/// A ``w`` x ``h`` canvas with nothing on it, its background all of ``color``:
/// see-through when that is empty.
[[nodiscard]] inline scene::SceneFrame plain_frame(scene::SceneMode mode, int w, int h,
                                                   std::string color = {})
{
    scene::SceneFrame frame;
    frame.mode = mode;
    frame.canvas_width = w;
    frame.canvas_height = h;
    if (!color.empty()) {
        frame.background.type = layout::BackgroundType::Color;
        frame.background.color = std::move(color);
    }
    return frame;
}

/// ``text`` on one line in ``box``.
[[nodiscard]] inline scene::SceneTextContent make_line_box(scene::SceneTextBoxStyle box,
                                                           const std::string& text)
{
    return {.box = std::move(box),
            .lines = {scene::SceneTextLine{.runs = {model::TextSpan{text, {}}}}}};
}

/// A ``canvas`` output of a big word over ``background``, changing by a Push:
/// the word scaled with the canvas's height.
[[nodiscard]] inline scene::SharedSceneFrame pushed_frame(const std::string& background,
                                                          QSize canvas = QSize(1920, 1080))
{
    auto frame = plain_frame(scene::SceneMode::Song, canvas.width(), canvas.height(), background);
    frame.content_transition = {.type = model::TransitionType::Push, .duration_ms = 1000};
    frame.text = make_line_box({.width = canvas.width(),
                                .height = canvas.height(),
                                .font_family = sans_family(),
                                .font_size = 400 * canvas.height() / 1080},
                               "WM");
    return scene::share_frame(frame);
}

/// A full slide the way a live service shows one: a scaled background picture,
/// 84 px ``lyrics`` (inline markup), a 96 px title, a rotated outlined star, a
/// photo and a clock, in Liberation Sans (``ShippedFonts`` has it). Every
/// element is static between slide changes.
[[nodiscard]] inline scene::SceneFrame full_slide(
    layout::ITextMeasurer& measurer,
    std::initializer_list<const char*> lyrics = {"A mighty fortress is our God,",
                                                 "a bulwark never failing;",
                                                 "our helper he amid the flood",
                                                 "of mortal ills prevailing."})
{
    scene::SceneFrame frame;
    frame.mode = scene::SceneMode::Song;
    frame.background.type = layout::BackgroundType::Image;
    frame.background.image = "/static/images/bg.png";

    scene::SceneTextContent text;
    text.box = {100, 160, 1720, 760, "Liberation Sans", 84};
    for (const char* words : lyrics) {
        scene::SceneTextLine line;
        line.runs = model::parse_inline_markup(words);
        text.lines.push_back(line);
    }
    scene::measure_text_content(text, measurer);
    frame.text = text;

    layout::OverlayBox title{{160, 20, 1600, 130}, {.font_size = 96}};
    title.lines.push_back(model::parse_inline_markup("<b>A Mighty Fortress</b>"));
    title.layout = layout::lay_out_overlay(title, measurer);
    frame.overlay.boxes.push_back(title);

    scene::SceneObject star;
    star.z = 1;
    star.object = placed(canvas::ObjectType::Shape, 1560, 760, 300, 300);
    star.object->shape_kind = geom::ShapeKind::Star;
    star.object->rotation = 12;
    star.object->fill.color = "#c81e3c";
    star.object->line.color = "#ffffff";
    star.object->line.width = 8;
    frame.objects.push_back(star);

    scene::SceneObject photo;
    photo.z = 2;
    photo.object = placed(canvas::ObjectType::Image, 60, 760, 450, 300);
    photo.object->filename = "photo.png";
    frame.objects.push_back(photo);

    scene::SceneObject clock;
    clock.z = 3;
    clock.object = placed(canvas::ObjectType::Clock, 1600, 960, 300, 100);
    clock.object->font_family = "Liberation Sans";
    clock.object->font_size = 72;
    frame.objects.push_back(clock);
    return frame;
}

}  // namespace seventhslide::test
