#pragma once

// What the readers of uploaded XML share.
// Seam: plain C++20 (no Qt).

#include <exception>
#include <string>
#include <string_view>

namespace seventhslide::parse {

/// The most elements deep an uploaded file may nest. Real songs and Bibles
/// nest a handful. The OpenLyrics reader walks the tree recursively, so a file
/// nested far deeper would overflow the stack; every reader of uploaded XML
/// holds to the same limit.
inline constexpr int k_max_xml_depth = 256;

/// An element or attribute name without its namespace prefix.
[[nodiscard]] inline std::string_view xml_local_name(const char* name) noexcept
{
    const std::string_view s = name != nullptr ? name : "";
    const auto pos = s.rfind(':');
    return pos == std::string_view::npos ? s : s.substr(pos + 1);
}

/// Run ``parse``; any failure other than ``Error`` itself is rethrown as
/// ``Error`` so importers report one exception type.
template <class Error, class Fn>
auto with_xml_errors(Fn&& parse) -> decltype(parse())
{
    try {
        return parse();
    } catch (const Error&) {
        throw;
    } catch (const std::exception& e) {
        throw Error(std::string("Failed to parse XML: ") + e.what());
    }
}

}  // namespace seventhslide::parse
