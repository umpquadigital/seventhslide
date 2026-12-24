#include "seventhslide/freeform/limits.hpp"

#include "seventhslide/json/read.hpp"

#include <algorithm>

namespace seventhslide::freeform {
namespace {

using nlohmann::json;

/// ``n`` with its thousands grouped: 2,000.
[[nodiscard]] std::string grouped(std::size_t n)
{
    std::string digits = std::to_string(n);
    for (auto at = digits.size(); at > 3; at -= 3) {
        digits.insert(at - 3, ",");
    }
    return digits;
}

/// What a document holds, as the limits count it.
struct Held {
    /// The most cues in one list: the document's own, or a deck's flow.
    std::size_t cues = 0;
    /// The most text, in bytes, of one cue or object.
    std::size_t text = 0;
    std::size_t decks = 0;
    /// The most slides on one deck.
    std::size_t slides = 0;
    /// The most objects on one slide.
    std::size_t on_slide = 0;
    std::size_t objects = 0;
    std::size_t animations = 0;
};

/// The first limit ``held`` is past, as a sentence for people; empty when it
/// is within them all.
[[nodiscard]] std::string refusal(const Held& held)
{
    if (held.cues > k_max_cues) {
        return "A Freeform item may hold at most " + grouped(k_max_cues) + " cues.";
    }
    if (held.text > k_max_text_bytes) {
        return "A cue or an object may hold at most " + grouped(k_max_text_bytes / (1024 * 1024))
               + " MB of text.";
    }
    if (held.decks > k_max_decks) {
        return "A Freeform item may have decks for at most " + grouped(k_max_decks) + " outputs.";
    }
    if (held.slides > k_max_slides_per_deck) {
        return "A deck may hold at most " + grouped(k_max_slides_per_deck) + " slides.";
    }
    if (held.on_slide > k_max_objects_per_slide) {
        return "A slide may hold at most " + grouped(k_max_objects_per_slide) + " objects.";
    }
    if (held.objects > k_max_objects) {
        return "A Freeform item may hold at most " + grouped(k_max_objects) + " objects.";
    }
    if (held.animations > k_max_animations) {
        return "A Freeform item may hold at most " + grouped(k_max_animations) + " animations.";
    }
    return {};
}

/// ``j[key]`` when it is an array, else null.
[[nodiscard]] const json* list_at(const json& j, const char* key)
{
    const auto* v = seventhslide::json::find(j, key);
    return v != nullptr && v->is_array() ? v : nullptr;
}

[[nodiscard]] std::size_t text_size(const json& j)
{
    return j.is_string() ? j.get_ref<const std::string&>().size() : 0;
}

/// The bytes of text a stored object holds: its own, its table's cells and
/// its words for each cue.
[[nodiscard]] std::size_t stored_text_bytes(const json& obj)
{
    std::size_t bytes = 0;
    if (const auto* text = seventhslide::json::find(obj, "text")) {
        bytes += text_size(*text);
    }
    if (const auto* table = seventhslide::json::find(obj, "table"); table != nullptr) {
        if (const auto* cells = list_at(*table, "cells")) {
            for (const auto& cell : *cells) {
                bytes += text_size(cell);
            }
        }
    }
    if (const auto* overlays = seventhslide::json::find(obj, "cue_overlays");
        overlays != nullptr && overlays->is_object()) {
        for (const auto& overlay : *overlays) {
            bytes += text_size(overlay);
        }
    }
    return bytes;
}

/// The same for an object in memory.
[[nodiscard]] std::size_t text_bytes(const Object& obj)
{
    std::size_t bytes = obj.text.size();
    for (const auto& cell : obj.table.cells) {
        bytes += cell.size();
    }
    for (const auto& [cue, overlay] : obj.cue_overlays) {
        bytes += overlay.size();
    }
    return bytes;
}

/// What the stored document ``blob`` holds, by the lengths of its lists.
[[nodiscard]] Held held_by(const json& blob)
{
    Held held;
    if (const auto* cues = list_at(blob, "cues")) {
        held.cues = cues->size();
        for (const auto& cue : *cues) {
            if (const auto* text = seventhslide::json::find(cue, "text")) {
                held.text = std::max(held.text, text_size(*text));
            }
        }
    }
    const auto* decks = list_at(blob, "decks");
    if (decks == nullptr) {
        return held;
    }
    held.decks = decks->size();
    for (const auto& deck : *decks) {
        if (const auto* flow = list_at(deck, "cue_flow")) {
            held.cues = std::max(held.cues, flow->size());
        }
        const auto* slides = list_at(deck, "slides");
        if (slides == nullptr) {
            continue;
        }
        held.slides = std::max(held.slides, slides->size());
        for (const auto& slide : *slides) {
            const auto* objects = list_at(slide, "objects");
            if (objects == nullptr) {
                continue;
            }
            held.on_slide = std::max(held.on_slide, objects->size());
            held.objects += objects->size();
            for (const auto& obj : *objects) {
                held.text = std::max(held.text, stored_text_bytes(obj));
                if (const auto* animations = list_at(obj, "animations")) {
                    held.animations += animations->size();
                }
            }
        }
    }
    return held;
}

/// The same for a document in memory.
[[nodiscard]] Held held_by(const Document& doc)
{
    Held held;
    held.cues = doc.cues.size();
    for (const auto& cue : doc.cues) {
        held.text = std::max(held.text, cue.text.size());
    }
    held.decks = doc.decks.size();
    for (const auto& deck : doc.decks) {
        held.cues = std::max(held.cues, deck.cue_flow.size());
        held.slides = std::max(held.slides, deck.slides.size());
        for (const auto& slide : deck.slides) {
            held.on_slide = std::max(held.on_slide, slide.objects.size());
            held.objects += slide.objects.size();
            for (const auto& obj : slide.objects) {
                held.text = std::max(held.text, text_bytes(obj));
                held.animations += obj.animations.size();
            }
        }
    }
    return held;
}

}  // namespace

std::string limits_refusal(const json& blob)
{
    return refusal(held_by(blob));
}

std::string limits_refusal(const Document& doc)
{
    return refusal(held_by(doc));
}

LoadedSize loaded_size(const json& blob)
{
    LoadedSize size;
    const auto* decks = list_at(blob, "decks");
    if (decks == nullptr) {
        return size;
    }
    const bool lines = seventhslide::json::bool_or(blob, "line_control", false);
    std::size_t longest = 0;
    for (const auto& deck : *decks) {
        const auto* slides = list_at(deck, "slides");
        const std::size_t n = slides != nullptr ? slides->size() : 0;
        longest = std::max(longest, n);
        // Under line control each deck keeps its own slides, at least one.
        size.slides += std::max<std::size_t>(n, 1);
        if (slides == nullptr) {
            continue;
        }
        for (const auto& slide : *slides) {
            if (const auto* objects = list_at(slide, "objects")) {
                size.objects += objects->size();
            }
        }
    }
    if (!lines) {
        // Otherwise every deck is evened to the longest.
        size.slides = longest * decks->size();
    }
    return size;
}

}  // namespace seventhslide::freeform
