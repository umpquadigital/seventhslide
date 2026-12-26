#include "media_library.hpp"

#include "media_controller.hpp"
#include "qml_ids.hpp"

#include <seventhslide/util/leaf_filename.hpp>

#include <string>
#include <vector>

namespace seventhslide::app {

MediaLibrary::MediaLibrary(MediaController& media, db::MediaKind kind, QObject* parent)
    : FolderLibrary(parent)
    , media_(media)
    , kind_(kind)
{
}

bool MediaLibrary::attached() const
{
    return media_.attached();
}

FolderLibrary::FileRows MediaLibrary::file_rows(const db::SearchQuery& /*query*/)
{
    return media_.media_file_rows(kind_);
}

void MediaLibrary::announce()
{
    emit media_.changed();
}

QString MediaLibrary::delete_items(const QVariantList& items, const std::vector<std::int64_t>& folders)
{
    return media_.delete_media(kind_, ids_from_list(QVariant(items).toStringList()), folders);
}

QString MediaLibrary::move_items(const QVariantList& items, std::optional<std::int64_t> folder)
{
    std::vector<std::string> filenames;
    for (const auto& item : items) {
        if (auto fn = util::leaf_filename(item.toString().toStdString()); !fn.empty()) {
            filenames.push_back(std::move(fn));
        }
    }
    media_.media_repo_->move_filenames_to_folder(kind_, filenames, folder);
    return {};
}

bool MediaLibrary::reorder_items(std::optional<std::int64_t> folder,
                                 const std::vector<std::int64_t>& ids)
{
    if (!folder) {
        return false;
    }
    media_.media_repo_->reorder_folder_items(kind_, *folder, ids);
    return true;
}

} // namespace seventhslide::app
