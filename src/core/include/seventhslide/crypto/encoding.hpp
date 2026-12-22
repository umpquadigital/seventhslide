#pragma once

// Bytes as text, for keys, signatures and codes kept in JSON or shown to
// people: base64 (RFC 4648, padded) and base32 (RFC 4648, no padding), each
// both ways, and hex and base64url (RFC 4648, no padding), one way. Decoding
// refuses anything that is not exactly the encoding, and returns
// ``std::nullopt``.
//
// Plain C++20 (no Qt, no OpenSSL).

#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::crypto {

/// Lower-case hex, two digits a byte.
[[nodiscard]] std::string to_hex(std::string_view bytes);

[[nodiscard]] std::string to_base64(std::string_view bytes);
/// The standard alphabet with padding, nothing else (no line breaks).
[[nodiscard]] std::optional<std::string> from_base64(std::string_view text);

/// The URL- and file-safe alphabet (``-`` and ``_`` for ``+`` and ``/``),
/// with no padding: for a secret sent in a header or typed into a program.
[[nodiscard]] std::string to_base64url(std::string_view bytes);

/// Upper-case letters and digits 2-7, no padding: for codes people type.
[[nodiscard]] std::string to_base32(std::string_view bytes);
/// Either case; spaces and dashes between groups are allowed and ignored.
[[nodiscard]] std::optional<std::string> from_base32(std::string_view text);

}  // namespace seventhslide::crypto
