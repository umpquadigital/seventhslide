#pragma once

// SessionFacade as the tests open it: each type is the application, the facade
// and an open library in one line. Opening it is a check, so a library that
// does not open fails the test.

#include "facade_all.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

namespace seventhslide::test {

/// A facade on a library in memory.
struct MemoryFacade : private QtBootstrap, app::SessionFacade {
    MemoryFacade() { REQUIRE(open_memory_database()); }
};

/// MemoryFacade with a media folder of its own: ``media_root()``, until a
/// test sets another or closes the library.
struct MediaFacade : private TempDir, MemoryFacade {
    MediaFacade() { set_media_root(path); }
};

/// A facade on ``dir``'s "library.db", made if it is not there.
struct DiskFacade : private QtBootstrap, app::SessionFacade {
    explicit DiskFacade(const std::filesystem::path& dir)
    {
        REQUIRE(open_database(dir / "library.db"));
    }
};

/// A facade on the active library of the registry in ``data_dir``, as the app
/// opens one.
struct LibrariesFacade : private QtBootstrap, app::SessionFacade {
    explicit LibrariesFacade(const std::filesystem::path& data_dir)
    {
        REQUIRE(init_libraries(data_dir));
    }
};

}  // namespace seventhslide::test
