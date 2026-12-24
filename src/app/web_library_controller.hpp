#pragma once

// The Browser tab's web pages: the stored pages, the folder tree they live
// in, and the browser model QML binds to.
//
// SessionFacade owns one and exposes it as `session.webLibrary`. Its folder
// calls are every library's (FolderLibrary); its pages are keyed by id. It
// makes what a rundown row or a live item showing a page carries
// (``item_data``, ``folder_items_data``); the rundown controller adds the
// rows and LiveController plays them.

#include "folder_library.hpp"
#include "library_models.hpp"
#include "qml_ids.hpp"
#include "web_renderer.hpp"
#include "web_thumbs.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/model/web_page.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <nlohmann/json.hpp>

#include <memory>
#include <optional>
#include <vector>

namespace seventhslide::app {

class OpenLibrary;

class WebLibraryController : public FolderLibrary {
    Q_OBJECT
    QML_ANONYMOUS

    /// The least and most a page's width or height may be.
    Q_PROPERTY(int minSide READ minSide CONSTANT)
    Q_PROPERTY(int maxSide READ maxSide CONSTANT)
    /// More pixels than this (4K) and the page dialog warns of the cost.
    Q_PROPERTY(int heavyPixels READ heavyPixels CONSTANT)

public:
    /// The pages' thumbnails are kept in ``library``'s thumbs folder.
    explicit WebLibraryController(const OpenLibrary& library, QObject* parent = nullptr);
    ~WebLibraryController() override;

    /// How pages are drawn for their thumbnails.
    void set_renderer_factory(const WebRendererFactory& factory);
    [[nodiscard]] WebThumbs& thumbs() noexcept { return thumbs_; }

    void attach(db::Database& db);
    void detach();

    [[nodiscard]] db::WebPageRepository* repo() noexcept { return repo_.get(); }
    [[nodiscard]] static int minSide() noexcept { return model::k_web_min_side; }
    [[nodiscard]] static int maxSide() noexcept { return model::k_web_max_side; }
    [[nodiscard]] static int heavyPixels() noexcept { return model::k_web_heavy_pixels; }

    // --- pages ---
    /// A page as ``{id, uid, name, url, width, height, zoom}``; empty when
    /// gone.
    Q_INVOKABLE QVariantMap page(qint64 page_id);
    /// The id now of the page of uid ``uid``; 0, which no page has, when it
    /// is gone.
    Q_INVOKABLE qint64 pageIdFor(const QString& uid);
    /// Save ``fields`` (``name``, ``url``, ``width``, ``height``, ``zoom``) as
    /// a new page, or over page ``page_id`` (>= 0). A new one goes in folder
    /// ``folderId`` (-1: the root), or without it in the one showing.
    /// Returns ``{id}``, or ``{error}`` saying why not.
    Q_INVOKABLE QVariantMap savePage(qint64 page_id, const QVariantMap& fields);
    /// The URL ``text`` stands for, as it would be saved; empty when it is not
    /// one a page can show.
    Q_INVOKABLE QString urlFromText(const QString& text) const;
    /// The data a rundown row or a live item showing page ``page_id``
    /// carries; nullopt when there is no such page.
    [[nodiscard]] std::optional<nlohmann::json> item_data(qint64 page_id) const;
    /// ``item_data`` for each page of folder ``folder_id``, in order.
    [[nodiscard]] std::vector<nlohmann::json> folder_items_data(qint64 folder_id) const;
    Q_INVOKABLE qint64 duplicateItem(qint64 page_id);
    /// Page ``page_id`` (deleteItems).
    QString delete_item(qint64 page_id);

protected:
    // --- FolderLibrary: pages keyed by id ---
    [[nodiscard]] bool attached() const override { return repo_ != nullptr; }
    [[nodiscard]] std::unordered_map<std::int64_t, int> folder_item_counts() override;
    /// The folder's pages, found by name or address; then the thumbnails of
    /// those without one are asked for.
    [[nodiscard]] FileRows file_rows(const db::SearchQuery& query) override;
    QString delete_items(const QVariantList& items, const std::vector<std::int64_t>& folders) override;
    QString move_items(const QVariantList& items, std::optional<std::int64_t> folder) override;
    bool reorder_items(std::optional<std::int64_t> folder,
                       const std::vector<std::int64_t>& ids) override;

private:
    const OpenLibrary& library_;
    /// The library's database while one is attached.
    db::Database* db_ = nullptr;
    std::unique_ptr<db::WebPageRepository> repo_;
    WebThumbs thumbs_;
    /// A rebuild for new thumbnails is queued.
    bool thumbs_posted_ = false;
};

} // namespace seventhslide::app
