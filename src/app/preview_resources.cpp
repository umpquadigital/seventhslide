#include "preview_resources.hpp"

namespace seventhslide::app {

PreviewResources::PreviewResources() : measurer_(fonts_) {}

void PreviewResources::set_media_root(const std::filesystem::path& media_root)
{
    image_cache_->set_static_root(media_root);
}

bool PreviewResources::forget_missing_pictures(const std::vector<std::string>& urls)
{
    if (!image_cache_->forget_missing(urls)) {
        return false;
    }
    ++pictures_revision_;
    return true;
}

}  // namespace seventhslide::app
