#include "live_controller.hpp"

#include "entry_error.hpp"
#include "freeform_library_controller.hpp"
#include "bible_library_controller.hpp"
#include "library_controller.hpp"
#include "live_library_controller.hpp"
#include "media_controller.hpp"
#include "send_target.hpp"
#include "web_library_controller.hpp"

#include <seventhslide/json/read.hpp>
#include <seventhslide/model/library.hpp>

#include <utility>

namespace seventhslide::app {

LiveController::LiveController(session::Session& session,
                               const LibraryController& library,
                               const BibleLibraryController& bibles,
                               FreeformLibraryController& freeform_library,
                               const MediaController& media,
                               const WebLibraryController& web_library,
                               const LiveLibraryController& live_library,
                               QObject* parent)
    : QObject(parent)
    , session_(session)
    , library_(library)
    , bibles_(bibles)
    , freeform_library_(freeform_library)
    , media_(media)
    , web_library_(web_library)
    , live_library_(live_library)
{
}

namespace {

/// Where a send lands: straight on the outputs, or as its stack has it.
[[nodiscard]] session::Land land_of(bool live) noexcept
{
    return live ? session::Land::Live : session::Land::Cue;
}

}  // namespace

bool LiveController::selectServiceItem(int index, bool live, const QString& stack_id, int line)
{
    const auto stack = send_target(session_, stack_id);
    if (!stack) {
        return false;
    }
    return guarded_change(*this, __func__,
                          [&] {
                              const auto landed =
                                  stack->empty()
                                      ? session_.select_service_item(index, true, land_of(live))
                                      : session_.send_service_item_to(index, *stack, land_of(live));
                              // On the side it landed on, cued or live.
                              if (landed && line > 0) {
                                  (void)session_.runtime(*landed)->jump_to_line(line);
                              }
                              return landed.has_value();
                          },
                          [this] { changed(true); });
}

QString LiveController::resolvePlannedStack(const QString& item_type,
                                            const QString& item_override) const
{
    return QString::fromStdString(session_.resolve_planned_stack(
        item_type.trimmed().toStdString(), item_override.trimmed().toStdString()));
}

QString LiveController::message() const
{
    return QString::fromStdString(session_.message());
}

void LiveController::sendMessage(const QString& text)
try {
    const auto line = text.simplified();
    if (line == message()) {
        return;
    }
    session_.set_message(line.toStdString());
    emit messageChanged();
    changed(false);
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

void LiveController::toggleGlobalBlank()
{
    set_global_blank(!global_blank());
}

void LiveController::toggleGlobalFreeze()
{
    set_global_freeze(!global_freeze());
}

// Blank and freeze change what outputs paint, not which rows the models hold.
void LiveController::set_global_blank(bool on)
try {
    session_.set_global_blank(on);
    changed(false);
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

void LiveController::set_global_freeze(bool on)
try {
    session_.set_global_freeze(on);
    changed(false);
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

bool LiveController::toggleOutputBlank(const QString& output_id)
{
    return guarded_change(*this, __func__,
                          [&] { return session_.toggle_output_blank(output_id.toStdString()); },
                          [this] { changed(false); });
}

bool LiveController::toggleOutputFreeze(const QString& output_id)
{
    return guarded_change(*this, __func__,
                          [&] { return session_.toggle_output_freeze(output_id.toStdString()); },
                          [this] { changed(false); });
}

void LiveController::clearBlankFreeze()
try {
    session_.clear_blank_freeze();
    changed(false);
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

bool LiveController::playFreeform(qint64 freeform_id, bool live, const QString& stack_id)
try {
    const auto stack = send_target(session_, stack_id);
    auto content = stack ? freeform_library_.live_content(freeform_id) : std::nullopt;
    if (!content) {
        return false;
    }
    session_.play_freeform(std::move(*content), *stack, land_of(live));
    changed(true);
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return false;
}

bool LiveController::playSong(qint64 song_id, bool live, const QString& stack_id)
try {
    const auto stack = send_target(session_, stack_id);
    auto song = stack ? library_.song(song_id) : std::nullopt;
    if (!song) {
        return false;
    }
    play_song(std::move(*song), land_of(live), *stack);
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return false;
}

void LiveController::play_song(model::Song song, session::Land land, std::string stack_id)
{
    session_.play_song(std::move(song), std::move(stack_id), land);
    // A library song goes live on a stack; the open service stays open, so
    // its name and list selection are left alone (as every other play path does).
    changed(true);
}

bool LiveController::playImage(const QString& filename, bool live, const QString& stack_id)
{
    return play_media_file(__func__, db::MediaKind::Image, filename, false, live, stack_id);
}

bool LiveController::playImageFolder(qint64 folder_id,
                                     int start_index,
                                     bool live,
                                     const QString& stack_id)
try {
    const auto stack = send_target(session_, stack_id);
    auto data = stack ? media_.image_folder_data(folder_id) : std::nullopt;
    if (!data) {
        return false;
    }
    const auto landed = session_.play_media(
        {.kind = model::ContentKind::Image, .data = std::move(*data)}, *stack, land_of(live));
    if (start_index > 0) {
        (void)session_.runtime(landed)->set_image_index(start_index);
    }
    changed(true);
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return false;
}

bool LiveController::playWebPage(qint64 page_id, bool live, const QString& stack_id)
try {
    const auto stack = send_target(session_, stack_id);
    auto data = stack ? web_library_.item_data(page_id) : std::nullopt;
    if (!data) {
        return false;
    }
    session_.play_media(
        {.kind = model::ContentKind::Web, .data = std::move(*data)}, *stack, land_of(live));
    changed(true);
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return false;
}

bool LiveController::playLiveSource(const QString& kind,
                                    const QString& name,
                                    bool live,
                                    const QString& stack_id)
try {
    const auto stack = send_target(session_, stack_id);
    auto data = stack ? live_library_.item_data(kind, name) : std::nullopt;
    if (!data) {
        return false;
    }
    session_.play_media(
        {.kind = model::ContentKind::Live, .data = std::move(*data)}, *stack, land_of(live));
    changed(true);
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return false;
}

bool LiveController::playVideo(const QString& filename,
                               bool loop,
                               bool live,
                               const QString& stack_id)
{
    return play_media_file(__func__, db::MediaKind::Video, filename, loop, live, stack_id);
}

bool LiveController::playAudio(const QString& filename,
                               bool loop,
                               bool live,
                               const QString& stack_id)
{
    return play_media_file(__func__, db::MediaKind::Audio, filename, loop, live, stack_id);
}

bool LiveController::play_media_file(const char* entry,
                                     db::MediaKind kind,
                                     const QString& filename,
                                     bool loop,
                                     bool live,
                                     const QString& stack_id)
try {
    const auto stack = send_target(session_, stack_id);
    const auto fn = filename.trimmed().toStdString();
    if (!stack || fn.empty()) {
        return false;
    }
    session::LiveMediaContent media;
    switch (kind) {
    case db::MediaKind::Image:
        media.kind = model::ContentKind::Image;
        break;
    case db::MediaKind::Video:
        media.kind = model::ContentKind::Video;
        break;
    case db::MediaKind::Audio:
        media.kind = model::ContentKind::Audio;
        break;
    }
    media.data = media_.item_data(kind, fn, loop);
    session_.play_media(std::move(media), *stack, land_of(live));
    changed(true);
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(entry, ex));
    return false;
}

bool LiveController::playBible(int verse_start,
                               int verse_end,
                               bool live,
                               const QString& stack_id)
{
    // The browse selection is resolved here; the work happens in the
    // explicit-coordinate overload.
    const auto stack = send_target(session_, stack_id);
    if (!stack || bibles_.selectedBibleId() < 0) {
        return false;
    }
    return play_bible_ref(bibles_.selectedBibleId(), bibles_.selectedBibleBook(),
                          bibles_.selectedBibleChapter(), verse_start, verse_end,
                          land_of(live), *stack);
}

bool LiveController::play_bible_ref(qint64 bible_id,
                                    const QString& book_name,
                                    int chapter,
                                    int verse_start,
                                    int verse_end,
                                    session::Land land,
                                    std::string stack_id)
try {
    auto passage = bibles_.bible_passage(bible_id, book_name, chapter, verse_start, verse_end);
    if (!passage) {
        return false;
    }
    session_.play_bible(std::move(*passage), std::move(stack_id), land);
    changed(true);
    return true;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return false;
}

QString LiveController::title_of_stack(const session::StackRuntime& st) const
{
    const auto id = st.service_item_id();
    const auto* item = id ? session_.find_service_item(*id) : nullptr;
    if (st.bible_mode_active()) {
        const auto ref = QString::fromStdString(st.bible().ref);
        return ref.isEmpty() ? QStringLiteral("Bible") : ref;
    }
    if (st.freeform_mode_active()) {
        if (!st.freeform().name.empty()) {
            return QString::fromStdString(st.freeform().name);
        }
        if (item) {
            const auto name = json::str_or(item->data, "name");
            return QString::fromStdString(name.empty() ? item->title() : name);
        }
        return QString::fromUtf8(model::k_untitled_freeform_name);
    }
    if (st.has_transport()) {
        return QString::fromStdString(st.playback().title);
    }
    if (item) {
        return QString::fromStdString(item->title());
    }
    if (st.content_kind() == model::ContentKind::Song) {
        return QString::fromStdString(st.song().title);
    }
    // Pictures, a web page or a live source with no row: as a theme's
    // {media-title} names it. Nothing on an empty stack.
    const auto& values = st.scene_extras().values;
    const auto title = values.find("media-title");
    return title != values.end() ? QString::fromStdString(title->second) : QString();
}

}  // namespace seventhslide::app

