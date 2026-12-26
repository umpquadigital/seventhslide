// The HTTP routes: the web remote's page, and the public API under /api/v1/
// (docs/API.md).
//
// A client that follows the show does so on the WebSocket. Over HTTP it signs
// in, pages through the library and fetches thumbnails, and one that cannot
// keep a socket runs single commands and reads the state now and then.
//
// A request with a token (``Authorization: Bearer``) may come from any page. Any
// other is the web remote's, which only this server's own page may make: a
// browser would send this device's cookie from any page.

#include <seventhslide/remote/remote_http_util.hpp>
#include <seventhslide/remote/remote_protocol.hpp>
#include <seventhslide/remote/remote_server.hpp>

#include "remote_failure_internal.hpp"

#include <seventhslide/json/parse.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/util/find.hpp>
#include <seventhslide/util/strings.hpp>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFuture>
#include <QHostAddress>
#include <QHttpHeaders>
#include <QHttpServer>
#include <QHttpServerRequest>
#include <QHttpServerResponse>
#include <QMetaObject>
#include <QPromise>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace seventhslide::remote {

namespace {

using Status = QHttpServerResponse::StatusCode;

/// What every answer tells the browser about how it may be used: as the type
/// it says and no other, sending no Referer onwards, read by no page of
/// another site (a picture, a file), inside no other site's frame (a page on
/// any site could otherwise frame the remote and steer its buttons), with no
/// camera, microphone or location, and for the page, with only its own
/// scripts and connections. The glyph sprite in the page styles itself
/// inline, and a stack's icon is a data: URL. The socket is named outright:
/// older Safari does not count ws: to the page's own host as 'self'. An API
/// answer without a cache rule of its own is not kept; anything else is asked
/// for again each time, as a rebuilt binary ships new files.
void add_security_headers(const QHttpServerRequest& request, QHttpServerResponse& response)
{
    QByteArray authority = request.url().authority(QUrl::FullyEncoded).toLatin1();
    authority.removeIf([](char c) {
        return !(util::is_alnum(c) || c == '.' || c == ':'
                 || c == '-' || c == '[' || c == ']');
    });
    QHttpHeaders headers = response.headers();
    headers.append("X-Content-Type-Options", "nosniff");
    headers.append("Referrer-Policy", "no-referrer");
    headers.append("Cross-Origin-Resource-Policy", "same-origin");
    headers.append("Permissions-Policy", "camera=(), microphone=(), geolocation=()");
    headers.append("Content-Security-Policy",
                   "default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; "
                   "connect-src 'self' ws://" + authority + "; object-src 'none'; "
                   "base-uri 'none'; form-action 'self'; frame-ancestors 'none'");
    if (!headers.contains(QHttpHeaders::WellKnownHeader::CacheControl)) {
        const bool api = request.url().path().startsWith(QLatin1String("/api/"));
        headers.append(QHttpHeaders::WellKnownHeader::CacheControl, api ? "no-store" : "no-cache");
    }
    response.setHeaders(std::move(headers));
}

/// The bytes of resource ``resource_path``; empty when there is none.
QByteArray read_asset(const QString& resource_path)
{
    QFile file(QStringLiteral(":/remote/") + resource_path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QHttpServerResponse asset(const QString& resource_path)
{
    return QHttpServerResponse(http::mime_for(resource_path), read_asset(resource_path));
}

/// The request's query as a browser's form encoding writes it
/// (URLSearchParams, a form's GET): "+" is a space, as QUrlQuery does not
/// read it; a "+" itself comes as "%2B".
QUrlQuery form_query(const QHttpServerRequest& request)
{
    QString raw = request.url().query(QUrl::FullyEncoded);
    raw.replace(QLatin1Char('+'), QStringLiteral("%20"));
    return QUrlQuery(raw);
}

/// Why the body of ``request`` is not read; none when it is.
std::optional<QHttpServerResponse> refused_body(const QHttpServerRequest& request,
                                                std::size_t limit = protocol::k_max_client_message)
{
    // This spares the parse and nothing else: QHttpServer has read the whole
    // body into memory before any handler sees it, and Qt 6.8 has no limit of
    // its own on a body's size (Listener bounds what it reads).
    if (std::cmp_greater(request.body().size(), limit)) {
        return http::json_error(ErrorCode::TooLarge, "request too large");
    }
    return std::nullopt;
}

/// The request body as JSON, nested no deeper than any request needs; none
/// when it is not.
std::optional<nlohmann::json> parse_body(const QHttpServerRequest& request)
{
    return json::parse_limited(request.body().toStdString(), json::k_max_depth);
}

QHttpServerResponse internal_error()
{
    return http::json_error(ErrorCode::Failed, "internal error");
}

/// Register an API route. ``handler`` answers at once, or later through a
/// QFuture. QHttpServer calls handlers straight from the event loop, where an
/// escaping exception terminates the process, so a failure becomes a 500 for
/// that one request; the work of a future it returned is the handler's to
/// keep from throwing. ``Args`` spells out the handler's signature because
/// QHttpServer deduces route arguments from it.
template <typename... Args, typename Handler>
void add_api_route(QHttpServer& server,
                   const char* path,
                   QHttpServerRequest::Method method,
                   Handler handler)
{
    using Answer = std::invoke_result_t<const Handler&, Args...>;
    server.route(QString::fromLatin1(path), method,
                 [path, handler = std::move(handler)](Args... args) -> Answer {
                     try {
                         return handler(std::forward<Args>(args)...);
                     } catch (...) {
                         log_failure(path);
                     }
                     if constexpr (std::is_same_v<Answer, QHttpServerResponse>) {
                         return internal_error();
                     } else {
                         return QtFuture::makeReadyValueFuture(internal_error());
                     }
                 });
}

/// A response that RemoteServer::answer_waiting will give; it joins
/// ``waiters``.
QFuture<QHttpServerResponse> add_waiter(std::vector<QPromise<QHttpServerResponse>>& waiters)
{
    QPromise<QHttpServerResponse>& waiter = waiters.emplace_back();
    waiter.start();
    return waiter.future();
}

/// A thumbnail as an HTTP response.
QHttpServerResponse thumb_response(const ThumbResult& thumb, const std::string& revision)
{
    if (!thumb.ok) {
        return http::json_error(ErrorCode::NotFound, "not found");
    }
    QHttpServerResponse response(QByteArray::fromStdString(thumb.mime),
                                 QByteArray::fromStdString(thumb.bytes));
    QHttpHeaders headers = response.headers();
    // The revision is the cache buster: with one present the bytes can never
    // change, so the browser refetches exactly when the scene did. Private:
    // they are operator data behind the PIN, which a shared cache or proxy
    // between phone and app must not keep.
    headers.append(QHttpHeaders::WellKnownHeader::CacheControl,
                   revision.empty() ? "no-cache" : "private, max-age=31536000, immutable");
    response.setHeaders(std::move(headers));
    return response;
}

/// Let a page on any site read the answer to a program's request: it holds
/// the program's token, which only the operator gave out. Never with
/// credentials, so a browser does not send the web remote's cookie with it.
void allow_any_origin(QHttpServerResponse& response)
{
    QHttpHeaders headers = response.headers();
    headers.append("Access-Control-Allow-Origin", "*");
    headers.append("Access-Control-Expose-Headers", "Retry-After");
    response.setHeaders(std::move(headers));
}

/// A refusal of what ``access`` may not do, ``why``.
QHttpServerResponse forbidden(const std::string& why)
{
    return http::json_error(ErrorCode::Forbidden, why);
}

constexpr const char* k_web_remote_off = "The web remote is off.";

/// An error that goes away by itself: ``seconds`` says when to ask again.
QHttpServerResponse ask_again(ErrorCode code, const std::string& why, qint64 seconds)
{
    QHttpServerResponse response = http::json_response(
        {{"error", why}, {"code", error_name(code)}, {"retryAfterSec", seconds}},
        http::status_of(code));
    QHttpHeaders headers = response.headers();
    headers.append(QHttpHeaders::WellKnownHeader::RetryAfter, QByteArray::number(seconds));
    response.setHeaders(std::move(headers));
    return response;
}

int int_param(const QUrlQuery& query, const QString& key, int fallback)
{
    bool ok = false;
    const int value = query.queryItemValue(key).toInt(&ok);
    return ok ? value : fallback;
}

std::string text_param(const QUrlQuery& query, const QString& key)
{
    return query.queryItemValue(key, QUrl::FullyDecoded).toStdString();
}

/// True when the request comes from a network the server serves
/// (``http::is_private_address``), sent to this computer by a name of its own
/// (``http::host_is_local``). Every route but a program's checks it.
bool peer_allowed(const QHttpServerRequest& request)
{
    return http::host_is_local(request) && http::is_private_address(request.remoteAddress());
}

/// The thumbnail of ``name``, as its route's path has it.
ThumbRequest thumb_request(const char* kind, const QString& name)
{
    ThumbRequest r;
    r.kind = kind;
    r.name = QUrl::fromPercentEncoding(name.toUtf8()).toStdString();
    return r;
}

} // namespace

void RemoteServer::register_routes()
{
    register_asset_routes();
    register_api_routes();
    // Every answer, a route's or the one for no route. The request is whole,
    // so its connection's time stops until the answer is sent.
    http_->addAfterRequestHandler(
        this, [this](const QHttpServerRequest& request, QHttpServerResponse& response) {
            add_security_headers(request, response);
            if (http::bearer_token(request)) {
                allow_any_origin(response);
            }
            tcp_->answering(request.remoteAddress(), request.remotePort());
        });
}

void RemoteServer::register_asset_routes()
{
    // Static assets carry no operator data, so they stay reachable before the
    // PIN is entered - the gate itself is part of the app. Like every route,
    // they answer only the networks the remote serves.
    struct AssetRoute {
        const char* path;
        const char* file;
    };
    static constexpr AssetRoute k_asset_routes[] = {
        {"/manifest.webmanifest", "manifest.webmanifest"},
        // Browser tab / home-screen icons. index.html links favicon.png, but
        // browsers auto-probe /favicon.ico regardless, so the multi-resolution
        // ICO answers that.
        {"/favicon.png", "icons/favicon.png"},
        {"/favicon.ico", "icons/favicon.ico"},
        // iOS requests both spellings when adding the remote to the home screen.
        {"/apple-touch-icon.png", "icons/apple-touch-icon.png"},
        {"/apple-touch-icon-precomposed.png", "icons/apple-touch-icon.png"},
        // Manifest icons (Android "Add to Home Screen").
        {"/icons/icon-192.png", "icons/icon-192.png"},
        {"/icons/icon-512.png", "icons/icon-512.png"},
    };
    // Route ``path`` to what ``answer`` gives, for a peer the remote serves.
    // Off, the web remote's page and its files are not there.
    const auto serve = [this](const QString& path, auto answer) {
        http_->route(path, [this, answer = std::move(answer)](const QHttpServerRequest& request) {
            if (!peer_allowed(request)) {
                return http::json_error(ErrorCode::Forbidden, "forbidden");
            }
            if (!cfg_.web_remote) {
                return http::json_error(ErrorCode::NotFound, "not found");
            }
            return answer();
        });
    };
    const auto file_at = [](const QString& file) { return [file] { return asset(file); }; };
    for (const auto& route : k_asset_routes) {
        serve(QString::fromLatin1(route.path), file_at(QString::fromLatin1(route.file)));
    }
    for (const char* path : {"/", "/index.html"}) {
        serve(QString::fromLatin1(path), [this] { return index_page(); });
    }
    // The client's modules (index.html loads js/main.js, which imports the
    // rest) and its stylesheets: every file the resources hold there, at its
    // own path.
    for (const char* dir : {"js", "css"}) {
        const QString prefix = QString::fromLatin1(dir) + QLatin1Char('/');
        for (QDirIterator it(QStringLiteral(":/remote/") + prefix, QDir::Files); it.hasNext();) {
            const QString file = prefix + it.nextFileInfo().fileName();
            serve(QLatin1Char('/') + file, file_at(file));
        }
    }
}

QHttpServerResponse RemoteServer::index_page()
{
    if (index_html_.isEmpty()) {
        const QByteArray sprite = QByteArray::fromStdString(bridge_.glyph_sprite());
        index_html_ = read_asset(QStringLiteral("index.html")).replace("<!-- glyphs -->", sprite);
    }
    return QHttpServerResponse(http::mime_for(QStringLiteral("index.html")), index_html_);
}

void RemoteServer::register_api_routes()
{
    using Request = const QHttpServerRequest&;
    using Method = QHttpServerRequest::Method;

    // Each path is written whole: a test reads them here, and asks every one
    // with no token. refused_route takes a route by its path without /api/v1/,
    // and a library list by its own name, as the web remote shows only some.

    // A browser's question before a request from another page, for any path.
    add_api_route<const QUrl&, Request>(
        *http_, "/api/v1/<arg>", Method::Options,
        [this](const QUrl&, Request request) { return answer_preflight(request); });

    // --- gate ---------------------------------------------------------------
    add_api_route<Request>(*http_, "/api/v1/hello", Method::Get, [this](Request request) {
        // While the web remote is off, a phone is told to sign in, so its
        // page asks for the PIN and shows why sign-in is refused.
        nlohmann::json body{
            {"version", protocol::k_api_version},
            {"webRemote", cfg_.web_remote},
            {"needsPin", !cfg_.web_remote || !auth_.open_access()},
        };
        // A program sees what its token may do; a wrong token is told so.
        if (http::bearer_token(request)) {
            Caller caller = caller_of(request);
            if (caller.refusal) {
                return std::move(*caller.refusal);
            }
            // NOLINTNEXTLINE(bugprone-unchecked-optional-access): a caller with no refusal that carries a token is the token's
            body["scopes"] = caller.access.token->scopes;
            body["signedIn"] = true;
            return http::json_response(body);
        }
        if (!peer_allowed(request) || !http::same_origin(request)) {
            return http::json_error(ErrorCode::Forbidden, "forbidden");
        }
        body["signedIn"] = cfg_.web_remote && signed_in(request);
        return http::json_response(body);
    });

    add_api_route<Request>(*http_, "/api/v1/sign-in", Method::Post, [this](Request request) {
        if (!peer_allowed(request)) {
            return http::json_error(ErrorCode::Forbidden, "forbidden");
        }
        if (http::bearer_token(request)) {
            return forbidden("The PIN is the web remote's: a token needs no sign-in.");
        }
        // A sign-in must come from this server's own page: a wrong PIN makes
        // this device wait, so a page on another site must not be able to send
        // one. A script there says where it is from, and a form cannot send
        // JSON.
        if (!http::same_origin(request)) {
            return forbidden("forbidden");
        }
        if (!http::is_json(request)) {
            return http::json_error(ErrorCode::InvalidArgs,
                                    "Content-Type must be application/json");
        }
        if (auto refused = refused_body(request)) {
            return std::move(*refused);
        }
        if (!cfg_.web_remote) {
            return forbidden(k_web_remote_off);
        }
        if (auth_.open_access()) {
            return http::json_response(nlohmann::json{{"ok", true}});
        }
        const QHostAddress peer = request.remoteAddress();
        if (const qint64 wait = auth_.lockout_remaining(peer); wait > 0) {
            return ask_again(ErrorCode::TooMany, "too many attempts", wait);
        }
        // A PIN is a string: a number would silently drop leading zeros.
        const QString pin = QString::fromStdString(
            json::str_or(parse_body(request).value_or(nlohmann::json()), "pin"));
        if (!auth_.check_pin(pin)) {
            auth_.note_failure(peer);
            return http::json_error(ErrorCode::Unauthorized, "incorrect PIN");
        }
        auth_.note_success(peer);

        QHttpServerResponse response = http::json_response(nlohmann::json{{"ok", true}});
        QHttpHeaders headers = response.headers();
        headers.append(QHttpHeaders::WellKnownHeader::SetCookie,
                       QString::fromLatin1(http::k_cookie_name) + "=" + auth_.mint_token()
                           + "; Path=/; HttpOnly; SameSite=Strict; Max-Age="
                           + QString::number(cfg_.token_ttl.count()));
        response.setHeaders(std::move(headers));
        return response;
    });

    // --- reference, state, commands -------------------------------------------
    add_api_route<Request>(*http_, "/api/v1/schema", Method::Get, [this](Request request) {
        if (auto refused = refused_route(request, "schema")) {
            return std::move(*refused);
        }
        return http::json_response(protocol::schema());
    });

    add_api_route<Request>(*http_, "/api/v1/state", Method::Get, [this](Request request) {
        return answer_state(request, std::nullopt);
    });

    add_api_route<const QString&, Request>(
        *http_, "/api/v1/state/<arg>", Method::Get,
        [this](const QString& name, Request request) {
            return answer_state(request, name.toStdString());
        });

    add_api_route<const QString&, Request>(
        *http_, "/api/v1/commands/<arg>", Method::Post,
        [this](const QString& name, Request request) {
            return answer_command(request, name.toStdString());
        });

    add_api_route<const QString&, Request>(
        *http_, "/api/v1/uploads/<arg>", Method::Post,
        [this](const QString& upload, Request request) {
            return answer_upload(request, upload.toStdString());
        });

    // --- library ------------------------------------------------------------
    add_api_route<const QString&, Request>(
        *http_, "/api/v1/library/<arg>", Method::Get,
        [this](const QString& kind, Request request) {
            if (auto refused = refused_route(request, "library/" + kind.toStdString())) {
                return std::move(*refused);
            }
            const QUrlQuery query = form_query(request);
            LibraryQuery q;
            q.kind = kind.toStdString();
            q.query = text_param(query, QStringLiteral("q"));
            q.folder = text_param(query, QStringLiteral("folder"));
            q.bible = text_param(query, QStringLiteral("bible"));
            q.book = text_param(query, QStringLiteral("book"));
            q.chapter = int_param(query, QStringLiteral("chapter"), 0);
            q.tag = text_param(query, QStringLiteral("tag"));
            q.offset = std::max(0, int_param(query, QStringLiteral("offset"), 0));
            q.limit = std::clamp(int_param(query, QStringLiteral("limit"), 50), 1, 200);
            const auto page = bridge_.library_page(q);
            return page ? http::json_response(*page)
                        : http::json_error(ErrorCode::NotFound, "no such library list");
        });

    // --- thumbnails ---------------------------------------------------------
    add_api_route<const QString&, Request>(
        *http_, "/api/v1/thumbs/output/<arg>", Method::Get,
        [this](const QString& output, Request request) {
            const QUrlQuery query(request.query());
            ThumbRequest r = thumb_request("output", output);
            r.slide_index = int_param(query, QStringLiteral("slide"), -1);
            r.stack = text_param(query, QStringLiteral("stack"));
            r.side = text_param(query, QStringLiteral("side"));
            return serve_thumb(request, "thumbs/output/<arg>", std::move(r));
        });

    add_api_route<const QString&, const QString&, Request>(
        *http_, "/api/v1/thumbs/media/<arg>/<arg>", Method::Get,
        [this](const QString& kind, const QString& filename, Request request) {
            ThumbRequest r = thumb_request("media", filename);
            r.sub = kind.toStdString();
            return serve_thumb(request, "thumbs/media/<arg>/<arg>", std::move(r));
        });

    for (const auto& [path, route, kind] :
         {std::tuple{"/api/v1/thumbs/freeform/<arg>", "thumbs/freeform/<arg>", "freeform"},
          std::tuple{"/api/v1/thumbs/web-page/<arg>", "thumbs/web-page/<arg>", "web-page"},
          std::tuple{"/api/v1/thumbs/live-source/<arg>", "thumbs/live-source/<arg>",
                     "live-source"}}) {
        add_api_route<const QString&, Request>(
            *http_, path, Method::Get,
            [this, route, kind](const QString& id, Request request) {
                return serve_thumb(request, route, thumb_request(kind, id));
            });
    }
}

QHttpServerResponse RemoteServer::answer_state(const QHttpServerRequest& request,
                                               const std::optional<std::string>& section)
{
    if (auto refused = refused_route(request, section ? "state/<arg>" : "state")) {
        return std::move(*refused);
    }
    if (!take_state_read(request.remoteAddress())) {
        return ask_again(ErrorCode::TooMany, "too many reads of the state: use the WebSocket", 1);
    }
    View view;
    view.stack = text_param(QUrlQuery(request.query()), QStringLiteral("stack"));
    view.exact = !view.stack.empty();
    const std::string named = view.stack;
    bridge_.settle(view);
    if (view.exact && view.stack != named) {
        return http::json_error(ErrorCode::NotFound, "no such stack");
    }
    if (!section) {
        return http::json_response(
            {{"sections", protocol::section_bodies(bridge_, view, all_sections())}});
    }
    const Section* found = util::find_by(all_sections(), std::string_view(*section), &section_name);
    return found != nullptr ? http::json_response(bridge_.section(*found, view))
                            : http::json_error(ErrorCode::NotFound, "no such section");
}

bool RemoteServer::take_state_read(const QHostAddress& address)
{
    const auto now = std::chrono::steady_clock::now();
    if (now - state_reads_since_ >= std::chrono::seconds{1}) {
        state_reads_since_ = now;
        state_reads_.clear();
    }
    return state_reads_[http::sender_key(address)]++ < cfg_.limits.state_reads_per_second;
}

QHttpServerResponse RemoteServer::answer_command(const QHttpServerRequest& request,
                                                 const std::string& name)
{
    Caller caller = caller_of(request);
    if (caller.refusal) {
        return std::move(*caller.refusal);
    }
    // The web remote runs no command over HTTP, so a body read here is a
    // program's, which no page elsewhere can send without its token.
    if (std::string why = route_refusal(caller.access, "commands/<arg>"); !why.empty()) {
        return forbidden(why);
    }
    if (auto refused = refused_body(request)) {
        return std::move(*refused);
    }
    const auto answer = [](const CommandResult& result) {
        return http::json_response(protocol::result_body(result),
                                   result.ok ? Status::Ok : http::status_of(result.code));
    };
    // No body is no arguments.
    nlohmann::json args = nlohmann::json::object();
    if (!request.body().trimmed().isEmpty()) {
        auto body = parse_body(request);
        if (!body) {
            return answer(CommandResult::fail("the body is not JSON", ErrorCode::InvalidArgs));
        }
        if (!body->is_object()) {
            return answer(
                CommandResult::fail("the body must be a JSON object", ErrorCode::InvalidArgs));
        }
        args = std::move(*body);
    }
    if (name == protocol::command_spec(Command::TabSelect).name) {
        return answer(CommandResult::fail("only a WebSocket connection has a tab"));
    }
    // The console's tab, for this one command.
    View view;
    bridge_.settle(view);
    return answer(run(caller.access, name, args, view));
}

QFuture<QHttpServerResponse> RemoteServer::answer_upload(const QHttpServerRequest& request,
                                                        const std::string& upload)
{
    const auto now = [](QHttpServerResponse response) {
        return QtFuture::makeReadyValueFuture(std::move(response));
    };
    if (auto refused = refused_route(request, "uploads/<arg>", protocol::Scope::Library)) {
        return now(std::move(*refused));
    }
    if (auto refused = refused_body(request, protocol::k_max_upload_part)) {
        return now(std::move(*refused));
    }
    bool ok = false;
    const quint64 offset =
        QUrlQuery(request.query()).queryItemValue(QStringLiteral("offset")).toULongLong(&ok);
    if (!ok) {
        return now(http::json_error(ErrorCode::InvalidArgs, "offset must be a whole number"));
    }
    // Answered later, as a thumbnail is.
    tcp_->answering(request.remoteAddress(), request.remotePort());
    const auto waiter = upload_waiters_->emplace(upload_waiters_->end());
    waiter->start();
    QFuture<QHttpServerResponse> response = waiter->future();
    bridge_.receive_upload(
        upload, offset, request.body().toStdString(),
        [waiters = std::weak_ptr(upload_waiters_), waiter](const CommandResult& result) {
            const auto waiting = waiters.lock();
            if (!waiting) {
                return;
            }
            waiter->addResult(result.ok ? http::json_response(result.data)
                              : result.code == ErrorCode::Busy
                                  ? ask_again(result.code, result.error, 1)
                                  : http::json_error(result.code, result.error));
            waiter->finish();
            waiting->erase(waiter);
        });
    return response;
}

bool RemoteServer::signed_in(const QHttpServerRequest& request) const
{
    return auth_.open_access() || auth_.valid_token(http::token_from(request));
}

RemoteServer::Caller RemoteServer::caller_of(const QHttpServerRequest& request)
{
    const auto refuse = [](ErrorCode code, const std::string& why) {
        return Caller{{}, http::json_error(code, why)};
    };
    if (!http::is_private_address(request.remoteAddress())) {
        return refuse(ErrorCode::Forbidden, "forbidden");
    }
    if (const auto secret = http::bearer_token(request)) {
        std::optional<library::ApiToken> token = token_for(*secret, request.remoteAddress());
        if (!token) {
            return refuse(ErrorCode::Unauthorized, "unauthorized");
        }
        return Caller{Access{Access::Kind::Token, std::move(token)}, std::nullopt};
    }
    if (!http::host_is_local(request) || !http::same_origin(request)) {
        return refuse(ErrorCode::Forbidden, "forbidden");
    }
    if (!cfg_.web_remote) {
        return refuse(ErrorCode::Forbidden, k_web_remote_off);
    }
    if (!signed_in(request)) {
        return refuse(ErrorCode::Unauthorized, "unauthorized");
    }
    return Caller{Access{Access::Kind::Remote, std::nullopt}, std::nullopt};
}

std::optional<QHttpServerResponse> RemoteServer::refused_route(const QHttpServerRequest& request,
                                                               std::string_view route,
                                                               protocol::Scope scope)
{
    Caller caller = caller_of(request);
    if (caller.refusal) {
        return std::move(caller.refusal);
    }
    if (std::string why = route_refusal(caller.access, route, scope); !why.empty()) {
        return forbidden(why);
    }
    return std::nullopt;
}

QHttpServerResponse RemoteServer::answer_preflight(const QHttpServerRequest& request) const
{
    if (!http::is_private_address(request.remoteAddress())) {
        return http::json_error(ErrorCode::Forbidden, "forbidden");
    }
    // No Private Network Access header: a page on the internet is not meant
    // to reach this computer.
    QHttpServerResponse response(QHttpServerResponse::StatusCode::NoContent);
    QHttpHeaders headers = response.headers();
    headers.append("Access-Control-Allow-Origin", "*");
    headers.append("Access-Control-Allow-Methods", "GET, POST");
    headers.append("Access-Control-Allow-Headers", "Authorization, Content-Type");
    headers.append("Access-Control-Max-Age", "600");
    response.setHeaders(std::move(headers));
    return response;
}

QFuture<QHttpServerResponse> RemoteServer::serve_thumb(const QHttpServerRequest& request,
                                                      std::string_view route,
                                                      ThumbRequest r)
{
    if (auto refused = refused_route(request, route)) {
        return QtFuture::makeReadyValueFuture(std::move(*refused));
    }
    const QUrlQuery query(request.query());
    r.width = clamp_width(int_param(query, QStringLiteral("width"), 320));
    const std::string revision = query.queryItemValue(QStringLiteral("revision")).toStdString();
    const std::string key = ThumbCache::key_for(r, revision);
    if (std::optional<ThumbResult> hit = thumbs_.get(key)) {
        return QtFuture::makeReadyValueFuture(thumb_response(*hit, revision));
    }
    // Answered later: meanwhile the connection waits for the server, and its
    // time to send a request does not run.
    tcp_->answering(request.remoteAddress(), request.remotePort());

    if (const auto waiting = waiting_.find(key); waiting != waiting_.end()) {
        return add_waiter(waiting->second);  // that encode answers this one too
    }
    // The bridge draws these here, on the GUI thread, so every miss queues
    // for the budget and is drawn in turn (render_waiting).
    const bool budgeted = r.kind == "output" || r.kind == "freeform";
    if (budgeted && render_queue_.size() >= cfg_.max_waiting_renders) {
        return QtFuture::makeReadyValueFuture(ask_again(ErrorCode::Busy, "busy", 1));
    }
    QFuture<QHttpServerResponse> answer = add_waiter(waiting_[key]);
    ThumbDraw job{key, revision, std::move(r)};
    if (budgeted) {
        render_queue_.push_back(std::move(job));
        render_waiting();
    } else {
        draw(job);
    }
    return answer;
}

bool RemoteServer::take_render()
{
    const auto now = std::chrono::steady_clock::now();
    const auto earned = (now - render_refilled_) / cfg_.render_interval;
    if (earned > 0) {
        render_refilled_ += earned * cfg_.render_interval;
        render_tokens_ = static_cast<int>(
            std::min<decltype(earned)>(cfg_.render_burst, render_tokens_ + earned));
    }
    if (render_tokens_ <= 0) {
        return false;
    }
    --render_tokens_;
    return true;
}

void RemoteServer::render_waiting()
{
    while (!render_queue_.empty() && take_render()) {
        ThumbDraw next = std::move(render_queue_.front());
        render_queue_.pop_front();
        draw(next);
    }
    if (render_queue_.empty()) {
        render_timer_.stop();
    } else if (!render_timer_.isActive()) {
        render_timer_.start();
    }
}

void RemoteServer::draw(const ThumbDraw& job)
{
    PendingThumb pending;
    try {
        pending = bridge_.thumb(job.request);
    } catch (...) {
        log_failure("thumbnail render");
        answer_waiting(job.key, internal_error);
        return;
    }
    if (!pending.encode) {
        answer_waiting(job.key, [&job] { return thumb_response(ThumbResult{}, job.revision); });
        return;
    }
    // By value: ``job`` is gone when these run.
    encode_pool_.start([this, key = job.key, revision = job.revision,
                        generation = thumb_generation_, encode = std::move(pending.encode)] {
        ThumbResult thumb;
        try {
            thumb = encode();
        } catch (...) {
            log_failure("thumbnail encode");
        }
        // Queued to the server's thread. The pool is destroyed before the
        // server's QObject part, so ``this`` is still a valid receiver; a call
        // still queued at destruction is dropped with it.
        QMetaObject::invokeMethod(
            this,
            [this, key, revision, generation, thumb = std::move(thumb)] {
                if (generation != thumb_generation_) {
                    return;  // stop() dropped the cache and the requests meanwhile
                }
                thumbs_.put(key, thumb);
                answer_waiting(key, [&] { return thumb_response(thumb, revision); });
            },
            Qt::QueuedConnection);
    });
}

void RemoteServer::answer_waiting(const std::string& key,
                                  const std::function<QHttpServerResponse()>& response)
{
    const auto waiting = waiting_.find(key);
    if (waiting == waiting_.end()) {
        return;
    }
    auto waiters = std::move(waiting->second);
    waiting_.erase(waiting);
    for (auto& waiter : waiters) {
        waiter.addResult(response());
        waiter.finish();
    }
}

} // namespace seventhslide::remote
