#pragma once

// How large a Freeform document may be.
//
// A document comes from other people (a Freeform file, a service package) and
// from other computers (sync), and loading one builds a record for every
// element of its lists, and a padded deck for every output. These limits hold
// what a document may ask for, well above any real one. A stored document
// past them is refused before anything is built from it (document_refusal),
// and the editor refuses an edit that would take one past them, so a document
// the app made always loads again.
//
// Plain C++20 + nlohmann/json (no Qt).

#include "seventhslide/freeform/document.hpp"
#include "seventhslide/model/output_library.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>

namespace seventhslide::freeform {

/// One deck for each of a library's outputs.
inline constexpr std::size_t k_max_decks = model::k_max_outputs;
inline constexpr std::size_t k_max_slides_per_deck = 2000;
inline constexpr std::size_t k_max_cues = 500;
inline constexpr std::size_t k_max_objects_per_slide = 500;
/// Objects on every slide of every deck together.
inline constexpr std::size_t k_max_objects = 100'000;
/// Animations on every object together.
inline constexpr std::size_t k_max_animations = 5000;
/// The text one cue holds, or one object: its words, its table's cells and
/// its words for each cue together.
inline constexpr std::size_t k_max_text_bytes = 4 * 1024 * 1024;

/// Which limit a stored document is past, as a sentence for people; empty
/// when it is within them. Reads only the lengths of the stored lists and
/// texts, so a document claiming millions of slides is refused at once.
/// A list's every element counts, whatever it is.
[[nodiscard]] std::string limits_refusal(const nlohmann::json& blob);

/// The same for a document in memory: an edit, or a converted document.
[[nodiscard]] std::string limits_refusal(const Document& doc);

/// What a stored document becomes once loaded: its slides on every deck
/// once the decks are evened (``normalize``), and its objects. Read from the
/// lengths of its lists, so a reader holding many documents at once can
/// count them before it builds any.
struct LoadedSize {
    std::size_t slides = 0;
    std::size_t objects = 0;
};
[[nodiscard]] LoadedSize loaded_size(const nlohmann::json& blob);

}  // namespace seventhslide::freeform
