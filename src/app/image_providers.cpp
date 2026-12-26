#include "image_providers.hpp"

#include "freeform_library_controller.hpp"
#include "freeform_thumb_cache.hpp"
#include "freeform_thumb_provider.hpp"
#include "function_image_provider.hpp"
#include "gui_thread.hpp"
#include "icon_image_provider.hpp"
#include "media_thumb_provider.hpp"
#include "output_preview_controller.hpp"
#include "parallel_image_provider.hpp"
#include "requested_size.hpp"
#include "service_thumbs.hpp"
#include "session_facade.hpp"
#include "show_console.hpp"
#include "slide_edit_session.hpp"
#include "theme_controller.hpp"

#include <QQmlEngine>
#include <QUrl>
#include <QUrlQuery>

namespace seventhslide::app {

namespace {

/// An output's picture: the size asked for, or none (the controller draws
/// one in the output's shape); in the well's colour while there is none.
[[nodiscard]] FunctionImageProvider::Placeholder output_placeholder()
{
    return {.size = [](const QSize& requested) { return size_or(requested, QSize(320, 180)); },
            .colour = k_thumb_well};
}

/// The slide number a URL's ``slide`` names; -1 for none.
[[nodiscard]] int slide_of(const QUrlQuery& query)
{
    bool ok = false;
    const int parsed = query.queryItemValue(QStringLiteral("slide")).toInt(&ok);
    return ok ? parsed : -1;
}

/// The show a URL names: ``show``.
[[nodiscard]] QString show_of(const QUrlQuery& query)
{
    return query.queryItemValue(QStringLiteral("show"), QUrl::FullyDecoded);
}

/// The theme picture ``request`` names, of the show ``show_id``, prepared: at
/// the size its URL gives (``size=WxH``), or else the size asked for. The draft
/// stage may ask before it is laid out: a sharp default, not a tile's.
[[nodiscard]] PreviewJob prepare_theme(SessionFacade& session, const ImageRequest& request,
                                       const QString& show_id)
{
    const auto given = request.query.queryItemValue(QStringLiteral("size")).split(QLatin1Char('x'));
    const QSize size = given.size() == 2 ? QSize(given.at(0).toInt(), given.at(1).toInt())
                                         : request.requested;
    return call_on_gui_thread(
        &session, [&session, id = request.id, show_id, want = size_or(size, QSize(960, 540))] {
            auto* show = session.find_show(show_id);
            return show != nullptr ? show->themes()->prepare_preview(id, want) : PreviewJob{};
        });
}

[[nodiscard]] FunctionImageProvider::Placeholder theme_placeholder()
{
    return {.size = [](const QSize& requested) { return size_or(requested, QSize(960, 540)); },
            .colour = k_thumb_well_dark};
}

/// A service's or a program's first slide: ``image://<scheme>/<id>?k=<key>``.
/// One drawn under the URL's key is current; anything else is prepared on
/// the GUI thread by ``prepare``, then laid out and painted here. A service
/// whose rows lay out no slide is the dark of an empty output.
template<typename Prepare>
[[nodiscard]] FunctionImageProvider* service_thumb_provider(SessionFacade& session, Prepare prepare)
{
    return new FunctionImageProvider(
        [&session, prepare](const ImageRequest& request) {
            bool ok = false;
            const qint64 id = request.path.toLongLong(&ok);
            if (!ok || id < 0) {
                return QImage();
            }
            const QSize want = ServiceThumbs::requested_or_default(request.requested);
            auto* thumbs = session.serviceThumbs();
            const auto key = request.query.queryItemValue(QStringLiteral("k"), QUrl::FullyDecoded);
            if (QImage hit = thumbs->cached(key, want); !hit.isNull()) {
                return hit;
            }
            return finish_preview(
                call_on_gui_thread(&session, [=] { return prepare(*thumbs, id, want); }));
        },
        FunctionImageProvider::Placeholder{
            .size =
                [](const QSize& requested) {
                    const QSize want = ServiceThumbs::requested_or_default(requested);
                    return QSize(want.width(), want.width() * 9 / 16).expandedTo(QSize(1, 1));
                },
            .colour = k_thumb_well_dark});
}

} // namespace

void add_image_providers(QQmlEngine& engine, SessionFacade& session)
{
    // Qt may call these on its pixmap-reader thread. The providers that read
    // live session state prepare on the GUI thread via call_on_gui_thread and
    // paint here, on the worker (see preview_job.hpp); file decoding stays on
    // the worker too. mediathumb needs only the media folder, which
    // OpenLibrary keeps readable from any thread.
    // The show a URL draws from is its ``show`` (ShowConsole::id), looked
    // up on the GUI thread: one closed since draws nothing.
    // ``image://outputpreview/<output id>?r=<rev>`` (and ``slide=``,
    // ``side=preview``, ``show=``): an output's picture, of what is live or a
    // stack's Preview.
    engine.addImageProvider(
        QStringLiteral("outputpreview"),
        new FunctionImageProvider(
            [&session](const ImageRequest& request) {
                const QString& output_id = request.path;
                const int slide_index = slide_of(request.query);
                const QSize size = size_or(request.requested, QSize());
                // A slide of a stack's Preview, or of what is live.
                const auto side = request.query.queryItemValue(QStringLiteral("side"))
                                          == QLatin1String("preview")
                                      ? session::StackSide::Preview
                                      : session::StackSide::Program;
                const auto show_id =
                    request.query.queryItemValue(QStringLiteral("show"), QUrl::FullyDecoded);
                return finish_preview(call_on_gui_thread(&session, [=, &session]() -> PreviewJob {
                    auto* show = session.find_show(show_id);
                    if (show == nullptr) {
                        return {};
                    }
                    return show->outputPreviews()->prepare_output_preview(output_id, size,
                                                                          slide_index, side);
                }));
            },
            output_placeholder()));
    // ``image://themepreview/<draft or grid>?...``: the slide editor's stage.
    engine.addImageProvider(
        QStringLiteral("themepreview"),
        new FunctionImageProvider(
            [&session](const ImageRequest& request) {
                // The draft names its show; the grid is the same for every show.
                return finish_preview(prepare_theme(session, request,
                                                    request.id.startsWith(QLatin1String("grid"))
                                                        ? QString::fromLatin1(ShowConsole::k_library_id)
                                                        : show_of(request.query)));
            },
            theme_placeholder()));
    // ``image://themethumb/theme/...`` and ``.../look/...``: a theme's thumb,
    // or a change's look. Several at once: a gallery asks for a screen of them.
    auto* theme_thumbs = new ParallelImageProvider(
        session.previews().thumb_jobs().pool(),
        [&session](const ImageRequest& request) {
            return finish_preview(prepare_theme(session, request, show_of(request.query)));
        },
        theme_placeholder());
    theme_thumbs->stop_with(engine);
    engine.addImageProvider(QStringLiteral("themethumb"), theme_thumbs);
    // ``image://themeready/theme/...``: one in memory when its address was made
    // (ThemeController::galleryThumbUrl), loaded as the card is made, on the GUI
    // thread. So only what is prepared already: nothing is painted or read here.
    engine.addImageProvider(
        QStringLiteral("themeready"),
        new FunctionImageProvider(
            [&session](const ImageRequest& request) {
                return prepare_theme(session, request, show_of(request.query)).image;
            },
            theme_placeholder()));
    // ``image://freeformpreview/<output id>?id=<slide id>&...``: a slide of
    // the Freeform editor's document, as that output shows it.
    engine.addImageProvider(
        QStringLiteral("freeformpreview"),
        new FunctionImageProvider(
            [&session](const ImageRequest& request) {
                const QString& output_id = request.path;
                const QSize size = size_or(request.requested, QSize());
                const QString slide_id = QUrl::fromPercentEncoding(
                    request.query.queryItemValue(QStringLiteral("id")).toUtf8());
                return finish_preview(call_on_gui_thread(&session, [=, &session] {
                    return session.slideEdit()->slides()->prepare_preview(output_id, size, slide_id);
                }));
            },
            output_placeholder()));
    engine.addImageProvider(
        QStringLiteral("mediathumb"),
        new MediaThumbProvider(session.open_library()));
    // UI glyph set. Provider-backed (not data: URLs) so recoloured icons load
    // synchronously and never blank for a frame - see IconImageProvider.
    engine.addImageProvider(
        QStringLiteral("ssicon"),
        new IconImageProvider());
    engine.addImageProvider(
        QStringLiteral("freeformthumb"),
        new FreeformThumbProvider([&session](qint64 freeform_id, const QSize& size,
                                             const QString& key, const QString& themes) {
            // A disk thumb whose stamp matches the URL and the fonts now is
            // current; anything else is prepared on the GUI thread, then
            // painted and stored here.
            const auto root = session.open_library().media_root_any_thread();
            if (freeform_thumb_fresh(root, freeform_id, key.toStdString(), themes.toStdString(),
                                     session.previews().fonts())) {
                if (QImage disk = load_freeform_thumb_fitted(root, freeform_id, size);
                    !disk.isNull()) {
                    return disk;
                }
            }
            return finish_preview(call_on_gui_thread(&session, [=, &session] {
                return session.freeformLibrary()->prepare_library_thumb(freeform_id, size);
            }));
        }));
    engine.addImageProvider(
        QStringLiteral("servicethumb"),
        service_thumb_provider(session, [](ServiceThumbs& thumbs, qint64 id, const QSize& size) {
            return thumbs.prepare(id, size);
        }));
    engine.addImageProvider(
        QStringLiteral("programthumb"),
        service_thumb_provider(session, [](ServiceThumbs& thumbs, qint64 id, const QSize& size) {
            return thumbs.prepare_program(id, size);
        }));
}

}  // namespace seventhslide::app
