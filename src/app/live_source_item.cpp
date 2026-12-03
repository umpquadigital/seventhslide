#include "live_source_item.hpp"

#include "output_preview_controller.hpp"
#include "show_console.hpp"

namespace seventhslide::app {

LiveSourceItem::LiveSourceItem(QQuickItem* parent)
    : LiveFrameItem(parent)
{
}

void LiveSourceItem::connect_show(ShowConsole& show)
{
    // A new picture.
    keep(connect(&show, &ShowConsole::liveSourceFrameChanged, this, &LiveSourceItem::take_frame));
}

void LiveSourceItem::setView(SideView* view)
{
    if (view_ == view) {
        return;
    }
    if (view_) {
        disconnect(view_, nullptr, this, nullptr);
    }
    view_ = view;
    if (view_) {
        // Another source on the side, or another stack in focus.
        connect(view_, &SideView::focusedStackChanged, this, &LiveSourceItem::take_frame);
    }
    emit viewChanged();
    take_frame();
}

void LiveSourceItem::take_frame()
{
    ShowConsole* console = show();
    show_frame(console != nullptr && view_
                   ? console->outputPreviews()->live_source_frame(view_->live_source_key())
                   : QImage());
}

} // namespace seventhslide::app
