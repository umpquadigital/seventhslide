#include "session_remote_bridge.hpp"

#include "session_remote_bridge_internal.hpp"

#include "bible_reference.hpp"
#include "freeform_library_controller.hpp"
#include "line_map_model.hpp"
#include "live_controller.hpp"
#include "live_library_controller.hpp"
#include "media_controller.hpp"
#include "media_thumb_provider.hpp"
#include "media_uploads.hpp"
#include "output_preview_controller.hpp"
#include "preview_job.hpp"
#include "qml_ids.hpp"
#include "refusals.hpp"
#include "rundown_controller.hpp"
#include "section_controller.hpp"
#include "service_item_model.hpp"
#include "session_facade.hpp"
#include "stack_controller.hpp"
#include "side_view.hpp"
#include "web_library_controller.hpp"
#include "web_thumbs.hpp"
#include "glyphs.hpp"

#include <seventhslide/build/sections.hpp>
#include <seventhslide/db/bible_lookup.hpp>
#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/section.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/remote/remote_protocol.hpp>
#include <seventhslide/util/find.hpp>

#include <QBuffer>
#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QString>
#include <QUrl>
#include <QVariantList>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace seventhslide::app {

using remote::Section;
using namespace bridge_internal;

namespace {

/// Tints the stack strip paints its glyphs with: Style.textMuted and
/// Style.textStrong, as the desktop controller's stack tabs use them. Copied
/// because C++ cannot read the QML Style; keep the two in step.
constexpr auto k_stack_icon_idle = "#8a8a8a";
constexpr auto k_stack_icon_active = "#ffffff";

/// While alive, the session's focused stack is the remote's own tab, so
/// everything that reads "the focused stack" describes what the remote shows.
/// Emits nothing, and puts the console's focus back when it goes.
class TabLens {
public:
    TabLens(session::Session& session, const std::string& view)
        : session_(session)
        , console_(session.focused_stack_id())
        , active_(!view.empty() && view != console_ && session.find_stack(view) != nullptr)
    {
        if (active_) {
            session_.set_focused_stack_id(view);
        }
    }
    ~TabLens()
    {
        if (active_) {
            session_.set_focused_stack_id(console_);
        }
    }
    TabLens(const TabLens&) = delete;
    TabLens& operator=(const TabLens&) = delete;

private:
    session::Session& session_;
    std::string console_;
    bool active_;
};

/// Encode for the wire. Photographic content goes out as JPEG; rendered slides
/// keep PNG so text edges stay crisp on a phone screen. Reads only ``image``,
/// so it may run on any thread.
remote::ThumbResult encode(const QImage& image, bool photographic)
{
    if (image.isNull()) {
        return {};
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    const bool ok = photographic ? image.save(&buffer, "JPEG", 82)
                                 : image.save(&buffer, "PNG");
    if (!ok) {
        return {};
    }
    remote::ThumbResult out;
    out.ok = true;
    out.mime = photographic ? "image/jpeg" : "image/png";
    out.bytes.assign(bytes.constData(), static_cast<std::size_t>(bytes.size()));
    return out;
}

/// ``job`` waiting to be painted and encoded on the server's pool; none when
/// there is nothing to show.
remote::PendingThumb pending(PreviewJob job)
{
    if (job.image.isNull() && !job.still && !job.lay_out && !job.then) {
        return {};
    }
    return {[job = std::move(job)] {
        return encode(finish_preview(job), /*photographic=*/false);
    }};
}

/// Resolve a scripture reference against a specific bible without touching the
/// operator console's browse selection.
CommandResult resolve_bible_ref(db::BibleRepository& repo, std::int64_t bible_id,
                                const std::string& bible_uid, const QString& reference)
{
    const auto found = db::resolve_reference(repo, bible_id, reference.toStdString());
    if (!found.ok) {
        return CommandResult::good(nlohmann::json{{"found", false}, {"message", found.message}});
    }

    nlohmann::json verses = nlohmann::json::array();
    for (const auto& v : found.verses) {
        verses.push_back({{"verse", v.verse_num}, {"text", v.text}});
    }

    return CommandResult::good(nlohmann::json{
        {"found", true},
        {"bible", bible_uid},
        {"book", found.book},
        {"chapter", found.chapter},
        {"verseStart", found.verse_start},
        {"verseEnd", found.verse_end},
        {"reference", found.ref},
        {"verses", std::move(verses)},
    });
}

/// What a side holds, as ``content`` says it; null for nothing.
nlohmann::json content_name(model::ContentKind kind)
{
    return or_null(std::string(model::to_string(kind)));
}

/// Line ``line``'s label, whole (the line model cuts a long one short, for
/// the console's narrow column); null for none.
nlohmann::json line_label(const session::StackRuntime& st, int line)
{
    const auto* label = util::at(st.last_build().player.all_line_labels, line);
    return label != nullptr ? or_null(*label) : nlohmann::json();
}

/// The line or picture ``side`` is on; null for none.
nlohmann::json current_line(const SideView& side)
{
    return side.totalLines() > 0 ? or_null(side.lineCursor()) : nlohmann::json();
}

std::string line_text(const LineMapModel& lines, int line)
{
    return lines.data(lines.index(line), LineMapModel::TextRole).toString().toStdString();
}

/// The rundown's item ``st`` shows, by uid, as on the console: one of the
/// service open now. Null for content from the library, or a row of a
/// service that is not open.
nlohmann::json item_uid(const session::Session& session, const session::StackRuntime& st,
                        WireIds& ids)
{
    const auto item = st.service_item_id();
    const bool listed = item && session.service_row_of(*item) >= 0;
    return listed ? or_null(ids.uid(k_items, *item)) : nlohmann::json();
}

/// One side's keys; empty for a Preview the stack does not have.
SideKeys side_keys(const session::StackRuntime* st)
{
    if (st == nullptr) {
        return {};
    }
    return {.arrival = st->arrival(),
            .holds = st->occupied(),
            .line = side_line(*st),
            .step = side_step(*st)};
}

} // namespace

SessionRemoteBridge::SessionRemoteBridge(SessionFacade& facade) noexcept
    : facade_(facade)
    , media_thumbs_(std::make_unique<MediaThumbProvider>(facade.open_library()))
    , uploads_(std::make_unique<MediaUploads>(facade))
{
}

SessionRemoteBridge::~SessionRemoteBridge() = default;

void SessionRemoteBridge::receive_upload(const std::string& upload, std::uint64_t offset,
                                         std::string bytes,
                                         std::function<void(remote::CommandResult)> answer)
{
    uploads_->receive(upload, offset, std::move(bytes), answer);
}

// ---------------------------------------------------------------- sections --

void SessionRemoteBridge::settle(remote::View& view) const
{
    // No tab yet, or it was removed: start from the console's, then keep it
    // separately from here on.
    const auto& session = facade_.library_show().session();
    if (view.stack.empty() || session.find_stack(view.stack) == nullptr) {
        view.stack = session.focused_stack_id();
    }
}

std::string SessionRemoteBridge::primary_output_id() const
{
    const auto* oc = facade_.library_show().session().primary_output();
    return oc != nullptr ? oc->id : std::string();
}

std::string SessionRemoteBridge::shown_stack(const remote::View& view) const
{
    const auto& session = facade_.library_show().session();
    const auto* stack = session.find_stack(view.stack);
    if (view.exact || stack == nullptr || stack->holds_content()) {
        return view.stack;
    }
    // The tab was left with nothing live or cued: show what the console
    // would move to after a clear.
    const auto* front = session.frontmost_holding();
    return front != nullptr ? front->id() : view.stack;
}

nlohmann::json SessionRemoteBridge::section(Section s, const remote::View& view) const
{
    auto& show = facade_.library_show();
    const TabLens lens(show.session(), shown_stack(view));
    switch (s) {
    case Section::Show: return section_show();
    case Section::Stacks: return section_stacks();
    case Section::Outputs: return section_outputs();
    case Section::Destinations: return section_destinations();
    case Section::Rundown: return section_rundown();
    case Section::AutoAdvance: return section_auto_advance();
    case Section::Mixer: return section_mixer();
    case Section::Timers: return section_timers();
    case Section::Program: return side_state(*show.program());
    case Section::ProgramLines: return side_lines(*show.program());
    case Section::ProgramImages: return side_images(*show.program());
    case Section::Preview: return side_state(*show.preview());
    case Section::PreviewLines: return side_lines(*show.preview());
    case Section::PreviewImages: return side_images(*show.preview());
    }
    return nlohmann::json::object();
}

nlohmann::json SessionRemoteBridge::section_show() const
{
    auto& show = facade_.library_show();
    return {
        {"blank", show.live()->global_blank()},
        {"frozen", show.live()->global_freeze()},
        // As Transition's menu offers it.
        {"takeFadeMs", show.stacks()->takeFadeMs()},
        {"message", or_null(show.live()->message())},
        {"libraryRevision", facade_.media()->library_revision()},
    };
}

nlohmann::json SessionRemoteBridge::section_stacks() const
{
    const auto& session = facade_.library_show().session();
    nlohmann::json list = nlohmann::json::array();
    for (const auto& def : session.stack_defs()) {
        const auto* stack = session.find_stack(def.id);
        // Inline SVG data: URIs, so a client can draw them without another
        // round trip. A tab strip tints its glyph by state and a data: URI
        // cannot be recoloured once it is in an <img>, so each tint travels
        // as its own URL rather than as a CSS filter approximating one. The
        // untinted one is a rundown row's mark of its stack.
        const auto icon_url = [&def](const QString& ink) {
            return glyphs::data_url(glyphs::svg(def.icon, ink, 2)).toStdString();
        };
        list.push_back({
            {"id", def.id},
            {"name", def.name},
            {"icon", def.icon},
            {"iconUrl", icon_url(QString())},
            {"iconUrlIdle", icon_url(QLatin1String(k_stack_icon_idle))},
            {"iconUrlActive", icon_url(QLatin1String(k_stack_icon_active))},
            {"hasPreview", stack->preview.has_value()},
            {"live", stack->program.occupied()},
            {"cued", stack->preview && stack->preview->occupied()},
            {"blank", session.stack_is_blank(def.id)},
            {"frozen", session.stack_is_frozen(def.id)},
            {"previewBlank", session.preview_is_blank(def.id)},
        });
    }
    return {{"list", std::move(list)}};
}

nlohmann::json SessionRemoteBridge::section_outputs() const
{
    // Status only, of the outputs on; the destinations section has the rest.
    const auto& session = facade_.library_show().session();
    nlohmann::json list = nlohmann::json::array();
    for (const auto& oc : session.outputs_on()) {
        list.push_back({{"id", oc.id},
                        {"name", oc.name},
                        {"blank", session.output_is_blank(oc.id)},
                        {"frozen", session.output_is_frozen(oc.id)}});
    }
    return {{"primary", or_null(primary_output_id())}, {"list", std::move(list)}};
}

nlohmann::json SessionRemoteBridge::section_rundown() const
{
    auto& show = facade_.library_show();
    auto* rundown = show.rundown();
    // The session names rows by local id; the wire by uid.
    WireIds ids(facade_.open_library().database());
    nlohmann::json service;
    if (auto uid = ids.uid("services", rundown->service_id()); !uid.empty()) {
        service = {{"id", std::move(uid)}, {"name", rundown->name().toStdString()}};
    }
    const auto& listed = *rundown->items();
    const auto& rows = show.session().service_items();
    const QVariantList playing = show.sections()->playingIds();
    nlohmann::json items = nlohmann::json::array();
    for (int r = 0; std::cmp_less(r, rows.size()); ++r) {
        const auto& row = rows[static_cast<std::size_t>(r)];
        // What the console's list works out of the rows and the stacks.
        const auto shown = [&listed, r](int role) { return listed.data(listed.index(r), role); };
        const int number = shown(ServiceItemModel::DisplayNumberRole).toInt();
        nlohmann::json actions = nlohmann::json::array();
        for (const auto& action : model::actions_of(row)) {
            if (!show.session().takes_action(row, action)) {
                continue;
            }
            const auto* play = std::get_if<model::PlayAction>(&action);
            const auto* clear = std::get_if<model::ClearAction>(&action);
            const auto* timer = std::get_if<model::TimerAction>(&action);
            nlohmann::json listed_action{
                {"play", play ? or_null(ids.uid(k_items, play->item_id)) : nlohmann::json()},
                {"clear", clear ? nlohmann::json(clear->stack_id) : nlohmann::json()}};
            for (const auto& [name, work] : k_timer_works_sent) {
                listed_action[name] =
                    timer && timer->work == work ? nlohmann::json(timer->timer_uid) : nlohmann::json();
            }
            const auto* display = std::get_if<model::DisplayAction>(&action);
            for (const auto& [what, name] : model::k_displays) {
                listed_action[std::string(name)] =
                    display && display->what == what ? nlohmann::json(display->on) : nlohmann::json();
            }
            const auto* mixer = std::get_if<model::MixerAction>(&action);
            const bool level = mixer && mixer->work == model::MixerAction::Work::Level;
            listed_action["gainDb"] = level ? nlohmann::json(mixer->gain_db) : nlohmann::json();
            listed_action["mute"] =
                mixer && !level ? nlohmann::json(mixer->work == model::MixerAction::Work::Mute) : nlohmann::json();
            const auto named = [&](model::DisplayAction::Of display_of, model::MixerAction::Of mixer_of) {
                return display && display->of == display_of ? nlohmann::json(display->id)
                       : mixer && mixer->of == mixer_of     ? nlohmann::json(mixer->id)
                                                            : nlohmann::json();
            };
            const auto* shows = std::get_if<model::OutputAction>(&action);
            for (const auto& [name, work] : k_output_works_sent) {
                listed_action[name] =
                    shows && shows->work == work ? nlohmann::json(shows->id) : nlohmann::json();
            }
            listed_action["output"] =
                shows ? nlohmann::json(shows->output_id)
                      : named(model::DisplayAction::Of::Output, model::MixerAction::Of::Output);
            listed_action["stack"] = named(model::DisplayAction::Of::Stack, model::MixerAction::Of::Stack);
            const auto* message = std::get_if<model::MessageAction>(&action);
            listed_action["sendMessage"] = message ? or_null(message->text) : nlohmann::json();
            listed_action["clearMessage"] =
                message && message->text.empty() ? nlohmann::json(true) : nlohmann::json();
            const auto* media = std::get_if<model::MediaAction>(&action);
            for (const auto& [name, work] : k_media_works_sent) {
                listed_action[name] =
                    media && media->work == work ? nlohmann::json(media->stack_id) : nlohmann::json();
            }
            listed_action["seconds"] =
                media && model::takes_seconds(media->work) ? nlohmann::json(media->seconds) : nlohmann::json();
            listed_action["headerOnly"] =
                row.item_type == model::k_item_type_divider ? nlohmann::json(action.header_only) : nlohmann::json();
            actions.push_back(std::move(listed_action));
        }
        nlohmann::json section;
        if (row.item_type == model::k_item_type_divider) {
            const auto kept = model::section_of(row);
            section = {{"playing", playing.contains(QVariant::fromValue(qml_id(row.item_id)))},
                       {"intervalSec", kept.advance_ms / 1000},
                       {"loop", kept.loop},
                       {"playNext", kept.play_next}};
        }
        items.push_back({
            {"id", or_null(ids.uid(k_items, row.item_id))},
            {"title", row.title()},
            {"type", row.item_type},
            {"number", number > 0 ? nlohmann::json(number) : nlohmann::json()},
            {"live", shown(ServiceItemModel::SelectedRole).toBool()},
            {"cued", shown(ServiceItemModel::CuedRole).toBool()},
            {"stack", or_null(model::service_item_stack_id(row))},
            {"actions", std::move(actions)},
            {"filename", or_null(row.item_type == model::k_item_type_image
                                     ? json::str_or(row.data, "filename")
                                     : std::string())},
            {"section", std::move(section)},
        });
    }
    return {{"service", std::move(service)}, {"items", std::move(items)}};
}

nlohmann::json SessionRemoteBridge::section_auto_advance() const
{
    nlohmann::json stacks = nlohmann::json::object();
    const auto& session = facade_.library_show().session();
    for (const auto& def : session.stack_defs()) {
        const auto state = session.auto_advance(def.id);
        stacks[def.id] = {
            {"enabled", state.enabled},
            {"intervalSec", state.interval_ms / 1000},
            {"loop", state.loop},
        };
    }
    return {{"stacks", std::move(stacks)}};
}

nlohmann::json SessionRemoteBridge::side_state(SideView& side) const
{
    auto& show = facade_.library_show();
    const auto* st = side.runtime();
    nlohmann::json slides = nlohmann::json::object();
    if (st != nullptr) {
        for (const auto& oc : st->player().outputs()) {
            slides[oc.output_id] = oc.index;
        }
    }
    WireIds ids(facade_.open_library().database());
    nlohmann::json body = {
        // The stack a take or a Clear names, which may arrive before the
        // stacks section says what it holds.
        {"stack", show.session().focused_stack_id()},
        {"content", st != nullptr ? content_name(st->content_kind()) : nlohmann::json()},
        {"title", st != nullptr ? or_null(show.live()->title_of_stack(*st)) : nlohmann::json()},
        {"item", st != nullptr ? item_uid(show.session(), *st, ids) : nlohmann::json()},
        {"gallery", side.freeformGallery()},
        {"line", current_line(side)},
        {"lineCount", side.totalLines()},
        // The build step on the slide: "step 2 of 3".
        {"step", side.current_step()},
        {"stepCount", side.step_count()},
        {"slides", std::move(slides)},
        {"slideText", slide_text(side, 0)},
        {"nextSlideText", slide_text(side, 1)},
        {"filename", or_null(side.currentImageFilename())},
        {"playback", nullptr},
        {"web", nullptr},
        {"liveSource", nullptr},
    };
    if (side.mediaTransport()) {
        body["playback"] = {{"playing", side.mediaPlaying()},
                            {"positionSec", side.mediaPositionSec()},
                            {"durationSec", side.mediaDurationSec()}};
    }
    if (side.webMode()) {
        // Where the page is now, and why it does not show.
        body["web"] = {{"url", or_null(side.webUrl())},
                       {"loading", side.webLoading()},
                       {"problem", or_null(side.webProblem())},
                       {"canGoBack", side.webCanGoBack()}};
    }
    if (side.liveSourceMode()) {
        body["liveSource"] = {{"problem", or_null(side.liveSourceProblem())},
                              {"lost", side.liveSourceLost()}};
    }
    return body;
}

nlohmann::json SessionRemoteBridge::slide_text(const SideView& side, int ahead) const
{
    const auto* st = side.runtime();
    // A gallery's lines are its slides' numbers, and a picture folder's its
    // files: no words.
    if (st == nullptr || side.freeformGallery() || st->image_mode_active()) {
        return nullptr;
    }
    const std::string primary = primary_output_id();
    const auto* nav = st->player().find_output(primary);
    const auto* built = util::find_by(st->last_build().outputs, primary,
                                      &build::OutputRuntime::output_id);
    if (nav == nullptr || built == nullptr) {
        return nullptr;
    }
    // An output that shows none of this content (its theme hides Bible text,
    // a Freeform item has no deck for it) has one slide with nothing on it,
    // and every line mapped there.
    const bool shows = !built->layout.groups.empty() || !built->compiled_slides.empty()
                       || std::ranges::any_of(built->slide_texts,
                                              [](const std::string& t) { return !t.empty(); });
    if (!shows) {
        return nullptr;
    }
    nlohmann::json label;
    std::string text;
    bool found = false;
    for (int line = 0; std::cmp_less(line, nav->line_to_slide.size()); ++line) {
        if (nav->line_to_slide[static_cast<std::size_t>(line)] != nav->index + ahead) {
            continue;
        }
        if (found) {
            text += '\n';
        } else {
            label = line_label(*st, line);
        }
        found = true;
        text += line_text(*side.lines(), line);
    }
    if (!found) {
        return nullptr;
    }
    return {{"text", std::move(text)}, {"label", std::move(label)}};
}

nlohmann::json SessionRemoteBridge::side_lines(const SideView& side) const
{
    const auto* st = side.runtime();
    // No current / next / visible flags: a client derives them from the
    // cursor and the slide maps, and per-line flags would change this section
    // (and re-send every lyric) on each next/prev.
    nlohmann::json lines = nlohmann::json::array();
    nlohmann::json slides = nlohmann::json::object();
    // Where next / prev go from each line, by the rule the session moves by.
    // A client looks its targets up here, from a cursor the server may not
    // have reached yet, instead of working them out a second way. Per line,
    // so the section still does not change when the cursor moves.
    nlohmann::json next = nlohmann::json::array();
    nlohmann::json previous = nlohmann::json::array();
    if (st != nullptr) {
        const auto& player = st->player();
        for (const auto& oc : player.outputs()) {
            slides[oc.output_id] = oc.line_to_slide;
        }
        // A picture folder's pictures are in the images section.
        const int count = st->image_mode_active() ? 0 : player.total_lines();
        for (int line = 0; line < count; ++line) {
            lines.push_back({{"text", line_text(*side.lines(), line)},
                             {"label", line_label(*st, line)},
                             {"verse", nullptr}});
            next.push_back(or_null(player.find_next_change_line(line, +1).value_or(-1)));
            previous.push_back(
                or_null(line > 0 ? player.find_next_change_line(line, -1).value_or(0) : -1));
        }
        if (count > 0) {
            for (const auto& [line, code] : build::section_starts(st->last_build())) {
                lines[static_cast<std::size_t>(line)]["verse"] = or_null(code);
            }
        }
    }
    // Which deck the lines are, and which build of it: slide thumbnails name
    // both, so they change exactly when the slides do.
    return {{"stack", facade_.library_show().session().focused_stack_id()},
            {"build", st != nullptr ? st->build_id() : 0},
            {"lines", std::move(lines)},
            {"slides", std::move(slides)},
            {"next", std::move(next)},
            {"previous", std::move(previous)}};
}

nlohmann::json SessionRemoteBridge::side_images(const SideView& side)
{
    const auto* st = side.runtime();
    if (st == nullptr || !st->image_mode_active()) {
        return {{"folderName", nullptr},
                {"filenames", nlohmann::json::array()},
                {"index", nullptr}};
    }
    const auto& playlist = st->image_playlist();
    return {
        {"folderName", or_null(json::str_or(st->media().data, "folder_name"))},
        {"filenames", playlist.images},
        {"index", playlist.empty() ? nlohmann::json() : or_null(playlist.index)},
    };
}

// ------------------------------------------------------------------ events --

ShowKeys SessionRemoteBridge::show_keys() const
{
    auto& show = facade_.library_show();
    const auto& session = show.session();
    ShowKeys keys;
    keys.service = show.rundown()->service_id();
    keys.rundown = session.service_items_revision();
    // Every stack, not only the one the console shows.
    for (const auto& stack : session.stacks()) {
        keys.stacks.push_back({.id = stack.id(),
                               .live = side_keys(&stack.program),
                               .cued = side_keys(stack.side(session::StackSide::Preview)),
                               .blank = session.stack_is_blank(stack.id()),
                               .frozen = session.stack_is_frozen(stack.id())});
    }
    for (const auto& oc : session.outputs_on()) {
        keys.outputs.push_back({.id = oc.id,
                                .blank = session.output_is_blank(oc.id),
                                .frozen = session.output_is_frozen(oc.id)});
    }
    return keys;
}

nlohmann::json SessionRemoteBridge::event_data(const ShowEvent& event) const
{
    using remote::Event;
    auto& show = facade_.library_show();
    const auto& session = show.session();
    const auto* stack = session.find_stack(event.stack);
    WireIds ids(facade_.open_library().database());
    switch (event.event) {
    case Event::ItemLive:
    case Event::ItemCued:
    case Event::MediaEnded: {
        const auto* st = stack != nullptr ? stack->side(event.event == Event::ItemCued
                                                            ? session::StackSide::Preview
                                                            : session::StackSide::Program)
                                          : nullptr;
        if (st == nullptr) {
            return {};
        }
        return {{"stack", event.stack},
                {"content", content_name(st->content_kind())},
                {"title", or_null(show.live()->title_of_stack(*st))},
                {"item", item_uid(session, *st, ids)}};
    }
    case Event::SlideChanged: {
        if (stack == nullptr) {
            return {};
        }
        const auto& st = stack->program;
        const int line = side_line(st);
        // A picture has no label.
        return {{"stack", event.stack},
                {"line", line},
                {"step", side_step(st)},
                {"label",
                 st.image_mode_active() ? nlohmann::json() : line_label(st, line)}};
    }
    case Event::StackCleared:
        return {{"stack", event.stack},
                {"side", event.side == session::StackSide::Preview ? "preview" : "program"}};
    case Event::StackBlanked:
        return {{"stack", event.stack}, {"blank", event.on}};
    case Event::StackFrozen:
        return {{"stack", event.stack}, {"frozen", event.on}};
    case Event::OutputBlanked:
        return {{"output", event.output}, {"blank", event.on}};
    case Event::OutputFrozen:
        return {{"output", event.output}, {"frozen", event.on}};
    case Event::ServiceOpened:
        return {{"service", or_null(ids.uid("services", show.rundown()->service_id()))},
                {"name", or_null(show.rundown()->name())}};
    case Event::RundownChanged:
        return {{"service", or_null(ids.uid("services", show.rundown()->service_id()))}};
    }
    return nlohmann::json::object();
}

// ---------------------------------------------------------------- commands --

namespace {

/// Whether blank or freeze is to change: asked for the other (``on``), or to
/// the other of what it is (``now``).
bool to_toggle(const nlohmann::json& args, bool now)
{
    return qb(args, "on", !now) != now;
}

/// Where a command runs.
enum class Where {
    Tab,      ///< on the client's tab, which follows what it plays elsewhere
    Stack,    ///< on the ``stack`` it names, else on the client's tab
    NoStack,  ///< on a record, a level or an output: no tab is worked
};

Where where_it_runs(remote::Command command)
{
    switch (command) {
    case Command::SlideNext:
    case Command::SlidePrevious:
    case Command::SlideGoTo:
    case Command::SlideGoToVerse:
    case Command::SlideNextVerse:
    case Command::SlidePreviousVerse:
    case Command::PlaybackPlay:
    case Command::PlaybackPause:
    case Command::PlaybackSeek:
    case Command::PlaybackRestart:
    case Command::WebPageBack:
    case Command::WebPageReload:
    case Command::RundownNext:
    case Command::RundownPrevious:
        return Where::Stack;
    // Working a tab refreshes the console's, which a level that moves under a
    // finger, or a program that reads songs, must not do each time.
    case Command::OutputSetGain:
    case Command::OutputMute:
    case Command::OutputListen:
    case Command::StackSetGain:
    case Command::StackMute:
    case Command::StackListen:
    case Command::ShowSetLive:
    case Command::OutputSetOn:
    case Command::DestinationSetOn:
    case Command::BibleResolve:
    case Command::BibleSuggestBooks:
    case Command::SongGet:
    case Command::SongCreate:
    case Command::SongUpdate:
    case Command::SongDelete:
    case Command::WebPageGet:
    case Command::WebPageCreate:
    case Command::WebPageUpdate:
    case Command::WebPageMove:
    case Command::WebPageDelete:
    case Command::ImageRename:
    case Command::ImageMove:
    case Command::ImageDelete:
    case Command::VideoRename:
    case Command::VideoMove:
    case Command::VideoDelete:
    case Command::AudioRename:
    case Command::AudioMove:
    case Command::AudioDelete:
    case Command::FreeformRename:
    case Command::FreeformMove:
    case Command::FreeformDelete:
    case Command::FolderCreate:
    case Command::FolderRename:
    case Command::FolderMove:
    case Command::FolderDelete:
    case Command::UploadStart:
    case Command::UploadCancel:
    case Command::ServiceCreate:
    case Command::ServiceDuplicate:
    case Command::ServiceRename:
    case Command::ServiceSetDate:
    case Command::ServiceSetTags:
    case Command::RundownGetSong:
    case Command::TimerCreate:
    case Command::TimerUpdate:
    case Command::TimerMove:
    case Command::TimerDelete:
    case Command::TimerStart:
    case Command::TimerPause:
    case Command::TimerReset:
    case Command::MessageSend:
    case Command::MessageClear:
        return Where::NoStack;
    default:
        return Where::Tab;
    }
}

/// The kind of file in the library list ``args`` names, which is of media.
db::MediaKind listed_media(const nlohmann::json& args)
{
    return *std::ranges::find(db::k_media_kinds, json::str_or(args, "kind"), &db::media_subdir);
}

/// The table of the folders in the library list ``args`` names.
std::string_view listed_folder_table(const nlohmann::json& args)
{
    const auto list = json::str_or(args, "kind");
    if (list == "freeform") {
        return "freeform_folders";
    }
    return list == "web-pages" ? "web_folders" : db::media_tables(listed_media(args)).folders;
}

/// The library tab that shows the library list ``args`` names.
FolderLibrary& listed_library(SessionFacade& facade, const nlohmann::json& args)
{
    const auto list = json::str_or(args, "kind");
    if (list == "freeform") {
        return *facade.freeformLibrary();
    }
    if (list == "web-pages") {
        return *facade.webLibrary();
    }
    return facade.media()->library_for(listed_media(args));
}

/// The table of the folder ``command`` takes; empty for one that takes none.
std::string_view folder_table(remote::Command command, const nlohmann::json& args)
{
    switch (command) {
    case Command::ImageFolderPlay:
    case Command::ImageMove:
    case Command::RundownAddImageFolder:
        return "image_folders";
    case Command::VideoMove:
    case Command::RundownAddVideoFolder:
        return "video_folders";
    case Command::AudioMove:
    case Command::RundownAddAudioFolder:
        return "audio_folders";
    case Command::FreeformMove:
    case Command::RundownAddFreeformFolder:
        return "freeform_folders";
    case Command::WebPageMove:
    case Command::RundownAddWebPageFolder:
    case Command::WebPageCreate:
        return "web_folders";
    case Command::FolderCreate:
    case Command::FolderRename:
    case Command::FolderMove:
    case Command::FolderDelete:
    case Command::UploadStart:
        return listed_folder_table(args);
    default:
        return {};
    }
}

/// The kind of the file ``command`` takes; none for one that takes none.
std::optional<db::MediaKind> file_kind(remote::Command command)
{
    switch (command) {
    case Command::ImagePlay:
    case Command::ImageRename:
    case Command::ImageMove:
    case Command::ImageDelete:
    case Command::RundownAddImage:
        return db::MediaKind::Image;
    case Command::VideoPlay:
    case Command::VideoRename:
    case Command::VideoMove:
    case Command::VideoDelete:
    case Command::RundownAddVideo:
        return db::MediaKind::Video;
    case Command::AudioPlay:
    case Command::AudioRename:
    case Command::AudioMove:
    case Command::AudioDelete:
    case Command::RundownAddAudio:
        return db::MediaKind::Audio;
    default:
        return std::nullopt;
    }
}

/// The kind of the file ``command`` takes, which must take one.
db::MediaKind kind_of_file(remote::Command command)
{
    if (const auto kind = file_kind(command)) {
        return *kind;
    }
    throw std::logic_error("A command that takes no media file");
}

/// Why something ``command`` names in ``args`` is not there; empty when all of
/// it is. The controllers take any id or file name, for the console names only
/// what it lists.
QString what_is_gone(SessionFacade& facade, remote::Command command, const nlohmann::json& args)
{
    struct Record {
        const char* key;
        std::string_view table;
        QString (*gone)();
    };
    static constexpr Record k_records[] = {
        {"song", "songs", &refusal::song_gone},
        {"bible", "bibles", &refusal::bible_gone},
        {"freeform", "freeform_items", &refusal::freeform_gone},
        {"page", "web_pages", &refusal::web_page_gone},
        {"service", "services", &refusal::service_gone},
        {"timer", "timers", &refusal::timer_gone},
    };
    WireIds ids(facade.open_library().database());
    for (const Record& record : k_records) {
        if (sent(args, record.key) && id_arg(ids, args, record.key, record.table) < 0) {
            return record.gone();
        }
    }
    if (const auto table = folder_table(command, args); !table.empty()) {
        for (const char* key : {"folder", "into"}) {
            if (sent(args, key) && id_arg(ids, args, key, table) < 0) {
                return refusal::folder_gone();
            }
        }
    }
    if (const auto kind = file_kind(command)) {
        auto* repo = facade.media_repo();
        const auto filename = json::str_or(args, "filename");
        const auto file = repo != nullptr ? repo->get_file(*kind, filename) : std::nullopt;
        // One deleted while something used it still plays, but is listed only
        // if a folder holds it: to move it would bring it back.
        const bool changes = remote::protocol::command_spec(command).scope == library::Scope::Library;
        if (!file || (changes && !file->library_visible
                      && !repo->list_linked_filenames(*kind).contains(filename))) {
            return refusal::media_file_gone();
        }
    }
    if (sent(args, "source") && !source_named(facade, json::str_or(args, "source"))) {
        return refusal::live_source_gone();
    }
    const auto& session = facade.library_show().session();
    if (sent(args, "output")
        && model::find_output_by_id(session.outputs(), json::str_or(args, "output")) == nullptr) {
        return refusal::output_gone();
    }
    // An item of another service is not the open rundown's to change.
    if (sent(args, "item") && session.service_row_of(id_arg(ids, args, "item", k_items)) < 0) {
        return refusal::service_item_gone();
    }
    if (sent(args, "items")
        && std::ranges::any_of(args.at("items"), [&](const nlohmann::json& uid) {
               return session.service_row_of(ids.id(k_items, uid.get_ref<const std::string&>())) < 0;
           })) {
        return refusal::items_gone();
    }
    return {};
}

} // namespace

CommandResult SessionRemoteBridge::invoke(remote::Command command,
                                          const nlohmann::json& a,
                                          remote::View& view)
{
    const std::string named = json::str_or(a, "stack");
    // Only rundown.setStack takes an empty one: the item goes by its type.
    const bool by_type = command == Command::RundownSetStack && named.empty();
    if (sent(a, "stack") && !by_type
        && facade_.library_show().session().find_stack(named) == nullptr) {
        return not_found(refusal::stack_gone());
    }
    // Picking a tab changes only the client's own.
    if (command == Command::TabSelect) {
        view.stack = named;
        return CommandResult::good();
    }
    // Only the open service has items to name.
    if ((sent(a, "item") || sent(a, "items")) && !facade_.library_show().rundown()->is_open()) {
        return refused(refusal::no_service_open());
    }
    if (const QString gone = what_is_gone(facade_, command, a); !gone.isEmpty()) {
        return not_found(gone);
    }
    const Where where = where_it_runs(command);
    if (where == Where::NoStack) {
        return invoke_command(command, a);
    }
    // A command that works a stack runs on the one it names, and leaves the
    // client's tab. Every other runs on that tab, which content sent to
    // another stack takes with it. The console's focus, and every other
    // client's tab, stay where they were.
    const bool on_named = !named.empty() && where == Where::Stack;
    std::string stack = on_named ? named : shown_stack(view);
    CommandResult result = CommandResult::good();
    facade_.library_show().run_in_view(stack, [&] { result = invoke_command(command, a); });
    if (!on_named) {
        view.stack = std::move(stack);
    }
    return result;
}

CommandResult SessionRemoteBridge::invoke_command(remote::Command command, const nlohmann::json& a)
{
    // A client works the library show alone: what it plays goes live there,
    // whatever the console shows.
    auto& show = facade_.library_show();
    const auto& session = show.session();
    auto* live = show.live();
    auto* stacks = show.stacks();
    WireIds ids(facade_.open_library().database());
    const QString stack = qs(a, "stack");
    const std::string stack_id = stack.toStdString();
    const QString output = qs(a, "output");
    // The side named (the protocol checked the name): of the stack worked,
    // for a command that moves or plays what is on it.
    const bool cued = qs(a, "side") == QLatin1String("preview");
    // What is played goes past its stack's Preview.
    const bool at_once = qb(a, "live");
    // invoke() found what is played; what still fails is told to the operator.
    const auto played = [](bool ok) {
        return from_bool(ok, tr("It could not be played."), remote::ErrorCode::Failed);
    };
    // The folder ``key`` names; -1, the top level, without one.
    const auto folder_id = [&](const char* key) {
        return static_cast<qint64>(id_arg(ids, a, key, folder_table(command, a)));
    };
    SideView* side = cued ? show.preview() : show.program();
    if (cued && where_it_runs(command) == Where::Stack && !session.focused_stack().preview) {
        return refused(refusal::no_preview());
    }

    // The line the side is on after a move, whether or not it moved.
    const auto now_on = [side] {
        return CommandResult::good({{"line", current_line(*side)}});
    };

    switch (command) {
    // Moving through what is showing.
    // Running off either end does nothing, quietly, as on the console: a
    // client must not complain at the end of every song. (The web remote
    // predicts from the same per-line targets the server moves by, see
    // side_lines, so it never waits on a move that did not happen.)
    case Command::SlideNext:
        (void)side->nextSlide();
        return now_on();
    case Command::SlidePrevious:
        (void)side->prevSlide();
        return now_on();
    case Command::SlideGoTo:
        // Straight to a build, as the console's build marks go to one. A
        // picture has no builds, but its build 0 is the picture itself.
        if (sent(a, "step")) {
            const int step = arg_int(a, "step");
            if (side->jumpToStep(arg_int(a, "line"), step)
                || (step == 0 && side->jumpToLine(arg_int(a, "line")))) {
                return CommandResult::good();
            }
            return refused(tr("That line or build is not in what is showing."));
        }
        return from_bool(side->jumpToLine(arg_int(a, "line")),
                         tr("That line is not in what is showing."));
    case Command::SlideGoToVerse:
        (void)side->jumpToSection(qs(a, "verse").toLower());
        return now_on();
    case Command::SlideNextVerse:
        (void)side->nextSection();
        return now_on();
    case Command::SlidePreviousVerse:
        (void)side->prevSection();
        return now_on();
    case Command::PlaybackPlay:
        return from_bool(side->mediaPlay(), tr("No video or sound is playing."));
    case Command::PlaybackPause:
        return from_bool(side->mediaPause(), tr("No video or sound is playing."));
    case Command::PlaybackSeek:
        return from_bool(side->mediaSeek(json::num_or(a, "positionSec", 0.0)),
                         tr("No video or sound is playing."));
    case Command::PlaybackRestart:
        return from_bool(side->mediaRestart(), tr("No video or sound is playing."));
    case Command::WebPageBack:
        return from_bool(side->webGoBack(), tr("There is no page before this one."));
    case Command::WebPageReload:
        return from_bool(side->reloadWeb(), tr("No web page is live."));

    // The whole show. Lifting a blank lifts it from the outputs that have
    // it, even when not every one does.
    case Command::ShowBlank:
        live->set_global_blank(qb(a, "on", !live->global_blank()));
        return CommandResult::good();
    case Command::ShowFreeze:
        live->set_global_freeze(qb(a, "on", !live->global_freeze()));
        return CommandResult::good();
    case Command::ShowClearBlankFreeze:
        live->clearBlankFreeze();
        return CommandResult::good();
    case Command::ShowClear:
        stacks->clearAllStacks();
        return CommandResult::good();
    case Command::ShowSetTakeFade:
        return from_error(stacks->setTakeFadeMs(arg_int(a, "durationMs")));

    // The stage message
    case Command::MessageSend: {
        const QString text = qs(a, "text").simplified();
        if (text.isEmpty()) {
            return refused(refusal::message_empty());
        }
        if (text.size() > LiveController::longestMessage()) {
            return refused(refusal::message_too_long());
        }
        live->sendMessage(text);
        return CommandResult::good();
    }
    case Command::MessageClear:
        live->sendMessage({});
        return CommandResult::good();

    // One output
    case Command::OutputBlank:
        return from_bool(!to_toggle(a, session.output_is_blank(output.toStdString()))
                             || live->toggleOutputBlank(output),
                         refusal::output_gone());
    case Command::OutputFreeze:
        return from_bool(!to_toggle(a, session.output_is_frozen(output.toStdString()))
                             || live->toggleOutputFreeze(output),
                         refusal::output_gone());

    // One stack
    case Command::StackBlank:
        if (cued) {
            return from_bool(!to_toggle(a, session.preview_is_blank(stack_id))
                                 || stacks->togglePreviewBlank(stack),
                             tr("Nothing is cued in that stack’s Preview."));
        }
        return from_bool(!to_toggle(a, session.stack_is_blank(stack_id))
                             || stacks->toggleStackBlank(stack),
                         tr("Nothing is live on that stack."));
    case Command::StackFreeze:
        return from_bool(!to_toggle(a, session.stack_is_frozen(stack_id))
                             || stacks->toggleStackFreeze(stack),
                         tr("Nothing is live on that stack."));
    case Command::StackTake:
        if (!sent(a, "transition")) {
            if (sent(a, "durationMs") || sent(a, "direction") || sent(a, "easing")) {
                return refused(tr("A transition’s length, direction and easing go with its type."));
            }
            return from_error(stacks->transition(stack));
        }
        // Named as core names them; one it does not know is refused.
        return from_error(stacks->transitionWith(
            stack, qs(a, "transition"), arg_int(a, "durationMs", model::k_default_transition_ms),
            qs(a, "direction"), qs(a, "easing")));
    case Command::StackClear:
        if (cued) {
            return from_error(stacks->clearPreview(stack));
        }
        return from_error(qs(a, "side") == QLatin1String("either") ? stacks->clearTab(stack)
                                                                   : stacks->clearStack(stack));
    // What the arguments leave out stays as it is.
    case Command::StackSetAutoAdvance: {
        const auto current = session.auto_advance(stack_id);
        return from_error(stacks->setAutoAdvance(
            stack, qb(a, "enabled", current.enabled),
            arg_int(a, "intervalSec", current.interval_ms / 1000), qb(a, "loop", current.loop)));
    }

    // Handled in invoke().
    case Command::TabSelect:
        break;

    // The Audio Mixer's strips (session_remote_bridge_mixer.cpp).
    case Command::OutputSetGain:
    case Command::OutputMute:
    case Command::OutputListen:
    case Command::StackSetGain:
    case Command::StackMute:
    case Command::StackListen:
        return invoke_mixer_command(command, a);

    // Outputs, destinations and Live on and off (session_remote_bridge_outputs.cpp).
    case Command::ShowSetLive:
    case Command::OutputSetOn:
    case Command::DestinationSetOn:
        return invoke_setup_command(command, a);

    // Library: play only, never change. Each lands where the console would
    // send it, unless it names a stack: cued, on a stack with a Preview.
    case Command::SongPlay:
        return played(live->playSong(id_arg(ids, a, "song", "songs"), at_once, stack));
    case Command::BiblePlay:
        return from_bool(live->play_bible_ref(id_arg(ids, a, "bible", "bibles"), qs(a, "book"),
                                              arg_int(a, "chapter"), arg_int(a, "verseStart"),
                                              arg_int(a, "verseEnd"),
                                              at_once ? session::Land::Live : session::Land::Cue,
                                              stack_id),
                         refusal::passage_not_found());
    case Command::FreeformPlay:
        return played(
            live->playFreeform(id_arg(ids, a, "freeform", "freeform_items"), at_once, stack));
    case Command::ImagePlay:
        return played(live->playImage(qs(a, "filename"), at_once, stack));
    case Command::ImageFolderPlay:
        return played(live->playImageFolder(id_arg(ids, a, "folder", "image_folders"),
                                            arg_int(a, "line", 0), at_once, stack));
    case Command::VideoPlay:
        return played(live->playVideo(qs(a, "filename"), qb(a, "loop"), at_once, stack));
    case Command::AudioPlay:
        return played(live->playAudio(qs(a, "filename"), qb(a, "loop"), at_once, stack));
    case Command::WebPagePlay:
        return played(live->playWebPage(id_arg(ids, a, "page", "web_pages"), at_once, stack));
    case Command::LiveSourcePlay: {
        const auto source = source_named(facade_, json::str_or(a, "source"));
        return played(source
                      && live->playLiveSource(QString::fromStdString(source->kind),
                                              controller_name(*source), at_once, stack));
    }
    case Command::BibleResolve:
        // Stateless: a client resolving a passage must not move the
        // operator's own bible browse selection on the console.
        return resolve_bible_ref(*facade_.bible_repo(), id_arg(ids, a, "bible", "bibles"),
                                 json::str_or(a, "bible"), qs(a, "reference"));
    case Command::BibleSuggestBooks: {
        const std::int64_t bible_id = id_arg(ids, a, "bible", "bibles");
        // Each with the reference as picking it makes it, so the phone
        // takes a pick at once, whatever it types meanwhile.
        const QString typed = qs(a, "reference");
        nlohmann::json books = nlohmann::json::array();
        for (const auto& name :
             bible_book_suggestions(facade_.bible_repo()->list_books(bible_id), typed)) {
            books.push_back({{"name", name.toStdString()},
                             {"reference", with_bible_book(typed, name).toStdString()}});
        }
        return CommandResult::good(nlohmann::json{{"books", std::move(books)}});
    }

    // Songs read and changed (session_remote_bridge_songs.cpp).
    case Command::SongGet:
    case Command::SongCreate:
    case Command::SongUpdate:
    case Command::SongDelete:
    case Command::RundownGetSong:
    case Command::RundownUpdateSong:
        return invoke_song_command(command, a);

    // Web pages read and changed (session_remote_bridge_web_pages.cpp).
    case Command::WebPageGet:
    case Command::WebPageCreate:
    case Command::WebPageUpdate:
    case Command::WebPageMove:
    case Command::WebPageDelete:
        return invoke_web_page_command(command, a);

    // What the library lists and its folders, filed as on the console.
    case Command::ImageRename:
    case Command::VideoRename:
    case Command::AudioRename:
        return from_error(facade_.media()->renameMediaFile(
            static_cast<MediaKindQml::Kind>(kind_of_file(command)), qs(a, "filename"), qs(a, "name")));
    case Command::ImageMove:
    case Command::VideoMove:
    case Command::AudioMove:
        return from_error(facade_.media()->library_for(kind_of_file(command))
                              .move_item(qs(a, "filename"), folder_id("folder"), arg_int(a, "index")));
    case Command::ImageDelete:
    case Command::VideoDelete:
    case Command::AudioDelete:
        return from_error(
            facade_.media()->library_for(kind_of_file(command)).deleteItems({qs(a, "filename")}, {}));
    case Command::FreeformRename:
        return from_error(facade_.freeformLibrary()->rename_item(
            id_arg(ids, a, "freeform", "freeform_items"), qs(a, "name")));
    case Command::FreeformMove: {
        const auto id = id_arg(ids, a, "freeform", "freeform_items");
        return from_error(facade_.freeformLibrary()->move_item(
            static_cast<qint64>(id), folder_id("folder"), arg_int(a, "index")));
    }
    case Command::FreeformDelete: {
        const auto id = id_arg(ids, a, "freeform", "freeform_items");
        return from_error(facade_.freeformLibrary()->deleteItems({static_cast<qint64>(id)}, {}));
    }
    case Command::FolderCreate: {
        const auto made = listed_library(facade_, a).create_folder(qs(a, "name"), folder_id("folder"));
        if (const auto error = made.value(QStringLiteral("error")).toString(); !error.isEmpty()) {
            return refused(error);
        }
        const auto id = made.value(QStringLiteral("id")).toLongLong();
        return CommandResult::good(nlohmann::json{{"folder", ids.uid(listed_folder_table(a), id)}});
    }
    case Command::FolderRename:
        return from_error(listed_library(facade_, a).renameFolder(folder_id("folder"), qs(a, "name")));
    case Command::FolderMove:
        return from_error(listed_library(facade_, a).moveFolder(folder_id("folder"), folder_id("into"),
                                                                arg_int(a, "index")));
    case Command::FolderDelete:
        return from_error(listed_library(facade_, a).deleteItems({}, {folder_id("folder")}));

    case Command::UploadStart:
        return uploads_->start(listed_media(a), json::str_or(a, "name"), json::num_or(a, "bytes", 0.0),
                               optional_id(folder_id("folder")));
    case Command::UploadCancel:
        return uploads_->cancel(json::str_or(a, "upload"));

    // Services, their sections and the rundown (session_remote_bridge_services.cpp).
    case Command::ServiceOpen:
    case Command::ServiceClose:
    case Command::ServiceCreate:
    case Command::ServiceDuplicate:
    case Command::ServiceRename:
    case Command::ServiceSetDate:
    case Command::ServiceSetTags:
    case Command::ServiceDelete:
    case Command::SectionPlay:
    case Command::SectionStop:
    case Command::RundownPlay:
    case Command::RundownNext:
    case Command::RundownPrevious:
    case Command::RundownAddSong:
    case Command::RundownAddBible:
    case Command::RundownAddFreeform:
    case Command::RundownAddFreeformFolder:
    case Command::RundownAddImage:
    case Command::RundownAddImageFolder:
    case Command::RundownAddVideo:
    case Command::RundownAddVideoFolder:
    case Command::RundownAddAudio:
    case Command::RundownAddAudioFolder:
    case Command::RundownAddWebPage:
    case Command::RundownAddWebPageFolder:
    case Command::RundownAddLiveSource:
    case Command::RundownAddDivider:
    case Command::RundownSetDivider:
    case Command::RundownRemove:
    case Command::RundownMove:
    case Command::RundownReorder:
    case Command::RundownSetStack:
    case Command::RundownSetActions:
        return invoke_service_command(command, a);

    // The timers (session_remote_bridge_timers.cpp).
    case Command::TimerCreate:
    case Command::TimerUpdate:
    case Command::TimerMove:
    case Command::TimerDelete:
    case Command::TimerStart:
    case Command::TimerPause:
    case Command::TimerReset:
        return invoke_timer_command(command, a);
    }
    return refused(refusal::unknown_command());
}

std::string SessionRemoteBridge::glyph_sprite() const
{
    return glyphs::sprite().toStdString();
}

// -------------------------------------------------------------- thumbnails --

remote::PendingThumb SessionRemoteBridge::thumb(const remote::ThumbRequest& r) const
{
    if (r.kind == "output") {
        const QString output_id = QString::fromStdString(r.name);
        // A slide is one of its stack's deck: the stack the request names,
        // else the console's; and of its Program's, unless it names the
        // Preview, whose picture without a slide is its current slide's.
        const TabLens lens(facade_.library_show().session(), r.stack);
        const auto side =
            r.side == "preview" ? session::StackSide::Preview : session::StackSide::Program;
        int slide = r.slide_index;
        if (side == session::StackSide::Preview && slide < 0) {
            // Its current slide on that output: lines share slides, each
            // output its own way.
            const auto* cued = facade_.library_show().session().focused_stack().side(side);
            const auto* nav = cued != nullptr ? cued->player().find_output(r.name) : nullptr;
            slide = nav != nullptr ? nav->index : 0;
        }
        const auto* previews = facade_.library_show().outputPreviews();
        return pending(previews->prepare_output_preview(
                           output_id, previews->preview_size(output_id, r.width), slide, side));
    }

    if (r.kind == "media") {
        const QString id = QString::fromStdString(r.sub) + QLatin1Char('/')
            + QString::fromUtf8(QUrl::toPercentEncoding(QString::fromStdString(r.name)))
            + QStringLiteral("?v=%1").arg(facade_.media()->library_revision());
        // Needs no session state: the decode (and a thumbnail write on a
        // miss) runs on the pool with the rest of the encode.
        return {[thumbs = media_thumbs_.get(), id, width = r.width] {
            QSize produced;
            return encode(thumbs->requestImage(id, &produced, QSize(width, width)),
                          /*photographic=*/true);
        }};
    }

    if (r.kind == "freeform") {
        // A bounding box: the tile keeps its deck's canvas shape, whatever
        // it is.
        const std::int64_t id =
            WireIds(facade_.open_library().database()).id("freeform_items", r.name);
        return pending(
            facade_.freeformLibrary()->prepare_library_thumb(id, QSize(r.width, r.width)));
    }

    if (r.kind == "web-page") {
        auto* web = facade_.webLibrary();
        auto* repo = web->repo();
        const std::int64_t id =
            WireIds(facade_.open_library().database()).id("web_pages", r.name);
        const auto page = repo != nullptr ? repo->get_item(id) : std::nullopt;
        if (!page) {
            return {};
        }
        // The still the library keeps, read and scaled on the pool.
        return {[path = web->thumbs().path_of(*page), width = r.width] {
            const QImage still(QString::fromStdString(path.string()));
            return encode(still.isNull() ? still
                                         : still.scaledToWidth(std::min(width, still.width()),
                                                               Qt::SmoothTransformation),
                          /*photographic=*/true);
        }};
    }

    if (r.kind == "live-source") {
        const auto source = source_named(facade_, r.name);
        const QImage still =
            source ? facade_.liveLibrary()->thumbnail(
                QString::fromStdString(model::live_source_key(*source)))
                   : QImage();
        if (still.isNull()) {
            return {};
        }
        return {[still, width = r.width] {
            return encode(still.scaledToWidth(std::min(width, still.width()),
                                              Qt::SmoothTransformation),
                          /*photographic=*/true);
        }};
    }

    return {};
}

} // namespace seventhslide::app
