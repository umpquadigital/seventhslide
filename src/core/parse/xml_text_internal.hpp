#pragma once

// The text of an XML element, as the song and Bible readers take it. Not
// part of the public API.
// Seam: plain C++20 + pugixml (no Qt).

#include <pugixml.hpp>

#include <initializer_list>
#include <string>
#include <string_view>

namespace seventhslide::parse {

/// The text in ``node`` and in the elements in it, in document order, markup
/// and all (``King James <hi>Version</hi>``). An element named in ``dropped``
/// (by local name, in any case) adds ``gap`` in place of its text, and one
/// named in ``spaces`` adds a space. Walks without recursion.
[[nodiscard]] std::string xml_text(pugi::xml_node node,
                                   std::initializer_list<std::string_view> dropped = {},
                                   std::initializer_list<std::string_view> spaces = {},
                                   std::string_view gap = {});

}  // namespace seventhslide::parse
