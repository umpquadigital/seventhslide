#pragma once

// What the files of SessionRemoteBridge share: how a command's arguments are
// read, how an answer is given, and the names records have on the wire.
// Included by session_remote_bridge*.cpp alone.

#include "session_facade.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/record_uids.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/remote/remote_bridge.hpp>

#include <nlohmann/json.hpp>

#include <QString>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app::bridge_internal {

using remote::CommandResult;

inline QString qs(const nlohmann::json& args, const char* key)
{
    const auto it = args.find(key);
    return it != args.end() && it->is_string()
        ? QString::fromStdString(it->get_ref<const std::string&>())
        : QString();
}

inline std::int64_t qi(const nlohmann::json& args, const char* key, std::int64_t fallback = -1)
{
    const auto it = args.find(key);
    return it != args.end() && it->is_number_integer() ? it->get<std::int64_t>() : fallback;
}

inline bool qb(const nlohmann::json& args, const char* key, bool fallback = false)
{
    const auto it = args.find(key);
    return it != args.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

inline double qd(const nlohmann::json& args, const char* key, double fallback = 0.0)
{
    const auto it = args.find(key);
    return it != args.end() && it->is_number() ? it->get<double>() : fallback;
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

    /// The uid of ``table``'s record ``local``; empty when there is none.
    std::string uid(std::string_view table, std::int64_t local)
    {
        auto found = uids_ && local >= 0 ? uids_->uid_of(table, local) : std::nullopt;
        return found ? std::move(*found) : std::string();
    }

    /// ``uid`` for a record that may be absent.
    std::string uid(std::string_view table, std::optional<std::int64_t> local)
    {
        return local ? uid(table, *local) : std::string();
    }

private:
    std::optional<db::RecordUids> uids_;
};

/// The local id of the ``table`` record whose uid is ``args[key]``; -1 when
/// it is not sent or no record has it.
inline std::int64_t id_arg(WireIds& ids, const nlohmann::json& args, const char* key,
                           std::string_view table)
{
    const auto it = args.find(key);
    return it != args.end() && it->is_string() ? ids.id(table, it->get_ref<const std::string&>())
                                               : -1;
}

inline int arg_int(const nlohmann::json& args, const char* key, int fallback = -1)
{
    return static_cast<int>(qi(args, key, fallback));
}

/// ``key`` was sent (the protocol reads a null as not sent).
inline bool sent(const nlohmann::json& args, const char* key)
{
    const auto it = args.find(key);
    return it != args.end() && !it->is_null();
}

/// The local id of the open service's item whose uid is ``uid``, ``items``
/// being the open service's; -1 when no item of it has that uid. An item of
/// another service is not the open rundown's to change.
inline std::int64_t open_item_id(WireIds& ids, const std::vector<model::ServiceItem>& items,
                                 const nlohmann::json& uid)
{
    const std::int64_t id =
        uid.is_string() ? ids.id(k_items, uid.get_ref<const std::string&>()) : -1;
    const bool in_service = std::ranges::any_of(
        items, [id](const model::ServiceItem& item) { return item.item_id == id; });
    return id >= 0 && in_service ? id : -1;
}

/// ``open_item_id`` of ``args[key]``.
inline std::int64_t item_arg(WireIds& ids, const std::vector<model::ServiceItem>& items,
                             const nlohmann::json& args, const char* key)
{
    const auto it = args.find(key);
    return it != args.end() ? open_item_id(ids, items, *it) : -1;
}

/// The rundown row of the item ``args["item"]`` names; -1 for none.
inline int item_row(WireIds& ids, const std::vector<model::ServiceItem>& items,
                    const nlohmann::json& args)
{
    const std::int64_t id = item_arg(ids, items, args, "item");
    const auto it = std::ranges::find_if(
        items, [id](const model::ServiceItem& item) { return id >= 0 && item.item_id == id; });
    return it != items.end() ? static_cast<int>(it - items.begin()) : -1;
}

/// Whether the library has a file of ``kind`` named ``args["filename"]``. The
/// controllers play or add any name, for the console only names files it
/// lists.
inline bool in_library(SessionFacade& facade, db::MediaKind kind, const nlohmann::json& args)
{
    auto* repo = facade.media_repo();
    return repo != nullptr && repo->get_file(kind, qs(args, "filename").toStdString()).has_value();
}

/// A live source as the controllers know it.
struct LiveSourceName {
    QString kind;
    QString name;  ///< or a stream's address
};

/// The live source ``args["source"]`` names by its key
/// (model::live_source_key): the kind, a colon, and the name. None for what is
/// no key.
inline std::optional<LiveSourceName> source_arg(const nlohmann::json& args)
{
    const QString key = qs(args, "source");
    const auto colon = key.indexOf(QLatin1Char(':'));
    if (colon <= 0) {
        return std::nullopt;
    }
    return LiveSourceName{key.left(colon), key.mid(colon + 1)};
}

/// A command the remote refused, and why (the phone shows it as it is).
inline CommandResult refused(const QString& why)
{
    return CommandResult::fail(why.toStdString());
}

/// Facade calls that answer bool: false means "the session refused", for
/// ``why``.
inline CommandResult from_bool(bool ok, const QString& why)
{
    return ok ? CommandResult::good() : refused(why);
}

/// Facade calls that answer an error string, empty on success.
inline CommandResult from_error(const QString& error)
{
    return error.isEmpty() ? CommandResult::good() : refused(error);
}

}  // namespace seventhslide::app::bridge_internal
