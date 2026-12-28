#pragma once

// Syphon sender sink (macOS): the output as a source other apps on this Mac,
// such as OBS, can show.

#include "seventhslide/render/offscreen_sink.hpp"

#include <QColor>
#include <QImage>
#include <QSize>
#include <QString>
#include <QtGlobal>

#include <memory>

namespace seventhslide::render {

/// Compile-time: this build can send to Syphon.
[[nodiscard]] constexpr bool syphon_implemented() noexcept
{
#if defined(Q_OS_MACOS)
    return true;
#else
    return false;
#endif
}

/**
 * Offscreen SceneFrame -> Syphon server.
 *
 * A server's picture is one surface that every client reads. It is written and
 * announced on a thread of the sink's own. A client that connects is given the
 * last one by the server, so a keepalive sends nothing.
 *
 * Syphon carries no sound and no frame rate. Its alpha is straight, as OBS
 * reads it.
 */
class SyphonSink final : public OffscreenSink {
    Q_OBJECT

public:
    SyphonSink();
    ~SyphonSink() override;

    /// Send the picture over a transparent background instead of black. Takes
    /// effect on the next frame.
    void set_alpha_enabled(bool on) override;

protected:
    bool on_start(QSize size) override;
    void on_stop() override;
    bool on_rename(const QString& target) override;
    void deliver(const QImage& image, bool changed) override;
    [[nodiscard]] QColor letterbox_color() const override;

private:
    struct Server;

    bool alpha_ = false;
    /// While live.
    std::unique_ptr<Server> server_;
};

}  // namespace seventhslide::render
