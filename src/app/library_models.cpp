#include "library_models.hpp"
#include "list_model_replace.hpp"

#include <seventhslide/util/find.hpp>

#include <tuple>

namespace seventhslide::app {

// --- BibleVerseListModel ---

int BibleVerseListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(verses_.size());
}

QVariant BibleVerseListModel::data(const QModelIndex& index, int role) const
{
    const auto* found = util::at(verses_, index.row());
    if (found == nullptr) {
        return {};
    }
    const auto& v = *found;
    switch (role) {
    case VerseNumRole:
        return v.verse_num;
    case TextRole:
        return QString::fromStdString(v.text);
    default:
        return {};
    }
}

QHash<int, QByteArray> BibleVerseListModel::roleNames() const
{
    return {{VerseNumRole, "verseNum"}, {TextRole, "text"}};
}

void BibleVerseListModel::set_verses(std::vector<model::BibleVerse> verses)
{
    // Another chapter is another list.
    RowSteps::replace(*this, verses_, std::move(verses), [](const model::BibleVerse& v) {
        return std::tuple(v.bible_id, v.book, v.chapter, v.verse_num);
    });
}

// --- MediaBrowserModel ---

int MediaBrowserModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(entries_.size());
}

QVariant MediaBrowserModel::data(const QModelIndex& index, int role) const
{
    const auto* found = util::at(entries_, index.row());
    if (found == nullptr) {
        return {};
    }
    const auto& e = *found;
    switch (role) {
    case KindRole:
        switch (e.kind) {
        case MediaBrowserEntry::Kind::Parent:
            return QStringLiteral("parent");
        case MediaBrowserEntry::Kind::Folder:
            return QStringLiteral("folder");
        case MediaBrowserEntry::Kind::File:
            return QStringLiteral("file");
        }
        return {};
    case IdRole:
        return static_cast<qint64>(e.id);
    case NameRole:
        return QString::fromStdString(e.name);
    case FilenameRole:
        return QString::fromStdString(e.filename);
    case ThumbUrlRole:
        return QString::fromStdString(e.thumb_url);
    default:
        return {};
    }
}

QHash<int, QByteArray> MediaBrowserModel::roleNames() const
{
    return {{KindRole, "kind"},
            {IdRole, "entryId"},
            {NameRole, "name"},
            {FilenameRole, "filename"},
            {ThumbUrlRole, "thumbUrl"}};
}

void MediaBrowserModel::set_entries(std::vector<MediaBrowserEntry> entries, const QString& view)
{
    if (view != view_) {
        view_ = view;
        beginResetModel();
        entries_ = std::move(entries);
        endResetModel();
        return;
    }
    RowSteps::replace(
        *this, entries_, std::move(entries),
        [](const MediaBrowserEntry& e) {
            return std::tuple<int, std::int64_t, std::string>{static_cast<int>(e.kind), e.id, e.filename};
        },
        Reordered::Carried);
}

QVariantList MediaBrowserModel::entryIds(const QString& kind) const
{
    using Kind = MediaBrowserEntry::Kind;
    const auto want = kind == QLatin1String("folder") ? Kind::Folder : Kind::File;
    QVariantList out;
    for (const auto& e : entries_) {
        if (e.kind == want && e.id >= 0) {
            out.push_back(static_cast<qint64>(e.id));
        }
    }
    return out;
}

} // namespace seventhslide::app
