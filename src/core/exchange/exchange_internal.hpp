#pragma once

// What bundle.cpp and bundle_io.cpp share: how a file is refused. Private to
// src/core/exchange.

#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::exchange {

/// ``why``, for people, into ``refusal``, and the nullopt a reader returns
/// with it.
[[nodiscard]] inline std::nullopt_t refuse(std::string& refusal, std::string_view why)
{
    refusal = why;
    return std::nullopt;
}

}  // namespace seventhslide::exchange
