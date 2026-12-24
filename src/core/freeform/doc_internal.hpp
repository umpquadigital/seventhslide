#pragma once

// Helpers the doc_*.cpp files and compile.cpp share. Not part of the public API.
// Seam: plain C++20 (no Qt).

#include "seventhslide/freeform/document.hpp"

namespace seventhslide::freeform {

/// A slide with a fresh id and nothing on it.
[[nodiscard]] Slide empty_slide(Document& doc);

/// A copy of ``src``, everything it has, with a fresh id for the slide and
/// each object. Every slide copied (duplicated, pasted) is made here.
[[nodiscard]] Slide clone_slide(Document& doc, const Slide& src);

/// Size ``deck``'s cue-to-slide map to ``cue_count`` entries (new cues land
/// on the last slide) and make it valid: each entry one of the deck's slides,
/// and no cue on an earlier slide than the cue before it.
void pad_map(Deck& deck, int cue_count);

/// Whether ``cue`` goes on with the line before it on ``deck``. ``owed`` becomes
/// true when a space then comes before its words: a cue with none leaves it
/// owed to the next.
[[nodiscard]] bool continues_line(const Deck& deck, const Cue& cue, bool& owed);

} // namespace seventhslide::freeform
