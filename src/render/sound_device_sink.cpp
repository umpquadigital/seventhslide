#include <seventhslide/render/sound_device_sink.hpp>

#include <utility>

namespace seventhslide::render {

SoundDeviceSink::SoundDeviceSink(audio::AudioEngine::Backend backend, QObject* parent)
    : OffscreenSink(parent)
    , device_(backend)
{
    // No picture: nothing to draw, and no presenter's cadence to keep.
    set_video_enabled(false);
}

SoundDeviceSink::~SoundDeviceSink()
{
    stop();
}

void SoundDeviceSink::set_audio(audio::Mixer* mixer, std::string output_id, bool on)
{
    // Out of the mixer it had first: that one may be going.
    device_.stop();
    mixer_ = on ? mixer : nullptr;
    output_id_ = std::move(output_id);
    if (is_live()) {
        play();
    }
}

bool SoundDeviceSink::retry()
{
    if (is_live() && mixer_ != nullptr && !device_.running()) {
        play();
    }
    return device_.running();
}

QString SoundDeviceSink::device_name() const
{
    return QString::fromStdString(device_.device_name());
}

bool SoundDeviceSink::on_start(QSize /*size*/)
{
    // Started whether or not the device is there: unplugged, it plays once
    // it is back and tried again (``retry``).
    play();
    return true;
}

void SoundDeviceSink::on_stop()
{
    device_.stop();
}

void SoundDeviceSink::deliver(const QImage& /*image*/, bool /*changed*/) {}

void SoundDeviceSink::play()
{
    if (mixer_ != nullptr) {
        (void)device_.start(*mixer_, output_id_, target().toStdString(), layout_);
    }
}

}  // namespace seventhslide::render
