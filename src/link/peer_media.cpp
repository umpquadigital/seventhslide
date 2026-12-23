// Peer: media shared between connections. What this one may be asked for and
// how good a way it is, the files the link gives it to fetch or takes from it,
// what each end says is on its way, and what came of a file coming in
// (``MediaIn``).

#include "seventhslide/link/peer.hpp"

#include "peer_internal.hpp"

#include <algorithm>
#include <utility>

namespace seventhslide::link {
namespace {

/// The most files one ``coming`` message names: enough to say why, and what a
/// computer keeps of what another tells it stays small.
constexpr std::size_t k_max_coming = 1000;

}  // namespace

std::set<std::string> Peer::media_coming(const std::string& library) const
{
    std::set<std::string> out;
    const auto st = state_.find(library);
    if (closed_ || st == state_.end()) {
        return out;
    }
    for (const auto& name : st->second.requested) {
        if (name.starts_with("media/")) {
            out.insert(name.substr(6));
        }
    }
    for (const auto& pending : st->second.pending) {
        out.insert(pending.needs.begin(), pending.needs.end());
    }
    if (const auto owed = shared_.owed_media.find(library); owed != shared_.owed_media.end()) {
        for (const auto& [path, digest] : owed->second) {
            if (!said_missing(library, path)) {
                out.insert(path);
            }
        }
    }
    return out;
}

std::map<std::string, Arriving> Peer::media_arriving(const std::string& library) const
{
    return closed_ ? std::map<std::string, Arriving>{} : media_in_.arriving(library);
}

std::set<std::string> Peer::media_going(const std::string& library) const
{
    return closed_ ? std::set<std::string>{} : outbox_.media_going(library);
}

bool Peer::said_missing(const std::string& library, const std::string& path) const
{
    constexpr auto lacks = FetchTable::flag(FetchTable::Said::Missing) | FetchTable::flag(FetchTable::Said::Refused);
    return (fetches_.said(library, this, item("media", path)) & lacks) != 0;
}

std::int64_t Peer::library_size(const std::string& library) const
{
    const auto st = state_.find(library);
    return st != state_.end() && allowed_.contains(library) && st->second.their_have ? st->second.their_have->size
                                                                                     : 0;
}

bool Peer::says_coming(const std::string& library, const std::string& path) const
{
    const auto st = state_.find(library);
    return st != state_.end() && st->second.coming_there.contains(path);
}

Route Peer::route() const
{
    return {shared_.close_by && shared_.close_by(*this), in_rate_.per_second()};
}

void Peer::measure(double seconds)
{
    in_rate_.sample(std::exchange(media_bytes_in_, 0), seconds, !closed_ && !halted() && media_in_.expecting());
}

std::optional<MediaSource> Peer::media_source() const
{
    if (!ready_ || closed_ || failing_ || halted()) {
        return std::nullopt;
    }
    MediaSource out{.by = this, .libraries = {}, .route = route()};
    for (const auto& [uid, st] : state_) {
        if (const auto* lib = library(uid); lib != nullptr && allowed_.contains(uid) && !undecided_.contains(uid)
                                            && st.their_have && !fetches_.quiet(uid, this) && !list_only(*lib)) {
            out.libraries.insert(uid);
        }
        for (const auto& name : st.requested) {
            if (!name.starts_with("media/")) {
                continue;
            }
            ++out.files;
            const auto expected = st.media_expected.find(name.substr(6));
            if (expected != st.media_expected.end() && expected->second.size >= k_large_media) {
                ++out.large;
            }
        }
        for (const auto& [path, file] : media_in_.to_come(uid)) {
            out.left += file.left;
        }
    }
    return out.libraries.empty() ? std::nullopt : std::optional(std::move(out));
}

std::vector<MediaWanted> Peer::media_waited_for() const
{
    std::vector<MediaWanted> out;
    for (const auto& [uid, st] : state_) {
        MediaWanted wanted{.library = uid, .files = {}, .only = this};
        for (const auto& pending : st.pending) {
            for (const auto& path : pending.needs) {
                if (const auto digest = st.media_expected.find(path); digest != st.media_expected.end()) {
                    wanted.files.push_back(digest->second);
                }
            }
        }
        if (!wanted.files.empty()) {
            out.push_back(std::move(wanted));
        }
    }
    return out;
}

std::vector<MediaOnWay> Peer::media_on_way() const
{
    std::vector<MediaOnWay> out;
    for (const auto& [uid, st] : state_) {
        const auto* lib = library(uid);
        if (closed_ || lib == nullptr || list_only(*lib)) {
            continue;
        }
        for (const auto& [path, file] : media_in_.to_come(uid)) {
            const auto digest = st.media_expected.find(path);
            if (digest != st.media_expected.end() && media_in_.free_to_begin(uid, path)
                && std::ranges::none_of(st.pending, [&](const Pending& p) { return p.needs.contains(path); })) {
                out.push_back({uid, digest->second, file.unwritten});
            }
        }
    }
    return out;
}

void Peer::ask_media(const std::string& uid, const std::vector<db::MediaDigest>& files)
{
    const auto* lib = library(uid);
    if (closed_ || failing_ || lib == nullptr) {
        return;
    }
    contained([&] {
        auto& st = state_[uid];
        json media = json::array();
        for (const auto& file : files) {
            const auto name = item("media", file.path);
            // Claimed first: the part on the disk is then this connection's to
            // write.
            if (!media_in_.free_to_begin(uid, file.path) || !fetches_.claim(uid, name, this, shared_.now())) {
                continue;
            }
            st.media_expected[file.path] = file;
            st.requested.insert(name);
            media.push_back({{"path", file.path}, {"offset", media_in_.begin(*lib, file)}});
        }
        if (!media.empty()) {
            send({{"type", "want"}, {"library", uid}, {"media", std::move(media)}});
        }
    });
}

void Peer::let_go_of_media(const std::string& uid, const std::string& path)
{
    if (closed_ || failing_) {
        return;
    }
    contained([&] {
        const auto name = item("media", path);
        media_in_.forget(uid, path);
        state_[uid].requested.erase(name);
        fetches_.release(uid, name, this);
        send({{"type", "cancel"}, {"library", uid}, {"path", path}});
    });
}

void Peer::tell_coming(const std::string& library, const std::set<std::string>& paths)
{
    const auto* lib = this->library(library);
    if (!ready_ || closed_ || failing_ || halted() || !allowed_.contains(library) || lib == nullptr
        || list_only(*lib)) {
        return;
    }
    std::set<std::string> told(paths.begin(),
                               std::next(paths.begin(), static_cast<std::ptrdiff_t>(std::min(paths.size(), k_max_coming))));
    auto& st = state_[library];
    if (told == st.told_coming) {
        return;
    }
    contained([&] { send({{"type", "coming"}, {"library", library}, {"paths", told}}); });
    st.told_coming = std::move(told);
}

void Peer::media_arrived(const std::string& uid, const std::string& path)
{
    if (closed_ || failing_) {
        return;
    }
    contained([&] {
        if (const auto* lib = library(uid); ready_ && allowed_.contains(uid) && lib != nullptr && !list_only(*lib)) {
            send({{"type", "have_media"}, {"library", uid}, {"path", path}});
        }
        const auto it = state_.find(uid);
        if (it == state_.end()) {
            return;
        }
        for (auto& p : it->second.pending) {
            p.needs.erase(path);
        }
        settle_pending(uid);
    });
}

void Peer::take_have_media(const SyncedLibrary& lib, const json& message)
{
    // Come there since it said it had not got it: it may be asked again.
    if (fetches_.has_now(lib.uid, this, item("media", media_path_of(message)))) {
        want_more(lib.uid);
    }
}

void Peer::take_coming(const SyncedLibrary& lib, const json& message)
{
    const auto& paths = list_of(message, "paths");
    if (paths.size() > k_max_coming) {
        malformed("more files said to be coming than are told of");
    }
    std::set<std::string> coming;
    for (const auto& path : paths) {
        if (!path.is_string() || !db::is_sync_media_path(path.get_ref<const std::string&>())) {
            malformed("a media path that is not one");
        }
        coming.insert(path.get<std::string>());
    }
    state_[lib.uid].coming_there = std::move(coming);
}

void Peer::take_cancel(const SyncedLibrary& lib, const json& m)
{
    // The other end has enough of it from here: no more is sent.
    outbox_.cancel_media(lib.uid, media_path_of(m));
}

void Peer::drop_media(const std::string& uid, const std::string& path, const QString& why)
{
    if (edition_file_asked(uid, path)) {
        edition_failed(uid, QStringLiteral("A file of the program came that is not what it names."));
        return;
    }
    // The other end sent it wrong (hashes not those expected, damaged, too
    // long or short, out of turn), and its copy is the same however often it
    // says what it has: it is not asked for again over this connection.
    refuse(uid, item("media", path));
    auto& st = state_[uid];
    // What else of it is on its way is let go by.
    send({{"type", "cancel"}, {"library", uid}, {"path", path}});
    emit refused(why.arg(QString::fromStdString(path)));
    for (auto& p : st.pending) {
        p.needs.erase(path);  // kept without it, for another to supply
    }
    settle_pending(uid);
    got(uid, item("media", path), Got::NotHere);
}

void Peer::media_failed(const std::string& uid, const std::string& path, const QString& why)
{
    if (edition_file_asked(uid, path)) {
        edition_failed(uid, why.arg(QString::fromStdString(path)));
        return;
    }
    // This computer's own trouble: the other end is not blamed, and what
    // waits for the file goes on waiting. Asked for again a while later, not
    // at once: a full disk would take the same piece for ever.
    send({{"type", "cancel"}, {"library", uid}, {"path", path}});
    not_taken(uid, item("media", path), {Put::Ours, why.arg(QString::fromStdString(path)).toStdString()});
    got(uid, item("media", path), Got::NotHere);
}

void Peer::media_placed(const std::string& uid, const std::string& path)
{
    heard_answer();
    if (edition_file_asked(uid, path)) {
        edition_file_placed(uid, path);
        return;
    }
    // Over a connection with a signage machine, files are an edition's
    // alone: one placed after its edition went is let go of.
    if (const auto* lib = library(uid); lib != nullptr && list_only(*lib)) {
        stray_edition_file(uid, path);
        return;
    }
    if (library(uid) == nullptr) {
        got(uid, item("media", path), Got::NotHere);  // taken offline here meanwhile
        return;
    }
    if (const auto owed = shared_.owed_media.find(uid); owed != shared_.owed_media.end()) {
        owed->second.erase(path);
    }
    emit media_done(uid, path);
    auto& st = state_[uid];
    for (auto& p : st.pending) {
        p.needs.erase(path);
    }
    settle_pending(uid);
    got(uid, item("media", path), Got::Stored);
    // Outside reading: what went into the store is told now.
    tell_stored();
}

}  // namespace seventhslide::link
