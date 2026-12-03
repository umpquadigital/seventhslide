// The editions a signage machine is sent, as they arrive (see the header).

#include "seventhslide/link/editions_in.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/link/off_thread.hpp"
#include "seventhslide/util/atomic_file.hpp"
#include "seventhslide/util/read_file.hpp"

#include <QDateTime>
#include <QLoggingCategory>

#include <algorithm>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

namespace seventhslide::link {
namespace {

Q_LOGGING_CATEGORY(lc_editions, "seventhslide.link")

/// What the Sends taken are kept in.
constexpr std::string_view k_sends_filename = "sends.json";

/// What of an edition is not here.
struct Lacking {
    std::map<std::string, std::int64_t> parts;
    std::vector<db::MediaDigest> files;
};

[[nodiscard]] bool here(const std::filesystem::path& file, std::int64_t size)
{
    std::error_code ec;
    return std::filesystem::is_regular_file(file, ec)
           && static_cast<std::int64_t>(std::filesystem::file_size(file, ec)) == size && !ec;
}

/// Write ``text`` to ``to`` whole, or not at all.
[[nodiscard]] bool write_whole(const std::filesystem::path& to, const std::string& text)
{
    std::error_code ec;
    std::filesystem::create_directories(to.parent_path(), ec);
    return util::write_file_atomically(to, text);
}

/// Put the file ``from`` (``size`` bytes) at ``to`` for good: moved where
/// the disk lets it, else copied whole and then let go of where it was.
/// Whether it is there, whole.
[[nodiscard]] bool keep_file(const std::filesystem::path& from, const std::filesystem::path& to, std::int64_t size)
{
    std::error_code ec;
    std::filesystem::create_directories(to.parent_path(), ec);
    std::filesystem::rename(from, to, ec);
    if (ec) {
        // Another device: copied under another name, put in place once
        // whole.
        auto part = to;
        part += ".part";
        std::filesystem::copy_file(from, part, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec || !here(part, size)) {
            std::filesystem::remove(part, ec);
            return false;
        }
        std::filesystem::rename(part, to, ec);
        if (ec) {
            std::filesystem::remove(part, ec);
            return false;
        }
        std::filesystem::remove(from, ec);
    }
    return here(to, size);
}

}  // namespace

EditionsIn::EditionsIn(std::filesystem::path folder, QObject* parent)
    : QObject(parent), folder_(std::move(folder))
{
    pool_.setMaxThreadCount(1);
    wait_look_.setInterval(k_wait_look_ms);
    connect(&wait_look_, &QTimer::timeout, this, &EditionsIn::look_at_waiting);
    retry_.setSingleShot(true);
    retry_.setInterval(k_retry_ms);
    connect(&retry_, &QTimer::timeout, this, &EditionsIn::try_again);
    load();
}

EditionsIn::~EditionsIn()
{
    pool_.waitForDone();
}

std::filesystem::path EditionsIn::part_path(const std::filesystem::path& folder, std::string_view sha256)
{
    return folder / "parts" / std::string(sha256);
}

std::filesystem::path EditionsIn::file_path(const std::filesystem::path& folder, std::string_view root)
{
    return folder / "files" / std::string(root);
}

std::filesystem::path EditionsIn::index_path(const std::filesystem::path& folder, std::string_view hash)
{
    return folder / std::string(hash) / "index.json";
}

std::optional<signage::EditionIndex> EditionsIn::read_index(const std::filesystem::path& folder, const std::string& hash)
{
    const auto text = util::read_file(index_path(folder, hash));
    if (!text) {
        return std::nullopt;
    }
    try {
        auto index = signage::edition_index_from_json(nlohmann::json::parse(*text));
        if (signage::edition_hash(index) != hash) {
            throw std::runtime_error("it is not the one its folder names");
        }
        return index;
    } catch (const std::exception& ex) {
        qCWarning(lc_editions).noquote() << "A program's index kept here could not be read:" << ex.what();
        return std::nullopt;
    }
}

void EditionsIn::load()
{
    const auto text = util::read_file(folder_ / k_sends_filename);
    const auto j = text ? nlohmann::json::parse(*text, nullptr, false) : nlohmann::json();
    if (!j.is_object()) {
        return;
    }
    for (const auto& [library, kept] : j.items()) {
        try {
            auto send = signage::unseal_send(kept.at("send").get<std::string>());
            if (send.send.library == library) {
                libraries_[library].taken = Taken{std::move(send), kept.at("done").get<bool>()};
            }
        } catch (const std::exception& ex) {
            qCWarning(lc_editions).noquote() << "A Send kept here could not be read:" << ex.what();
        }
    }
}

void EditionsIn::save() const
{
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [library, lib] : libraries_) {
        if (lib.taken) {
            j[library] = {{"send", lib.taken->send.text}, {"done", lib.taken->done}};
        }
    }
    if (!write_whole(folder_ / k_sends_filename, j.dump(2))) {
        qCWarning(lc_editions).noquote() << "The Sends taken could not be kept in" << QString::fromStdString(folder_.string());
    }
}

std::optional<signage::Send> EditionsIn::taken(const std::string& library) const
{
    const auto it = libraries_.find(library);
    return it != libraries_.end() && it->second.taken ? std::optional(it->second.taken->send.send) : std::nullopt;
}

EditionsIn::Incoming* EditionsIn::incoming(const std::string& library)
{
    const auto it = libraries_.find(library);
    return it != libraries_.end() && it->second.in ? &*it->second.in : nullptr;
}

EditionsIn::Incoming* EditionsIn::current(const std::string& library, const std::string& hash)
{
    auto* in = incoming(library);
    return in != nullptr && in->send.edition == hash ? in : nullptr;
}

nlohmann::json EditionsIn::progress(const std::string& library) const
{
    const auto it = libraries_.find(library);
    if (it == libraries_.end()) {
        return nullptr;
    }
    if (const auto& in = it->second.in) {
        return {{"send", in->send.uid},
                {"hash", in->send.edition},
                {"parts", in->parts.size()},
                {"files", in->files.size()},
                {"of_parts", in->index.parts.size()},
                {"of_files", in->index.files.size()},
                {"source", !in->peer.isNull()}};
    }
    if (const auto& waits = it->second.waiting) {
        return {{"waits", waits->send.send.sent_at}};
    }
    return nullptr;
}

void EditionsIn::offered(Peer& from, const signage::SealedSend& send, const std::optional<signage::EditionIndex>& index,
                         const std::filesystem::path& media)
{
    const auto& library = send.send.library;
    auto& lib = libraries_[library];
    // One it offered before this is not its library's newest any more.
    if (lib.waiting && lib.waiting->from == &from) {
        lib.waiting.reset();
    }
    if (lib.taken && !signage::newer(send.send, lib.taken->send.send)) {
        // The one taken: another way to its edition.
        if (lib.taken->send.send.uid == send.send.uid && !lib.taken->done && index) {
            add_source(lib, from);
            if (!lib.in) {
                begin(send.send, *index, media);
            } else if (lib.in->peer.isNull()) {
                next_way(library);
            }
        }
        return;
    }
    // Dated ahead of this clock: it waits, the newest that waits kept.
    if (signage::is_ahead(send.send.sent_at, QDateTime::currentMSecsSinceEpoch())) {
        if (!lib.waiting || signage::newer(send.send, lib.waiting->send.send)) {
            lib.waiting = Waiting{send, index, &from, media};
        }
        wait_look_.start();
        emit progressed(library);
        return;
    }
    take(&from, send, index, media);
}

void EditionsIn::take(Peer* from, const signage::SealedSend& send, const std::optional<signage::EditionIndex>& index,
                      const std::filesystem::path& media)
{
    const auto& library = send.send.library;
    auto& lib = libraries_[library];
    // In place of what was on its way.
    end_fetch(library);
    lib.in.reset();
    lib.sources.clear();
    const bool stop = send.send.stop() || !index;
    lib.taken = Taken{send, stop};
    if (!stop && !write_whole(index_path(folder_, send.send.edition), signage::edition_index_to_json(*index).dump())) {
        qCWarning(lc_editions).noquote() << "A program's index could not be kept in"
                                         << QString::fromStdString(folder_.string());
    }
    save();
    if (stop) {
        emit stopped(library, send.send);
        return;
    }
    if (from != nullptr) {
        add_source(lib, *from);
    }
    begin(send.send, *index, media);
}

void EditionsIn::add_source(Library& lib, Peer& from)
{
    const auto it = std::ranges::find_if(lib.sources, [&](const Source& s) { return s.peer == &from; });
    if (it != lib.sources.end()) {
        *it = Source{&from, {}, {}};  // it says what it has anew
    } else {
        lib.sources.push_back(Source{&from, {}, {}});
    }
}

void EditionsIn::resume(const std::string& library, const std::filesystem::path& media)
{
    const auto it = libraries_.find(library);
    if (it == libraries_.end() || it->second.in) {
        return;
    }
    const auto& taken = it->second.taken;
    if (!taken || taken->done) {
        return;
    }
    if (const auto index = read_index(folder_, taken->send.send.edition)) {
        begin(taken->send.send, *index, media);
    }
}

void EditionsIn::done(const std::string& library, const std::string& send)
{
    const auto it = libraries_.find(library);
    if (it != libraries_.end() && it->second.taken && it->second.taken->send.send.uid == send
        && !std::exchange(it->second.taken->done, true)) {
        save();
    }
}

void EditionsIn::begin(const signage::Send& send, const signage::EditionIndex& index,
                       const std::filesystem::path& media)
{
    const auto& library = send.library;
    Incoming in;
    in.send = send;
    in.index = index;
    in.media = media;
    libraries_.at(library).in = std::move(in);
    look(library);
    emit progressed(library);
}

void EditionsIn::end_fetch(const std::string& library)
{
    if (auto* in = incoming(library); in != nullptr && in->peer) {
        const auto peer = std::exchange(in->peer, QPointer<Peer>());
        peer->drop_edition(library);
    }
}

void EditionsIn::next_way(const std::string& library)
{
    auto& lib = libraries_.at(library);
    auto& in = *incoming(library);
    end_fetch(library);
    if (in.looking || in.held) {
        return;  // once what is lacking is known, or once it is tried again
    }
    std::erase_if(lib.sources, [](const Source& s) { return s.peer.isNull() || s.peer->is_closed(); });
    auto parts = in.parts;
    std::erase_if(parts, [&](const auto& part) { return in.keeping.contains(part.first); });
    bool later = false;
    for (auto& source : lib.sources) {
        std::vector<db::MediaDigest> files;
        for (const auto& [path, file] : in.files) {
            if (!source.lacks.contains(path) && !in.keeping.contains(path)) {
                files.push_back(file);
            }
        }
        if (parts.empty() && files.empty()) {
            continue;  // it has none of what is still to come
        }
        if (!source.not_before.hasExpired()) {
            later = true;
            continue;
        }
        in.peer = source.peer;
        if (source.peer->fetch_edition(library, in.send.edition, parts, files)) {
            later = false;
            break;
        }
        in.peer = nullptr;
        source.not_before.setRemainingTime(k_retry_ms);
        later = true;
    }
    if (later) {
        retry_.start();
    }
    emit progressed(library);
}

void EditionsIn::hold_source(const std::string& library, const Peer& over)
{
    for (auto& source : libraries_.at(library).sources) {
        if (source.peer == &over) {
            source.not_before.setRemainingTime(k_retry_ms);
        }
    }
}

void EditionsIn::try_again()
{
    std::vector<std::string> waiting;
    for (const auto& [library, lib] : libraries_) {
        if (lib.in && lib.in->peer.isNull() && !lib.in->looking) {
            waiting.push_back(library);
        }
    }
    for (const auto& library : waiting) {
        auto* in = incoming(library);
        if (in == nullptr) {
            continue;
        }
        if (std::exchange(in->held, false)) {
            look(library);
        } else {
            next_way(library);
        }
    }
}

void EditionsIn::look_at_waiting()
{
    const auto now = QDateTime::currentMSecsSinceEpoch();
    std::vector<Waiting> come;
    bool any = false;
    for (auto& [library, lib] : libraries_) {
        auto& waiting = lib.waiting;
        if (!waiting) {
            continue;
        }
        // Offered again by whichever connection has it next.
        if (waiting->from.isNull() || waiting->from->is_closed()) {
            waiting.reset();
            emit progressed(library);
        } else if (signage::is_ahead(waiting->send.send.sent_at, now)) {
            any = true;
        } else {
            come.push_back(std::move(*waiting));
            waiting.reset();
        }
    }
    for (const auto& waits : come) {
        const auto& lib = libraries_[waits.send.send.library];
        if (!lib.taken || signage::newer(waits.send.send, lib.taken->send.send)) {
            take(waits.from.data(), waits.send, waits.index, waits.media);
        }
    }
    if (!any) {
        wait_look_.stop();
    }
}

void EditionsIn::look(const std::string& library)
{
    auto& in = *incoming(library);
    in.looking = true;
    in.parts.clear();
    in.files.clear();
    // What is here already is looked for off this thread: an edition may
    // name thousands of files.
    run_off_thread(
        this, pool_,
        [folder = folder_, index = in.index] {
            Lacking out;
            for (const auto& part : index.parts) {
                if (!here(part_path(folder, part.sha256), part.size)) {
                    out.parts.emplace(part.sha256, part.size);
                }
            }
            for (const auto& file : index.files) {
                if (!here(file_path(folder, file.root), file.size)) {
                    out.files.push_back(file);
                }
            }
            return out;
        },
        [this, library, hash = in.send.edition](const Lacking& lacking) {
            auto* now = current(library, hash);
            if (now == nullptr || !now->looking) {
                return;  // another in its place meanwhile
            }
            now->looking = false;
            now->parts = lacking.parts;
            for (const auto& file : lacking.files) {
                now->files.emplace(file.path, file);
            }
            if (!arrive_if_whole(library)) {
                next_way(library);
            }
        });
}

void EditionsIn::part_came(Peer& from, const std::string& library, const std::string& hash, const std::string& sha256,
                           std::shared_ptr<const std::string> text)
{
    auto* coming = current(library, hash);
    if (coming == nullptr) {
        return;
    }
    coming->keeping.insert(sha256);
    enum class Kept { Yes, NotIt, No };
    run_off_thread(
        this, pool_,
        [to = part_path(folder_, sha256), sha256, text] {
            if (crypto::sha256_hex(*text) != sha256) {
                return Kept::NotIt;
            }
            return write_whole(to, *text) ? Kept::Yes : Kept::No;
        },
        [this, library, hash, sha256, from = QPointer(&from)](Kept kept) {
            auto* in = current(library, hash);
            if (in == nullptr) {
                return;
            }
            in->keeping.erase(sha256);
            switch (kept) {
            case Kept::NotIt:
                qCWarning(lc_editions) << "A part of a program came that is not what it names";
                if (from) {
                    hold_source(library, *from);
                }
                // Asked for again, of another: now, or once what comes over
                // the connection it is fetched over ends.
                if (in->peer.isNull() || in->peer == from) {
                    next_way(library);
                }
                return;
            case Kept::No:
                hold(library, QStringLiteral("This machine could not keep the program: its disk may be full."));
                return;
            case Kept::Yes:
                break;
            }
            in->parts.erase(sha256);
            emit progressed(library);
            (void)arrive_if_whole(library);
        });
}

void EditionsIn::file_came(const std::string& library, const std::string& hash, const std::string& path,
                           const std::filesystem::path& media)
{
    auto* coming = hash.empty() ? nullptr : current(library, hash);
    if (coming == nullptr || !coming->files.contains(path)) {
        // Of an edition no longer fetched: let go of. Left be while the one
        // on its way fetches the same path, which puts its own there.
        const auto* in = incoming(library);
        if (in != nullptr && in->files.contains(path)) {
            return;
        }
        run_off_thread(
            this, pool_,
            [stray = media / path] {
                std::error_code ec;
                std::filesystem::remove(stray, ec);
                return !ec;
            },
            [](bool) {});
        return;
    }
    const auto& file = coming->files.at(path);
    coming->keeping.insert(path);
    run_off_thread(
        this, pool_,
        [from = media / path, to = file_path(folder_, file.root), size = file.size] {
            return keep_file(from, to, size);
        },
        [this, library, hash, path](bool kept) {
            auto* in = current(library, hash);
            if (in == nullptr) {
                return;
            }
            in->keeping.erase(path);
            if (!kept) {
                hold(library, QStringLiteral("This machine could not keep a file of the program: its disk may "
                                             "be full."));
                return;
            }
            in->files.erase(path);
            emit progressed(library);
            (void)arrive_if_whole(library);
        });
}

void EditionsIn::ended(const Peer& over, const std::string& library, const std::string& hash,
                       const std::set<std::string>& lacking)
{
    auto* in = current(library, hash);
    if (in == nullptr) {
        return;
    }
    for (auto& source : libraries_.at(library).sources) {
        if (source.peer == &over) {
            source.lacks.insert(lacking.begin(), lacking.end());
        }
    }
    if (!lacking.empty()) {
        qCInfo(lc_editions) << "A computer that offers a program has not got all of its files";
    }
    leave(library, *in, over);
}

void EditionsIn::lost(const Peer& over, const std::string& library, const std::string& hash, const QString& why)
{
    auto* in = current(library, hash);
    if (in == nullptr) {
        return;
    }
    hold_source(library, over);
    qCInfo(lc_editions).noquote() << QStringLiteral("A program on its way stopped coming from one computer: %1").arg(why);
    leave(library, *in, over);
}

void EditionsIn::leave(const std::string& library, Incoming& in, const Peer& over)
{
    if (in.peer == &over) {
        in.peer = nullptr;
        next_way(library);
    }
}

void EditionsIn::forget(const std::string& library)
{
    end_fetch(library);
    libraries_.erase(library);
    save();
}

bool EditionsIn::arrive_if_whole(const std::string& library)
{
    auto* in = incoming(library);
    if (in == nullptr || in->looking || !in->parts.empty() || !in->files.empty()) {
        return false;
    }
    end_fetch(library);
    const auto whole = std::move(*in);
    libraries_.at(library).in.reset();
    emit arrived(library, whole.send, whole.index);
    return true;
}

void EditionsIn::hold(const std::string& library, const QString& why)
{
    auto* in = incoming(library);
    const auto hash = in->send.edition;
    qCWarning(lc_editions).noquote() << QStringLiteral("A program sent to this machine was not kept: %1").arg(why);
    in->held = true;
    end_fetch(library);
    retry_.start();
    emit failed(library, hash, why);
}

}  // namespace seventhslide::link
