#include "seventhslide/db/media_kind.hpp"

#include "seventhslide/model/content.hpp"
#include "seventhslide/model/static_media.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>

namespace seventhslide::db {
namespace {

constexpr std::array<std::string_view, 7> k_image_extensions = {
    ".jpg", ".jpeg", ".png", ".gif", ".webp", ".bmp", ".svg"};
constexpr std::array<std::string_view, 6> k_video_extensions = {
    ".mp4", ".webm", ".ogg", ".mov", ".avi", ".mkv"};
// ``.ogg`` is both: an Ogg file can hold either, so its tab decides.
constexpr std::array<std::string_view, 10> k_audio_extensions = {
    ".mp3", ".wav", ".m4a", ".aac", ".flac", ".ogg", ".oga", ".opus", ".aif", ".aiff"};

constexpr std::uintmax_t k_mib = 1024ull * 1024ull;

/// What a kind has of its own.
struct KindRow {
    MediaTables tables;
    std::string_view subdir;
    std::string_view item_type;
    std::span<const std::string_view> extensions;
    std::uintmax_t max_import_bytes;
};

/// By ``media_index``.
constexpr std::array<KindRow, k_media_kinds.size()> k_kinds = {{
    {{"image_files", "image_folders", "image_folder_items"},
     model::k_images_subdir, model::k_item_type_image, k_image_extensions, 50 * k_mib},
    {{"video_files", "video_folders", "video_folder_items"},
     model::k_videos_subdir, model::k_item_type_video, k_video_extensions, 8 * 1024 * k_mib},
    {{"audio_files", "audio_folders", "audio_folder_items"},
     model::k_audio_subdir, model::k_item_type_audio, k_audio_extensions, 2 * 1024 * k_mib},
}};
static_assert(!k_kinds.back().subdir.empty(), "every kind in k_media_kinds has its row");

[[nodiscard]] constexpr const KindRow& row_of(MediaKind kind) noexcept
{
    return k_kinds[media_index(kind)];
}

}  // namespace

MediaTables media_tables(MediaKind kind) noexcept
{
    return row_of(kind).tables;
}

std::string_view media_subdir(MediaKind kind) noexcept
{
    return row_of(kind).subdir;
}

std::string_view media_item_type(MediaKind kind) noexcept
{
    return row_of(kind).item_type;
}

std::span<const std::string_view> media_extensions(MediaKind kind) noexcept
{
    return row_of(kind).extensions;
}

std::uintmax_t max_import_bytes(MediaKind kind) noexcept
{
    return row_of(kind).max_import_bytes;
}

bool is_media_filename(MediaKind kind, std::string_view name)
{
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    const auto ext = util::to_lower(name.substr(dot));
    const auto allowed = media_extensions(kind);
    return std::find(allowed.begin(), allowed.end(), ext) != allowed.end();
}

bool is_any_media_filename(std::string_view name)
{
    return std::any_of(k_media_kinds.begin(), k_media_kinds.end(),
                       [&](MediaKind kind) { return is_media_filename(kind, name); });
}

}  // namespace seventhslide::db
