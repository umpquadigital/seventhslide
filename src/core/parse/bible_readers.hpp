#pragma once

// The Bible readers bible.cpp hands a parsed document to, beside its own
// Zefania and OpenSong one, and what they share; see bible.hpp.

#include <seventhslide/parse/bible.hpp>

#include <pugixml.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::parse {

/// OSIS: an ``<osis>`` root whose ``<osisText>`` is in it or in its
/// ``<osisCorpus>`` (the first, if several). The document is parsed with
/// ``parse_ws_pcdata``: the spaces between marked-up words are text.
[[nodiscard]] ParsedBible read_osis(pugi::xml_node root);

/// The English name of the book Zefania numbers ``number``: 1 is Genesis and
/// 66 Revelation. Nullopt for any other number.
[[nodiscard]] std::optional<std::string_view> canonical_book_name(int number);

/// Where a dropped note or heading was in a verse's text, until the text is
/// tidied. Taken out of the file's own text, which XML forbids it in anyway.
inline constexpr char k_gap = '\x01';

/// A verse's text as it is kept: whitespace runs to one space, trimmed. A run
/// with a gap in it goes before closing punctuation (``Sivan <note>..</note>,
/// am``), and a gap with no space beside it leaves none
/// (``word<note>..</note>s``).
[[nodiscard]] std::string tidy_verse_text(std::string_view raw);

}  // namespace seventhslide::parse
