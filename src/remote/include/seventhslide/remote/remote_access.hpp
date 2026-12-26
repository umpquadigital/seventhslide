#pragma once

// Who a request or a socket is, and what it may do.
//
// A program that uses the API holds a token, which grants scopes
// (protocol::Scope). A phone that signed in with the PIN, or any device on
// the local network when no PIN is set, is the web remote: it may do what the
// bundled web remote does and no more (``pin_access``), whatever later
// commands are added beside those.
//
// The server never sees the tokens' store: the app gives it two functions
// (``Tokens``) and tells it when a token is revoked
// (RemoteServer::token_revoked).

#include <seventhslide/library/api_token_store.hpp>
#include <seventhslide/remote/remote_bridge.hpp>
#include <seventhslide/remote/remote_protocol.hpp>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::remote {

/// The app's tokens, as the server reaches them: both, or neither, and then
/// no token is known.
struct Tokens {
    /// The token whose secret this is; none for one that is not a token's.
    /// Looks only: it notes no use.
    std::function<std::optional<library::ApiToken>(std::string_view secret)> find;
    /// Token ``id`` was used: a request, or a command on a socket.
    std::function<void(std::string_view id)> used;
};

/// Who a request or socket is.
struct Access {
    enum class Kind {
        None,    ///< nobody yet: a socket waiting for its token
        Remote,  ///< the web remote: signed in with the PIN, or no PIN is set
        Token,   ///< a program, with ``token``
    };
    Kind kind = Kind::None;
    std::optional<library::ApiToken> token;
};

/// What the web remote may do: what its bundled client does.
struct PinAccess {
    /// Each command it sends, with the arguments it sends it with.
    std::map<Command, std::vector<std::string_view>> commands;
    /// The sections its socket is sent.
    std::vector<Section> sections;
    /// The routes it may GET, as registered but without ``/api/v1/``
    /// (``thumbs/output/<arg>``), and each library list it shows
    /// (``library/songs``). ``hello`` and ``sign-in`` answer anyone, so are
    /// not here.
    std::vector<std::string_view> reads;
};

/// The one list (remote_pin_access.cpp). A test holds it to
/// fixtures/remote/pin_access.json.
[[nodiscard]] const PinAccess& pin_access();

/// Why ``access`` may not run ``spec`` with ``args``, as sent and not yet
/// checked, for the client (``forbidden``); empty when it may. A token needs
/// the command's scope; the web remote, the command and each argument on its
/// list.
[[nodiscard]] std::string command_refusal(const Access& access,
                                          const protocol::CommandSpec& spec,
                                          const nlohmann::json& args);
/// The sections a socket of ``access`` is sent, in snapshot order: every one
/// for a token, for each has ``read``; for the web remote, those on its list;
/// for nobody, none.
[[nodiscard]] const std::vector<Section>& sections_of(const Access& access);
/// Why ``access`` may not use the HTTP route ``route``, as registered but
/// without ``/api/v1/``, for the client (``forbidden``); empty when it may. A
/// token needs ``scope``; the web remote, the route on its list.
[[nodiscard]] std::string route_refusal(const Access& access, std::string_view route,
                                        protocol::Scope scope = protocol::Scope::Read);

}  // namespace seventhslide::remote
