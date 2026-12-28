#pragma once

// One library tab as QML sees it: a browser over one folder tree, with the
// same folder calls on every tab (images, videos and audio, Freeform, web
// pages), so MediaBrowser asks whichever library it shows without asking
// which one it is.
//
// The folder half is written once here, and so is the browser's build: the
// shown folder's folders that match the search, then the library's own rows.
// Each library says what is its own: its rows, how its items are keyed (media
// files by name, Freeform items and web pages by id), and what deleting a
// folder does to what is in it.
//
// Ids arrive as QML sends them, where -1 (any negative) means none: the root.

#include "library_models.hpp"
#include "qml_ids.hpp"

#include <seventhslide/db/folder_tree.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::db {
class FolderedRepository;
class SearchQuery;
}

namespace seventhslide::app {

class FolderLibrary : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("A library tab's folders: session.media.library(kind), session.freeformLibrary, session.webLibrary")

    Q_PROPERTY(seventhslide::app::MediaBrowserModel* browser READ browser CONSTANT)
    Q_PROPERTY(qint64 folderId READ folderId NOTIFY changed)

public:
    [[nodiscard]] MediaBrowserModel* browser() noexcept { return &browser_model_; }
    [[nodiscard]] qint64 folderId() const noexcept { return qml_id(folder_); }

    /// Browse ``tree``, from the root with an empty search.
    void attach_folders(db::FolderTree tree);
    /// Nothing to browse: back to the root, search cleared.
    void detach_folders();
    [[nodiscard]] bool has_folder(std::int64_t id) const;

    /// Build the browser again for the folder shown, the search and the rows:
    /// the shown folder's folders that match the search, then ``file_rows``;
    /// empty with no library open.
    void rebuild_browser();

    /// Show ``folder_id`` (-1: the root).
    Q_INVOKABLE void setFolder(qint64 folder_id);
    Q_INVOKABLE void folderUp();
    /// The shown folder's parent: -1 for the root, or at the root.
    Q_INVOKABLE qint64 folderParentId();
    /// A new folder inside the one shown; its id, or -1 once
    /// ``errorOccurred`` has said why.
    Q_INVOKABLE qint64 createFolder(const QString& name);
    /// A new folder in ``parent_id`` (-1: the root), whatever is shown: its
    /// "id", or as "error" why not.
    [[nodiscard]] QVariantMap create_folder(const QString& name, qint64 parent_id);
    /// Empty on success, else why not.
    Q_INVOKABLE QString renameFolder(qint64 folder_id, const QString& name);
    /// ``items`` (as this library keys them: see ``move_items``) and
    /// ``folders`` (each with the folders under it and what is in them), all
    /// or none: a refusal leaves every one as it was. An item already gone is
    /// passed over (an item library refuses only when none was left). Empty on
    /// success, else why not.
    Q_INVOKABLE QString deleteItems(const QVariantList& items, const QVariantList& folders);
    /// ``folder_id`` into ``new_parent_id`` (-1: the root), at ``at`` among its
    /// other folders (-1: last). Empty on success, else why not.
    Q_INVOKABLE QString moveFolder(qint64 folder_id, qint64 new_parent_id, int at = -1);
    /// ``items`` (as this library keys them: see ``move_items``) into
    /// ``folder_id`` (-1: the root), all or none. Empty on success, else why
    /// not.
    Q_INVOKABLE QString moveItems(const QVariantList& items, qint64 folder_id);
    /// ``moveItems`` for one item, to ``at`` among the folder's others (-1: last).
    [[nodiscard]] QString move_item(const QVariant& item, qint64 folder_id, int at);
    /// The rows of ``folder_id`` in this order (their browser entry ids).
    Q_INVOKABLE bool reorderItems(qint64 folder_id, const QVariantList& ordered_ids);
    Q_INVOKABLE bool reorderFolders(qint64 parent_id, const QVariantList& ordered_folder_ids);
    Q_INVOKABLE void setSearch(const QString& query);

signals:
    /// The folder shown, the search or the rows moved.
    void changed();
    /// See entry_error.hpp.
    void errorOccurred(const QString& message);

protected:
    explicit FolderLibrary(QObject* parent = nullptr);

    /// The folder shown; nullopt for the root.
    [[nodiscard]] std::optional<std::int64_t> folder() const noexcept { return folder_; }

    /// The shown folder's own rows that match ``query``. Thumbnails it asks
    /// for must be told of later, not in the call: the rows are not shown yet.
    [[nodiscard]] virtual std::vector<MediaBrowserEntry> file_rows(const db::SearchQuery& query) = 0;
    /// Delete ``items`` and ``folders`` (ids >= 0), each folder with the
    /// folders under it and what is in them, all or none, and rebuild. Empty
    /// on success, else why not.
    virtual QString delete_items(const QVariantList& items, const std::vector<std::int64_t>& folders) = 0;
    /// The open library's items where they are filed by id; null where they
    /// go by name, and the library moves and orders them itself.
    [[nodiscard]] virtual db::FolderedRepository* item_rows() { return nullptr; }
    /// Move ``items`` into ``folder`` (which exists; nullopt: the root), all
    /// or none. Empty on success, else why not.
    virtual QString move_items(const QVariantList& items, std::optional<std::int64_t> folder);
    /// Move ``item`` to ``at`` among the others in ``folder`` (nullopt: last).
    /// Empty on success, else why not.
    virtual QString place_item(const QVariant& item, std::optional<std::int64_t> folder,
                               std::optional<int> at);
    /// Put the rows ``ids`` of ``folder`` in that order. False when this
    /// library cannot.
    virtual bool reorder_items(std::optional<std::int64_t> folder,
                               const std::vector<std::int64_t>& ids);

private:
    void show_folder(std::optional<std::int64_t> folder);
    /// The shown folder's parent; nullopt for the root, or at the root.
    [[nodiscard]] std::optional<std::int64_t> parent_folder() const;
    /// Entry point ``entry`` that files items in ``folder_id`` by ``change``,
    /// with the browser rebuilt and announced after it. Empty on success, else
    /// why not.
    QString filed_by(const char* entry, qint64 folder_id,
                     const std::function<QString(std::optional<std::int64_t>)>& change);
    /// Entry point ``entry`` that makes ``change``: whether it made one, with
    /// the browser rebuilt and announced after it. A throw is reported.
    bool changed_by(const char* entry, const std::function<bool()>& change);

    MediaBrowserModel browser_model_;
    std::optional<db::FolderTree> tree_;
    std::optional<std::int64_t> folder_;
    /// The uid of ``folder_``; empty at the root.
    std::string folder_uid_;
    QString search_;
};

} // namespace seventhslide::app
