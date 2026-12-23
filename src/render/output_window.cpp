#include <seventhslide/render/output_window.hpp>

#include <seventhslide/geom/canvas.hpp>

#include <seventhslide/render/device_catalog.hpp>
#include <seventhslide/render/presenter_view.hpp>
#include <seventhslide/render/scene_presenter.hpp>

#include "output_window_shape.hpp"

#if defined(Q_OS_MACOS)
#include "output_window_mac.hpp"
#endif

#include <QCloseEvent>
#include <QExposeEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QResizeEvent>
#include <QScreen>
#include <QSGRendererInterface>
#include <QTimer>

#if SEVENTHSLIDE_RENDER_RHI
#include <rhi/qrhi.h>
#endif

#include <algorithm>
#include <chrono>
#include <numeric>

namespace seventhslide::render {
namespace {

/// Whether a GPU draws ``window``, not the CPU: Qt's software renderer, or
/// Direct3D, Vulkan or OpenGL in software. OpenGL alone does not say so by
/// type, only by the name of its driver, Mesa's here. Render thread.
[[nodiscard]] bool drawn_by_gpu([[maybe_unused]] QQuickWindow& window)
{
#if SEVENTHSLIDE_RENDER_RHI
    // Not ``window.rhi()``: after a lost device it is still the destroyed one
    // when ``sceneGraphInitialized`` comes.
    if (const auto* rhi = static_cast<const QRhi*>(
            window.rendererInterface()->getResource(&window, QSGRendererInterface::RhiResource))) {
        const QRhiDriverInfo info = rhi->driverInfo();
        return info.deviceType != QRhiDriverInfo::CpuDevice && !info.deviceName.contains("llvmpipe");
    }
#endif
    return false;
}

}  // namespace

OutputWindow::OutputWindow(QString output_id, QString output_name, QScreen* screen,
                           QString destination_id)
    : QQuickWindow()
    , output_id_(std::move(output_id))
    , output_name_(std::move(output_name))
    , destination_id_(std::move(destination_id))
{
    setObjectName(QStringLiteral("OutputWindow:%1").arg(destination_id_));
    setFlags(Qt::Window | Qt::FramelessWindowHint);
    setColor(Qt::black);
    setPersistentSceneGraph(true);

    make_view();

    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (screen) {
        target_screen_ = screen;
        setScreen(screen);
        setGeometry(screen->geometry());
    }

    update_title();
    sync_view_geometry();
}

OutputWindow::OutputWindow(QString output_id, QString output_name, QRect geometry,
                           QString destination_id)
    : QQuickWindow()
    , output_id_(std::move(output_id))
    , output_name_(std::move(output_name))
    , destination_id_(std::move(destination_id))
    , desktop_(true)
{
    setObjectName(QStringLiteral("OutputWindow:%1").arg(destination_id_));
    // The system's frame: a title bar to move it by and edges to size it.
    setFlags(Qt::Window);
    setColor(Qt::black);
    setPersistentSceneGraph(true);
    setMinimumSize(QSize(160, 90));

    make_view();
    setGeometry(geometry);

    // Where the operator leaves it is kept with its destination.
    const auto moved = [this] { emit placeChanged(destination_id_, this->geometry()); };
    connect(this, &QWindow::xChanged, this, moved);
    connect(this, &QWindow::yChanged, this, moved);
    connect(this, &QWindow::widthChanged, this, moved);
    connect(this, &QWindow::heightChanged, this, moved);
    // Qt states the size hints anew for another screen. Moved there as it
    // is made, it is held once shown (show_on_desktop).
    connect(this, &QWindow::screenChanged, this, [this] {
        if (!aspect_.isEmpty() && handle() != nullptr) {
            hold_window_aspect(*this, aspect_);
        }
    });
    // Maximized when the shape was taken, it is fitted once restored.
    connect(this, &QWindow::windowStateChanged, this, [this](Qt::WindowState state) {
        if (state == Qt::WindowNoState && !aspect_.isEmpty()) {
            fit_to_aspect();
            hold_window_aspect(*this, aspect_);
        }
    });

    update_title();
    sync_view_geometry();
}

OutputWindow::~OutputWindow() = default;

void OutputWindow::make_view()
{
    view_ = new PresenterView(contentItem(), PresenterSeat::Role::Destination);
    // Lost graphics are only noticed, and made again, as a frame is drawn: a
    // picture that stays is drawn again now and then.
    auto* redraw = new QTimer(this);
    redraw->setInterval(std::chrono::seconds(1));
    connect(redraw, &QTimer::timeout, this, [this] {
        if (!view_->is_ticking()) {
            update();
        }
    });
    // On the render thread, where the graphics are.
    connect(this, &QQuickWindow::sceneGraphInitialized, this, [this, redraw] {
        QMetaObject::invokeMethod(
            this,
            [this, redraw, gpu = drawn_by_gpu(*this)] {
                view_->set_draws_video(gpu);
                // Qt never reports Metal's lost.
                if (gpu && graphicsApi() != QSGRendererInterface::Metal) {
                    redraw->start();
                } else {
                    redraw->stop();
                }
            },
            Qt::QueuedConnection);
    }, Qt::DirectConnection);
}

QScreen* OutputWindow::target_screen() const
{
    return target_screen_;
}

QString OutputWindow::screen_key() const
{
    return DeviceCatalog::screen_key(target_screen_);
}

void OutputWindow::set_output_name(QString name)
{
    if (name == output_name_) {
        return;
    }
    output_name_ = std::move(name);
    update_title();
}

void OutputWindow::move_to_screen(QScreen* screen)
{
    if (!screen) {
        return;
    }
    target_screen_ = screen;

    if (visibility() == QWindow::FullScreen) {
        setVisibility(QWindow::Windowed);
    }

    setScreen(screen);
    setGeometry(screen->geometry());
    show_full_screen();
    sync_view_geometry();
}

void OutputWindow::show_full_screen()
{
#if defined(Q_OS_MACOS)
    if (QScreen* s = screen()) {
        setGeometry(s->geometry());
    }
    // Shown without becoming the key window: Cocoa's show() would make it
    // key, taking the arrows, B and F from the operator window, and a stray
    // Esc meant for the operator would close this output. Clicking the
    // output still makes it key.
    setProperty("_q_showWithoutActivating", true);
    show();
    apply_stacking();
#else
    showFullScreen();
#endif
}

void OutputWindow::show_on_desktop()
{
    // Opening it (Live, or switching it on) must not take the arrows and the
    // shortcuts from the operator's window. Cocoa, Windows and X11 honour
    // this; Wayland has no such request, and its compositor decides.
    setProperty("_q_showWithoutActivating", true);
    showNormal();
    // Shown, Qt has stated its size hints: the shape goes back with them.
    if (!aspect_.isEmpty()) {
        hold_window_aspect(*this, aspect_);
    }
}

void OutputWindow::apply_stacking()
{
    if (desktop_) {
        return;
    }
#if defined(Q_OS_MACOS)
    // Above everything on an audience screen. On the operator's own screen
    // (no other to put it on) an ordinary window, which Command+` and
    // Command+Tab get past, so the operator is never shut out.
    QScreen* own = DeviceCatalog::operator_screen();
    if (own != nullptr && screen() == own) {
        keep_as_window(*this);
    } else {
        keep_above_menu_bar(*this);
    }
#endif
}

void OutputWindow::set_presenter(ScenePresenter* presenter)
{
    view_->set_presenter(presenter);
    presentation_changed();
}

void OutputWindow::set_max_height(int max_height)
{
    view_->set_max_height(max_height);
}

void OutputWindow::set_frame_rate(double rate)
{
    view_->set_frame_rate(rate);
}

std::chrono::nanoseconds OutputWindow::period() const
{
    return view_->period();
}

void OutputWindow::set_view(const OutputView& view)
{
    view_->set_view(view);
    follow_aspect();
}

void OutputWindow::set_keep_aspect(bool keep)
{
    if (!desktop_ || keep == keep_aspect_) {
        return;
    }
    keep_aspect_ = keep;
    follow_aspect();
}

void OutputWindow::follow_aspect()
{
    QSize want;
    if (keep_aspect_) {
        // Until a frame tells it, the shape it kept so far.
        want = aspect_;
        const scene::SceneFrame* frame = current_frame();
        if (frame != nullptr && frame->canvas_width > 0 && frame->canvas_height > 0) {
            const PixelRect part =
                region_pixels(frame->canvas_width, frame->canvas_height, view_->view().region);
            const int d = std::gcd(part.width, part.height);
            want = QSize(part.width / d, part.height / d);
        }
    }
    if (want == aspect_) {
        return;
    }
    aspect_ = want;
    fit_to_aspect();
    // Not shown yet, it is held once it is (show_on_desktop).
    if (handle() != nullptr) {
        hold_window_aspect(*this, aspect_);
    }
}

void OutputWindow::fit_to_aspect()
{
    if (aspect_.isEmpty() || windowStates().testAnyFlags(Qt::WindowMaximized | Qt::WindowFullScreen)) {
        return;
    }
    QRect place(position(),
                QSize(width(), qRound(static_cast<double>(width()) * aspect_.height()
                                      / aspect_.width())));
    if (QScreen* s = screen()) {
        // Its frame within the screen's free area, and moved up where it
        // grew past the bottom.
        const QRect room = s->availableGeometry().marginsRemoved(frameMargins());
        if (!room.isEmpty()) {
            place.setSize(place.size().scaled(place.size().boundedTo(room.size()),
                                              Qt::KeepAspectRatio));
            if (place.bottom() > room.bottom()) {
                place.moveBottom(room.bottom());
            }
            if (place.top() < room.top()) {
                place.moveTop(room.top());
            }
        }
    }
    if (place != geometry()) {
        setGeometry(place);
    }
}

ScenePresenter* OutputWindow::presenter() const noexcept
{
    return view_->presenter();
}

void OutputWindow::presentation_changed()
{
    update_title();
    follow_aspect();
    view_->refresh();
}

const scene::SceneFrame* OutputWindow::current_frame() const noexcept
{
    const ScenePresenter* presenter = view_->presenter();
    return presenter != nullptr ? presenter->current_frame() : nullptr;
}

QImage OutputWindow::snapshot()
{
    const QSize px = view_->pixel_size();
    ScenePresenter* presenter = view_->presenter();
    if (presenter != nullptr && presenter->has_content()) {
        return presenter->surface(px, Qt::black, view_->view());
    }
    QImage img(px, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::black);
    return img;
}

void OutputWindow::update_title()
{
    QString title = QStringLiteral("SeventhSlide - %1").arg(output_name_);
    if (const scene::SceneFrame* frame = current_frame()) {
        title += QStringLiteral(" [%1]").arg(
            QString::fromUtf8(scene::to_string(frame->mode)));
    }
    setTitle(title);
}

QSize OutputWindow::logical_size() const
{
    if (width() > 0 && height() > 0) {
        return size();
    }
    if (QScreen* s = screen()) {
        return s->geometry().size();
    }
    return {geom::k_reference_canvas.width, geom::k_reference_canvas.height};
}

void OutputWindow::sync_view_geometry()
{
    const QSize logical = logical_size();
    view_->setPosition(QPointF(0, 0));
    view_->setSize(QSizeF(std::max(1, logical.width()), std::max(1, logical.height())));
}

void OutputWindow::resizeEvent(QResizeEvent* event)
{
    QQuickWindow::resizeEvent(event);
    sync_view_geometry();
}

void OutputWindow::exposeEvent(QExposeEvent* event)
{
    QQuickWindow::exposeEvent(event);
    if (isExposed()) {
        sync_view_geometry();
        view_->refresh();
    }
}

void OutputWindow::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        event->accept();
        emit closeRequested(destination_id_);
        return;
    }
    QQuickWindow::keyPressEvent(event);
}

void OutputWindow::closeEvent(QCloseEvent* event)
{
    if (may_close_) {
        QQuickWindow::closeEvent(event);
        return;
    }
    // Not the host's: the host closes it, keeping its destination on. Later,
    // not inside the system's close.
    event->ignore();
    QMetaObject::invokeMethod(
        this, [this] { emit closeRequested(destination_id_); }, Qt::QueuedConnection);
}

#if defined(Q_OS_WIN)
bool OutputWindow::nativeEvent(const QByteArray& event_type, void* message, qintptr* result)
{
    if (keep_aspect_while_sizing(message, aspect_)) {
        *result = 1;  // TRUE: the rectangle was changed
        return true;
    }
    return QQuickWindow::nativeEvent(event_type, message, result);
}
#endif

#if !defined(Q_OS_MACOS)
void keep_above_outputs(QWindow& /*window*/) {}
#endif

#if !defined(Q_OS_MACOS) && !defined(SEVENTHSLIDE_RENDER_X11)
void hold_window_aspect(QWindow& /*window*/, QSize /*aspect*/) {}
#endif

}  // namespace seventhslide::render
