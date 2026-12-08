#pragma once

// The image providers the operator QML loads from: output, theme and Freeform
// previews, media, Freeform, service and program thumbnails, and the icon set.

class QQmlEngine;

namespace seventhslide::app {

class SessionFacade;

/// Add every provider to ``engine``. ``session`` must outlive the engine.
void add_image_providers(QQmlEngine& engine, SessionFacade& session);

}  // namespace seventhslide::app
