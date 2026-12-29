// SessionRemoteBridge's commands on services, their sections and the open
// service's rundown.

#include "session_remote_bridge.hpp"

#include "session_remote_bridge_internal.hpp"

#include "library_controller.hpp"
#include "live_controller.hpp"
#include "qvariant_json.hpp"
#include "refusals.hpp"
#include "rundown_controller.hpp"
#include "section_controller.hpp"
#include "session_facade.hpp"
#include "show_console.hpp"

#include <seventhslide/json/read.hpp>
#include <seventhslide/media/audio_levels.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/section.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/util/find.hpp>

#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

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

/// The ids of the items ``args["items"]`` names; invoke() found each in the
/// open service.
QVariantList item_list(WireIds& ids, const nlohmann::json& args)
{
    QVariantList out;
    for (const auto& uid : args.at("items")) {
        out.push_back(static_cast<qint64>(ids.id(k_items, uid.get_ref<const std::string&>())));
    }
    return out;
}

/// How a divider's section plays, as the console's divider dialog gives it:
/// what was sent of ``intervalSec``, ``loop`` and ``playNext``.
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
    if (sent(args, "playNext")) {
        out.insert(QStringLiteral("playNext"), qb(args, "playNext"));
    }
    return out;
}

} // namespace

CommandResult SessionRemoteBridge::invoke_service_command(remote::Command command,
                                                          const nlohmann::json& a)
{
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
    const std::int64_t service = id_arg(ids, a, "service", "services");
    // invoke() found it in the open service.
    const std::int64_t item = id_arg(ids, a, "item", k_items);
    const int item_at = session.service_row_of(item);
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
    const auto add_file = [&](const char* kind) {
        return added(library_add(*rundown, kind, "filenames", QVariantList{qs(a, "filename")}, at_index),
                     tr("The file could not be added to the service."));
    };
    const auto add_folder = [&](const char* kind, std::string_view table) {
        return added(library_add(*rundown, kind, "folderIds", one_item(id_arg(ids, a, "folder", table)),
                                 at_index),
                     tr("The folder could not be added to the service."));
    };

    switch (command) {
    // Services
    case Command::ServiceOpen:
        return from_bool(rundown->openService(service), tr("The service could not be opened."),
                         remote::ErrorCode::Failed);
    case Command::ServiceClose:
        return from_error(rundown->closeService());
    case Command::ServiceCreate:
    case Command::ServiceDuplicate: {
        const QString name = qs(a, "name");
        if (name.trimmed().isEmpty()) {
            return refused(refusal::name_required());
        }
        const auto made = command == Command::ServiceCreate
                              ? library->create_service(name)
                              : library->duplicate_service(service, name);
        return made < 0
                   ? refused(refusal::no_library())
                   : CommandResult::good(nlohmann::json{{"service", ids.uid("services", made)}});
    }
    case Command::ServiceRename:
        return from_error(
            library->updateService(service, {{QStringLiteral("name"), qs(a, "name")}}));
    case Command::ServiceSetDate:
        return from_error(library->updateService(
            service, {{QStringLiteral("at"), qs(a, "serviceAt")}}));
    case Command::ServiceSetTags:
        return from_error(library->updateService(
            service, {{QStringLiteral("tags"), to_qvariant(a.at("tags"))}}));
    case Command::ServiceDelete:
        return from_error(library->deleteService(service));

    // A service's section
    case Command::SectionPlay:
    case Command::SectionStop:
        if (items[static_cast<std::size_t>(item_at)].item_type != model::k_item_type_divider) {
            return refused(refusal::not_a_divider());
        }
        return from_error(show.sections()->set_playing(item, command == Command::SectionPlay));

    // The open service's rundown
    case Command::RundownPlay:
        // SectionPlay plays its items.
        if (items[static_cast<std::size_t>(item_at)].item_type == model::k_item_type_divider) {
            return refused(tr("A divider cannot be played."));
        }
        return played(live->selectServiceItem(item_at, at_once, stack, arg_int(a, "line")));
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
        return added(rundown->addPayload(
                         {{QStringLiteral("kind"), QStringLiteral("bible")},
                          {QStringLiteral("bibleId"),
                           static_cast<qint64>(id_arg(ids, a, "bible", "bibles"))},
                          {QStringLiteral("book"), qs(a, "book")},
                          {QStringLiteral("chapter"), arg_int(a, "chapter")},
                          {QStringLiteral("verseStart"), arg_int(a, "verseStart")},
                          {QStringLiteral("verseEnd"), arg_int(a, "verseEnd")}},
                         at_index),
                     refusal::passage_not_found());
    case Command::RundownAddFreeform:
        return added(library_add(*rundown, "freeform", "freeformId",
                                 static_cast<qint64>(id_arg(ids, a, "freeform", "freeform_items")),
                                 at_index),
                     tr("The item could not be added to the service."));
    case Command::RundownAddFreeformFolder:
        return add_folder("freeform_folder", "freeform_folders");
    case Command::RundownAddImage:
        return add_file("image");
    case Command::RundownAddImageFolder:
        return add_folder("image_folder", "image_folders");
    case Command::RundownAddVideo:
        return add_file("video");
    case Command::RundownAddVideoFolder:
        return add_folder("video_folder", "video_folders");
    case Command::RundownAddAudio:
        return add_file("audio");
    case Command::RundownAddAudioFolder:
        return add_folder("audio_folder", "audio_folders");
    case Command::RundownAddWebPage:
        return added(library_add(*rundown, "web", "pageIds",
                                 one_item(id_arg(ids, a, "page", "web_pages")), at_index),
                     tr("The page could not be added to the service."));
    case Command::RundownAddWebPageFolder:
        return add_folder("web_folder", "web_folders");
    case Command::RundownAddLiveSource: {
        const auto source = source_named(facade_, json::str_or(a, "source"));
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
        const QString title = sent(a, "title")
                                  ? qs(a, "title")
                                  : rundown->divider(item).value(QStringLiteral("title")).toString();
        return from_error(rundown->setDivider(item, title, section_args(a)));
    }
    case Command::RundownRemove:
        return from_error(rundown->removeItems(one_item(item)));
    case Command::RundownMove:
        // Where it is already is where it was asked to be.
        return from_bool(item_at == at_index || rundown->moveItemTo(item_at, at_index),
                         tr("The item could not be moved."));
    case Command::RundownReorder:
        return from_bool(rundown->reorderItems(item_list(ids, a)),
                         tr("The service could not be put in that order."));
    case Command::RundownSetStack:
        return from_error(rundown->setItemsStack(one_item(item), stack));
    case Command::RundownSetActions: {
        std::vector<model::Action> actions;
        for (const auto& action : a.at("actions")) {
            int kinds = (sent(action, "play") ? 1 : 0) + (sent(action, "clear") ? 1 : 0);
            std::optional<model::TimerAction> works;
            for (const auto& [arg, work] : k_timer_works_sent) {
                if (sent(action, arg)) {
                    ++kinds;
                    works = model::TimerAction{work, json::str_or(action, arg)};
                }
            }
            std::optional<model::DisplayAction> display;
            for (const auto& [what, arg] : model::k_displays) {
                if (sent(action, arg.data())) {
                    ++kinds;
                    display = model::DisplayAction{.what = what, .on = json::bool_or(action, arg, true)};
                }
            }
            for (const char* arg : {"sendMessage", "clearMessage"}) {
                kinds += sent(action, arg) ? 1 : 0;
            }
            std::optional<model::MediaAction> media;
            for (const auto& [arg, work] : k_media_works_sent) {
                if (sent(action, arg)) {
                    ++kinds;
                    media = model::MediaAction{work, json::str_or(action, arg), json::int_or(action, "seconds", 0)};
                }
            }
            std::optional<model::MixerAction> mixer;
            if (sent(action, "gainDb")) {
                ++kinds;
                // A level that is not a number is refused below, not read as 0 dB.
                const double sent_db = json::num_or(action, "gainDb", std::numeric_limits<double>::quiet_NaN());
                mixer = model::MixerAction{.work = model::MixerAction::Work::Level,
                                           .gain_db = std::clamp(sent_db, media::k_fader_floor_db, 0.0)};
            }
            if (sent(action, "mute")) {
                ++kinds;
                mixer = model::MixerAction{.work = json::bool_or(action, "mute", true)
                                                       ? model::MixerAction::Work::Mute
                                                       : model::MixerAction::Work::Unmute};
            }
            std::optional<model::OutputAction> shows;
            for (const auto& [arg, work] : k_output_works_sent) {
                if (sent(action, arg)) {
                    ++kinds;
                    shows = model::OutputAction{work, json::str_or(action, arg), json::str_or(action, "output")};
                }
            }
            if (kinds != 1) {
                return refused(tr("Each action does one thing: it plays an item, clears a stack, works a timer or "
                                  "a stack's media, sets a level, mutes, blanks, freezes, turns something on or off "
                                  "on an output, or sends or clears the message."));
            }
            if (sent(action, "seconds") != (media && model::takes_seconds(media->work))) {
                return refused(tr("Send seconds with seekMedia and skipMedia, and only with them."));
            }
            const bool of_output = sent(action, "output");
            const bool of_stack = sent(action, "stack");
            if (shows && (!of_output || of_stack)) {
                return refused(tr("Name the output, and no stack to blank or freeze."));
            }
            if ((of_output && of_stack) || (!display && !mixer && !shows && (of_output || of_stack))) {
                return refused(tr("Name an output or a stack only with blank, freeze, gainDb or mute, and only one "
                                  "of them."));
            }
            if (mixer && !of_output && !of_stack) {
                return refused(tr("Name an output or a stack with gainDb and mute."));
            }
            const auto named = json::str_or(action, of_output ? "output" : "stack");
            if (of_output && model::find_output_by_id(session.outputs(), named) == nullptr) {
                return not_found(refusal::output_gone());
            }
            if (of_stack && session.find_stack(named) == nullptr) {
                return not_found(refusal::stack_gone());
            }
            if (shows) {
                if (model::works_stack(shows->work) && session.find_stack(shows->id) == nullptr) {
                    return not_found(refusal::stack_gone());
                }
                actions.emplace_back(*std::move(shows));
                continue;
            }
            if (display) {
                if (of_output || of_stack) {
                    display->of = of_output ? model::DisplayAction::Of::Output : model::DisplayAction::Of::Stack;
                    display->id = named;
                }
                actions.emplace_back(*std::move(display));
                continue;
            }
            if (mixer) {
                mixer->of = of_output ? model::MixerAction::Of::Output : model::MixerAction::Of::Stack;
                mixer->id = named;
                actions.emplace_back(*std::move(mixer));
                continue;
            }
            if (media) {
                if (session.find_stack(media->stack_id) == nullptr) {
                    return not_found(refusal::stack_gone());
                }
                actions.emplace_back(*std::move(media));
                continue;
            }
            if (sent(action, "sendMessage")) {
                const auto text = qs(action, "sendMessage").simplified();
                if (text.isEmpty()) {
                    return refused(refusal::message_empty());
                }
                actions.emplace_back(model::MessageAction{text.toStdString()});
                continue;
            }
            if (sent(action, "clearMessage")) {
                if (!json::bool_or(action, "clearMessage", false)) {
                    return refused(tr("Send clearMessage as true, or leave it out."));
                }
                actions.emplace_back(model::MessageAction{});
                continue;
            }
            if (works) {
                const auto* board = session.timers();
                if (board == nullptr
                    || util::find_by(board->timers(), works->timer_uid, &model::Timer::uid) == nullptr) {
                    return not_found(refusal::timer_gone());
                }
                actions.emplace_back(std::move(*works));
                continue;
            }
            if (sent(action, "clear")) {
                auto cleared = json::str_or(action, "clear");
                if (session.find_stack(cleared) == nullptr) {
                    return not_found(refusal::stack_gone());
                }
                actions.emplace_back(model::ClearAction{std::move(cleared)});
                continue;
            }
            const auto play = ids.id(k_items, json::str_or(action, "play"));
            if (session.service_row_of(play) < 0) {
                return not_found(refusal::service_item_gone());
            }
            actions.emplace_back(model::PlayAction{play});
        }
        for (std::size_t i = 0; i < actions.size(); ++i) {
            actions[i].header_only = json::bool_or(a.at("actions")[i], "headerOnly", false);
        }
        return from_error(rundown->set_item_actions(item, actions));
    }
    default:
        break;
    }
    return refused(refusal::unknown_command());
}

} // namespace seventhslide::app
