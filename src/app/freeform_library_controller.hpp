#pragma once

// The Freeform document library.
//
// Owns the stored Freeform items, the folder tree they live in, the browser
// model QML binds to, and their thumbnails, and is the editor's document store.
// It borrows the outputs a thumbnail is rendered for (the library show's,
// read only), where the files live (the open library) and what previews
// render with. It makes what a rundown row or a live item showing an item
// carries (``item_data``, ``folder_items_data``, ``live_content``); the
// rundown controller adds the rows and LiveController plays them. It touches
// no show: a saved item reaches the shows through the application
// (``documentSaved``).
//
// SessionFacade owns one and exposes it as `session.freeformLibrary`.

#include "folder_library.hpp"
#include "freeform_document_store.hpp"
#include "library_models.hpp"
#include "open_library.hpp"
#include "preview_job.hpp"
#include "preview_resources.hpp"
#include "qml_ids.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/session/session.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::app {

class FreeformLibraryController : public FolderLibrary, public IFreeformDocumentStore {
    Q_OBJECT
    QML_ANONYMOUS

public:
    /// The Freeform documents live or cued anywhere: the files of their own
    /// they name stay when the rest are pruned.
    using LiveDocuments = std::function<std::vector<nlohmann::json>()>;

    /// Tiles are drawn for ``show``'s outputs, in its theme priority.
    FreeformLibraryController(OpenLibrary& library,
                              const session::Session& show,
                              PreviewResources& previews,
                              LiveDocuments live_documents,
                              QObject* parent = nullptr);

    void attach(db::Database& db);
    void detach();
    [[nodiscard]] bool attached() const noexcept override { return repo_ != nullptr; }

    /// Create a blank simple-mode Freeform item. Returns id or -1.
    Q_INVOKABLE qint64 createFreeform(const QString& name = QString());

    Q_INVOKABLE qint64 duplicateItem(qint64 freeform_id);

    /// Item ``freeform_id``, its thumbnails and its own files (deleteItems).
    QString delete_item(qint64 freeform_id);

    /// The data a rundown row of item ``freeform_id`` carries; nullopt when
    /// there is no such item.
    [[nodiscard]] std::optional<nlohmann::json> item_data(qint64 freeform_id) const;
    /// ``item_data`` for each item directly in folder ``folder_id``, in order.
    [[nodiscard]] std::vector<nlohmann::json> folder_items_data(qint64 folder_id) const;

    /// First-slide library thumb for ``image://freeformthumb/<freeformId>``.
    [[nodiscard]] QImage render_freeform_library_thumb(qint64 freeform_id, const QSize& size);
    /// ``render_freeform_library_thumb``, prepared here and painted (and the
    /// thumbnail stored) by whoever finishes it (see preview_job.hpp). GUI
    /// thread; elsewhere it only reads what is on disk.
    [[nodiscard]] PreviewJob prepare_library_thumb(qint64 freeform_id, const QSize& size);

    /// ``rebuild_browser``.
    void rebuild_freeform_browser() { rebuild_browser(); }
    /// Times the browser has been built with a library open (tests).
    [[nodiscard]] std::uint64_t browser_builds() const noexcept { return browser_builds_; }

    [[nodiscard]] db::FreeformRepository* repo() noexcept { return repo_.get(); }

    // --- IFreeformDocumentStore ------------------------------------------
    /// Says why on ``errorOccurred`` when the stored document cannot be read.
    [[nodiscard]] std::optional<freeform::Document> load_freeform_document(
        std::int64_t id) override;
    /// Every file ``doc`` names is item ``id``'s own once it is stored
    /// (``own_files``).
    [[nodiscard]] QString commit_freeform_document(std::int64_t id,
                                                   const freeform::Document& doc) override;
    [[nodiscard]] std::string freeform_media_owner(std::int64_t id) override;
    void freeform_document_closed(std::int64_t id) override;

    /// Library item ``id`` as live content, tagged with its id. nullopt when
    /// it cannot be loaded.
    [[nodiscard]] std::optional<session::LiveFreeformContent> live_content(std::int64_t id);
    /// ``document``, stored as library item ``id``, as live content.
    [[nodiscard]] static session::LiveFreeformContent live_content(std::int64_t id,
                                                                   freeform::Document document);
    /// Store ``doc`` as a new item in the library root, with its thumbnails,
    /// every file it names its own. ``owner`` is the uid it is stored under
    /// when files were brought into it for it already (freeform/own_media.hpp);
    /// empty, it takes a new one. Returns its id, or -1 without a library.
    [[nodiscard]] qint64 add_document(freeform::Document doc, std::string owner = {});

    /// ``doc`` naming only ``owner``'s own files (freeform::take_own_media),
    /// a library file taken in under the title the library gives it: an
    /// item's, or a schedule entry's copy saved from the Freeform editor.
    /// Says on ``errorOccurred`` when a file could not be taken.
    void own_files(freeform::Document& doc, const std::string& owner);

    /// The files of each owner's folder that no document names any more go
    /// (freeform::remove_unnamed_own_media): those of ``owners``, or with
    /// none given, of every owner. Nothing goes from a library only viewed.
    void prune_own_media(const std::vector<std::string>& owners = {});

signals:
    /// Item ``freeformId`` was saved as ``stored`` (naming its own files):
    /// whatever shows it live shows that in place (``live_content``). Rundown
    /// rows keep their own copy.
    void documentSaved(qint64 freeformId, const seventhslide::freeform::Document& stored);

protected:
    // --- FolderLibrary: items keyed by id ---
    [[nodiscard]] std::unordered_map<std::int64_t, int> folder_item_counts() override;
    /// The folder's items found by name, each with its thumbnail's URL.
    [[nodiscard]] FileRows file_rows(const db::SearchQuery& query) override;
    /// Items and folders with the items in them, their thumbnails and their
    /// own files.
    QString delete_items(const QVariantList& items, const std::vector<std::int64_t>& folders) override;
    QString move_items(const QVariantList& items, std::optional<std::int64_t> folder) override;
    bool reorder_items(std::optional<std::int64_t> folder,
                       const std::vector<std::int64_t>& ids) override;

private:
    void remove_freeform_library_thumbs(std::int64_t freeform_id);
    /// The uids of every item.
    [[nodiscard]] std::set<std::string> item_uids();

    OpenLibrary& library_;
    const session::Session& show_;
    PreviewResources& previews_;
    LiveDocuments live_documents_;
    std::uint64_t browser_builds_ = 0;
    std::unique_ptr<db::FreeformRepository> repo_;
};

} // namespace seventhslide::app
