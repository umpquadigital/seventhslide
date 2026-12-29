#pragma once

// What the files of SessionRemoteBridge share: how a command's arguments are
// read, how an answer is given, and the names records have on the wire.
// Included by session_remote_bridge*.cpp alone.

#include "live_library_controller.hpp"
#include "session_facade.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/record_uids.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/remote/remote_bridge.hpp>

#include <nlohmann/json.hpp>

#include <QString>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::app::bridge_internal {

using remote::Command;
using remote::CommandResult;

inline QString qs(const nlohmann::json& args, const char* key)
{
    return QString::fromStdString(json::str_or(args, key));
}

inline bool qb(const nlohmann::json& args, const char* key, bool fallback = false)
{
    return json::bool_or(args, key, fallback);
}

/// ``text``, or null for none: the wire never says "nothing" with "".
inline nlohmann::json or_null(std::string text)
{
    return text.empty() ? nlohmann::json() : nlohmann::json(std::move(text));
}

inline nlohmann::json or_null(const QString& text)
{
    return or_null(text.toStdString());
}

/// ``value``, or null for none, which the session says with -1.
inline nlohmann::json or_null(int value)
{
    return value < 0 ? nlohmann::json() : nlohmann::json(value);
}

/// What an action that works a timer is called on the wire.
inline constexpr std::pair<const char*, model::TimerWork> k_timer_works_sent[] = {
    {"startTimer", model::TimerWork::Start},
    {"pauseTimer", model::TimerWork::Pause},
    {"resetTimer", model::TimerWork::Reset},
};

/// The same for the actions that work a stack's media.
inline constexpr std::pair<const char*, model::MediaWork> k_media_works_sent[] = {
    {"playMedia", model::MediaWork::Play},
    {"pauseMedia", model::MediaWork::Pause},
    {"restartMedia", model::MediaWork::Restart},
    {"seekMedia", model::MediaWork::Seek},
    {"skipMedia", model::MediaWork::Skip},
};

/// The same for the actions that turn a stack or content type on or off on an
/// output.
inline constexpr std::pair<const char*, model::OutputWork> k_output_works_sent[] = {
    {"showStack", model::OutputWork::ShowStack},
    {"hideStack", model::OutputWork::HideStack},
    {"showContent", model::OutputWork::ShowContent},
    {"hideContent", model::OutputWork::HideContent},
};

/// The table a service's items are rows of.
inline constexpr std::string_view k_items = "service_items";

/// Records as the wire names them, by uid, and as the controllers take them,
/// by local id. Made for one call from the library open then, and never
/// kept: its statements belong to that library's database.
class WireIds {
public:
    explicit WireIds(db::Database* database)
    {
        if (database != nullptr) {
            uids_.emplace(*database);
        }
    }

    /// The local id of the ``table`` record whose uid is ``wire``; -1, which
    /// the controllers refuse as a record that is gone, when there is none.
    std::int64_t id(std::string_view table, std::string_view wire)
    {
        const auto found = uids_ && !wire.empty() ? uids_->id_of(table, wire) : std::nullopt;
        return found.value_or(-1);
    }

    std::string uid(std::string_view table, std::optional<std::int64_t> local)
    {
        auto found = uids_ && local ? uids_->uid_of(table, *local) : std::nullopt;
        return found ? std::move(*found) : std::string();
    }

private:
    std::optional<db::RecordUids> uids_;
};

/// The local id of the ``table`` record whose uid is ``args[key]``; -1 when
/// it is not sent or no record has it.
inline std::int64_t id_arg(WireIds& ids, const nlohmann::json& args, const char* key,
                           std::string_view table)
{
    return ids.id(table, json::str_or(args, key));
}

inline int arg_int(const nlohmann::json& args, const char* key, int fallback = -1)
{
    return json::int_or(args, key, fallback);
}

/// ``key`` was sent (the protocol reads a null as not sent).
inline bool sent(const nlohmann::json& args, const char* key)
{
    const auto it = args.find(key);
    return it != args.end() && !it->is_null();
}

/// The live source the API names ``id`` (model::live_source_id); none for what
/// is no id, or a stream that is not saved. Any other kind need not be there
/// now: it shows when it comes.
inline std::optional<model::LiveSource> source_named(SessionFacade& facade, std::string_view id)
{
    const auto colon = id.find(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    if (id.substr(0, colon) == model::k_live_kind_stream) {
        return facade.liveLibrary()->stream_by_id(id);
    }
    // Empty for a kind there is not.
    auto source = model::live_source_from_item_data(model::live_item_data(
        {std::string(id.substr(0, colon)), std::string(id.substr(colon + 1)), {}}));
    return source.empty() ? std::nullopt : std::optional(std::move(source));
}

/// ``source``'s name as the controllers take it: a stream's is its address.
inline QString controller_name(const model::LiveSource& source)
{
    return QString::fromStdString(source.url.empty() ? source.name : source.url);
}

/// A command the remote refused, and why (the phone shows it as it is).
inline CommandResult refused(const QString& why)
{
    return CommandResult::fail(why.toStdString());
}

/// A command that named something that is not there.
inline CommandResult not_found(const QString& why)
{
    return CommandResult::fail(why.toStdString(), remote::ErrorCode::NotFound);
}

/// Facade calls that answer bool: false means "the session refused", for
/// ``why``, or something went wrong (``code``).
inline CommandResult from_bool(bool ok, const QString& why,
                               remote::ErrorCode code = remote::ErrorCode::Refused)
{
    return ok ? CommandResult::good() : CommandResult::fail(why.toStdString(), code);
}

/// Facade calls that answer an error string, empty on success.
inline CommandResult from_error(const QString& error)
{
    return error.isEmpty() ? CommandResult::good() : refused(error);
}

}  // namespace seventhslide::app::bridge_internal
