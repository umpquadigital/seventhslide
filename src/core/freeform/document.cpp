#include "seventhslide/freeform/document.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/json/write.hpp"
#include "seventhslide/layout/overlay_layout.hpp"
#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/util/enum_names.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>

namespace seventhslide::freeform {
namespace {
using seventhslide::json::bool_or;
using seventhslide::json::int_or;
using seventhslide::json::optional_bool;
using seventhslide::json::put_unless;
using seventhslide::json::records_or_empty;
using seventhslide::json::str_or;

/// The strings of the object ``j[key]`` by their names.
[[nodiscard]] std::map<std::string, std::string> strings_by_name(const nlohmann::json& j, const char* key)
{
    std::map<std::string, std::string> out;
    const auto* object = seventhslide::json::find(j, key);
    if (object == nullptr || !object->is_object()) {
        return out;
    }
    for (const auto& [name, value] : object->items()) {
        if (value.is_string()) {
            out[name] = value.get<std::string>();
        }
    }
    return out;
}

/// A slide background's stored kinds; an unknown one is none.
constexpr util::Named<SlideBackgroundKind> k_background_kinds[] = {
    {SlideBackgroundKind::None, "none"},
    {SlideBackgroundKind::Color, "color"},
    {SlideBackgroundKind::Image, "image"},
    {SlideBackgroundKind::Video, "video"},
};
static_assert(std::size(k_background_kinds) == static_cast<std::size_t>(SlideBackgroundKind::Video) + 1);
} // namespace

std::string_view to_string(SlideBackgroundKind kind) noexcept
{
    return util::name_of(k_background_kinds, kind);
}

SlideBackgroundKind slide_background_kind_from_string(std::string_view s) noexcept
{
    return util::value_of(k_background_kinds, s);
}

std::optional<parse::VerseRef> cue_verse_ref(const Cue& cue)
{
    if (cue.chapter <= 0) {
        return std::nullopt;
    }
    return parse::VerseRef{.chapter = cue.chapter, .verse = cue.verse};
}

std::string cue_label_code(const Cue& cue)
{
    if (const auto ref = cue_verse_ref(cue)) {
        return parse::format_verse_ref(*ref);
    }
    return parse::verse_code_from_label(cue.verse_type, cue.verse_number);
}

CueSections cue_sections(const std::vector<Cue>& cues)
{
    CueSections out;
    out.cue_section.reserve(cues.size());
    for (std::size_t i = 0; i < cues.size(); ++i) {
        auto code = cue_label_code(cues[i]);
        if (i == 0 || cues[i].section_start || code != out.codes.back()) {
            out.codes.push_back(std::move(code));
        }
        out.cue_section.push_back(static_cast<int>(out.codes.size()) - 1);
    }
    return out;
}

bool can_start_section(const std::vector<Cue>& cues, int index)
{
    if (index <= 0 || index >= static_cast<int>(cues.size())) {
        return false;
    }
    const auto i = static_cast<std::size_t>(index);
    const auto code = cue_label_code(cues[i]);
    return !code.empty() && code == cue_label_code(cues[i - 1]);
}

void tidy_section_starts(std::vector<Cue>& cues)
{
    for (int i = 0; i < static_cast<int>(cues.size()); ++i) {
        auto& cue = cues[static_cast<std::size_t>(i)];
        if (cue.section_start && !can_start_section(cues, i)) {
            cue.section_start = false;
        }
    }
}

void to_json(nlohmann::json& j, const Cue& v)
{
    j = nlohmann::json{{"id", v.id}, {"text", v.text}};
    if (!v.verse_type.empty()) {
        j["verse_type"] = v.verse_type;
        j["verse_number"] = v.verse_number;
    }
    if (v.chapter > 0) {
        j["chapter"] = v.chapter;
        j["verse"] = v.verse;
        j["show_ref"] = v.show_ref;
    }
    put_unless(j, "section_start", v.section_start, false);
}

void from_json(const nlohmann::json& j, Cue& v)
{
    v = {};
    v.id = str_or(j, "id");
    v.text = str_or(j, "text");
    v.verse_type = parse::canonicalize_verse_type(str_or(j, "verse_type"));
    v.verse_number = parse::clamp_verse_number(int_or(j, "verse_number", parse::k_min_verse_number));
    // A verse out of range is no verse; one in range wins over a song label.
    const int chapter = int_or(j, "chapter", 0);
    const int verse = int_or(j, "verse", 0);
    if (chapter >= 1 && chapter <= parse::k_max_bible_chapter && verse >= 1
        && verse <= parse::k_max_bible_verse) {
        v.chapter = chapter;
        v.verse = verse;
        v.show_ref = bool_or(j, "show_ref", false);
        v.verse_type.clear();
        v.verse_number = parse::k_min_verse_number;
    }
    v.section_start = bool_or(j, "section_start", false);
}

void to_json(nlohmann::json& j, const Object& v)
{
    canvas::to_json(j, v);
    put_unless(j, "animations", v.animations, {});
    if (v.type != ObjectType::Text) {
        return;
    }
    put_unless(j, "cue_linked", v.cue_linked, false);
    put_unless(j, "show_upcoming", v.show_upcoming, false);
    put_unless(j, "upcoming_color", v.upcoming_color, {});
    put_unless(j, "upcoming_font_size", v.upcoming_font_size, 0);
    if (v.upcoming_bold) {
        j["upcoming_bold"] = *v.upcoming_bold;
    }
    if (v.upcoming_italic) {
        j["upcoming_italic"] = *v.upcoming_italic;
    }
    if (v.upcoming_underline) {
        j["upcoming_underline"] = *v.upcoming_underline;
    }
    put_unless(j, "show_chords", v.show_chords, false);
    if (v.chords != layout::ChordStyle{}) {
        j["chord_size_pct"] = v.chords.size_pct;
        j["chord_gap_pct"] = v.chords.gap_pct;
        j["chord_color"] = v.chords.color;
    }
    put_unless(j, "verse_ref_look", v.verse_ref_look, {});
    put_unless(j, "cue_ref_looks", v.cue_ref_looks, {});
    put_unless(j, "cue_overlays", v.cue_overlays, {});
}

void from_json(const nlohmann::json& j, Object& v)
{
    v = {};
    canvas::from_json(j, v);
    v.animations = records_or_empty<canvas::Animation>(j, "animations");
    // Text layout's clamps, which the stored form does not apply.
    v.line_height = layout::clamp_overlay_line_height(v.line_height);
    v.line_gap = layout::clamp_overlay_line_gap(v.line_gap);
    v.letter_spacing = layout::clamp_overlay_letter_spacing(v.letter_spacing);
    v.paragraph.columns = std::clamp(v.paragraph.columns, 1, layout::k_max_columns);
    v.cue_linked = bool_or(j, "cue_linked", false);
    v.show_upcoming = bool_or(j, "show_upcoming", false);
    v.upcoming_color = str_or(j, "upcoming_color");
    v.upcoming_font_size =
        std::clamp(int_or(j, "upcoming_font_size", 0), 0, static_cast<int>(canvas::k_max_reach));
    v.upcoming_bold = optional_bool(j, "upcoming_bold");
    v.upcoming_italic = optional_bool(j, "upcoming_italic");
    v.upcoming_underline = optional_bool(j, "upcoming_underline");
    v.show_chords = bool_or(j, "show_chords", false);
    const layout::ChordStyle chords;
    v.chords = layout::clamped(layout::ChordStyle{
        .size_pct = int_or(j, "chord_size_pct", chords.size_pct),
        .gap_pct = int_or(j, "chord_gap_pct", chords.gap_pct),
        .color = str_or(j, "chord_color", chords.color),
    });
    v.verse_ref_look = str_or(j, "verse_ref_look");
    v.cue_ref_looks = strings_by_name(j, "cue_ref_looks");
    v.cue_overlays = strings_by_name(j, "cue_overlays");
}

void to_json(nlohmann::json& j, const SlideBackground& v)
{
    j = nlohmann::json{{"kind", to_string(v.kind)}};
    put_unless(j, "color", v.color, {});
    put_unless(j, "image", v.image, {});
    put_unless(j, "video", v.video, {});
    put_unless(j, "video_loop_fade", v.video_loop_fade_ms, 0);
}

void from_json(const nlohmann::json& j, SlideBackground& v)
{
    v = {};
    v.kind = slide_background_kind_from_string(str_or(j, "kind", "none"));
    v.color = str_or(j, "color");
    v.image = str_or(j, "image");
    v.video = str_or(j, "video");
    v.video_loop_fade_ms = std::max(0, int_or(j, "video_loop_fade", 0));
}

void to_json(nlohmann::json& j, const Slide& v)
{
    j = nlohmann::json{{"id", v.id}, {"objects", v.objects}};
    if (!v.background.is_none()) {
        j["background"] = v.background;
    }
    if (v.transition) {
        j["transition"] = *v.transition;
    }
    if (v.background_transition) {
        j["background_transition"] = *v.background_transition;
    }
    put_unless(j, "notes", v.notes, {});
}

void from_json(const nlohmann::json& j, Slide& v)
{
    v = {};
    v.id = str_or(j, "id");
    v.notes = str_or(j, "notes");
    v.objects = records_or_empty<Object>(j, "objects");
    seventhslide::json::read_object(j, "background", v.background);
    v.transition = model::optional_transition(j, "transition");
    v.background_transition = model::optional_transition(j, "background_transition");
}

void to_json(nlohmann::json& j, const Deck& v)
{
    j = nlohmann::json{
        {"output", v.output_id},
        {"canvas", {{"width", v.canvas.width}, {"height", v.canvas.height}}},
        {"slides", v.slides},
        {"line_to_slide", v.line_to_slide},
    };
    put_unless(j, "hide_verse_refs", v.hide_verse_refs, false);
    if (!v.cue_flow.empty()) {
        auto& flow = j["cue_flow"] = nlohmann::json::array();
        for (const auto& cue : v.cue_flow) {
            nlohmann::json entry{{"id", cue.id}};
            put_unless(entry, "runs_on", cue.runs_on, false);
            put_unless(entry, "in_word", cue.in_word, false);
            put_unless(entry, "gap_above", cue.gap_above, 0);
            flow.push_back(std::move(entry));
        }
    }
}

void from_json(const nlohmann::json& j, Deck& v)
{
    v = {};
    v.output_id = str_or(j, "output");
    const auto canvas = seventhslide::json::object_or_empty(j, "canvas");
    v.canvas = geom::canvas_or_reference(int_or(canvas, "width", 0), int_or(canvas, "height", 0));
    v.slides = records_or_empty<Slide>(j, "slides");
    for (const auto& el : seventhslide::json::array_or_empty(j, "line_to_slide")) {
        if (el.is_number()) {
            v.line_to_slide.push_back(seventhslide::json::int_value(el, 0));
        }
    }
    v.hide_verse_refs = bool_or(j, "hide_verse_refs", false);
    for (const auto& el : seventhslide::json::array_or_empty(j, "cue_flow")) {
        if (el.is_object() && el.contains("id") && el["id"].is_string()) {
            v.cue_flow.push_back({el["id"].get<std::string>(),
                                  bool_or(el, "runs_on", false),
                                  bool_or(el, "in_word", false),
                                  std::max(0, int_or(el, "gap_above", 0))});
        }
    }
}

nlohmann::json Document::to_json() const
{
    nlohmann::json out = nlohmann::json{
        {"schema", k_schema},
        {"schema_version", k_schema_version},
        {"name", name},
        {"line_control", line_control},
        {"next_id", next_id},
        {"cues", cues},
        {"fields", fields},
        {"decks", decks},
    };
    if (background_transition) {
        out["background_transition"] = *background_transition;
    }
    return out;
}

Document Document::from_json(const nlohmann::json& j)
{
    Document d;
    d.name = str_or(j, "name");
    d.line_control = bool_or(j, "line_control", false);
    d.next_id = std::max(1, int_or(j, "next_id", 1));
    d.cues = records_or_empty<Cue>(j, "cues");
    if (j.contains("fields") && j["fields"].is_object()) {
        for (auto it = j["fields"].begin(); it != j["fields"].end(); ++it) {
            if (it.value().is_string()) {
                d.fields[it.key()] = it.value().get<std::string>();
            } else if (it.value().is_number() || it.value().is_boolean()) {
                d.fields[it.key()] = it.value().dump();
            }
        }
    }
    d.decks = records_or_empty<Deck>(j, "decks");
    d.background_transition = model::optional_transition(j, "background_transition");
    return d;
}

} // namespace seventhslide::freeform
