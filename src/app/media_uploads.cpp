#include "media_uploads.hpp"

#include "media_controller.hpp"
#include "media_importer.hpp"
#include "off_gui.hpp"
#include "refusals.hpp"
#include "session_facade.hpp"

#include <seventhslide/crypto/random.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/remote/remote_protocol.hpp>
#include <seventhslide/util/atomic_file.hpp>
#include <seventhslide/util/strings.hpp>

#include <QByteArray>
#include <QByteArrayView>
#include <QImageReader>
#include <QString>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace seventhslide::app {

namespace fs = std::filesystem;
using remote::CommandResult;
using remote::ErrorCode;

namespace {

/// Left free on the disk, as a Freeform import leaves it.
constexpr std::uint64_t k_disk_margin = std::uint64_t{64} << 20;

/// The formats a picture may be in, as QImageReader names them. Not SVG: one
/// can show any other picture on this computer, which the program that sent
/// it could then read from its thumbnail.
constexpr QByteArrayView k_picture_formats[] = {"bmp", "gif", "jpeg", "png", "webp"};

CommandResult refused(const std::string& title, const QString& why)
{
    return CommandResult::fail(title + ": " + why.toStdString());
}

CommandResult no_room(const std::string& title)
{
    return refused(title, MediaUploads::tr("there is not room enough on the disk"));
}

CommandResult gone()
{
    return CommandResult::fail(
        MediaUploads::tr("That upload is over: finished, canceled, left too long, or its library was closed.")
            .toStdString(),
        ErrorCode::NotFound);
}

CommandResult progress(std::uint64_t received, const std::string& filename)
{
    return CommandResult::good(
        {{"received", received}, {"filename", filename.empty() ? nlohmann::json() : nlohmann::json(filename)}});
}

}  // namespace

MediaUploads::MediaUploads(SessionFacade& facade)
    : facade_(facade)
{
    pool_.setMaxThreadCount(1);
    idle_timer_.setInterval(std::chrono::minutes(1));
    connect(&idle_timer_, &QTimer::timeout, this, [this] { drop_idle(); });
    connect(&facade_, &SessionFacade::readyChanged, this, &MediaUploads::drop_all);
    connect(&facade_, &SessionFacade::readOnlyChanged, this, [this] {
        if (facade_.open_library().read_only()) {
            drop_all();
        }
    });
}

MediaUploads::~MediaUploads()
{
    drop_all();
}

CommandResult MediaUploads::start(db::MediaKind kind, const std::string& name, double bytes,
                                  std::optional<std::int64_t> folder)
{
    const auto& library = facade_.open_library();
    if (!library.is_open() || library.media_root().empty()) {
        return CommandResult::fail(refusal::no_library().toStdString());
    }
    if (library.read_only()) {
        return CommandResult::fail(refusal::view_only().toStdString());
    }
    // A path may be any system's.
    const std::string title = name.substr(name.find_last_of("/\\") + 1);
    if (!db::is_media_filename(kind, title)) {
        return refused(title, not_a_kind_of(kind));
    }
    const std::string extension = title.substr(title.rfind('.'));
    if (extension.size() == title.size()) {
        return CommandResult::fail(tr("The file needs a name before its extension.").toStdString());
    }
    if (kind == db::MediaKind::Image && util::iequals(extension, ".svg")) {
        return refused(title, tr("an SVG picture can only be imported on the computer itself"));
    }
    if (!(bytes >= 1.0) || bytes != std::floor(bytes)) {
        return CommandResult::fail(tr("The file's size must be a whole number of bytes, 1 or more.").toStdString(),
                                   ErrorCode::InvalidArgs);
    }
    if (bytes > static_cast<double>(db::max_import_bytes(kind))) {
        return refused(title, QString::fromStdString(import_too_large()));
    }
    const auto dir = library.media_root() / db::media_subdir(kind);
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        return CommandResult::fail(tr("Could not write to the library’s media folder").toStdString(),
                                   ErrorCode::Failed);
    }
    Upload upload{.kind = kind,
                  .title = title,
                  .folder = folder,
                  .bytes = static_cast<std::uint64_t>(bytes),
                  .staged = library::staging_path(dir),
                  .used = std::chrono::steady_clock::now()};
    if (!has_room(upload)) {
        return no_room(title);
    }
    std::string id = crypto::random_hex(16);
    uploads_[id] = std::move(upload);
    idle_timer_.start();
    return CommandResult::good({{"upload", std::move(id)}, {"partBytes", remote::protocol::k_max_upload_part}});
}

CommandResult MediaUploads::cancel(const std::string& id)
{
    const auto it = uploads_.find(id);
    if (it == uploads_.end() || !it->second.filename.empty()) {
        return gone();
    }
    drop(it);
    return CommandResult::good();
}

void MediaUploads::receive(const std::string& id, std::uint64_t offset, std::string part, const Answer& answer)
{
    const auto it = uploads_.find(id);
    if (it == uploads_.end()) {
        answer(gone());
        return;
    }
    Upload& upload = it->second;
    upload.used = std::chrono::steady_clock::now();
    if (upload.writing) {
        answer(CommandResult::fail(tr("The part before is still being written.").toStdString(), ErrorCode::Busy));
        return;
    }
    // Finished, sent again, or sent past a part that was lost: the client
    // hears where to go on from.
    if (offset != upload.received || part.empty() || !upload.filename.empty()) {
        answer(progress(upload.received, upload.filename));
        return;
    }
    if (part.size() > upload.bytes - upload.received) {
        answer(CommandResult::fail(tr("More was sent than the file's size.").toStdString(),
                                   ErrorCode::InvalidArgs));
        return;
    }
    // Others may have begun to come since it was started.
    if (offset == 0 && !has_room(upload)) {
        const std::string title = upload.title;
        drop(it);
        answer(no_room(title));
        return;
    }
    upload.writing = true;
    const std::size_t size = part.size();
    const bool picture = upload.kind == db::MediaKind::Image && offset + size == upload.bytes;
    run_off_gui(
        this, pool_,
        [staged = upload.staged, offset, part = std::move(part), picture] {
            return write_part(staged, offset, part, picture);
        },
        [this, id, size, answer](const OffGui<Written>& told) {
            facade_.open_library().once_free(this, [this, id, size, answer, written = told.value.value_or(Written::No)] {
                answer(on_written(id, size, written));
            });
        });
}

bool MediaUploads::has_room(const Upload& upload) const
{
    std::uint64_t to_come = upload.bytes;
    for (const auto& [id, other] : uploads_) {
        // One of which nothing has come may be a client's that never heard its id.
        if (&other != &upload && (other.received > 0 || other.writing)) {
            to_come += other.bytes - other.received;
        }
    }
    std::error_code ec;
    const auto space = fs::space(upload.staged.parent_path(), ec);
    return ec || space.available >= to_come + k_disk_margin;
}

MediaUploads::Written MediaUploads::write_part(const fs::path& staged, std::uint64_t offset,
                                               const std::string& part, bool picture)
{
    SEVENTHSLIDE_EXPECT_OFF_GUI("MediaUploads::write_part");
    std::error_code ec;
    if (offset > 0 && fs::file_size(staged, ec) != offset) {
        return Written::No;
    }
    std::ofstream out(staged, std::ios::binary | (offset == 0 ? std::ios::trunc : std::ios::app));
    out.write(part.data(), static_cast<std::streamsize>(part.size()));
    out.close();
    if (!out) {
        return Written::No;
    }
    if (picture) {
        // By what is in it, as it is drawn: whatever its name says.
        const QByteArray format = QImageReader(QString::fromStdString(staged.string())).format();
        if (std::ranges::find(k_picture_formats, QByteArrayView(format)) == std::end(k_picture_formats)) {
            return Written::NotAPicture;
        }
    }
    return Written::Yes;
}

CommandResult MediaUploads::on_written(const std::string& id, std::size_t size, Written written)
{
    const auto it = uploads_.find(id);
    if (it == uploads_.end()) {
        return gone();
    }
    Upload& upload = it->second;
    upload.writing = false;
    if (written != Written::Yes) {
        const std::string title = upload.title;
        drop(it);
        return written == Written::NotAPicture
                   ? refused(title, not_a_kind_of(db::MediaKind::Image))
                   : CommandResult::fail(title + ": " + import_not_copied(), ErrorCode::Failed);
    }
    upload.received += size;
    if (upload.received == upload.bytes) {
        QString error;
        const auto filename = facade_.media()->importer().adopt_staged(
            {.kind = upload.kind,
             .staged = upload.staged,
             .extension = upload.title.substr(upload.title.rfind('.')),
             .title = upload.title,
             .folder_id = upload.folder},
            std::nullopt, error);
        // adopt_staged has the staged file either way.
        upload.staged.clear();
        if (!filename) {
            drop(it);
            return CommandResult::fail(error.toStdString(), ErrorCode::Failed);
        }
        upload.filename = *filename;
    }
    return progress(upload.received, upload.filename);
}

void MediaUploads::drop_idle(std::chrono::steady_clock::duration idle)
{
    const auto now = std::chrono::steady_clock::now();
    for (auto it = uploads_.begin(); it != uploads_.end();) {
        it = now - it->second.used >= idle ? drop(it) : std::next(it);
    }
    if (uploads_.empty()) {
        idle_timer_.stop();
    }
}

MediaUploads::Uploads::iterator MediaUploads::drop(Uploads::iterator upload)
{
    pool_.start([staged = upload->second.staged] { util::remove_quietly(staged); });
    return uploads_.erase(upload);
}

void MediaUploads::drop_all()
{
    drop_idle({});
}

}  // namespace seventhslide::app
