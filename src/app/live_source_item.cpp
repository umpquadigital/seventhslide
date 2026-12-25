#include "live_source_item.hpp"

#include "live_sources.hpp"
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
    keep(connect(show.live_sources(), &LiveSources::framesChanged, this, &LiveSourceItem::take_frame));
}

void LiveSourceItem::take_frame()
{
    ShowConsole* console = show();
    show_frame(console != nullptr && view() != nullptr
                   ? console->outputPreviews()->live_source_frame(view()->live_source_key())
                   : QImage());
}

} // namespace seventhslide::app
