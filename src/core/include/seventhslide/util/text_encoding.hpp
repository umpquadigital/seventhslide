#pragma once

// Text files from other programs, as UTF-8, and text from elsewhere as it may
// be shown.
// Seam: plain C++20 (no Qt).

#include <cstddef>
#include <string>
#include <string_view>

namespace seventhslide::util {

/// The length of the well-formed UTF-8 character at the start of ``bytes``,
/// and its code point in ``cp``; 0 when none starts there.
[[nodiscard]] std::size_t utf8_char(std::string_view bytes, char32_t& cp) noexcept;

/// True when ``bytes`` are well-formed UTF-8 (no overlongs, no surrogates).
[[nodiscard]] bool is_valid_utf8(std::string_view bytes) noexcept;

/// ``bytes`` as UTF-8, without a byte order mark. A BOM says what they are
/// (UTF-8, UTF-16 LE or BE); otherwise valid UTF-8 is taken as it is, and
/// anything else is read as Windows-1252, as older song files on Windows
/// are written. Never fails: what cannot be decoded becomes U+FFFD.
[[nodiscard]] std::string decode_text(std::string_view bytes);

/// ``units`` of UTF-16 as UTF-8; a surrogate without its pair becomes U+FFFD.
[[nodiscard]] std::string utf8_of_utf16(std::u16string_view units);

/// ``text``, which another computer or program chose, as it may be shown in a
/// line of a log or a window: its first ``most`` characters, without control
/// characters (a line break among them), characters that turn the text
/// around or are not seen (bidirectional overrides, zero-width spaces,
/// variation selectors, tags and the like, but for those emoji are made of),
/// or what is not UTF-8.
[[nodiscard]] std::string printable(std::string_view text, std::size_t most);

/// Whether ``text`` is as ``printable`` leaves it: UTF-8 of at most ``most``
/// characters, each one that is seen where it stands.
[[nodiscard]] bool is_printable(std::string_view text, std::size_t most) noexcept;

}  // namespace seventhslide::util
