#include "seventhslide/platform/library_search.hpp"

#if defined(_WIN32)
#include <windows.h>
#endif

namespace seventhslide::platform {

void keep_current_folder_out_of_library_search() noexcept
{
#if defined(_WIN32)
    // An empty string, not null: null puts the default order back, current
    // folder included.
    (void)::SetDllDirectoryW(L"");
#endif
}

}  // namespace seventhslide::platform
