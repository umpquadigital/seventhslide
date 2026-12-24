#pragma once

// A service's section: the rows under a divider, up to the next one. The
// divider keeps how the section plays when it is played as a whole: each row
// after the one before, each slide shown for ``advance_ms``. At its end it
// starts again if ``loop`` is set; otherwise the next section plays if
// ``play_next`` is set; otherwise it stops.
//
// Seam: plain C++20 + nlohmann/json (no Qt).

#include "seventhslide/model/content.hpp"

#include <nlohmann/json.hpp>


namespace seventhslide::model {

/// How long each slide of a section played as a whole shows, and its limits.
inline constexpr int k_section_advance_ms = 8000;
inline constexpr int k_section_advance_min_ms = 1000;
inline constexpr int k_section_advance_max_ms = 3600000;

struct Section {
    int advance_ms = k_section_advance_ms;
    bool loop = false;
    bool play_next = false;

    [[nodiscard]] bool operator==(const Section&) const = default;
};

/// What divider ``item`` keeps of its section; the defaults for any other
/// row, or a value it does not keep.
[[nodiscard]] Section section_of(const ServiceItem& item);

/// ``data``, a divider's, keeping ``section``: a value at its default is
/// left out.
void set_section(nlohmann::json& data, const Section& section);

}  // namespace seventhslide::model
