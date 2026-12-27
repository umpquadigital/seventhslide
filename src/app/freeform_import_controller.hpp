#pragma once

// Import: a Freeform file (.ssff, .ssfb) or a service's package (.zip) into
// the open library. ``readFile`` checks the file on a worker and says what it
// holds; ``importRead`` then brings in what the window chose. The files come
// out on the worker; the folders, files, items and service are made on the GUI
// thread in one transaction, and a failure leaves none of them. The fonts go to
// the font controller after it. What the library has is not changed. Each
// request reports once.
//
// SessionFacade owns one and exposes it as ``session.freeformImport``.

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QVariantMap>

#include <atomic>
#include <memory>
#include <string>

namespace seventhslide::session {
class Session;
}

namespace seventhslide::exchange {
struct OpenedFile;
}

namespace seventhslide::app {

class FontController;
class FreeformLibraryController;
class LibraryController;
class MediaController;
class OpenLibrary;

class FreeformImportController : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    /// A file is being read or imported.
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    /// 0 to 1 through the import under way.
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)

public:
    FreeformImportController(session::Session& session,
                             OpenLibrary& open_library,
                             FreeformLibraryController& freeform,
                             MediaController& media,
                             FontController& fonts,
                             LibraryController& library,
                             QObject* parent = nullptr);
    ~FreeformImportController() override;

    /// Read the file at ``url`` (a path or file:// URL). ``fileRead`` reports
    /// it under the id returned: ``{error}`` when it cannot be imported, else
    /// what it holds (see the .cpp's ``summary``).
    Q_INVOKABLE qint64 readFile(const QString& url);
    /// Import what was read, as chosen: ``{items: [index...], mapping:
    /// [outputId or "" per file output], folderName, addService,
    /// addItemsToLibrary}``. ``importFinished`` reports it: ``{ok, error,
    /// items, files, fonts, serviceId, notes}``.
    Q_INVOKABLE qint64 importRead(const QVariantMap& choices);
    /// Let go of what was read.
    Q_INVOKABLE void discardRead();
    /// Stop the read or import under way: it reports as stopped and leaves
    /// nothing behind.
    Q_INVOKABLE void cancel();
    /// The file name patterns of Freeform files (``"*.ssff *.ssfb"``) and of
    /// service packages (``"*.zip"``), for a file dialog's filters.
    Q_INVOKABLE [[nodiscard]] QString freeformFilePatterns() const;
    Q_INVOKABLE [[nodiscard]] QString packageFilePatterns() const;

    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] double progress() const noexcept { return progress_; }

    /// The library is closing: what was read goes, and the work under way is
    /// stopped and its result dropped.
    void library_closing();

    // What an import is made of, on its way between the GUI thread and the
    // worker (freeform_import_internal.hpp): public only so the helpers of
    // the two .cpp files can name them.
    struct Need;
    struct Got;
    struct Extracted;

signals:
    void fileRead(qint64 requestId, const QVariantMap& summary);
    void importFinished(qint64 requestId, const QVariantMap& result);
    void busyChanged();
    void progressChanged();

private:
    using CancelFlag = std::shared_ptr<std::atomic<bool>>;

    [[nodiscard]] qint64 refuse_read(const QString& why);
    [[nodiscard]] qint64 refuse_import(const QString& why);
    void set_busy(bool busy);
    void set_progress(double progress);
    /// What the window shows of ``read_``.
    [[nodiscard]] QVariantMap summary() const;
    /// Why the open library cannot take an import, or empty.
    [[nodiscard]] QString why_not_here() const;
    void commit(qint64 id, const std::shared_ptr<Extracted>& extracted, const CancelFlag& cancelled);

    session::Session& session_;
    OpenLibrary& open_library_;
    FreeformLibraryController& freeform_;
    MediaController& media_;
    FontController& fonts_;
    LibraryController& library_;

    std::shared_ptr<exchange::OpenedFile> read_;
    std::string read_name_;
    /// Each item's preview as a ``data:`` URL, made on the worker.
    QStringList read_previews_;
    qint64 last_request_id_ = 0;
    bool busy_ = false;
    double progress_ = 0.0;
    CancelFlag cancelled_ = std::make_shared<std::atomic<bool>>(false);
    QThreadPool pool_;
};

}  // namespace seventhslide::app
