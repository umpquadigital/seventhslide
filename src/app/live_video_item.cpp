#include "live_video_item.hpp"

#include "live_sources.hpp"
#include "output_preview_controller.hpp"
#include "show_console.hpp"

namespace seventhslide::app {

void LiveVideoItem::connect_show(ShowConsole& show)
{
    // A video's new frame from the playback tick, or a change to what is live
    // (another clip, a paused one showing its first frame).
    keep(connect(&show, &ShowConsole::previewRevisionChanged, this, &LiveVideoItem::take_frame));
    // A live source's new picture.
    keep(connect(show.live_sources(), &LiveSources::framesChanged, this, &LiveVideoItem::take_frame));
}

void LiveVideoItem::take_frame()
{
    ShowConsole* console = show();
    if (console == nullptr || view() == nullptr) {
        show_frame({});
        return;
    }
    show_frame(view()->liveSourceMode()
                   ? console->live_sources()->routing().picture(view()->live_source_key().toStdString())
                   : console->outputPreviews()->video_frame(view()));
}

} // namespace seventhslide::app
