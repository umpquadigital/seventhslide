#include "preview_resources.hpp"

#include "video_frame.hpp"

#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/render/scene_compositor.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <utility>

namespace seventhslide::app {

PreviewResources::PreviewResources()
    : measurer_(fonts_)
    , image_cache_(std::make_shared<render::BackgroundImageCache>(
          [](const std::filesystem::path& path, int edge) {
              return db::is_media_filename(db::MediaKind::Video, path.filename().string())
                         ? grab_video_frame(path, edge)
                         : render::read_scaled(path, QSize(edge, edge));
          }))
{
}

render::StillPaint PreviewResources::still(scene::SceneFrame frame, QSize size) const
{
    render::StillPaint paint;
    paint.frame = scene::share_frame(std::move(frame));
    paint.size = size;
    paint.cache = image_cache();
    paint.faces = &measurer_.faces();
    return paint;
}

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
