// One connection to another SeventhSlide (peer.hpp): making it, reading and
// sending its messages, closing it, and pausing. The rest is split by what it
// does: peer_hello.cpp (who may share what: the hello, offers, joining, and
// introductions), peer_want.cpp (what each end has, what is asked for, and
// what is sent when asked), peer_media.cpp (media shared between
// connections, and what came of each file), peer_pieces.cpp (what comes in
// pieces, and the bytes that follow), peer_files.cpp (member list entries,
// change files and snapshots' indexes: checked at the gate and stored) and
// peer_parts.cpp (snapshots' parts, and the indexes waiting for them).

#include "seventhslide/link/peer.hpp"

#include "peer_internal.hpp"

#include "seventhslide/json/parse.hpp"
#include "seventhslide/json/read.hpp"

#include <QSslError>

#include <algorithm>
#include <set>
#include <string_view>
#include <utility>

namespace seventhslide::link {

// QT_LOGGING_RULES="seventhslide.link.debug=true" traces every message.
Q_LOGGING_CATEGORY(lc_link, "seventhslide.link", QtWarningMsg)

namespace {

/// How much of each field the trace shows: the other end chose them.
constexpr std::size_t k_traced = 200;

/// A message in one line, for the trace.
QString brief(const json& message)
{
    const auto type = message.find("type");
    QString out = type != message.end() && type->is_string()
                      ? QString::fromStdString(type->get_ref<const std::string&>().substr(0, k_traced))
                      : QStringLiteral("?");
    const auto field = [&](const char* name, const json& value) {
        out += QStringLiteral(" %1=%2").arg(name, QString::fromStdString(seventhslide::json::brief(value, k_traced)));
    };
    for (const char* name : {"machine", "sequence", "files", "sha256", "path", "offset", "last", "kind",
                             "fingerprint", "digest", "after", "more"}) {
        if (const auto it = message.find(name); it != message.end()) {
            field(name, *it);
        }
    }
    for (const char* name : {"members", "changes", "snapshots", "parts", "admin_keys", "media", "paths",
                             "ends", "yours", "entries"}) {
        if (const auto it = message.find(name); it != message.end() && !it->empty()) {
            field(name, *it);
        }
    }
    return out;
}

/// What a connection reads ahead of handling it. TCP holds the rest back at
/// the other end, so one read is little work, a pause is heard soon after it
/// is said, and a window too busy to keep up does not gather a fast sender's
/// bytes in memory.
constexpr qint64 k_read_ahead = 2 * 1024 * 1024;

}  // namespace

Peer::Peer(QSslSocket* socket, const sync::Identity& me, const std::vector<SyncedLibrary>& libraries,
           PeerShared& shared, std::optional<crypto::PublicKey> expected,
           std::vector<Joining> joining, bool outgoing, QObject* parent)
    : QObject(parent), socket_(socket), me_(me), libraries_(libraries), shared_(shared), fetches_(shared.fetches), expected_(std::move(expected)),
      joining_(std::move(joining)), outgoing_(outgoing), outbox_(*socket, shared, libraries),
      media_in_(shared, libraries,
                {[this](const std::string& uid, const std::string& path, std::int64_t bytes) {
                     emit media_progress(uid, path, bytes);
                 },
                 [this](const std::string& uid, const std::string& path, const QString& why) {
                     contained([&] { drop_media(uid, path, why); });
                 },
                 [this](const std::string& uid, const std::string& path, const QString& why) {
                     contained([&] { media_failed(uid, path, why); });
                 },
                 [this](const std::string& uid, const std::string& path, const QString& why) {
                     contained([&] {
                         emit refused(why.arg(QString::fromStdString(path)));
                         got(uid, item("media", path), Got::NotHere);
                     });
                 },
                 [this](const std::string& uid, const std::string& path) {
                     contained([&] { media_placed(uid, path); });
                 },
                 [this] { read_frames(); }})
{
    // A computer on this network is not held to the upload speed cap: the cap
    // keeps room on the uplink, which it does not use.
    outbox_.set_capped([this] { return !(shared_.close_by && shared_.close_by(*this)); });
    outbox_.set_media_gone([this](const std::string& uid) { emit media_gone(uid); });
    // Not at once: it drains as messages go, which may be while one is read.
    outbox_.set_room([this] { read_soon(); });
    outbox_.set_failed([this](const QString& why) { fail(why); });
    socket_->setParent(this);
    socket_->setReadBufferSize(k_read_ahead);
    opened_.start();
    heard_.start();
    answered_ = shared_.now();
    keep_alive_.setInterval(
        std::max(100, std::min({shared_.ping_ms, shared_.silent_ms, shared_.hello_ms, shared_.handshake_ms}) / 3));
    connect(&keep_alive_, &QTimer::timeout, this, [this] { contained([this] { keep_alive(); }); });
    keep_alive_.start();
    held_long_enough_.setSingleShot(true);
    connect(&held_long_enough_, &QTimer::timeout, this, [this] { contained([this] { settle_held(); }); });
    // Small messages go at once, not held back for a fuller packet.
    const auto low_delay = [this] { socket_->setSocketOption(QAbstractSocket::LowDelayOption, 1); };
    if (socket_->state() == QAbstractSocket::ConnectedState) {
        low_delay();
    } else {
        connect(socket_, &QSslSocket::connected, this, low_delay);
    }
    connect(socket_, &QSslSocket::readyRead, this, &Peer::on_read);
    // Written on as what went drains: into TLS (``bytesWritten``), and out to
    // the network (``encryptedBytesWritten``), which is what ``unsent``
    // waits on.
    connect(socket_, &QSslSocket::bytesWritten, this, [this](qint64) { outbox_.pump(); });
    connect(socket_, &QSslSocket::encryptedBytesWritten, this, [this](qint64) { outbox_.pump(); });
    connect(socket_, &QSslSocket::disconnected, this,
            [this] { close(QStringLiteral("The connection closed")); });
    connect(socket_, &QSslSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError) { close(socket_->errorString()); });
    // QueryPeer: a self-signed certificate is noted, not refused; peer_key
    // says whose it is.
    connect(socket_, &QSslSocket::sslErrors, this, [](const QList<QSslError>&) {});
    if (socket_->isEncrypted()) {
        QMetaObject::invokeMethod(this, [this] { on_encrypted(); }, Qt::QueuedConnection);
    } else {
        connect(socket_, &QSslSocket::encrypted, this, &Peer::on_encrypted);
    }
}

Peer::~Peer()
{
    // What it said before closing is still going out: the connection goes
    // once it has, or in a moment, whichever is first.
    if (flushing_ && socket_->state() != QAbstractSocket::UnconnectedState) {
        auto* socket = socket_;
        socket->setParent(nullptr);
        QObject::connect(socket, &QAbstractSocket::disconnected, socket, &QObject::deleteLater);
        QTimer::singleShot(k_opening_grace_ms, socket, [socket] {
            socket->abort();
            socket->deleteLater();
        });
    }
}

void Peer::keep_alive()
{
    if (closed_) {
        return;
    }
    if (!ready_) {
        const bool hanging_back = !outgoing_ && !socket_->isEncrypted();
        if (opened_.elapsed() >= (hanging_back ? std::min(shared_.handshake_ms, shared_.hello_ms) : shared_.hello_ms)) {
            close(QStringLiteral("The other computer did not say who it is in time"));
        }
        return;
    }
    if (heard_.elapsed() >= shared_.silent_ms) {
        close(QStringLiteral("Nothing heard from the other computer for a while: the connection "
                             "is gone"));
    } else if (outbox_.quiet_ms() >= shared_.ping_ms) {
        send({{"type", "ping"}});
    }
    for (const auto& uid : allowed_) {
        // A sync waits to hear what it has: not for ever.
        auto& st = state_[uid];
        if (!unnamed(uid)) {
            st.unnamed_since.reset();
        } else if (!st.unnamed_since) {
            st.unnamed_since = shared_.now();
        }
        if (st.their_have || st.says_nothing || undecided_.contains(uid)) {
            st.awaited_since.reset();
        } else if (const auto now = shared_.now(); !st.awaited_since) {
            st.awaited_since = now;
        } else if (now - *st.awaited_since >= std::chrono::milliseconds(shared_.unanswered_ms)) {
            close(QStringLiteral("The other computer did not say what it has"));
            return;
        }
    }
    pass_on_overdue_entries();
    let_go_of_unanswered();
    ask_damaged_again();
    for (const auto& uid : std::set(allowed_)) {
        waits_changed(uid);
    }
    let_go_of_quiet_editions();
    settle_held();
    // A list that could not be read is read again, on its library's worker:
    // the library's own thread reads it through another store, and may find
    // it can be read before the view says so.
    std::vector<std::string> gone;
    for (const auto& [uid, offered] : undecided_) {
        if (const auto* lib = library(uid)) {
            lib->files->refresh(this, [this, uid] { contained([&] { list_read_again(uid); }); });
        } else {
            gone.push_back(uid);
        }
    }
    for (const auto& uid : gone) {
        list_read_again(uid);
    }
}

void Peer::list_read_again(const std::string& uid)
{
    if (closed_ || failing_ || !undecided_.contains(uid)) {
        return;
    }
    if (const auto* lib = library(uid); lib == nullptr) {
        undecided_.erase(uid);
    } else if (const auto read = members(*lib);
               read.now() != nullptr
               || (read.lost()
                   && (allowed_.contains(uid) || may_have_lost(read)
                       || let_in_by_join(*lib, read, undecided_.at(uid))))) {
        library_changed(uid);
    } else {
        return;
    }
    // What waited was all that kept it open (``end_listed_only``), and none
    // of it is shared.
    if (!closed_ && allowed_.empty() && joining_.empty() && listed_only_.empty() && undecided_.empty()) {
        close(QStringLiteral("The other computer may no longer share any library with this one"));
    }
}

bool Peer::busy() const
{
    if (closed_) {
        return false;
    }
    // A connection from elsewhere that has not said who it is may be anyone's,
    // and is not this computer's work.
    if (!ready_) {
        return outgoing_;
    }
    if (outbox_.busy() || incoming_ || media_in_.busy() || !arrived_.empty() || checking_) {
        return true;
    }
    return fetches_.any(this) || std::ranges::any_of(state_, [](const auto& entry) {
               return !entry.second.requested.empty() || !entry.second.storing.empty();
           });
}

void Peer::library_changed(const std::string& uid)
{
    while_open([&] {
        const auto* lib = library(uid);
        if (lib != nullptr && newly_listed(*lib)) {
            library_added(uid);
            return;
        }
        const bool shared = ready_ && lib != nullptr && (allowed_.contains(uid) || undecided_.contains(uid));
        const auto read = shared ? members(*lib) : sync::MemberList();
        if (shared && read.now() == nullptr && !read.lost()) {
            // Nothing is decided by a list that cannot be read: what was
            // stands, and it is asked again (``keep_alive``).
            if (allowed_.contains(uid)) {
                undecide(uid);
            }
            return;
        }
        if (ready_ && resume_undecided(uid)) {
            return;
        }
        bool whole_again = false;
        if (shared && allowed_.contains(uid)) {
            // The member list may have changed: one removed, or whose invite
            // was withdrawn, is served no more. What is here was said first:
            // a computer that left hears its leave came. Taken back by the
            // list alone, though what is here could not be said.
            const bool said = send_have(*lib);
            const bool for_the_list = for_the_list_.contains(uid);
            if (!keep_sharing(*lib, read) || !said) {
                return;
            }
            whole_again = for_the_list && !for_the_list_.contains(uid);
            if (whole_again && !send_have(*lib)) {
                return;  // the rest of what is here, now that it may know
            }
        }
        if (shared && allowed_.contains(uid)) {
            say_wrote(*lib);
            if (compare_wrote(*lib)) {
                emit heard(uid);
            }
        }
        // A snapshot stored since may hold all that one waiting here does.
        settle_waiting(uid);
        // The member list may name a signage machine, or a Send's sender,
        // heard before it did.
        read_unlisted_statuses(uid);
        read_unlisted_send(uid);
        read_held_setup(uid);
        // What waited for more to be known here, through any connection, and
        // what was refused by who might write until now (``keep_sharing``),
        // is asked for again.
        fetches_.store_changed(uid, this);
        if (ready_ && allowed_.contains(uid)) {
            want_more(uid);
        }
        if (whole_again) {
            // What signage machines say, and the Sends for one, waited too.
            share_signage_status();
            emit library_shared(uid);
        }
    });
}

std::string Peer::name() const
{
    if (!listed_name_.empty()) {
        return listed_name_;
    }
    if (!name_.empty()) {
        return name_;
    }
    return key_ ? key_->fingerprint().substr(0, 16) : std::string();
}

bool Peer::moving(const std::string& library) const
{
    if (closed_) {
        return false;
    }
    if (incoming_ && incoming_->library == library) {
        return true;
    }
    if (outbox_.sending(library)) {
        return true;
    }
    return fetching(library, [](const std::string&) { return true; });
}

void Peer::upload_cap_changed()
{
    if (!closed_ && !failing_) {
        outbox_.pump();
    }
}

void Peer::fail(const QString& why)
{
    failing_ = true;
    QMetaObject::invokeMethod(this, [this, why] { close(why); }, Qt::QueuedConnection);
}

void Peer::close(const QString& why, bool said_first)
{
    if (closed_) {
        return;
    }
    qCDebug(lc_link).noquote() << QString::fromStdString(me_.machine) << "closes"
                               << QString::fromStdString(machine_) << ":" << why;
    closed_ = true;
    held_long_enough_.stop();
    store_held();
    outbox_.close();
    media_in_.forget_all();
    editions_end(why);
    if (said_first) {
        flushing_ = true;
        socket_->disconnectFromHost();
    } else {
        socket_->abort();
    }
    emit closed(why);
}

const SyncedLibrary* Peer::library(const std::string& uid) const
{
    const auto it = std::ranges::find(libraries_, uid, &SyncedLibrary::uid);
    return it == libraries_.end() ? nullptr : &*it;
}

void Peer::on_read()
{
    on_encrypted();  // greet before answering, whichever came first
    heard_.restart();
    read_frames();
}

bool Peer::may_read() const
{
    return !failing_ && media_in_.has_room() && outbox_.has_room() && arrived_.empty();
}

void Peer::read_soon()
{
    if (!std::exchange(reading_held_, true)) {
        QTimer::singleShot(0, this, [this] {
            reading_held_ = false;
            read_frames();
        });
    }
}

void Peer::read_frames()
{
    // No room for what the next frame may bring (pieces waiting to be
    // written, what waits to go out, a file waiting to be checked): the rest
    // stays where it is, and TCP holds the sender back until there is
    // (``MediaIn::room``, ``Outbox::set_room``, ``check_next``).
    if (closed_ || !may_read()) {
        waiting_for_check_ = waiting_for_check_ || !arrived_.empty();
        return;
    }
    if (shared_.hold_reading && shared_.hold_reading()) {
        // Nothing more may come to say it is let go of.
        if (!std::exchange(reading_held_, true)) {
            QTimer::singleShot(10, this, [this] {
                reading_held_ = false;
                read_frames();
            });
        }
        return;
    }
    heard_.restart();
    reader_.feed(socket_->readAll());
    try {
        while (!closed_ && may_read()) {
            // Before a library is shared, only small messages: one that has
            // proved nothing holds little memory.
            if (allowed_.empty()) {
                reader_.set_limits(k_max_json_frame_unadmitted, 0);
            } else {
                reader_.set_limits(k_max_json_frame, k_max_bytes_frame);
            }
            const auto frame = reader_.next();
            if (!frame) {
                break;
            }
            if (frame->bytes) {
                handle_bytes(frame->payload);
            } else if (const auto message = seventhslide::json::parse_limited(
                           std::string_view(frame->payload.constData(), static_cast<std::size_t>(frame->payload.size())),
                           k_max_message_depth)) {
                handle(*message);
            } else {
                malformed("not JSON, or nested too deep");
            }
        }
    } catch (const std::exception& ex) {
        // Whatever the other end sent, nothing it sends leaves this slot.
        close(QString::fromUtf8(ex.what()));
    }
    waiting_for_check_ = waiting_for_check_ || !arrived_.empty();
    contained([this] { tell_stored(); });
}

void Peer::send(const json& message)
{
    qCDebug(lc_link).noquote() << QString::fromStdString(me_.machine) << "->"
                               << QString::fromStdString(machine_.empty() ? "?" : machine_)
                               << brief(message);
    outbox_.message(message);
}

void Peer::store_changed(const std::string& uid)
{
    changed_.insert(uid);
    // Who may write, or what was built on, may have changed: what waited is
    // asked for again.
    fetches_.store_changed(uid, this);
}

void Peer::tell_stored_soon()
{
    if (std::exchange(telling_, true)) {
        return;
    }
    QMetaObject::invokeMethod(
        this,
        [this] {
            telling_ = false;
            contained([this] { tell_stored(); });
        },
        Qt::QueuedConnection);
}

void Peer::tell_stored()
{
    for (const auto& uid : std::exchange(changed_, {})) {
        emit stored(uid);
    }
    for (const auto& uid : std::exchange(logged_, {})) {
        emit logged(uid);
    }
}

void Peer::handle(const json& message)
{
    if (!message.is_object()) {
        malformed("not an object");
    }
    const auto type = text_of(message, "type");
    qCDebug(lc_link).noquote() << QString::fromStdString(me_.machine) << "<-"
                               << QString::fromStdString(machine_.empty() ? "?" : machine_)
                               << brief(message);
    if (type == "hello") {
        if (ready_) {
            malformed("a second hello");
        }
        take_hello(message);
        return;
    }
    // The rest of the opening, read whatever protocol the other end speaks.
    if (type == "update_now") {
        take_update_now(message);
        return;
    }
    if (!other_protocol_.isEmpty()) {
        close_after_opening();  // the opening is over: nothing else is read
        return;
    }
    if (!ready_) {
        malformed("spoke before saying hello");
    }
    if (type == "ping") {
        return;  // heard: that is all it asks
    }
    // Over a pairing connection, pairing alone.
    if (pairing_) {
        if (type.starts_with("pair_")) {
            emit pairing_message(message);
        }
        return;
    }
    if (type == "pause") {
        take_pause(message);
        return;
    }
    const auto uid = text_of(message, "library");
    if (type == "offer") {
        take_offer(uid, message);
        return;
    }
    const auto handler = handlers().find(type);
    if (handler == handlers().end()) {
        return;  // a message this version does not know: left alone
    }
    if (!allowed_.contains(uid)) {
        // Not shared over this connection, or not yet; or taken back, all but
        // its member list.
        if (const auto* lib = library(uid); lib != nullptr && listed_only_.contains(uid)) {
            take_listed_only(*lib, type, message);
        }
        return;
    }
    const auto* lib = library(uid);
    if (lib == nullptr) {
        return;  // taken offline here meanwhile
    }
    // An answer to what was asked, of a library shared here: the other end is
    // answering (its bytes too, ``handle_bytes``). What it asks or says it
    // has is no answer.
    const bool late = is_answer(type) && fetches_.quiet(uid, this);
    if (is_answer(type)) {
        heard_answer();
    }
    if (late) {
        // Asked for again first: what comes late is among it, and is taken.
        fetches_.answered_late(uid, this);
        want_more(uid);
        if (closed_ || !allowed_.contains(uid)) {
            return;
        }
    }
    (this->*handler->second)(*lib, message);
}

const std::map<std::string, Peer::Handler, std::less<>>& Peer::handlers()
{
    static const std::map<std::string, Handler, std::less<>> table{
        {"have", &Peer::take_have},
        {"have_media", &Peer::take_have_media},
        {"coming", &Peer::take_coming},
        {"wrote", &Peer::take_wrote},
        {"want", &Peer::serve},
        {"want_entries", &Peer::serve_entries},
        {"entries", &Peer::take_entries},
        {"member", &Peer::take_member},
        {"log", &Peer::take_log},
        {"admin_key", &Peer::take_admin_key},
        {store_file_name(StoreFile::Change), &Peer::take_store_file},
        {store_file_name(StoreFile::Snapshot), &Peer::take_store_file},
        {store_file_name(StoreFile::Part), &Peer::take_part},
        {"piece", &Peer::take_piece_announced},
        {"pieces", &Peer::take_media_announced},
        {"media", &Peer::take_media_announced},
        {"cancel", &Peer::take_cancel},
        {"missing", &Peer::take_missing},
        {"introduce", &Peer::take_introduce},
        {"signage_status", &Peer::take_signage_status},
        {"machine_name", &Peer::take_machine_name},
        {"update_settings", &Peer::take_update_settings},
        {"check_updates", &Peer::take_check_updates},
        {"signage_send", &Peer::take_signage_send},
        {"signage_want", &Peer::take_signage_want},
        {store_file_name(StoreFile::EditionPart), &Peer::take_edition_part},
        {"signage_gone", &Peer::take_signage_gone},
        {"met", &Peer::take_met},
    };
    return table;
}

void Peer::take_pause(const json& message)
{
    const bool now = seventhslide::json::bool_or(message, "paused", false);
    const bool was = halted();
    const bool went_on = std::exchange(their_pause_, now) && !now;
    if (went_on) {
        // Once this is read, so is all that was said before it, which may be
        // on its way still (``yet_to_say``).
        say_all();
    }
    if (halted() != was) {
        halted() ? halt() : go_on();
    }
}

void Peer::pause_changed()
{
    if (!ready_ || closed_ || failing_) {
        return;  // the hello says so, once it goes
    }
    contained([this] {
        const bool paused = shared_.paused;
        send({{"type", "pause"}, {"paused", paused}});
        if (paused) {
            for (auto& entry : state_) {
                entry.second.yet_to_say = false;
            }
            if (!their_pause_) {
                halt();
            }
            return;
        }
        for (const auto& uid : allowed_) {
            // One never heard from may never be (``lacks_own``).
            state_[uid].yet_to_say = told(uid);
        }
        // What is here, again: what the other end let go of, it asks for anew.
        say_all();
        if (!their_pause_) {
            go_on();
        }
    });
}

void Peer::say_all()
{
    for (const auto& uid : allowed_) {
        if (const auto* lib = library(uid)) {
            (void)send_have(*lib);
        }
    }
}

void Peer::halt()
{
    // A signage machine's editions go on moving: over a connection with one,
    // a pause holds the member list alone.
    std::set<std::string> signage;
    for (const auto& uid : allowed_) {
        if (const auto* lib = library(uid); lib != nullptr && with_signage(*lib)) {
            signage.insert(uid);
        }
    }
    const auto editions = [&signage](const std::string& uid) { return signage.contains(uid); };
    outbox_.drop_files(editions);
    media_in_.forget_all_but(editions);
    arrived_.clear();
    read_soon();
    if (incoming_ && !editions(incoming_->library)) {
        incoming_->accept = false;
    }
    std::vector<std::string> let_go_of;
    for (const auto& entry : state_) {
        if (release_asked(entry.first, true, nullptr)) {
            let_go_of.push_back(entry.first);
        }
    }
    // The other end paused: another connection may have it. (This computer
    // paused: none fetches anything now.)
    if (!shared_.paused) {
        for (const auto& uid : let_go_of) {
            emit let_go(uid);
        }
    }
    // The shared log, which moves while halted, is asked for again.
    for (const auto& uid : allowed_) {
        want_more(uid);
    }
}

bool Peer::in_hand(const std::string& uid, const std::string& name) const
{
    using Stage = FetchTable::Stage;
    // An entry or a file: come, and being checked or written.
    if (fetches_.holds(uid, name, this, Stage::Arrived) || fetches_.holds(uid, name, this, Stage::Storing)) {
        return true;
    }
    const auto st = state_.find(uid);
    if (st != state_.end() && st->second.storing.contains(name)) {
        return true;
    }
    return name.starts_with("media/") && media_in_.placing(uid, name.substr(6));
}

bool Peer::edition_ask(const std::string& uid, const std::string& name) const
{
    const auto* lib = library(uid);
    return allowed_.contains(uid) && lib != nullptr && with_signage(*lib)
           && (name.starts_with("media/") || is_edition_part_item(name));
}

bool Peer::release_asked(const std::string& uid, bool halting, std::set<std::string>* mark)
{
    auto& st = state_[uid];
    bool any = false;
    // Let go of: another connection may fetch it, or this one again.
    const auto drop = [&](const std::string& name) {
        any = true;
        st.in_pieces.erase(name);
        if (incoming_ && incoming_->library == uid
            && (incoming_->kind == Incoming::Kind::StoreFile ? incoming_->path : item("media", incoming_->path))
                   == name) {
            incoming_->accept = false;  // what is left of it is let by
        }
        // A part is not marked: the snapshot waiting for it is.
        if (mark != nullptr && !is_part_item(name)) {
            mark->insert(name);
        }
    };
    for (auto it = st.requested.begin(); it != st.requested.end();) {
        const auto name = *it;
        const bool media = name.starts_with("media/");
        // A media file being put in place stays this connection's: no other
        // may write its part meanwhile. An edition goes on, or is lost, by
        // itself (``let_go_of_quiet_editions``). Halted, nothing of it is in
        // this computer's hands; else what is ends by itself.
        const bool placing = media && media_in_.placing(uid, name.substr(6));
        if (placing || edition_ask(uid, name) || (!halting && in_hand(uid, name))) {
            ++it;
            continue;
        }
        fetches_.release(uid, name, this);
        it = st.requested.erase(it);
        if (name == k_entries_item) {
            st.entries = {.at_fault = st.entries.at_fault};
        }
        if (media) {
            media_in_.forget(uid, name.substr(6));
        }
        drop(name);
    }
    // Entries and files, by their stage. Halted, the shared log goes on
    // moving. What came is checked, and ends by itself, unless halted. What
    // waits here for its media or parts goes: another connection fetches it,
    // and with it what it waits for (from where the part ends). What is
    // being written ends when the write does.
    using Stage = FetchTable::Stage;
    for (const auto& [name, stage] : fetches_.held_by(this, uid)) {
        const bool keep = !is_entry_or_file(name) || stage == Stage::Storing
                          || (stage == Stage::Asked && halting && name.starts_with("log/"))
                          || (stage == Stage::Arrived && !halting);
        if (!keep) {
            fetches_.release(uid, name, this);
            drop(name);
        }
    }
    st.pending.clear();
    st.waiting.clear();
    if (halting) {
        std::erase_if(st.in_pieces, [&](const auto& entry) { return !edition_ask(uid, entry.first); });
    }
    return any;
}

void Peer::new_session(const std::string& uid)
{
    // What the other end was sending for it, it asked for before: it has
    // forgotten that, as this end forgets what it asked (``offer_joining``).
    // An edition being sent goes on: it is not asked for by what is had
    // (``fetch_edition``).
    const auto* lib = library(uid);
    outbox_.drop_library(uid, allowed_.contains(uid) && lib != nullptr && with_signage(*lib));
    const auto it = state_.find(uid);
    if (it == state_.end()) {
        return;
    }
    let_go_of_asked(uid);
    auto& st = it->second;
    // Nothing is asked for again until it says what it has.
    st.their_have.reset();
    st.says_nothing = false;
    st.entries = {};
    fetches_.new_have(uid, this);
    st.coming_there.clear();
    // It may have forgotten: told again at the next look.
    st.told_coming.clear();
    st.told_met.clear();
    st.said_wrote = false;
    st.wrote.clear();
}

void Peer::let_go_of_asked(const std::string& uid)
{
    if (!release_asked(uid, false, nullptr)) {
        return;
    }
    // Not while the link goes through its connections: what this one was
    // fetching, another may fetch.
    QMetaObject::invokeMethod(
        this,
        [this, uid] {
            if (!closed_) {
                emit let_go(uid);
            }
        },
        Qt::QueuedConnection);
}

void Peer::let_go_of_unanswered()
{
    ++sweeps_;
    const auto now = shared_.now();
    const auto longest = std::chrono::milliseconds(shared_.unanswered_ms);
    // What this computer could not keep is tried again, by any connection,
    // a while after: the first to look lifts it.
    const auto lifted = fetches_.lift_ours(now, std::chrono::milliseconds(shared_.try_again_ms), longest);
    if (shared_.fetch_again) {
        for (const auto& uid : lifted.asked) {
            shared_.fetch_again(uid);
        }
    }
    if (shared_.keeps_again) {
        for (const auto& uid : lifted.kept) {
            shared_.keeps_again(uid);
        }
    }
    if (closed_ || failing_) {
        return;
    }
    // Nothing asked of the other end, or this end not hearing it (a file
    // waits to be checked, on a thread every connection shares; no room for
    // more), is no silence of its: the time it has starts at what is asked
    // next, when first seen asked. An edition has a time of its own
    // (``let_go_of_quiet_editions``).
    const bool asked = std::ranges::any_of(state_, [&](const auto& entry) {
        const auto& uid = entry.first;
        return std::ranges::any_of(entry.second.requested,
                                   [&](const std::string& name) {
                                       return !in_hand(uid, name) && !edition_ask(uid, name);
                                   })
               || std::ranges::any_of(fetches_.held_by(this, uid), [](const auto& held) {
                      return held.second == FetchTable::Stage::Asked && is_entry_or_file(held.first);
                  });
    });
    if (!asked || !arrived_.empty() || checking_ || !may_read() || reading_held_) {
        answered_ = now;
        asked_ = asked;
        return;
    }
    if (!std::exchange(asked_, true)) {
        answered_ = now;
        return;
    }
    if (now - answered_ < longest) {
        return;
    }
    answered_ = now;
    std::vector<std::string> quiet;
    for (auto& [uid, st] : state_) {
        // Media let go of is not to come after all: what is on its way stops
        // there (``take_cancel``).
        for (const auto& name : st.requested) {
            if (name.starts_with("media/") && !in_hand(uid, name) && !edition_ask(uid, name)) {
                send({{"type", "cancel"}, {"library", uid}, {"path", name.substr(6)}});
            }
        }
        std::set<std::string> released;
        if (release_asked(uid, false, &released)) {
            fetches_.set_quiet(uid, this);
            quiet.push_back(uid);
        }
        // Taken as said missing there, until it says what it has or answers
        // late: but for media, of which it said nothing
        // (``said_missing``).
        for (const auto& name : released) {
            if (is_entry_or_file(name)) {
                fetches_.say(uid, this, name, FetchTable::Said::Missing);
                fetches_.say(uid, this, name, FetchTable::Said::Unanswered);
            }
        }
    }
    for (const auto& uid : quiet) {
        qCDebug(lc_link).noquote() << QString::fromStdString(me_.machine) << "lets go of what it asked of"
                                   << QString::fromStdString(machine_) << "for" << QString::fromStdString(uid)
                                   << ": nothing came";
        emit let_go(uid);
    }
}

void Peer::go_on()
{
    for (const auto& uid : allowed_) {
        want_more(uid);
    }
}

}  // namespace seventhslide::link
