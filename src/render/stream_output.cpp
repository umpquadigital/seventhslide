#include <seventhslide/render/stream_output.hpp>

#include <seventhslide/util/atomic_file.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QMetaObject>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QStandardPaths>

#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <utility>

namespace seventhslide::render {

std::string system_certificates_file()
{
    static const std::string file = [] {
        QByteArray pem;
        for (const QSslCertificate& certificate : QSslConfiguration::systemCaCertificates()) {
            pem += certificate.toPem();
        }
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        const QString path = dir + QStringLiteral("/certificates.pem");
        const bool written =
            !pem.isEmpty() && QDir().mkpath(dir)
            && util::write_cache_file(std::filesystem::path(path.toStdU16String()),
                                      std::string_view(pem.constData(),
                                                       static_cast<std::size_t>(pem.size())));
        return written ? path.toStdString() : std::string();
    }();
    return file;
}

StreamSink::StreamSink()
    : streamer_({.certificates = system_certificates_file})
{
    // The application's end waits for what stopped streams left to finish.
    static std::once_flag waited;
    std::call_once(waited, [] {
        qAddPostRoutine([] {
            if (!stream::Streamer::finish_stopped(std::chrono::seconds(5))) {
                qWarning("SeventhSlide: a stream was still ending as the program ended");
            }
        });
    });
    // Told on the streaming thread; said on this one. Dropped if the sink
    // has gone by then, and the streamer stops before it does.
    streamer_.set_status_listener([this] {
        QMetaObject::invokeMethod(this, [this] { emit statusChanged(); }, Qt::QueuedConnection);
    });
}

StreamSink::~StreamSink()
{
    stop();
}

OffscreenSink::Status StreamSink::status() const
{
    const stream::StreamStatus s = streamer_.status();
    Status out;
    out.stream_state = QString::fromUtf8(stream::state_name(s.state));
    out.encoder = QString::fromStdString(s.encoder.name);
    out.bitrate_kbps = s.bitrate_kbps;
    out.file = QString::fromStdString(s.file);
    out.error = QString::fromStdString(s.error);
    return out;
}

void StreamSink::set_audio(audio::Mixer* mixer, std::string output_id, bool on)
{
    if (link_.set(mixer, std::move(output_id), on) && is_live()) {
        link_.join();
    }
}

void StreamSink::push(const float* frames, std::size_t count)
{
    streamer_.push_audio(frames, count);
}

bool StreamSink::on_start(QSize size)
{
    if (!stream_at(size)) {
        return false;
    }
    copier_ = std::thread([this] { copy_loop(); });
    link_.join();
    return true;
}

void StreamSink::on_stop()
{
    // The mixer and the copier first: after this nothing reaches the
    // streamer.
    link_.leave();
    frames_.end(copier_);
    streamer_.stop();
}

void StreamSink::copy_loop()
{
    for (;;) {
        const auto next = frames_.wait();
        if (next.stopped) {
            return;
        }
        // The composite is premultiplied B,G,R,A in memory: read as B,G,R,X,
        // the picture over black. One of the size before a resize is scaled
        // by the streamer.
        const QImage& image = next.image;
        streamer_.submit_picture(image.constBits(), image.width(), image.height(),
                                 static_cast<int>(image.bytesPerLine()));
    }
}

bool StreamSink::stream_at(QSize size)
{
    std::string error;
    if (!streamer_.start(settings_, size.width(), size.height(), error, frame_rate())) {
        set_last_error(QString::fromStdString(error));
        return false;
    }
    return true;
}

void StreamSink::on_resize(QSize size)
{
    // The encoder and the stream's header are fixed at a size: start again.
    if (stream_at(size)) {
        set_output_size(size);
        mark_dirty();
    }
}

void StreamSink::on_frame_rate()
{
    // And at a frame rate.
    if (stream_at(output_size())) {
        mark_dirty();
    }
}

void StreamSink::deliver(const QImage& image, bool changed)
{
    if (!changed) {
        return;  // the streamer repeats the last picture
    }
    // Copied on the copier's thread, not this one.
    frames_.put(image);
}

}  // namespace seventhslide::render
