#include "library_resources.hpp"

#include "open_library.hpp"

namespace seventhslide::app {

LibraryResources::LibraryResources(const OpenLibrary& library, PreviewResources& previews)
    : library_(library)
    , previews_(previews)
    , live_(app::live_receiver_factory())
{
}

std::filesystem::path LibraryResources::media_root() const
{
    return library_.media_root();
}

std::filesystem::path LibraryResources::resolve_media_path(std::string_view subdir,
                                                           std::string_view filename) const
{
    return library_.resolve_media_path(subdir, filename);
}

}  // namespace seventhslide::app
