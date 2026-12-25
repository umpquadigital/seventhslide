// SessionRemoteBridge's library lists: one page of the songs, the media, the
// Bibles, the services and the rest, by the kind asked for.

#include "session_remote_bridge.hpp"

#include "session_remote_bridge_internal.hpp"

#include "freeform_library_controller.hpp"
#include "library_controller.hpp"
#include "live_library_controller.hpp"
#include "rundown_controller.hpp"
#include "session_facade.hpp"
#include "show_console.hpp"
#include "song_list_model.hpp"
#include "web_library_controller.hpp"
#include "web_thumbs.hpp"

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/media_listing.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/search_text.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/util/strings.hpp>

#include <QString>
#include <QVariant>
#include <QVariantMap>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::app {

using namespace bridge_internal;

namespace {

/// One page of a list as it is made: every match is counted for the total, and
/// only those in the window asked for are kept.
class PageRows {
public:
    PageRows(int offset, int limit) : offset_(offset), limit_(limit) {}

    /// Count the next match; true when it is in the window, to be added.
    [[nodiscard]] bool take()
    {
        const std::int64_t at = total_++;
        return at >= offset_ && at < static_cast<std::int64_t>(offset_) + limit_;
    }

    void add_item(nlohmann::json row)
    {
        row["type"] = "item";
        rows_.push_back(std::move(row));
    }
    void add_folder(const std::string& id, const std::string& name)
    {
        rows_.push_back({{"type", "folder"}, {"id", id}, {"name", name}});
    }

    /// The window, with the total and the offset it starts at.
    [[nodiscard]] nlohmann::json page() &&
    {
        return {{"total", total_}, {"offset", offset_}, {"rows", std::move(rows_)}};
    }

private:
    int offset_;
    int limit_;
    int total_ = 0;
    nlohmann::json rows_ = nlohmann::json::array();
};

/// What every list is made from.
struct Listing {
    SessionFacade& facade;
    const remote::LibraryQuery& q;
    WireIds ids;
    /// The rule every library search here follows.
    db::SearchQuery search;
    PageRows rows;

    [[nodiscard]] bool matches(const std::string& name) const
    {
        return search.matches(std::string_view(name));
    }
};

/// The folder a list shows: ``none`` for the top level, ``gone`` when the one
/// asked for is not there, whose list is empty.
struct ListedFolder {
    std::optional<std::int64_t> id;
    bool gone = false;
};

ListedFolder listed_folder(Listing& l, std::string_view table)
{
    if (l.q.folder.empty()) {
        return {};
    }
    const std::int64_t id = l.ids.id(table, l.q.folder);
    return id < 0 ? ListedFolder{std::nullopt, true} : ListedFolder{id, false};
}

/// Add ``folders``, rows of ``table``, that match the search.
template <class Folders>
void add_folders(Listing& l, std::string_view table, const Folders& folders)
{
    for (const auto& folder : folders) {
        if (folder.id && l.matches(folder.name) && l.rows.take()) {
            l.rows.add_folder(l.ids.uid(table, folder.id), folder.name);
        }
    }
}

/// By the console's own search: title, authors, songbooks, topics, key and
/// lyrics, ranked as its list ranks them; a song found by its lyrics names the
/// line.
void list_songs(Listing& l)
{
    const QString query = QString::fromStdString(l.q.query);
    for (const auto& song : l.facade.library()->songs()->search(query)) {
        if (l.rows.take()) {
            l.rows.add_item({{"id", l.ids.uid("songs", song.id)},
                             {"title", song.title.toStdString()},
                             {"authors", or_null(song.authors)},
                             {"matchedLine", or_null(song.matched_line)}});
        }
    }
}

void list_freeform(Listing& l)
{
    auto* repo = l.facade.freeform_repo();
    const auto folder = listed_folder(l, "freeform_folders");
    if (repo == nullptr || folder.gone) {
        return;
    }
    add_folders(l, "freeform_folders", repo->folders().children(folder.id));
    const auto thumbs = l.facade.freeformLibrary()->thumbs_revision();
    // The browser rows: a name needs no document.
    for (const auto& item : repo->list_browser_rows(folder.id)) {
        if (l.matches(item.name) && l.rows.take()) {
            // The picture is named by its first slide, the output that slide
            // is drawn for, and what it is drawn with.
            l.rows.add_item({{"id", l.ids.uid("freeform_items", item.id)},
                             {"name", item.name},
                             {"revision",
                              item.thumb_output_id + '-' + item.thumb_key + '-' + thumbs}});
        }
    }
}

void list_media(Listing& l, db::MediaKind kind)
{
    auto* repo = l.facade.media_repo();
    const std::string_view table = db::media_tables(kind).folders;
    const auto folder = listed_folder(l, table);
    if (repo == nullptr || folder.gone) {
        return;
    }
    // As the console's browser lists it, search and all.
    const auto listing = db::list_media(*repo, kind, folder.id, l.q.query);
    add_folders(l, table, listing.folders);
    for (const auto& [item_id, file] : listing.files) {
        if (l.rows.take()) {
            l.rows.add_item({{"filename", file.filename}, {"title", file.title()}});
        }
    }
}

void list_web_pages(Listing& l)
{
    auto* repo = l.facade.webLibrary()->repo();
    const auto folder = listed_folder(l, "web_folders");
    if (repo == nullptr || folder.gone) {
        return;
    }
    add_folders(l, "web_folders", repo->folders().children(folder.id));
    for (const auto& page : repo->list_items_in_folder(folder.id)) {
        if (page.id && l.matches(page.name) && l.rows.take()) {
            // The still is named by its look, so it is asked for again exactly
            // when the page changes.
            l.rows.add_item({{"id", l.ids.uid("web_pages", page.id)},
                             {"name", page.name},
                             {"url", page.url},
                             {"revision", WebThumbs::key_of(page)}});
        }
    }
}

void list_bibles(Listing& l)
{
    auto* repo = l.facade.bible_repo();
    if (repo == nullptr) {
        return;
    }
    for (const auto& row : repo->list_all()) {
        // A Bible switched off in Settings is not offered anywhere.
        if (row.id && row.enabled && l.matches(row.name) && l.rows.take()) {
            l.rows.add_item({{"id", l.ids.uid("bibles", row.id)}, {"name", row.name}});
        }
    }
}

/// The books, chapters or verses of the Bible the query names; none of one
/// that is not there.
void list_bible_parts(Listing& l)
{
    auto* repo = l.facade.bible_repo();
    const std::int64_t bible = l.ids.id("bibles", l.q.bible);
    if (repo == nullptr || bible < 0) {
        return;
    }
    if (l.q.kind == "bible-books") {
        for (const auto& book : repo->list_books(bible)) {
            if (l.matches(book) && l.rows.take()) {
                l.rows.add_item({{"book", book}});
            }
        }
    } else if (l.q.kind == "bible-chapters") {
        for (const int chapter : repo->list_chapters(bible, l.q.book)) {
            if (l.rows.take()) {
                l.rows.add_item({{"chapter", chapter}});
            }
        }
    } else if (l.q.chapter > 0) {
        for (const auto& verse : repo->get_chapter(bible, l.q.book, l.q.chapter)) {
            if (l.rows.take()) {
                l.rows.add_item({{"verse", verse.verse_num}, {"text", verse.text}});
            }
        }
    }
}

/// How long a read of the Live tab keeps sources looked for: the client
/// reads it again well within it while its tab shows.
constexpr std::chrono::milliseconds k_live_lease{5000};

void list_live_sources(Listing& l)
{
    auto* live = l.facade.liveLibrary();
    // Read again while a client shows them; looked for until then.
    live->keep_searching_for(k_live_lease);
    const auto thumbs = live->thumbnails_revision();
    for (const QVariant& entry : live->library_sources()) {
        const QVariantMap source = entry.toMap();
        const auto said = [&source](const char* key) {
            return source.value(QLatin1String(key)).toString().toStdString();
        };
        if (!l.matches(said("name")) || !l.rows.take()) {
            continue;
        }
        // A stream's address without its passphrase or key.
        l.rows.add_item(
            {{"id", model::live_source_id({said("kind"), said("name"), said("url")})},
             {"kind", said("kind")},
             {"kindLabel", said("kindLabel")},
             {"name", said("name")},
             {"detail", or_null(said("detail"))},
             {"signal", or_null(said("signal"))},
             {"live", source.value(QStringLiteral("live")).toBool()},
             {"url", or_null(model::stream_display_name(said("url")))},
             {"revision", thumbs}});
    }
}

void list_services(Listing& l)
{
    auto* repo = l.facade.service_repo();
    if (repo == nullptr) {
        return;
    }
    const std::string tag = util::trim(l.q.tag);
    const std::int64_t open_id = l.facade.library_show().rundown()->serviceId();
    for (const auto& service : repo->list_services()) {
        const auto tagged = [&service](const auto& is) {
            return std::ranges::any_of(service.tags, is);
        };
        const bool listed =
            service.id
            && (tag.empty()
                || tagged([&tag](const std::string& t) { return util::iequals(t, tag); }))
            && (l.matches(service.name)
                || tagged([&l](const std::string& t) { return l.matches(t); }));
        if (listed && l.rows.take()) {
            l.rows.add_item({{"id", l.ids.uid("services", service.id)},
                             {"name", service.name},
                             {"serviceAt", or_null(service.service_at)},
                             {"createdAt", or_null(service.created_at)},
                             {"tags", service.tags},
                             {"open", open_id >= 0 && *service.id == open_id}});
        }
    }
}

void list_service_tags(Listing& l)
{
    auto* repo = l.facade.service_repo();
    if (repo == nullptr) {
        return;
    }
    for (const auto& tag : db::service_tag_counts(repo->list_services())) {
        if (l.matches(tag.name) && l.rows.take()) {
            l.rows.add_item({{"name", tag.name}, {"count", tag.count}});
        }
    }
}

} // namespace

std::optional<nlohmann::json> SessionRemoteBridge::library_page(const remote::LibraryQuery& q) const
{
    Listing l{facade_, q, WireIds(facade_.open_library().database()),
              db::SearchQuery(std::string_view(q.query)), PageRows(q.offset, q.limit)};
    if (q.kind == "songs") {
        list_songs(l);
    } else if (q.kind == "freeform") {
        list_freeform(l);
    } else if (q.kind == "images") {
        list_media(l, db::MediaKind::Image);
    } else if (q.kind == "videos") {
        list_media(l, db::MediaKind::Video);
    } else if (q.kind == "audio") {
        list_media(l, db::MediaKind::Audio);
    } else if (q.kind == "web-pages") {
        list_web_pages(l);
    } else if (q.kind == "bibles") {
        list_bibles(l);
    } else if (q.kind == "bible-books" || q.kind == "bible-chapters" || q.kind == "bible-verses") {
        list_bible_parts(l);
    } else if (q.kind == "live-sources") {
        list_live_sources(l);
    } else if (q.kind == "services") {
        list_services(l);
    } else if (q.kind == "service-tags") {
        list_service_tags(l);
    } else {
        return std::nullopt;
    }
    return std::move(l.rows).page();
}

} // namespace seventhslide::app
