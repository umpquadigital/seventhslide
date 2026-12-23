#pragma once

// Text of the core, which is UTF-8, as Qt holds it. For .cpp files and
// headers private to them.

#include <QString>

#include <string_view>

namespace seventhslide::app {

[[nodiscard]] inline QString q(std::string_view s)
{
    return QString::fromUtf8(s);
}

}  // namespace seventhslide::app
