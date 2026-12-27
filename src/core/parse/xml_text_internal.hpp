#pragma once

// Loading an uploaded XML file, and the text of an element in it, as the song
// and Bible readers take them. Not part of the public API.

#include <pugixml.hpp>

#include <initializer_list>
#include <string>
#include <string_view>

namespace seventhslide::parse {

/// ``data`` as a document; every reader of uploaded XML loads through this.
/// Refuses bytes that hold ``<!DOCTYPE`` (in any case, in a comment too; in
/// UTF-16 it is not found, and pugixml passes over it), what pugixml cannot
/// parse, and elements more than ``k_max_xml_depth`` deep (the document element
/// is one deep). Throws std::runtime_error with the reason.
[[nodiscard]] pugi::xml_document load_xml(std::string_view data,
                                          unsigned flags,
                                          pugi::xml_encoding encoding);

/// Whether ``name`` is one of ``names``, in any case.
[[nodiscard]] bool is_one_of(std::initializer_list<std::string_view> names, std::string_view name);

/// The first child of ``node`` with this local name; an empty node when there
/// is none.
[[nodiscard]] pugi::xml_node child_named(pugi::xml_node node, std::string_view name);

/// The text in ``node`` and in the elements in it, in document order, markup
/// and all (``King James <hi>Version</hi>``). An element named in ``dropped``
/// (by local name, in any case) adds ``gap`` in place of its text, and one
/// named in ``spaces`` adds a space. Walks without recursion.
[[nodiscard]] std::string xml_text(pugi::xml_node node,
                                   std::initializer_list<std::string_view> dropped = {},
                                   std::initializer_list<std::string_view> spaces = {},
                                   std::string_view gap = {});

}  // namespace seventhslide::parse
