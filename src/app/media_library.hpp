#pragma once

// One media kind's library tab (images, videos or audio), its files keyed by
// name. MediaController keeps the work only it can do: the files, their
// thumbnails, and what the services still play.

#include "folder_library.hpp"

#include <seventhslide/db/media_kind.hpp>

#include <QtQml/qqmlregistration.h>
#include <QString>

namespace seventhslide::app {

class MediaController;

class MediaLibrary final : public FolderLibrary {
    Q_OBJECT
    QML_ANONYMOUS

public:
    MediaLibrary(MediaController& media, db::MediaKind kind, QObject* parent);

protected:
    /// The folder's files, as ``MediaController::media_file_rows`` lists
    /// them.
    [[nodiscard]] std::vector<MediaBrowserEntry> file_rows(const db::SearchQuery& query) override;
    /// ``items`` are filenames; folders go with the files in them, as
    /// ``MediaController::delete_media`` describes.
    QString delete_items(const QVariantList& items, const std::vector<std::int64_t>& folders) override;
    /// ``items`` are filenames. A file leaves every folder it was in.
    QString move_items(const QVariantList& items, std::optional<std::int64_t> folder) override;
    /// ``item`` is a filename. Given a place in a folder that holds it, it
    /// stays in its others; the root's files have no order of their own.
    QString place_item(const QVariant& item, std::optional<std::int64_t> folder,
                       std::optional<int> at) override;
    /// ``ids`` are the folder's file rows; the root's files have no order of
    /// their own.
    bool reorder_items(std::optional<std::int64_t> folder,
                       const std::vector<std::int64_t>& ids) override;

private:
    MediaController& media_;
    db::MediaKind kind_;
};

} // namespace seventhslide::app
