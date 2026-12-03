#include "seventhslide/signage/needs.hpp"

#include "seventhslide/canvas/object.hpp"
#include "seventhslide/db/font_repository.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/freeform/doc_edit.hpp"
#include "seventhslide/freeform/document.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/static_media.hpp"

namespace seventhslide::signage {
namespace {

constexpr std::string_view k_static = "/static/";

/// Note the file ``ref`` names, a library file of ``subdir`` or a URL.
void note(EntryNeeds& needs, std::string_view subdir, std::string_view ref)
{
    if (const auto url = model::media_ref_url(subdir, ref); url && url->starts_with(k_static)) {
        needs.files.insert(url->substr(k_static.size()));
    }
}

/// Note the URL ``url`` serves, when there is one.
void note_url(EntryNeeds& needs, const std::optional<std::string>& url)
{
    if (url && url->starts_with(k_static)) {
        needs.files.insert(url->substr(k_static.size()));
    }
}

}  // namespace

EntryNeeds needs_of(std::string_view item_type, const nlohmann::json& data)
{
    EntryNeeds needs;
    switch (model::content_kind_from_string(item_type)) {
    case model::ContentKind::Image:
        note(needs, model::k_images_subdir, json::str_or(data, "filename"));
        break;
    case model::ContentKind::ImageFolder:
        if (const auto* images = json::member(data, "images"); images != nullptr && images->is_array()) {
            for (const auto& image : *images) {
                if (image.is_string()) {
                    note(needs, model::k_images_subdir, image.get<std::string>());
                }
            }
        }
        break;
    case model::ContentKind::Video:
        note(needs, model::k_videos_subdir, json::str_or(data, "filename"));
        break;
    case model::ContentKind::Audio:
        note(needs, model::k_audio_subdir, json::str_or(data, "filename"));
        break;
    case model::ContentKind::Freeform: {
        const auto* stored = json::member(data, "document");
        if (stored == nullptr) {
            break;
        }
        const auto doc = freeform::load_document(*stored, json::str_or(data, "name"));
        if (!doc) {
            break;
        }
        for (const auto& deck : doc->decks) {
            for (const auto& slide : deck.slides) {
                if (slide.background.kind == freeform::SlideBackgroundKind::Image) {
                    note(needs, model::k_images_subdir, slide.background.image);
                } else if (slide.background.kind == freeform::SlideBackgroundKind::Video) {
                    note(needs, model::k_videos_subdir, slide.background.video);
                }
                for (const auto& object : slide.objects) {
                    note_url(needs, canvas::object_media_url(object));
                    note_url(needs, canvas::fill_picture_url(object.fill));
                }
            }
        }
        break;
    }
    default:
        break;
    }
    // The fonts its copy names: a Freeform document's, and any a song's or a
    // passage's words name in their markup.
    needs.families = db::font_families_named_in(data);
    // A name that serves no file of the library, or none at all, names
    // nothing to wait for.
    std::erase_if(needs.files, [](const std::string& path) { return !db::is_sync_media_path(path); });
    return needs;
}

}  // namespace seventhslide::signage
