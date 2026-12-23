#pragma once

// Wire protocol - the command whitelist, what each section and each event
// holds, and the message builders.
//
// The table below is the security boundary as well as the scope boundary. The
// facade exposes roughly 380 Q_INVOKABLEs; a remote may reach the few listed
// here and nothing else. Dispatch is by explicit table lookup - never by
// reflection over the metaobject.
//
// Everything in this file is a pure function of a bridge, so it tests against a
// fake with no sockets.

#include <seventhslide/remote/remote_bridge.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::remote::protocol {

/// The public API's version, the one in /api/v1/. docs/API.md is its
/// reference. Within it names are only added; renaming or removing one, or
/// changing what it means, makes the next version.
inline constexpr int k_api_version = 1;

/// The largest message, frame or request body a client may send: room for a
/// long song's lyrics, or for the uid of every item of a long service.
inline constexpr std::size_t k_max_client_message = std::size_t{64} * 1024;

/// ``Int`` is a whole number that fits an ``int`` (an index, a count, a
/// duration). A record is named by its uid, a ``String``.
enum class ArgType {
    Int,
    Number,
    Bool,
    String,
    StringArray,
    ObjectArray,  ///< each with ``fields``
};

/// What a command may do, which says what a client needs to be let run it.
enum class Scope {
    Read,     ///< answers a question, or moves only the client's own tab
    Control,  ///< runs the show
    Rundown,  ///< changes services and their rundowns
    Library,  ///< changes the library's songs and web pages
    Setup,    ///< turns outputs, their destinations and Live on and off
};

/// A scope's name in the schema and in a token (``read``).
[[nodiscard]] std::string_view scope_name(Scope scope) noexcept;
/// The scope named ``name``; none for a name that is none.
[[nodiscard]] std::optional<Scope> scope_named(std::string_view name) noexcept;

struct ArgSpec {
    std::string_view key;
    ArgType type;
    bool required;
    /// For the reference (docs/API.md).
    std::string_view description;
    /// The strings it may be; empty for any.
    std::vector<std::string_view> values{};
    /// What each entry of an ``ObjectArray`` may hold, checked as a command's
    /// arguments are.
    std::vector<ArgSpec> fields{};
};

struct CommandSpec {
    Command command;
    /// What a client sends.
    std::string_view name;
    std::vector<ArgSpec> args;
    Scope scope;
    /// For the reference (docs/API.md).
    std::string_view description;
    /// Sections a successful call invalidates.
    std::vector<Section> dirty;
};

/// The whitelist: one entry per Command, in Command order.
[[nodiscard]] const std::vector<CommandSpec>& command_table();
[[nodiscard]] const CommandSpec& command_spec(Command command);
/// Null when ``name`` is not whitelisted.
[[nodiscard]] const CommandSpec* find_command(std::string_view name);

/// Empty when ``args`` satisfies the spec, otherwise a client-facing reason.
[[nodiscard]] std::string validate_args(const CommandSpec& spec, const nlohmann::json& args);

struct Dispatch {
    CommandResult result;
    /// Sections to mark dirty; empty when the command failed.
    std::vector<Section> dirty;
};

/// What a field of a section holds. A nullable one may also be null.
enum class FieldType {
    Int,
    Number,
    Bool,
    String,
    StringArray,
    IntArray,  ///< each entry an int or null
    Object,       ///< with ``fields``
    ObjectArray,  ///< each with ``fields``
    // Objects keyed by a stack's or an output's id:
    IntMap,
    IntArrayMap,
    ObjectMap,  ///< each with ``fields``
};

struct FieldSpec {
    std::string_view name;
    FieldType type;
    bool nullable;
    std::string_view description;
    std::vector<FieldSpec> fields{};
};

struct SectionSpec {
    Section section;
    std::string_view description;
    std::vector<FieldSpec> fields;
};

/// What each section holds, in all_sections' order. The bridge's sections are
/// held to it by a test.
[[nodiscard]] const std::vector<SectionSpec>& section_table();

struct EventSpec {
    Event event;
    /// What a client needs to hear it.
    Scope scope;
    /// When it is raised, for the reference (docs/API.md).
    std::string_view description;
    /// What its ``data`` holds.
    std::vector<FieldSpec> fields;
};

/// What each event's data holds, in Event order. The bridge's data is held
/// to it by a test.
[[nodiscard]] const std::vector<EventSpec>& event_table();

/// The machine-readable reference, made from the three tables: what
/// /api/v1/schema answers and docs/API.md's tables are generated from.
[[nodiscard]] nlohmann::json schema();

/// Why whoever sent this command, with these valid arguments, may not run it;
/// empty when they may.
using Refusal = std::function<std::string(const CommandSpec& spec, const nlohmann::json& args)>;

/// Run one command. In order: a name the table lacks is ``unknown_command``,
/// arguments the command does not take ``invalid_args``, and what ``refusal``
/// turns down ``forbidden``. Never throws: a bridge that throws is reported as
/// a failed command.
[[nodiscard]] Dispatch dispatch(IRemoteBridge& bridge,
                                std::string_view name,
                                const nlohmann::json& args,
                                View& view,
                                const Refusal& refusal = {});

// --- client -> server frames ---

/// One decoded client frame. Fields of the wrong JSON type read as absent, so
/// a malformed frame is refused by the checks that follow rather than thrown.
struct ClientMessage {
    std::string type;
    std::string id;
    std::string name;
    nlohmann::json args = nlohmann::json::object();
    /// An ``auth`` message's.
    std::string token;
    /// A ``subscribe`` message's, as sent: read_subscription refuses what is
    /// not a list of names. Null when absent.
    nlohmann::json events;
};

struct DecodedMessage {
    /// Empty when the text is not a JSON object.
    std::optional<ClientMessage> message;
    /// Client-facing reason when ``message`` is empty.
    std::string error;
};

/// Decode one WebSocket text frame. Never throws.
[[nodiscard]] DecodedMessage decode_client_message(std::string_view text);

/// The events a ``subscribe`` message names.
struct Subscription {
    /// Each once, in the order first named.
    std::vector<Event> events;
    /// Client-facing reason (``invalid_args``) when the message names none
    /// rightly; then ``events`` is empty.
    std::string error;
};

/// Read a ``subscribe`` message's ``events``: a list of event names, which
/// may be empty. One that is not a list of strings, or names an event there
/// is not, is refused whole.
[[nodiscard]] Subscription read_subscription(const nlohmann::json& names);

// --- server -> client frames ---

/// ``boot`` names this run of the server. Thumbnail URLs carry it beside
/// their revision: a revision counts from 1 again after a restart, and a
/// browser keeps a thumbnail it fetched under the same URL before. ``tick``
/// is how often the server sends tick_frame (in seconds on the wire).
[[nodiscard]] nlohmann::json hello_frame(std::string_view boot, std::chrono::milliseconds tick);
/// Sent to every client every ``tick``, so a client that hears nothing for
/// longer knows its connection is gone (a browser's page cannot see pings).
[[nodiscard]] nlohmann::json tick_frame();
/// Each of ``sections`` as ``view`` (settled) sees it, by name.
[[nodiscard]] nlohmann::json section_bodies(const IRemoteBridge& bridge,
                                            const View& view,
                                            const std::vector<Section>& sections);
/// A client's whole state: ``sections`` are those it is sent
/// (remote_access.hpp's sections_of).
[[nodiscard]] nlohmann::json snapshot_frame(const IRemoteBridge& bridge,
                                            const View& view,
                                            const std::vector<Section>& sections,
                                            std::uint64_t rev);
/// How a command went, as HTTP answers it: ``ok``, with ``data`` or with
/// ``error`` and ``code``.
[[nodiscard]] nlohmann::json result_body(const CommandResult& result);
/// The same, as the answer to the cmd message ``id``.
[[nodiscard]] nlohmann::json ack_frame(const std::string& id, const CommandResult& result);
/// What the client sent is no message to act on: ``code``, and ``why``.
[[nodiscard]] nlohmann::json error_frame(ErrorCode code, std::string_view why);
/// ``event``, raised with ``data``, as a client that listens for it hears it.
[[nodiscard]] nlohmann::json event_frame(Event event, const nlohmann::json& data);

} // namespace seventhslide::remote::protocol
