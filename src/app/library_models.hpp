#pragma once

// List models of the library: a passage's verses, and the rows of a tab with
// folders.

#include <seventhslide/model/library.hpp>

#include <QtQml/qqmlregistration.h>
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QString>

#include <cstdint>
#include <string>
#include <vector>

namespace seventhslide::app {

/// Per-verse rows for the library Bibles tab (search results / chapter browse).
class BibleVerseListModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The session owns its list models; QML reads their roles by name")
public:
    enum Roles { VerseNumRole = Qt::UserRole + 1, TextRole };
    Q_ENUM(Roles)
    using QAbstractListModel::QAbstractListModel;
    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    void set_verses(std::vector<model::BibleVerse> verses);

private:
    friend struct RowSteps;

    std::vector<model::BibleVerse> verses_;
};

/// One row in the enter-folder media browser (parent / folder / file).
struct MediaBrowserEntry {
    enum class Kind { Parent, Folder, File };
    Kind kind = Kind::File;
    std::int64_t id = -1;       ///< Folder id (Folder) or item id (File); unused for Parent.
    std::string name;
    std::string filename;       ///< File only.
    std::string thumb_url;      ///< ``image://mediathumb`` thumb for images and videos; empty for sound/folder.

    [[nodiscard]] bool operator==(const MediaBrowserEntry&) const = default;
};

class MediaBrowserModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The session owns its list models; QML reads their roles by name")
public:
    enum Roles {
        KindRole = Qt::UserRole + 1,
        IdRole,
        NameRole,
        FilenameRole,
        ThumbUrlRole
    };
    Q_ENUM(Roles)
    using QAbstractListModel::QAbstractListModel;
    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    /// The rows now. ``view`` names what they are a view of (a folder and a
    /// search): the same one changes by the rows that changed, a row in
    /// another place moving there, and stays where it is scrolled; another
    /// starts over, from the top.
    void set_entries(std::vector<MediaBrowserEntry> entries, const QString& view = {});
    /// The ids of the folders (``kind`` "folder") or of the files ("file"),
    /// in order; an entry of no id is left out.
    Q_INVOKABLE QVariantList entryIds(const QString& kind) const;

private:
    friend struct RowSteps;

    std::vector<MediaBrowserEntry> entries_;
    QString view_;
};

} // namespace seventhslide::app
