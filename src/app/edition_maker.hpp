#pragma once

// The editions this computer would send signage machines
// (signage/edition.hpp): a program's records read from the open library as
// they stand here, edits not yet synced among them, and its files' digests
// worked out off the window's thread, one edition at a time.
//
// Seam: Qt Core + Qt Sql through db/. Call on the GUI thread.

#include <seventhslide/signage/edition.hpp>

#include <QObject>
#include <QString>
#include <QThreadPool>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace seventhslide::app {

class OpenLibrary;

class EditionMaker final : public QObject {
    Q_OBJECT

public:
    /// Where library ``uid`` keeps its media files' hashes
    /// (``sync::PieceHashes``); empty for nowhere.
    using Pieces = std::function<std::filesystem::path(const std::string& uid)>;
    /// The edition made, or why it was not.
    using Made = std::function<void(std::shared_ptr<const signage::Edition> edition, const QString& why)>;

    EditionMaker(OpenLibrary& library, Pieces pieces, QObject* parent = nullptr);
    ~EditionMaker() override;
    EditionMaker(const EditionMaker&) = delete;
    EditionMaker& operator=(const EditionMaker&) = delete;
    EditionMaker(EditionMaker&&) = delete;
    EditionMaker& operator=(EditionMaker&&) = delete;

    /// Make the edition of program ``program_id`` for ``machine``. ``done``
    /// is called once this returned, whatever came of it, unless this is gone.
    void make(std::int64_t program_id, const std::string& machine, Made done);

private:
    OpenLibrary& library_;
    Pieces pieces_;
    QThreadPool pool_;
};

}  // namespace seventhslide::app
