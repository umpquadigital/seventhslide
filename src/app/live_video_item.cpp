#include "live_video_item.hpp"

#include "output_preview_controller.hpp"
#include "show_console.hpp"

namespace seventhslide::app {

LiveVideoItem::LiveVideoItem(QQuickItem* parent)
    : LiveFrameItem(parent)
{
}

void LiveVideoItem::connect_show(ShowConsole& show)
{
    // A new frame from the playback tick, or a change to what is live
    // (another clip, a paused one showing its first frame).
    keep(connect(&show, &ShowConsole::videoFrameChanged, this, &LiveVideoItem::take_frame));
    keep(connect(&show, &ShowConsole::previewRevisionChanged, this, &LiveVideoItem::take_frame));
}

void LiveVideoItem::setView(SideView* view)
{
    if (view_ == view) {
        return;
    }
    if (view_) {
        disconnect(view_, nullptr, this, nullptr);
    }
    view_ = view;
    if (view_) {
        // Another video on the side, or another stack in focus.
        connect(view_, &SideView::focusedStackChanged, this, &LiveVideoItem::take_frame);
    }
    emit viewChanged();
    take_frame();
}

void LiveVideoItem::take_frame()
{
    ShowConsole* console = show();
    show_frame(console != nullptr && view_ ? console->outputPreviews()->video_frame(view_) : QImage());
}

} // namespace seventhslide::app
