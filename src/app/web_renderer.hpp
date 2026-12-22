#pragma once

// One web page drawn off screen: what WebSources asks of whatever draws it.
//
// The app's renderer is Qt WebEngine's (webengine_renderer.hpp), built only
// where Qt WebEngine is installed; the tests hand in their own. A renderer
// draws at the page's own size and keeps its latest picture for the outputs
// to fit wherever the page shows.

#include <QImage>
#include <QObject>
#include <QSize>
#include <QString>
#include <QUrl>

#include <chrono>
#include <functional>
#include <memory>

class QEvent;

namespace seventhslide::audio {
class AudioSource;
}

namespace seventhslide::app {

class WebRenderer : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    /// Lay the page at ``url`` out at ``size`` pixels and ``zoom``, and draw
    /// it from then on.
    virtual void load(const QUrl& url, QSize size, double zoom) = 0;
    /// Load the page again (the page it is on now, after a link).
    virtual void reload() = 0;
    /// The address it is on now: where it was loaded, or where a link took it.
    [[nodiscard]] virtual QUrl url() const = 0;
    /// It has a page to go back to.
    [[nodiscard]] virtual bool can_go_back() const = 0;
    /// Go back to the page before.
    virtual void go_back() = 0;
    /// Go to ``url``, as a link followed there would: back comes back from it.
    /// False when this renderer draws nothing (``problem()`` says why).
    virtual bool navigate(const QUrl& url) = 0;
    /// The latest picture of the page; null until the first one is drawn.
    [[nodiscard]] virtual QImage frame() const = 0;
    /// ``on``: the page is still drawn, but its picture is read only when
    /// ``picture_now`` asks for it (a thumbnail), not for every frame.
    virtual void set_pictures_on_demand(bool on) { (void)on; }
    /// Draw the page at most once every ``period`` (as often as the fastest
    /// destination wants pictures) from now on; about 30 a second until told.
    virtual void set_frame_period(std::chrono::nanoseconds period) { (void)period; }
    /// The page's picture as it is now; ``frame()`` unless this renderer
    /// reads pictures on demand.
    [[nodiscard]] virtual QImage picture_now() { return frame(); }
    /// Why the page is not showing ("The page could not be loaded: ..."); empty
    /// while it loads or shows.
    [[nodiscard]] virtual QString problem() const = 0;
    /// The page's sound, for its stack's strip in the mixer; null when this
    /// renderer has none. It lives as long as the renderer.
    [[nodiscard]] virtual audio::AudioSource* sound() { return nullptr; }
    /// Deliver a mouse, wheel or key event to the page, in page pixels; a
    /// FocusOut takes the keys away from it until the next. False when this
    /// renderer takes no input.
    virtual bool send_input(QEvent* event)
    {
        (void)event;
        return false;
    }

signals:
    /// ``frame()`` is a new picture.
    void frameChanged();
    /// ``problem()`` changed.
    void problemChanged();
    /// The page finished loading (again, after a reload or a link).
    void loaded();
    /// ``url()`` or ``can_go_back()`` changed: a link was followed, an address
    /// gone to, or back.
    void navigated();
};

/// Makes a renderer for each page that starts showing; null when this build
/// has none.
using WebRendererFactory = std::function<std::unique_ptr<WebRenderer>()>;

} // namespace seventhslide::app
