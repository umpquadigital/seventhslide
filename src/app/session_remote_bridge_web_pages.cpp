// SessionRemoteBridge's commands that read and change the library's web pages.

#include "session_remote_bridge.hpp"

#include "session_remote_bridge_internal.hpp"

#include "refusals.hpp"
#include "session_facade.hpp"
#include "web_library_controller.hpp"

#include <seventhslide/model/web_page.hpp>

#include <QString>
#include <QVariant>
#include <QVariantMap>

#include <cstdint>
#include <string>

namespace seventhslide::app {

using remote::CommandResult;
using namespace bridge_internal;

namespace {

/// ``page``, as WebLibraryController has one, with what ``args`` has in place
/// of its own.
void put_sent(QVariantMap& page, const nlohmann::json& args)
{
    for (const char* key : {"name", "url"}) {
        if (sent(args, key)) {
            page.insert(QString::fromLatin1(key), qs(args, key));
        }
    }
    for (const char* key : {"width", "height"}) {
        if (sent(args, key)) {
            page.insert(QString::fromLatin1(key), arg_int(args, key));
        }
    }
    if (sent(args, "zoom")) {
        page.insert(QStringLiteral("zoom"), qd(args, "zoom"));
    }
}

/// ``address`` is a file's. The console may show one; a client that could
/// would read any file of this computer from the page's picture.
bool names_a_file(const QString& address)
{
    const auto url = model::web_url_from_text(address.toStdString());
    return url && url->starts_with("file:");
}

} // namespace

CommandResult SessionRemoteBridge::invoke_web_page_command(remote::Command command,
                                                           const nlohmann::json& a)
{
    using remote::Command;
    auto* web = facade_.webLibrary();
    WireIds ids(facade_.open_library().database());

    const QString is_a_file = tr("A page added by another program must be on a website, not a file.");

    if (command == Command::WebPageCreate) {
        if (names_a_file(qs(a, "url"))) {
            return refused(is_a_file);
        }
        // -1, the top level, without one.
        QVariantMap page{{QStringLiteral("folderId"),
                          static_cast<qint64>(id_arg(ids, a, "folder", "web_folders"))}};
        put_sent(page, a);
        const auto made = web->savePage(-1, page);
        if (const auto error = made.value(QStringLiteral("error")).toString(); !error.isEmpty()) {
            return refused(error);
        }
        return CommandResult::good(nlohmann::json{
            {"page", ids.uid("web_pages", made.value(QStringLiteral("id")).toLongLong())}});
    }

    const std::int64_t id = id_arg(ids, a, "page", "web_pages");
    if (command == Command::WebPageDelete) {
        return from_error(web->delete_item(id));
    }
    QVariantMap page = web->page(id);
    if (page.isEmpty()) {
        return not_found(refusal::web_page_gone());
    }
    const QString url = page.value(QStringLiteral("url")).toString();
    if (command == Command::WebPageGet) {
        return CommandResult::good(nlohmann::json{
            {"page", a.at("page")},
            {"name", or_null(page.value(QStringLiteral("name")).toString())},
            {"url", or_null(url)},
            {"width", page.value(QStringLiteral("width")).toInt()},
            {"height", page.value(QStringLiteral("height")).toInt()},
            {"zoom", page.value(QStringLiteral("zoom")).toDouble()}});
    }
    if (command != Command::WebPageUpdate) {
        return refused(refusal::unknown_command());
    }
    // A file the console chose stays: what webPage.get answers can be sent
    // back.
    if (sent(a, "url") && qs(a, "url") != url && names_a_file(qs(a, "url"))) {
        return refused(is_a_file);
    }
    put_sent(page, a);
    return from_error(web->savePage(id, page).value(QStringLiteral("error")).toString());
}

} // namespace seventhslide::app
