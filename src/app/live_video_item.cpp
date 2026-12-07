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

void LiveVideoItem::take_frame()
{
    ShowConsole* console = show();
    show_frame(console != nullptr && view() != nullptr ? console->outputPreviews()->video_frame(view())
                                                       : QImage());
}

} // namespace seventhslide::app
