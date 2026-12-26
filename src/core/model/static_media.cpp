#include "seventhslide/model/static_media.hpp"

namespace seventhslide::model {

std::optional<std::string> static_media_url(std::string_view subdir,
                                            std::string_view filename)
{
    if (subdir.empty()) {
        return std::nullopt;
    }
    const auto name = media_basename(filename);
    if (name.empty() || name == "." || name == "..") {
        return std::nullopt;
    }
    return std::string(k_static_prefix) + std::string(subdir) + '/' + std::string(name);
}

std::optional<std::string> media_ref_url(std::string_view subdir, std::string_view ref)
{
    if (ref.starts_with(k_static_prefix)) {
        return std::string(ref);
    }
    return static_media_url(subdir, ref);
}

} // namespace seventhslide::model
