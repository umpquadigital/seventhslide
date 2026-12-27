#pragma once

namespace seventhslide::app {

class BibleLibraryController;
class FreeformLibraryController;
class LibraryController;
class LiveLibraryController;
class MediaController;
class WebLibraryController;

/// The library's tabs, which turn its items into content a show plays or
/// adds to its rundown.
struct LibraryTabs {
    const LibraryController& library;
    const BibleLibraryController& bibles;
    FreeformLibraryController& freeform;
    const MediaController& media;
    const WebLibraryController& web;
    const LiveLibraryController& live;
};

}  // namespace seventhslide::app
