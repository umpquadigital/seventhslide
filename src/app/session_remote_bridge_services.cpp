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
    const auto played = [](bool ok) {
        return from_bool(ok, tr("It could not be played."), remote::ErrorCode::Failed);
    };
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
                         tr("The service could not be opened."), remote::ErrorCode::Failed);
    case Command::ServiceClose:
        return from_error(rundown->closeService());
    case Command::ServiceCreate:
    case Command::ServiceDuplicate: {
        const QString name = qs(a, "name");
        if (name.trimmed().isEmpty()) {
            return refused(refusal::name_required());
        }
        const auto made =
            command == Command::ServiceCreate
                ? library->create_service(name)
                : library->duplicate_service(id_arg(ids, a, "service", "services"), name);
        return made < 0
                   ? refused(refusal::no_library())
                   : CommandResult::good(nlohmann::json{{"service", ids.uid("services", made)}});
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
        const auto row = static_cast<std::size_t>(item_row(ids, items, a));
        if (items[row].item_type != model::k_item_type_divider) {
            return refused(refusal::not_a_divider());
        }
        return from_error(show.sections()->set_playing(item_arg(ids, items, a, "item"),
                                                       command == Command::SectionPlay));
    }

    // The open service's rundown
    case Command::RundownPlay: {
        const int row = item_row(ids, items, a);
        // Played as an item, it would take its stack's picture away.
        if (items[static_cast<std::size_t>(row)].item_type == model::k_item_type_divider) {
            return refused(tr("A divider cannot be played."));
        }
        return played(live->selectServiceItem(row, at_once, stack, arg_int(a, "line", 0)));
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
        return played(live->selectServiceItem(*row, at_once));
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
        return added(library_add(*rundown, "image", "filenames", QVariantList{qs(a, "filename")},
                                 at_index),
                     tr("The file could not be added to the service."));
    case Command::RundownAddImageFolder:
        return added(library_add(*rundown, "image_folder", "folderIds",
                                 one_item(id_arg(ids, a, "folder", "image_folders")), at_index),
                     tr("The folder could not be added to the service."));
    case Command::RundownAddVideo:
        return added(library_add(*rundown, "video", "filenames", QVariantList{qs(a, "filename")},
                                 at_index),
                     tr("The file could not be added to the service."));
    case Command::RundownAddVideoFolder:
        return added(library_add(*rundown, "video_folder", "folderIds",
                                 one_item(id_arg(ids, a, "folder", "video_folders")), at_index),
                     tr("The folder could not be added to the service."));
    case Command::RundownAddAudio:
        return added(library_add(*rundown, "audio", "filenames", QVariantList{qs(a, "filename")},
                                 at_index),
                     tr("The file could not be added to the service."));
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
        const auto source = source_named(facade_, qs(a, "source").toStdString());
        return added(source
                         && library_add(*rundown, "live", "sources",
                                        QVariantList{QVariantMap{
                                            {QStringLiteral("kind"),
                                             QString::fromStdString(source->kind)},
                                            {QStringLiteral("name"), controller_name(*source)}}},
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
    return refused(refusal::unknown_command());
}

} // namespace seventhslide::app
