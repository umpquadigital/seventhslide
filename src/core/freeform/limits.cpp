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

// One sentence for each limit, read the same for a stored document and an edit.
[[nodiscard]] std::string too_many_decks()
{
    return "A Freeform item may have decks for at most " + grouped(k_max_decks) + " outputs.";
}

[[nodiscard]] std::string too_many_slides()
{
    return "A deck may hold at most " + grouped(k_max_slides_per_deck) + " slides.";
}

[[nodiscard]] std::string too_many_cues()
{
    return "A Freeform item may hold at most " + grouped(k_max_cues) + " cues.";
}

[[nodiscard]] std::string too_many_on_slide()
{
    return "A slide may hold at most " + grouped(k_max_objects_per_slide) + " objects.";
}

[[nodiscard]] std::string too_many_objects()
{
    return "A Freeform item may hold at most " + grouped(k_max_objects) + " objects.";
}

[[nodiscard]] std::string too_many_animations()
{
    return "A Freeform item may hold at most " + grouped(k_max_animations) + " animations.";
}

[[nodiscard]] std::string too_much_text()
{
    return "A cue or an object may hold at most " + grouped(k_max_text_bytes / (1024 * 1024))
           + " MB of text.";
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

}  // namespace

std::string limits_refusal(const json& blob)
{
    if (const auto* cues = list_at(blob, "cues")) {
        if (cues->size() > k_max_cues) {
            return too_many_cues();
        }
        for (const auto& cue : *cues) {
            if (const auto* text = seventhslide::json::find(cue, "text"); text != nullptr
                && text_size(*text) > k_max_text_bytes) {
                return too_much_text();
            }
        }
    }
    const auto* decks = list_at(blob, "decks");
    if (decks == nullptr) {
        return {};
    }
    if (decks->size() > k_max_decks) {
        return too_many_decks();
    }
    std::size_t objects = 0;
    std::size_t animations = 0;
    for (const auto& deck : *decks) {
        if (const auto* flow = list_at(deck, "cue_flow"); flow != nullptr
            && flow->size() > k_max_cues) {
            return too_many_cues();
        }
        const auto* slides = list_at(deck, "slides");
        if (slides == nullptr) {
            continue;
        }
        if (slides->size() > k_max_slides_per_deck) {
            return too_many_slides();
        }
        for (const auto& slide : *slides) {
            const auto* list = list_at(slide, "objects");
            if (list == nullptr) {
                continue;
            }
            if (list->size() > k_max_objects_per_slide) {
                return too_many_on_slide();
            }
            objects += list->size();
            if (objects > k_max_objects) {
                return too_many_objects();
            }
            for (const auto& obj : *list) {
                if (stored_text_bytes(obj) > k_max_text_bytes) {
                    return too_much_text();
                }
                if (const auto* anims = list_at(obj, "animations")) {
                    animations += anims->size();
                    if (animations > k_max_animations) {
                        return too_many_animations();
                    }
                }
            }
        }
    }
    return {};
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

std::string limits_refusal(const Document& doc)
{
    if (doc.cues.size() > k_max_cues) {
        return too_many_cues();
    }
    for (const auto& cue : doc.cues) {
        if (cue.text.size() > k_max_text_bytes) {
            return too_much_text();
        }
    }
    if (doc.decks.size() > k_max_decks) {
        return too_many_decks();
    }
    std::size_t objects = 0;
    std::size_t animations = 0;
    for (const auto& deck : doc.decks) {
        if (deck.cue_flow.size() > k_max_cues) {
            return too_many_cues();
        }
        if (deck.slides.size() > k_max_slides_per_deck) {
            return too_many_slides();
        }
        for (const auto& slide : deck.slides) {
            if (slide.objects.size() > k_max_objects_per_slide) {
                return too_many_on_slide();
            }
            objects += slide.objects.size();
            if (objects > k_max_objects) {
                return too_many_objects();
            }
            for (const auto& obj : slide.objects) {
                if (text_bytes(obj) > k_max_text_bytes) {
                    return too_much_text();
                }
                animations += obj.animations.size();
                if (animations > k_max_animations) {
                    return too_many_animations();
                }
            }
        }
    }
    return {};
}

}  // namespace seventhslide::freeform
