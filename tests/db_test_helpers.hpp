#pragma once

// What the tests of the library share: a library of their own, in memory.

#include "test_qt_app.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>

namespace seventhslide::test {

/// A new library in memory, its schema made, and the Qt application it
/// needs. Each call is a library of its own.
[[nodiscard]] inline db::Database memory_library()
{
    ensure_qt_application();
    auto made = db::Database::open_memory();
    REQUIRE(db::ensure_schema(made));
    return made;
}

}  // namespace seventhslide::test
