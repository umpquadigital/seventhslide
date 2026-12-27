#pragma once

// Freeform document checks and builders that only the tests need.

#include "fixture_files.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/freeform/compile.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/editor.hpp>
#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/rich_text.hpp>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

/// The document ``file`` under fixtures/freeform holds, normalized.
[[nodiscard]] inline freeform::Document load_doc(const char* file)
{
    auto doc = freeform::Document::from_json(load_json(fixtures_dir("freeform") / file));
    freeform::normalize(doc);
    return doc;
}

/// A song on "out-main" with ``cues`` (c1, c2, ...) on slides s1, s2, ...:
/// ``line_to_slide`` has the slide of each cue. The first slide has a linked box,
/// t1, 1600 by 900.
[[nodiscard]] inline freeform::Document linked_doc(const std::vector<std::string>& cues,
                                                   std::vector<int> line_to_slide)
{
    REQUIRE(line_to_slide.size() == cues.size());
    auto doc = freeform::make_document("Song", {"out-main"});
    doc.line_control = true;
    for (const auto& text : cues) {
        doc.cues.push_back({.id = "c" + std::to_string(doc.cues.size() + 1), .text = text});
    }
    auto& deck = doc.decks.front();
    deck.slides.clear();
    for (int i = 0; i <= line_to_slide.back(); ++i) {
        deck.slides.emplace_back().id = "s" + std::to_string(i + 1);
    }
    deck.line_to_slide = std::move(line_to_slide);
    freeform::Object box;
    box.id = "t1";
    box.w = 1600;
    box.h = 900;
    box.cue_linked = true;
    deck.slides.front().objects.push_back(std::move(box));
    freeform::normalize(doc);
    return doc;
}

/// The one box on ``slide`` that shows its cues.
[[nodiscard]] inline const freeform::Object& linked_box(const freeform::Slide& slide)
{
    REQUIRE(std::ranges::count(slide.objects, true, &freeform::Object::cue_linked) == 1);
    return *std::ranges::find(slide.objects, true, &freeform::Object::cue_linked);
}

/// What the linked box on ``deck``'s slide ``slide_index`` paints.
[[nodiscard]] inline layout::OverlayBox compiled_box(const freeform::Document& doc,
                                                     const freeform::Deck& deck, int slide_index,
                                                     layout::ITextMeasurer& measurer)
{
    const auto& box = linked_box(deck.slides.at(static_cast<std::size_t>(slide_index)));
    return freeform::compile_text_object(doc, deck, slide_index, box, {}, measurer);
}

/// Each of ``lines`` without its styling, any chords it shows included.
[[nodiscard]] inline std::vector<std::string> plain_lines(const std::vector<model::RichLine>& lines)
{
    std::vector<std::string> out;
    for (const auto& line : lines) {
        out.push_back(model::plain_text(line));
    }
    return out;
}

[[nodiscard]] inline std::vector<std::string> plain_lines(const layout::OverlayBox& box)
{
    return plain_lines(box.lines);
}

/// Each line the linked boxes of a deck paint, over all its slides.
[[nodiscard]] inline std::vector<std::string> painted_lines(const freeform::Document& doc,
                                                            std::size_t deck_index,
                                                            layout::ITextMeasurer& measurer)
{
    std::vector<std::string> out;
    const auto& deck = doc.decks.at(deck_index);
    for (int i = 0; i < deck.slide_count(); ++i) {
        for (const auto& obj : deck.slides[static_cast<std::size_t>(i)].objects) {
            if (obj.cue_linked) {
                const auto lines =
                    plain_lines(freeform::compile_text_object(doc, deck, i, obj, {}, measurer));
                out.insert(out.end(), lines.begin(), lines.end());
            }
        }
    }
    return out;
}

/// What breaks playback in ``doc``, one message per problem; empty when it
/// plays. Simple mode needs the same slide count on every output; line control
/// needs every deck's map to cover every cue, in order, onto slides it has.
[[nodiscard]] inline std::vector<std::string> validate(const freeform::Document& doc)
{
    std::vector<std::string> errs;
    if (!doc.line_control) {
        if (!freeform::can_disable_line_control(doc)) {
            errs.emplace_back("simple mode requires the same slide count on every output");
        }
        return errs;
    }
    const auto cues = doc.cues.size();
    for (const auto& deck : doc.decks) {
        const auto& map = deck.line_to_slide;
        if (map.size() != cues) {
            errs.push_back(deck.output_id + ": line_to_slide length must match cues");
            continue;
        }
        if (!std::is_sorted(map.begin(), map.end())) {
            errs.push_back(deck.output_id + ": line_to_slide must be non-decreasing");
        }
        const int last = std::max(0, deck.slide_count() - 1);
        if (std::any_of(map.begin(), map.end(), [last](int v) { return v < 0 || v > last; })) {
            errs.push_back(deck.output_id + ": line_to_slide index out of range");
        }
    }
    return errs;
}

/// Put ``obj`` on top of slide ``slide_index`` of ``output_id``'s deck, with a
/// fresh id when it has none. The editors add objects through their own
/// commands; tests build documents with this.
[[nodiscard]] inline freeform::EditResult add_object(freeform::Document& doc,
                                                     std::string_view output_id,
                                                     int slide_index,
                                                     freeform::Object obj)
{
    auto* slide = freeform::find_slide(doc, output_id, slide_index);
    if (slide == nullptr) {
        return freeform::EditResult::fail("unknown slide");
    }
    if (obj.id.empty()) {
        obj.id = freeform::alloc_id(doc, 'o');
    }
    int z = 0;
    for (const auto& other : slide->objects) {
        z = std::max(z, other.z + 1);
    }
    obj.z = z;
    slide->objects.push_back(std::move(obj));
    return freeform::EditResult::success();
}

/// An editor with ``doc`` open on output ``output_id``.
[[nodiscard]] inline freeform::Editor editor_of(freeform::Document doc,
                                                std::string output_id = "out-main")
{
    freeform::Editor ed;
    ed.load(std::move(doc), std::move(output_id));
    return ed;
}

}  // namespace seventhslide::test
