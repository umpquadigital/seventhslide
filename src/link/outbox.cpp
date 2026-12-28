#include "seventhslide/link/outbox.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/link/frames.hpp"
#include "seventhslide/link/off_thread.hpp"
#include "seventhslide/link/peer_shared.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/media_pieces.hpp"
#include "seventhslide/sync/member_list.hpp"

#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>

#include <algorithm>
#include <exception>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::link {
namespace {

Q_LOGGING_CATEGORY(lc_outbox, "seventhslide.link", QtWarningMsg)

using nlohmann::json;

/// What may wait to go out on the network: little enough that a slow
/// connection holds little in memory, enough to keep a fast one busy.
constexpr qint64 k_write_ahead = 2 * 1024 * 1024;

/// The most entries asked for read in one go, and about the most bytes of
/// them: one more is not begun past it.
constexpr std::size_t k_entries_at_once = 256;
constexpr std::int64_t k_entries_read = 256 * 1024;

// A frame never holds the end of one piece and the start of the next: each
// piece is checked as its last frame comes.
static_assert(sync::k_media_piece_bytes % k_media_piece == 0);
/// The largest media file sent: its pieces' hashes fill one bytes frame
/// (128 GiB).
constexpr std::int64_t k_max_media_pieces =
    k_max_bytes_frame / static_cast<std::int64_t>(sync::k_piece_hash_bytes);

/// Entry ``name`` of ``store``. Throws for one that is not what its name says.
std::string read_member(sync::SyncStore& store, const sync::EntryName& name)
{
    auto text = store.read_entry(name);
    if (sync::entry_name(text) != name) {
        throw sync::DamagedFile("A sync member list entry is not the one its file's name says");
    }
    return text;
}

/// ``message`` with what names the file: its machine and number, as a
/// ``missing`` or a whole file says them (``pieces``: as a ``piece`` does),
/// or a part's SHA-256.
json named(json message, StoreFile kind, const std::string& name, std::int64_t number, bool pieces = false)
{
    if (kind == StoreFile::Part || kind == StoreFile::EditionPart) {
        message["sha256"] = name;
        return message;
    }
    message["machine"] = name;
    message[pieces ? "number" : kind == StoreFile::Snapshot ? "files" : "sequence"] = number;
    return message;
}

/// What an entry is called in messages (``type``, and ``kind`` in a
/// ``missing``).
const char* entry_name(Entry kind)
{
    switch (kind) {
    case Entry::Member:
        return "member";
    case Entry::Log:
        return "log";
    case Entry::AdminKey:
        break;
    }
    return "admin_key";
}

/// ``message`` with what names the entry: a shared log entry's machine and number, an
/// admin key's fingerprint, or a member list entry's digest.
json named(json message, Entry kind, const std::string& name, std::int64_t number)
{
    if (kind == Entry::AdminKey) {
        message["fingerprint"] = name;
        return message;
    }
    if (kind == Entry::Member) {
        message["digest"] = name;
        return message;
    }
    message["machine"] = name;
    message["sequence"] = number;
    return message;
}

/// What names a store file in the log: ``change/<machine>/<number>``,
/// ``snapshot/<machine>/<files>`` or ``part/<sha256>``.
QString file_name(StoreFile kind, const std::string& name, std::int64_t number)
{
    auto out =
        QStringLiteral("%1/%2").arg(QString::fromUtf8(store_file_name(kind)), QString::fromStdString(name));
    return kind == StoreFile::Part || kind == StoreFile::EditionPart ? out
                                                                     : out + QStringLiteral("/%1").arg(number);
}

}  // namespace

Outbox::Outbox(QSslSocket& socket, PeerShared& shared, const std::vector<SyncedLibrary>& libraries)
    : socket_(socket), shared_(shared), libraries_(libraries)
{
    said_.start();
    wake_.setSingleShot(true);
    QObject::connect(&wake_, &QTimer::timeout, &context_, [this] { pump(); });
}

const SyncedLibrary* Outbox::library(const std::string& uid) const
{
    const auto it = std::ranges::find(libraries_, uid, &SyncedLibrary::uid);
    return it == libraries_.end() ? nullptr : &*it;
}

void Outbox::queue_message(QByteArray bytes)
{
    message_bytes_ += bytes.size();
    messages_.push_back(std::move(bytes));
}

void Outbox::message(const json& message)
{
    queue_message(encode_message(message));
    said_.restart();
    pump();
}

void Outbox::entry(std::string library, Entry kind, std::string name, std::int64_t number)
{
    entry_jobs_.push_back({std::move(library), kind, std::move(name), number, {}, nullptr});
}

void Outbox::member(std::string library, sync::EntryName name)
{
    entry_jobs_.push_back({std::move(library), Entry::Member, std::move(name.digest), name.sequence,
                           std::move(name.machine), nullptr});
}

void Outbox::file(std::string library, StoreFile kind, std::string machine, std::int64_t number)
{
    file_jobs_.push_back({std::move(library), kind, std::move(machine), number, nullptr, 0, {}});
}

void Outbox::part(std::string library, std::string sha256)
{
    part_jobs_.push_back({std::move(library), StoreFile::Part, std::move(sha256), 0, nullptr, 0, {}});
}

void Outbox::edition_part(std::string library, std::string edition, std::string sha256,
                          std::shared_ptr<const std::string> text)
{
    // Read already: an edition is held by the computer that sends it.
    part_jobs_.push_back(
        {std::move(library), StoreFile::EditionPart, std::move(sha256), 0, std::move(text), 0, std::move(edition)});
}

void Outbox::drop_edition_parts(const std::string& library)
{
    // One begun in pieces goes on: the other end holds it in part.
    std::erase_if(part_jobs_, [&](const FileJob& job) {
        return job.kind == StoreFile::EditionPart && job.library == library && job.offset == 0;
    });
}

void Outbox::too_large(const std::string& library, const QString& file, std::int64_t size)
{
    // Asked for again at every sync: said once.
    if (!shared_.said_once({"", library, file.toStdString()})) {
        return;
    }
    const auto most = file.startsWith(QStringLiteral("media/")) ? k_max_media_pieces * sync::k_media_piece_bytes
                                                                : sync::k_largest_store_file;
    qCWarning(lc_outbox).noquote() << QStringLiteral("%1 of library %2 is not sent: it is %3 bytes, and the most is %4")
                                          .arg(file, QString::fromStdString(library))
                                          .arg(size)
                                          .arg(most);
}

std::int64_t Outbox::queued() const
{
    const auto jobs = entry_jobs_.size() + file_jobs_.size() + part_jobs_.size();
    return message_bytes_ + static_cast<std::int64_t>(jobs) * k_queued_job;
}

void Outbox::tell_room()
{
    if (!has_room()) {
        full_ = true;
    } else if (std::exchange(full_, false) && room_) {
        room_();
    }
}

void Outbox::missing_media(const std::string& library, const std::string& path)
{
    message({{"type", "missing"}, {"library", library}, {"kind", "media"}, {"path", path}});
}

void Outbox::media_left(const std::string& library) const
{
    if (media_gone_ && !closed_) {
        media_gone_(library);
    }
}

void Outbox::media(const SyncedLibrary& lib, const std::string& path, std::int64_t offset)
{
    const auto key = lib.uid + "/" + path;
    const QFileInfo info(QString::fromStdString((lib.media / path).string()));
    // From the start of a piece, as a fetch goes on; a file too large for
    // its hashes to go in one frame is not sent.
    if (!info.isFile() || offset < 0 || offset > info.size() || offset % sync::k_media_piece_bytes != 0
        || sync::piece_count(info.size()) > k_max_media_pieces) {
        if (info.isFile() && sync::piece_count(info.size()) > k_max_media_pieces) {
            too_large(lib.uid, QStringLiteral("media/%1").arg(QString::fromStdString(path)), info.size());
        }
        missing_media(lib.uid, path);
        return;
    }
    const auto ask = ++asks_;
    hashing_[key] = ask;
    run_off_thread(
        &context_, shared_.checks,
        [pieces = sync::PieceHashes(lib.pieces), path, file = lib.media / path] { return pieces.of(path, file); },
        [this, uid = lib.uid, path, key, ask, offset, size = info.size()](std::optional<std::string> hashes) {
            // Not wanted any more: the connection paused, the library was
            // let go of, or the other end said it has enough (and may have
            // asked again since, from elsewhere in the file).
            const auto it = hashing_.find(key);
            if (it == hashing_.end() || it->second != ask) {
                return;
            }
            hashing_.erase(it);
            if (closed_) {
                return;
            }
            if (!hashes || static_cast<std::int64_t>(hashes->size())
                               != sync::piece_count(size) * static_cast<std::int64_t>(sync::k_piece_hash_bytes)) {
                missing_media(uid, path);
                media_left(uid);
                return;
            }
            // The hashes go ahead of the bytes: messages are written first.
            queue_message(encode_message({{"type", "pieces"}, {"library", uid}, {"path", path}}));
            queue_message(encode_bytes(QByteArray::fromStdString(*hashes)));
            media_jobs_.push_back({uid, path, offset, size});
            said_.restart();
            pump();
        });
}

void Outbox::cancel_media(const std::string& library, const std::string& path)
{
    const auto hashed = hashing_.erase(library + "/" + path);
    const auto jobs =
        std::erase_if(media_jobs_, [&](const MediaJob& job) { return job.library == library && job.path == path; });
    if (hashed + jobs > 0) {
        media_left(library);
    }
}

void Outbox::drop_library(const std::string& library, bool keep_editions)
{
    const auto of_it = [&](const auto& job) { return job.library == library; };
    std::erase_if(entry_jobs_, of_it);
    std::erase_if(file_jobs_, of_it);
    std::erase_if(part_jobs_,
                  [&](const FileJob& job) { return of_it(job) && !(keep_editions && job.kind == StoreFile::EditionPart); });
    tell_room();
    // Of a library only listed, the media that goes is an edition's.
    if (keep_editions) {
        return;
    }
    const auto jobs = std::erase_if(media_jobs_, [&](const MediaJob& job) { return job.library == library; });
    const auto hashed =
        std::erase_if(hashing_, [&](const auto& entry) { return entry.first.starts_with(library + "/"); });
    if (jobs + hashed > 0) {
        media_left(library);
    }
}

void Outbox::drop_files(const std::function<bool(const std::string& library)>& keep)
{
    const auto dropped = [&keep](const std::string& library) { return !keep || !keep(library); };
    std::set<std::string> left;
    for (const auto& job : media_jobs_) {
        if (dropped(job.library)) {
            left.insert(job.library);
        }
    }
    for (const auto& [key, ask] : hashing_) {
        if (const auto library = key.substr(0, key.find('/')); dropped(library)) {
            left.insert(library);
        }
    }
    // The shared log goes on moving.
    std::erase_if(entry_jobs_, [](const EntryJob& job) { return job.kind != Entry::Log; });
    // One begun in pieces is dropped whole, or not at all.
    std::erase_if(file_jobs_, [&](const FileJob& job) { return dropped(job.library); });
    std::erase_if(part_jobs_, [&](const FileJob& job) { return dropped(job.library); });
    std::erase_if(media_jobs_, [&](const MediaJob& job) { return dropped(job.library); });
    std::erase_if(hashing_, [&](const auto& entry) { return dropped(entry.first.substr(0, entry.first.find('/'))); });
    for (const auto& library : left) {
        media_left(library);
    }
    tell_room();
}

qint64 Outbox::unsent() const
{
    // A TLS socket's ``bytesToWrite`` counts only what is not encrypted yet:
    // it is encrypted at once into the connection's own buffer, which takes
    // anything. Held to the write-ahead by both, a whole video is never read
    // into memory faster than the network takes it.
    return socket_.bytesToWrite() + socket_.encryptedBytesToWrite();
}

bool Outbox::busy() const
{
    return !messages_.empty() || !entry_jobs_.empty() || !file_jobs_.empty() || !part_jobs_.empty()
           || !media_jobs_.empty() || !hashing_.empty() || unsent() > 0;
}

bool Outbox::sending(const std::string& library) const
{
    const auto of_it = [&](const auto& job) { return job.library == library; };
    return std::ranges::any_of(entry_jobs_, of_it) || std::ranges::any_of(file_jobs_, of_it)
           || std::ranges::any_of(part_jobs_, of_it)
           || std::ranges::any_of(media_jobs_, of_it)
           || std::ranges::any_of(hashing_, [&](const auto& entry) { return entry.first.starts_with(library + "/"); });
}

std::set<std::string> Outbox::media_going(const std::string& library) const
{
    std::set<std::string> out;
    for (const auto& job : media_jobs_) {
        if (job.library == library) {
            out.insert(job.path);
        }
    }
    const auto prefix = library + "/";
    for (const auto& [key, ask] : hashing_) {
        if (key.starts_with(prefix)) {
            out.insert(key.substr(prefix.size()));
        }
    }
    return out;
}

void Outbox::pump()
{
    if (closed_ || !socket_.isEncrypted()) {
        return;
    }
    try {
        write_on();
        tell_room();
    } catch (const std::exception& ex) {
        closed_ = true;
        if (failed_) {
            failed_(QString::fromUtf8(ex.what()));
        }
    }
}

void Outbox::write_on()
{
    while (unsent() < k_write_ahead) {
        if (!messages_.empty()) {
            socket_.write(messages_.front());
            message_bytes_ -= messages_.front().size();
            messages_.pop_front();
            continue;
        }
        // Member list entries, log entries and admin keys first, read one at
        // a time as files are: what a change file's writer is, before the
        // change file.
        if (!entry_jobs_.empty()) {
            if (entry_jobs_.front().text) {
                write_entry_job();
                said_.restart();
                continue;
            }
            if (read_entry_job()) {
                continue;
            }
        } else if (auto* queue = file_queue()) {
            // Change files and snapshots' indexes, then parts, before media:
            // a song edit is never held up by a snapshot, nor a snapshot by a
            // video. While one is read from the store, media goes.
            if (queue->front().text) {
                write_file_job(*queue);
                said_.restart();
                continue;
            }
            if (read_file_job(*queue)) {
                continue;
            }
        }
        if (!write_media_job()) {
            break;
        }
    }
}

bool Outbox::write_media_job()
{
    // Held to the cap, a frame of what it lets go in a moment, from where the
    // job is to the end of its piece at most.
    const bool capped = shared_.upload.rate() > 0 && (!capped_ || capped_());
    const auto frame = capped ? shared_.upload.frame(k_media_piece) : k_media_piece;
    const auto next_frame = [frame](const MediaJob& job) {
        const auto piece_end = (job.offset / sync::k_media_piece_bytes + 1) * sync::k_media_piece_bytes;
        return std::min({frame, job.size - job.offset, piece_end - job.offset});
    };
    while (!media_jobs_.empty()) {
        if (capped && !shared_.upload.take(next_frame(media_jobs_.front()))) {
            if (!wake_.isActive()) {
                wake_.start(static_cast<int>(std::max<std::int64_t>(1, shared_.upload.wait().count())));
            }
            return false;
        }
        MediaJob job = media_jobs_.front();
        media_jobs_.pop_front();
        const auto* lib = library(job.library);
        QFile file(lib ? QString::fromStdString((lib->media / job.path).string()) : QString());
        if (lib == nullptr || !file.open(QIODevice::ReadOnly) || !file.seek(job.offset)) {
            queue_message(encode_message(
                {{"type", "missing"}, {"library", job.library}, {"kind", "media"}, {"path", job.path}}));
            media_left(job.library);
            return true;  // the message goes next
        }
        const QByteArray piece = file.read(next_frame(job));
        if (piece.isEmpty() && job.offset < job.size) {
            // Shorter than it was when asked for.
            queue_message(encode_message(
                {{"type", "missing"}, {"library", job.library}, {"kind", "media"}, {"path", job.path}}));
            media_left(job.library);
            return true;
        }
        const bool last = job.offset + piece.size() >= job.size;
        socket_.write(encode_message({{"type", "media"},
                                      {"library", job.library},
                                      {"path", job.path},
                                      {"offset", job.offset},
                                      {"size", job.size},
                                      {"last", last}}));
        socket_.write(encode_bytes(piece));
        said_.restart();
        job.offset += piece.size();
        // The others get their turn between pieces of the file, not within
        // one: the other end holds a piece in memory until it is whole.
        if (!last) {
            if (job.offset % sync::k_media_piece_bytes == 0) {
                media_jobs_.push_back(job);
            } else {
                media_jobs_.push_front(job);
            }
        } else {
            media_left(job.library);
        }
        return true;
    }
    return false;
}

bool Outbox::read_entry_job()
{
    if (reading_file_) {
        return false;
    }
    const auto* lib = library(entry_jobs_.front().library);
    if (lib == nullptr) {
        entry_jobs_.pop_front();  // not synced here now: nothing more about it
        return true;
    }
    // Those at the front of one library, read in one go: a round trip to the
    // thread each would hold up a join's hundreds.
    std::vector<EntryJob> batch;
    for (const auto& job : entry_jobs_) {
        if (job.text || job.library != lib->uid || batch.size() >= k_entries_at_once) {
            break;
        }
        batch.push_back(job);
    }
    reading_file_ = true;
    run_off_thread(
        &context_, shared_.entries,
        [store = lib->store, batch] {
            std::vector<std::shared_ptr<const std::string>> texts;
            std::int64_t bytes = 0;
            for (const auto& job : batch) {
                if (bytes >= k_entries_read) {
                    break;  // the rest in another go
                }
                try {
                    auto text = std::make_shared<const std::string>(
                        job.kind == Entry::AdminKey ? store->read_admin_key(job.name)
                        : job.kind == Entry::Log
                            ? store->read(sync::Numbered::Log, job.name, job.number)
                            : read_member(*store, {job.machine, job.number, job.name}));
                    bytes += static_cast<std::int64_t>(text->size());
                    texts.push_back(std::move(text));
                } catch (const std::exception&) {
                    texts.push_back(nullptr);
                }
            }
            return texts;
        },
        [this, batch](std::vector<std::shared_ptr<const std::string>> texts) {
            reading_file_ = false;
            // Each still to send, in turn (a pause drops all but the log's).
            auto at = entry_jobs_.begin();
            for (std::size_t i = 0; i < texts.size() && at != entry_jobs_.end(); ++i) {
                if (at->text || !at->same(batch[i])) {
                    continue;
                }
                // Sent whole, as no entry this program writes is larger than
                // a file sent whole may be.
                if (texts[i] && static_cast<std::int64_t>(texts[i]->size()) <= k_inline_file) {
                    at->text = std::move(texts[i]);
                    ++at;
                } else {
                    queue_message(encode_message(named(
                        {{"type", "missing"}, {"library", at->library}, {"kind", entry_name(at->kind)}}, at->kind,
                        at->name, at->number)));
                    at = entry_jobs_.erase(at);
                }
            }
            pump();
        });
    return false;
}

void Outbox::write_entry_job()
{
    const auto& job = entry_jobs_.front();
    auto message = named({{"type", entry_name(job.kind)}, {"library", job.library}}, job.kind, job.name, job.number);
    message["text"] = *job.text;
    socket_.write(encode_message(message));
    entry_jobs_.pop_front();
}

std::deque<Outbox::FileJob>* Outbox::file_queue()
{
    // One begun in pieces goes on: the other end holds it in part meanwhile.
    // Then one read already, held back by the write-ahead: one file in memory
    // at a time (``PeerShared::files``).
    for (auto* queue : {&file_jobs_, &part_jobs_}) {
        if (!queue->empty() && queue->front().offset > 0) {
            return queue;
        }
    }
    for (auto* queue : {&file_jobs_, &part_jobs_}) {
        if (!queue->empty() && queue->front().text) {
            return queue;
        }
    }
    for (auto* queue : {&file_jobs_, &part_jobs_}) {
        if (!queue->empty()) {
            return queue;
        }
    }
    return nullptr;
}

bool Outbox::read_file_job(std::deque<FileJob>& queue)
{
    if (reading_file_) {
        return false;
    }
    const auto& job = queue.front();
    const auto* lib = library(job.library);
    if (lib == nullptr) {
        queue.pop_front();  // not synced here now: nothing more about it
        return true;
    }
    reading_file_ = true;
    run_off_thread(
        &context_, shared_.files,
        [store = lib->store, kind = job.kind, name = job.name, number = job.number]()
            -> std::shared_ptr<const std::string> {
            try {
                switch (kind) {
                case StoreFile::Change:
                    return std::make_shared<const std::string>(store->read(sync::Numbered::Changes, name, number));
                case StoreFile::Snapshot:
                    return std::make_shared<const std::string>(store->read_snapshot({name, number}));
                case StoreFile::Part:
                    break;
                case StoreFile::EditionPart:
                    return nullptr;  // held, never read
                }
                // Damaged here, it is set aside: not to be blamed on this computer.
                std::shared_ptr<const std::string> text;
                try {
                    text = std::make_shared<const std::string>(store->read_part(name));
                } catch (const std::exception&) {
                    store->set_aside_part(name);
                    return nullptr;
                }
                if (crypto::sha256_hex(*text) != name) {
                    store->set_aside_part(name);
                    return nullptr;
                }
                return text;
            } catch (const std::exception&) {
                return nullptr;
            }
        },
        [this, job, &queue](std::shared_ptr<const std::string> text) {
            reading_file_ = false;
            // Still the one to send (a pause drops them all).
            if (!queue.empty() && !queue.front().text && queue.front().same(job)) {
                // One larger than any computer takes is not sent.
                if (text && static_cast<std::int64_t>(text->size()) <= sync::k_largest_store_file) {
                    queue.front().text = std::move(text);
                } else {
                    if (text) {
                        too_large(job.library, file_name(job.kind, job.name, job.number),
                                  static_cast<std::int64_t>(text->size()));
                    }
                    queue_message(encode_message(
                        named({{"type", "missing"}, {"library", job.library}, {"kind", store_file_name(job.kind)}},
                              job.kind, job.name, job.number)));
                    queue.pop_front();
                }
            }
            pump();
        });
    return false;
}

void Outbox::write_file_job(std::deque<FileJob>& queue)
{
    auto& job = queue.front();
    const auto size = static_cast<std::int64_t>(job.text->size());
    // Whole when small.
    if (size <= k_inline_file) {
        auto message =
            named({{"type", store_file_name(job.kind)}, {"library", job.library}}, job.kind, job.name, job.number);
        if (job.kind == StoreFile::EditionPart) {
            message["edition"] = job.edition;
        }
        message["text"] = *job.text;
        socket_.write(encode_message(message));
        queue.pop_front();
        return;
    }
    const auto n = std::min<std::int64_t>(k_max_bytes_frame, size - job.offset);
    auto announce = named({{"type", "piece"},
                           {"library", job.library},
                           {"kind", store_file_name(job.kind)},
                           {"offset", job.offset},
                           {"size", size}},
                          job.kind, job.name, job.number, true);
    if (job.kind == StoreFile::EditionPart) {
        announce["edition"] = job.edition;
    }
    socket_.write(encode_message(announce));
    socket_.write(encode_bytes(QByteArray(job.text->data() + job.offset, static_cast<qsizetype>(n))));
    job.offset += n;
    if (job.offset >= size) {
        queue.pop_front();
    }
}

}  // namespace seventhslide::link
