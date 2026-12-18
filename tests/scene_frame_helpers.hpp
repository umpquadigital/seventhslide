#pragma once

// Scene frames tests paint: text in a sans family any machine has, and a
// Push of a big word.

#include <seventhslide/layout/background_fill.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <QFontDatabase>
#include <QLatin1StringView>
#include <QSize>
#include <QStringList>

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

/// A ``canvas`` output of a big word over ``background``, changing by a Push:
/// the word scaled with the canvas's height.
[[nodiscard]] inline scene::SharedSceneFrame pushed_frame(const std::string& key,
                                                          const std::string& background,
                                                          QSize canvas = QSize(1920, 1080))
{
    scene::SceneFrame frame;
    frame.mode = scene::SceneMode::Song;
    frame.transition_key = key;
    frame.canvas_width = canvas.width();
    frame.canvas_height = canvas.height();
    frame.background.type = layout::BackgroundType::Color;
    frame.background.color = background;
    frame.content_transition = {.type = model::TransitionType::Push, .duration_ms = 1000};
    scene::SceneTextContent text;
    text.box.width = canvas.width();
    text.box.height = canvas.height();
    text.box.font_family = sans_family();
    text.box.font_size = 400 * canvas.height() / 1080;
    text.box.color = "#ffffff";
    text.box.align = "center";
    text.box.valign = "middle";
    scene::SceneTextLine line;
    line.runs = model::RichLine{model::TextSpan{"WM", {}}};
    text.lines.push_back(std::move(line));
    frame.text = std::move(text);
    return scene::share_frame(frame);
}

}  // namespace seventhslide::test
