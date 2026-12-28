#include <seventhslide/render/syphon_output.hpp>

#include <seventhslide/render/latest_frame.hpp>
#include <seventhslide/render/pixel_pack.hpp>

#include <cstdint>
#include <thread>
#include <utility>

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <Syphon/SyphonServerBase.h>
#import <Syphon/SyphonSubclassing.h>

namespace seventhslide::render {

struct SyphonSink::Server {
    explicit Server(SyphonServerBase* to)
        : syphon(to)
        , thread([this] { run(); })
    {
    }

    ~Server()
    {
        // The thread first: it writes to the server's surface.
        frames.end(thread);
        [syphon stop];
    }

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    void run()
    {
        // The picture not sent yet: one that could not be is tried again on
        // the next keepalive.
        LatestFrame::Next unsent;
        for (;;) {
            auto next = frames.wait();
            if (next.stopped) {
                return;
            }
            if (!next.image.isNull()) {
                unsent = std::move(next);
            }
            if (!unsent.image.isNull() && send(unsent.image, unsent.keyable)) {
                unsent.image = QImage();  // the presenter's buffer, given back at once
            }
        }
    }

    [[nodiscard]] bool send(const QImage& image, bool keyable)
    {
        @autoreleasepool {
            IOSurfaceRef surface = [syphon newSurfaceForWidth:std::size_t(image.width())
                                                       height:std::size_t(image.height())
                                                      options:nil];
            if (surface == nullptr) {
                return false;
            }
            bool written = false;
            if (IOSurfaceLock(surface, 0, nullptr) == kIOReturnSuccess) {
                written = write_bgra(image, keyable ? BgraAlpha::Straight : BgraAlpha::Opaque,
                                     static_cast<std::uint8_t*>(IOSurfaceGetBaseAddress(surface)),
                                     qsizetype(IOSurfaceGetBytesPerRow(surface)), image.height(),
                                     RowOrder::BottomUp);
                IOSurfaceUnlock(surface, 0, nullptr);
            }
            CFRelease(surface);
            if (written) {
                [syphon publish];
            }
            return written;
        }
    }

    SyphonServerBase* syphon;
    LatestFrame frames;
    std::thread thread;
};

SyphonSink::SyphonSink() = default;

SyphonSink::~SyphonSink()
{
    stop();
}

QColor SyphonSink::letterbox_color() const
{
    return alpha_ ? QColor(Qt::transparent) : QColor(Qt::black);
}

void SyphonSink::set_alpha_enabled(bool on)
{
    if (alpha_ == on) {
        return;
    }
    alpha_ = on;
    mark_dirty();
}

bool SyphonSink::on_start(QSize /*size*/)
{
    if (target().isEmpty()) {
        set_last_error(QStringLiteral("This Syphon destination needs a source name."));
        return false;
    }
    SyphonServerBase* syphon = [[SyphonServerBase alloc] initWithName:target().toNSString()
                                                              options:nil];
    if (syphon == nil) {
        set_last_error(QStringLiteral("Could not start the Syphon source \"%1\".").arg(target()));
        return false;
    }
    server_ = std::make_unique<Server>(syphon);
    return true;
}

void SyphonSink::on_stop()
{
    server_.reset();
}

bool SyphonSink::on_rename(const QString& target)
{
    server_->syphon.name = target.toNSString();
    return true;
}

void SyphonSink::deliver(const QImage& image, bool changed)
{
    // Painted over a transparent letterbox, it is sent keyed.
    server_->frames.put(changed ? image : QImage(), picture_letterbox().alpha() == 0);
}

}  // namespace seventhslide::render
