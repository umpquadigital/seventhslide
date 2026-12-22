#include <seventhslide/render/srt_output.hpp>

#include <seventhslide/render/application_end.hpp>

#include <QMetaObject>

#include <mutex>
#include <utility>

namespace seventhslide::render {

SrtSink::SrtSink(QObject* parent)
    : OffscreenSink(parent)
{
    // The application's end waits for the encoders streams asked for: a
    // stream stopped while they are tried leaves them to be tried.
    static std::once_flag waited;
    std::call_once(waited, [] {
        wait_at_application_end("the encoders were still being tried",
                                &stream::SrtStreamer::finish_encoder_probes);
    });
    // Told on the streaming thread; said on this one. Dropped if the sink
    // has gone by then, and the streamer stops before it does.
    streamer_.set_status_listener([this] {
        QMetaObject::invokeMethod(this, [this] { emit statusChanged(); }, Qt::QueuedConnection);
    });
}

SrtSink::~SrtSink()
{
    stop();
}

OffscreenSink::Status SrtSink::status() const
{
    const stream::StreamStatus s = streamer_.status();
    Status out;
    out.stream_state = QString::fromUtf8(stream::state_name(s.state));
    out.encoder = QString::fromStdString(s.encoder.name);
    out.hardware_encoder = s.encoder.hardware;
    out.bitrate_kbps = s.bitrate_kbps;
    out.error = QString::fromStdString(s.error);
    return out;
}

void SrtSink::set_audio(audio::Mixer* mixer, std::string output_id, bool on)
{
    if (link_.set(mixer, std::move(output_id), on) && is_live()) {
        link_.join();
    }
}

void SrtSink::push(const float* frames, std::size_t count)
{
    streamer_.push_audio(frames, count);
}

bool SrtSink::on_start(QSize size)
{
    if (!stream_at(size)) {
        return false;
    }
    if (!copier_.joinable()) {
        frames_.reset();
        copier_ = std::thread([this] { copy_loop(); });
    }
    link_.join();
    return true;
}

void SrtSink::on_stop()
{
    // The mixer and the copier first: after this nothing reaches the
    // streamer.
    link_.leave();
    stop_copier();
    streamer_.stop();
}

void SrtSink::stop_copier()
{
    frames_.stop();
    if (copier_.joinable()) {
        copier_.join();
    }
    frames_.reset();
}

void SrtSink::copy_loop()
{
    for (;;) {
        auto next = frames_.wait();
        if (next.stopped) {
            return;
        }
        if (next.image.isNull()) {
            continue;
        }
        // Opaque B,G,R,X in memory, as the composite already is on an
        // opaque letterbox; anything else is converted first. A picture of
        // the size before a resize is scaled by the streamer.
        const QImage& image = next.image;
        const bool direct = image.format() == QImage::Format_RGB32
                            || image.format() == QImage::Format_ARGB32
                            || image.format() == QImage::Format_ARGB32_Premultiplied;
        const QImage pixels = direct ? image : image.convertToFormat(QImage::Format_RGB32);
        streamer_.submit_picture(pixels.constBits(), pixels.width(), pixels.height(),
                                 static_cast<int>(pixels.bytesPerLine()));
        // The presenter's buffer is given back at once, so its next paint
        // reuses it.
        next.image = QImage();
    }
}

bool SrtSink::stream_at(QSize size)
{
    std::string error;
    if (!streamer_.start(settings_, size.width(), size.height(), error, frame_rate())) {
        set_last_error(QString::fromStdString(error));
        return false;
    }
    return true;
}

bool SrtSink::on_resize(QSize size)
{
    // The encoder and the stream's header are fixed at a size: start again.
    if (!stream_at(size)) {
        return false;
    }
    set_output_size(size);
    mark_dirty();
    return true;
}

void SrtSink::on_frame_rate()
{
    // And at a frame rate.
    if (stream_at(output_size())) {
        mark_dirty();
    }
}

void SrtSink::deliver(const QImage& image, bool changed)
{
    if (!changed || image.isNull()) {
        return;  // the streamer repeats the last picture
    }
    // Copied on the copier's thread, not this one.
    frames_.put(image);
}

}  // namespace seventhslide::render
