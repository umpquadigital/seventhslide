#include "live_web_item.hpp"

#include "output_preview_controller.hpp"
#include "show_console.hpp"
#include "web_sources.hpp"

namespace seventhslide::app {

LiveWebItem::LiveWebItem(QQuickItem* parent)
    : WebPageItem(parent)
{
}

void LiveWebItem::connect_show(ShowConsole& show)
{
    // A new picture.
    keep(connect(&show, &ShowConsole::webFrameChanged, this, &LiveWebItem::take_frame));
}

void LiveWebItem::setView(SideView* view)
{
    if (view_ == view) {
        return;
    }
    if (view_) {
        disconnect(view_, nullptr, this, nullptr);
    }
    view_ = view;
    if (view_) {
        // Another page on the side, or another stack in focus.
        connect(view_, &SideView::focusedStackChanged, this, &LiveWebItem::take_frame);
    }
    emit viewChanged();
    take_frame();
}

void LiveWebItem::take_frame()
{
    ShowConsole* console = show();
    const QString source = console != nullptr && view_ ? view_->webSource() : QString();
    QImage next = console != nullptr ? console->outputPreviews()->live_web_frame(source) : QImage();
    // Another page, or none: the one that was being worked is given back.
    if (source != source_ || next.isNull()) {
        release();
    }
    source_ = source;
    show_frame(std::move(next));
}

WebRenderer* LiveWebItem::renderer() const
{
    ShowConsole* console = show();
    if (console == nullptr || !view_ || frame().isNull()) {
        return nullptr;
    }
    return console->web_sources()->renderer(view_->webSource().toStdString());
}

PointerConfinement* LiveWebItem::pointer_confinement() const
{
    ShowConsole* console = show();
    return console != nullptr ? console->pointer_confinement() : nullptr;
}

} // namespace seventhslide::app
