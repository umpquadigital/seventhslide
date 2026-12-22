// SessionRemoteBridge's commands on services, their sections and the open
// service's rundown.

#include "session_remote_bridge.hpp"

#include "session_remote_bridge_internal.hpp"

#include "library_controller.hpp"
#include "live_controller.hpp"
#include "refusals.hpp"
#include "rundown_controller.hpp"
#include "section_controller.hpp"
#include "session_facade.hpp"
#include "show_console.hpp"

#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/section.hpp>
#include <seventhslide/session/session.hpp>

#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {

using remote::CommandResult;
using namespace bridge_internal;

namespace {

/// The local id of the open service's item whose uid is ``uid``, ``items``
/// being the open service's; -1 when no item of it has that uid. An item of
/// another service is not the open rundown's to change.
std::int64_t open_item_id(WireIds& ids, const std::vector<model::ServiceItem>& items,
                          const nlohmann::json& uid)
{
    const std::int64_t id =
        uid.is_string() ? ids.id(k_items, uid.get_ref<const std::string&>()) : -1;
    const bool in_service = std::ranges::any_of(
        items, [id](const model::ServiceItem& item) { return item.item_id == id; });
    return id >= 0 && in_service ? id : -1;
}

/// ``open_item_id`` of ``args[key]``.
std::int64_t item_arg(WireIds& ids, const std::vector<model::ServiceItem>& items,
                      const nlohmann::json& args, const char* key)
{
    const auto it = args.find(key);
    return it != args.end() ? open_item_id(ids, items, *it) : -1;
}

/// Add what ``named`` names, records by id or files by name, as a library tab
/// adds it: ``kind`` and ``key`` are what RundownController::addPayload reads.
bool library_add(RundownController& rundown, const char* kind, const char* key,
                 const QVariant& named, int at_index)
{
    return rundown.addPayload({{QStringLiteral("kind"), QString::fromLatin1(kind)},
                               {QString::fromLatin1(key), named}},
                              at_index);
}

/// ``item`` alone, as the list the console's row edits take.
QVariantList one_item(std::int64_t item)
{
    return QVariantList{static_cast<qint64>(item)};
}

/// The rundown row of the item ``args["item"]`` names; -1 for none.
int item_row(WireIds& ids, const std::vector<model::ServiceItem>& items,
             const nlohmann::json& args)
{
    const std::int64_t id = item_arg(ids, items, args, "item");
    const auto it = std::ranges::find_if(
        items, [id](const model::ServiceItem& item) { return id >= 0 && item.item_id == id; });
    return it != items.end() ? static_cast<int>(it - items.begin()) : -1;
}

/// ``open_item_id`` of each uid in ``args[key]``, an array of strings (the
/// protocol checked): -1 for each that names no item of the open service,
/// which makes the controllers refuse the list.
QVariantList item_list_arg(WireIds& ids, const std::vector<model::ServiceItem>& items,
                           const nlohmann::json& args, const char* key)
{
    QVariantList out;
    const auto it = args.find(key);
    if (it != args.end() && it->is_array()) {
        for (const auto& e : *it) {
            out.push_back(static_cast<qint64>(open_item_id(ids, items, e)));
        }
    }
    return out;
}

/// How a divider's section plays, as the console's divider dialog gives it:
/// what was sent of ``intervalSec`` and ``loop``.
QVariantMap section_args(const nlohmann::json& args)
{
    QVariantMap out;
    if (sent(args, "intervalSec")) {
        constexpr int k_most_sec = model::k_section_advance_max_ms / 1000;
        out.insert(QStringLiteral("advanceMs"),
                   std::clamp(arg_int(args, "intervalSec"), 1, k_most_sec) * 1000);
    }
    if (sent(args, "loop")) {
        out.insert(QStringLiteral("loop"), qb(args, "loop"));
    }
    return out;
}

/// ``args[key]``, an array of strings (the protocol checked).
QStringList strings_arg(const nlohmann::json& args, const char* key)
{
    QStringList out;
    if (const auto it = args.find(key); it != args.end() && it->is_array()) {
        for (const auto& e : *it) {
            out.push_back(QString::fromStdString(e.get<std::string>()));
        }
    }
    return out;
}

} // namespace

CommandResult SessionRemoteBridge::invoke_service_command(remote::Command command,
                                                          const nlohmann::json& a)
{
    using remote::Command;
    // The library show's rundown, whatever the console shows.
    auto& show = facade_.library_show();
    const auto& session = show.session();
    auto* library = facade_.library();
    auto* rundown = show.rundown();
    auto* live = show.live();
    WireIds ids(facade_.open_library().database());
    // The open service's items: the only ones a uid names here.
    const auto& items = session.service_items();
    const int at_index = arg_int(a, "index");
    const QString stack = qs(a, "stack");
    // What is played goes past its stack's Preview.
    const bool at_once = qb(a, "live");
    // An add's answer: the ids of the items it made, or ``why`` it made none.
    const auto added = [&](bool ok, const QString& why) {
        if (!ok) {
            return refused(rundown->is_open() ? why : refusal::no_service_open());
        }
        nlohmann::json made = nlohmann::json::array();
        for (const auto id : rundown->added()) {
            made.push_back(ids.uid(k_items, id));
        }
        return CommandResult::good(nlohmann::json{{"items", std::move(made)}});
    };

    switch (command) {
    // Services
    case Command::ServiceOpen:
        return from_bool(rundown->openService(id_arg(ids, a, "service", "services")),
                         refusal::service_gone());
    case Command::ServiceClose:
        return from_error(rundown->closeService());
    case Command::ServiceCreate:
    case Command::ServiceDuplicate: {
        const QString name = qs(a, "name");
        if (name.trimmed().isEmpty()) {
            return refused(refusal::name_required());
        }
        qint64 made = -1;
        if (command == Command::ServiceCreate) {
            made = library->createService(name, false);
        } else {
            const std::int64_t from = id_arg(ids, a, "service", "services");
            if (from < 0) {
                return refused(refusal::service_gone());
            }
            made = library->duplicate_service(from, name);
        }
        const std::string uid = ids.uid("services", made);
        return uid.empty() ? refused(tr("The service could not be made."))
                           : CommandResult::good(nlohmann::json{{"service", uid}});
    }
    case Command::ServiceRename:
        return from_error(library->updateService(id_arg(ids, a, "service", "services"),
                                                 {{QStringLiteral("name"), qs(a, "name")}}));
    case Command::ServiceSetDate:
        return from_error(library->updateService(id_arg(ids, a, "service", "services"),
                                                 {{QStringLiteral("at"), qs(a, "serviceAt")}}));
    case Command::ServiceSetTags:
        return from_error(library->updateService(id_arg(ids, a, "service", "services"),
                                                 {{QStringLiteral("tags"), strings_arg(a, "tags")}}));
    case Command::ServiceDelete:
        return from_error(library->deleteService(id_arg(ids, a, "service", "services")));

    // A service's section
    case Command::SectionPlay:
    case Command::SectionStop: {
        const int row = item_row(ids, items, a);
        if (row < 0) {
            return refused(refusal::service_item_gone());
        }
        if (items[static_cast<std::size_t>(row)].item_type != model::k_item_type_divider) {
            return refused(refusal::not_a_divider());
        }
        return from_error(show.sections()->set_playing(item_arg(ids, items, a, "item"),
                                                       command == Command::SectionPlay));
    }

    // The open service's rundown
    case Command::RundownPlay: {
        const int row = item_row(ids, items, a);
        // Played as an item, it would take its stack's picture away.
        if (row >= 0
            && items[static_cast<std::size_t>(row)].item_type == model::k_item_type_divider) {
            return refused(tr("A divider cannot be played."));
        }
        return from_bool(live->selectServiceItem(row, at_once, stack, arg_int(a, "line", 0)),
                         refusal::service_item_gone());
    }
    // On from the row the stack shows, played as a double-click plays it.
    case Command::RundownNext:
    case Command::RundownPrevious: {
        if (!rundown->is_open()) {
            return refused(refusal::no_service_open());
        }
        const std::string worked = session.focused_stack_id();
        const int from = session.service_item_index_on(worked);
        if (from < 0) {
            return refused(tr("Nothing of the service is live on that stack."));
        }
        const bool next = command == Command::RundownNext;
        const auto row = session.next_service_row_on(worked, from, next);
        if (!row) {
            return refused(next ? tr("There is no item after this one for that stack.")
                                : tr("There is no item before this one for that stack."));
        }
        return from_bool(live->selectServiceItem(*row, at_once), refusal::service_item_gone());
    }
    case Command::RundownAddSong:
        return added(library_add(*rundown, "songs", "songIds",
                                 one_item(id_arg(ids, a, "song", "songs")), at_index),
                     tr("The song could not be added to the service."));
    case Command::RundownAddBible:
        return added(rundown->add_bible_ref(id_arg(ids, a, "bible", "bibles"), qs(a, "book"),
                                            arg_int(a, "chapter"), arg_int(a, "verseStart"),
                                            arg_int(a, "verseEnd"), at_index),
                     refusal::passage_not_found());
    case Command::RundownAddFreeform:
        return added(library_add(*rundown, "freeform", "freeformId",
                                 static_cast<qint64>(id_arg(ids, a, "freeform", "freeform_items")),
                                 at_index),
                     tr("The item could not be added to the service."));
    case Command::RundownAddFreeformFolder:
        return added(
            library_add(*rundown, "freeform_folder", "folderIds",
                        one_item(id_arg(ids, a, "folder", "freeform_folders")), at_index),
            tr("The folder could not be added to the service."));
    case Command::RundownAddImage:
        return added(in_library(facade_, db::MediaKind::Image, a)
                         && library_add(*rundown, "image", "filenames",
                                        QVariantList{qs(a, "filename")}, at_index),
                     refusal::media_file_gone());
    case Command::RundownAddImageFolder:
        return added(library_add(*rundown, "image_folder", "folderIds",
                                 one_item(id_arg(ids, a, "folder", "image_folders")), at_index),
                     tr("The folder could not be added to the service."));
    case Command::RundownAddVideo:
        return added(in_library(facade_, db::MediaKind::Video, a)
                         && library_add(*rundown, "video", "filenames",
                                        QVariantList{qs(a, "filename")}, at_index),
                     refusal::media_file_gone());
    case Command::RundownAddVideoFolder:
        return added(library_add(*rundown, "video_folder", "folderIds",
                                 one_item(id_arg(ids, a, "folder", "video_folders")), at_index),
                     tr("The folder could not be added to the service."));
    case Command::RundownAddAudio:
        return added(in_library(facade_, db::MediaKind::Audio, a)
                         && library_add(*rundown, "audio", "filenames",
                                        QVariantList{qs(a, "filename")}, at_index),
                     refusal::media_file_gone());
    case Command::RundownAddAudioFolder:
        return added(library_add(*rundown, "audio_folder", "folderIds",
                                 one_item(id_arg(ids, a, "folder", "audio_folders")), at_index),
                     tr("The folder could not be added to the service."));
    case Command::RundownAddWebPage:
        return added(library_add(*rundown, "web", "pageIds",
                                 one_item(id_arg(ids, a, "page", "web_pages")), at_index),
                     tr("The page could not be added to the service."));
    case Command::RundownAddWebPageFolder:
        return added(library_add(*rundown, "web_folder", "folderIds",
                                 one_item(id_arg(ids, a, "folder", "web_folders")), at_index),
                     tr("The folder could not be added to the service."));
    case Command::RundownAddLiveSource: {
        const auto source = source_arg(a);
        return added(source
                         && library_add(*rundown, "live", "sources",
                                        QVariantList{QVariantMap{
                                            {QStringLiteral("kind"), source->kind},
                                            {QStringLiteral("name"), source->name}}},
                                        at_index),
                     tr("The live source could not be added to the service."));
    }
    case Command::RundownAddDivider:
        return added(rundown->addDivider(qs(a, "title"), at_index, section_args(a)),
                     tr("The divider could not be added to the service."));
    // What the arguments leave out stays as it is.
    case Command::RundownSetDivider: {
        const std::int64_t divider = item_arg(ids, items, a, "item");
        const QString title = sent(a, "title")
                                  ? qs(a, "title")
                                  : rundown->divider(divider).value(QStringLiteral("title")).toString();
        return from_error(rundown->setDivider(divider, title, section_args(a)));
    }
    case Command::RundownRemove:
        return from_error(rundown->removeItems(one_item(item_arg(ids, items, a, "item"))));
    case Command::RundownMove: {
        const int row = item_row(ids, items, a);
        if (row < 0) {
            return refused(refusal::service_item_gone());
        }
        // Where it is already is where it was asked to be.
        return from_bool(row == at_index || rundown->moveItemTo(row, at_index),
                         tr("The item could not be moved."));
    }
    case Command::RundownReorder:
        return from_bool(rundown->reorderItems(item_list_arg(ids, items, a, "items")),
                         tr("The service could not be put in that order."));
    case Command::RundownSetStack:
        return from_error(
            rundown->setItemsStack(one_item(item_arg(ids, items, a, "item")), stack));
    case Command::RundownLink:
        return from_error(rundown->linkItems(item_list_arg(ids, items, a, "items")));
    case Command::RundownUnlink:
        return from_error(rundown->unlinkItem(item_arg(ids, items, a, "item")));
    default:
        break;
    }
    return refused(tr("SeventhSlide does not know that command."));
}

} // namespace seventhslide::app
