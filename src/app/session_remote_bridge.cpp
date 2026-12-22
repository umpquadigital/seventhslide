#include "session_remote_bridge.hpp"

#include "session_remote_bridge_internal.hpp"

#include "bible_reference.hpp"
#include "freeform_library_controller.hpp"
#include "library_controller.hpp"
#include "library_models.hpp"
#include "line_map_model.hpp"
#include "live_controller.hpp"
#include "live_library_controller.hpp"
#include "media_controller.hpp"
#include "media_thumb_provider.hpp"
#include "output_list_model.hpp"
#include "output_preview_controller.hpp"
#include "preview_job.hpp"
#include "qvariant_json.hpp"
#include "refusals.hpp"
#include "rundown_controller.hpp"
#include "section_controller.hpp"
#include "service_item_model.hpp"
#include "song_list_model.hpp"
#include "session_facade.hpp"
#include "stack_controller.hpp"
#include "side_view.hpp"
#include "web_library_controller.hpp"
#include "web_thumbs.hpp"
#include "glyphs.hpp"

#include <seventhslide/db/search_text.hpp>
#include <seventhslide/db/freeform_repository.hpp>
#include <seventhslide/db/bible_lookup.hpp>
#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/media_listing.hpp>
#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/db/service_repository.hpp>
#include <seventhslide/db/web_page_repository.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/output_library.hpp>
#include <seventhslide/model/stack.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/util/find.hpp>
#include <seventhslide/util/strings.hpp>

#include <QBuffer>
#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {

using remote::CommandResult;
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
remote::PendingThumb pending(PreviewJob job, bool photographic)
{
    if (job.image.isNull() && !job.still && !job.lay_out && !job.then) {
        return {};
    }
    return {[job = std::move(job), photographic] {
        return encode(finish_preview(job), photographic);
    }};
}

// What each model row sends, under its wire names. Listed, not taken from
// roleNames(): QML-only roles (the line map's cursor flags and styled text,
// the output list's screen fields) stay off the wire, and renaming a role for
// QML cannot change what a client receives.
constexpr WireField k_rundown_fields[] = {
    {"id", ServiceItemModel::ItemIdRole},
    {"title", ServiceItemModel::TitleRole},
    {"type", ServiceItemModel::ItemTypeRole},
    {"number", ServiceItemModel::DisplayNumberRole},
    {"live", ServiceItemModel::SelectedRole},
    {"cued", ServiceItemModel::CuedRole},
    {"stack", ServiceItemModel::StackIdRole},
    {"alsoPlay", ServiceItemModel::AlsoPlayIdsRole},
    {"filename", ServiceItemModel::ImageFileRole},
};
// Status only, of the outputs on. Screen assignment and open state are
// operator concerns, and configuration is out of scope here.
constexpr WireField k_output_fields[] = {
    {"id", OutputListModel::IdRole},
    {"name", OutputListModel::NameRole},
    {"blank", OutputListModel::IsBlankRole},
    {"frozen", OutputListModel::IsFrozenRole},
};

/// The rows of one page of a list: every match is counted for the total, and
/// only those in the window asked for are made.
class PageRows {
public:
    PageRows(int offset, int limit) : offset_(offset), limit_(limit) {}

    /// Count the next match; true when it is in the window, to be added.
    [[nodiscard]] bool take()
    {
        const std::int64_t at = total_++;
        return at >= offset_ && at < static_cast<std::int64_t>(offset_) + limit_;
    }

    void add(nlohmann::json row) { rows_.push_back(std::move(row)); }

    /// The window, with the total and the offset it starts at.
    [[nodiscard]] nlohmann::json page() &&
    {
        return {{"total", total_}, {"offset", offset_}, {"rows", std::move(rows_)}};
    }

private:
    int offset_;
    int limit_;
    int total_ = 0;
    nlohmann::json rows_ = nlohmann::json::array();
};

/// The media a library list ``kind`` lists; none for a list of anything else.
std::optional<db::MediaKind> listed_media(std::string_view kind)
{
    if (kind == "images") {
        return db::MediaKind::Image;
    }
    if (kind == "videos") {
        return db::MediaKind::Video;
    }
    if (kind == "audio") {
        return db::MediaKind::Audio;
    }
    return std::nullopt;
}

/// The table of the folders a library list ``kind`` is browsed by, ``media``
/// being the media it lists (``listed_media``); empty for a list with no
/// folders.
std::string_view folder_table(std::string_view kind, std::optional<db::MediaKind> media)
{
    if (media) {
        return db::media_tables(*media).folders;
    }
    if (kind == "freeform") {
        return "freeform_folders";
    }
    if (kind == "web-pages") {
        return "web_folders";
    }
    return {};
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
    return kind == model::ContentKind::Divider ? nlohmann::json()
                                               : or_null(std::string(model::to_string(kind)));
}

/// Line ``line``'s label, whole (the line model cuts a long one short, for
/// the console's narrow column); null for none.
nlohmann::json line_label(const session::PlayerController& player, int line)
{
    const auto& labels = player.all_line_labels();
    const auto at = static_cast<std::size_t>(line);
    return at < labels.size() ? or_null(labels[at]) : nlohmann::json();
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
    const bool listed = item && std::ranges::any_of(session.service_items(),
                                                    [&item](const model::ServiceItem& row) {
                                                        return row.item_id == item;
                                                    });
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
    , media_thumbs_(std::make_unique<MediaThumbProvider>(
          [&facade](const QString& subdir, const QString& filename) {
              return facade.media()->resolve_media_path(subdir, filename);
          },
          [&facade]() { return facade.open_library().media_root_any_thread(); }))
{
}

SessionRemoteBridge::~SessionRemoteBridge() = default;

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
    const TabLens lens(facade_.library_show().session(), shown_stack(view));
    return section_for(s);
}

nlohmann::json SessionRemoteBridge::section_for(Section s) const
{
    auto& show = facade_.library_show();
    const auto& stack = show.session().focused_stack();
    const auto* cued = stack.side(session::StackSide::Preview);
    switch (s) {
    case Section::Show: return section_show();
    case Section::Stacks: return section_stacks();
    case Section::Outputs: return section_outputs();
    case Section::Destinations: return section_destinations();
    case Section::Rundown: return section_rundown();
    case Section::AutoAdvance: return section_auto_advance();
    case Section::Mixer: return section_mixer();
    case Section::Program: return side_state(*show.program(), &stack.program);
    case Section::ProgramLines: return side_lines(*show.program(), &stack.program);
    case Section::ProgramImages: return side_images(&stack.program);
    case Section::Preview: return side_state(*show.preview(), cued);
    case Section::PreviewLines: return side_lines(*show.preview(), cued);
    case Section::PreviewImages: return side_images(cued);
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
    };
}

nlohmann::json SessionRemoteBridge::section_stacks() const
{
    const auto& session = facade_.library_show().session();
    nlohmann::json list = nlohmann::json::array();
    for (const auto& def : session.stack_defs()) {
        const auto* stack = session.find_stack(def.id);
        if (stack == nullptr) {
            continue;
        }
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
    return {{"primary", or_null(primary_output_id())},
            {"list", model_rows(*facade_.library_show().outputsOn(), k_output_fields)}};
}

nlohmann::json SessionRemoteBridge::section_rundown() const
{
    auto* rundown = facade_.library_show().rundown();
    // The model names rows by local id; the wire by uid.
    WireIds ids(facade_.open_library().database());
    nlohmann::json service;
    if (auto uid = ids.uid("services", rundown->service_id()); !uid.empty()) {
        service = {{"id", std::move(uid)}, {"name", rundown->name().toStdString()}};
    }
    nlohmann::json items = model_rows(*rundown->items(), k_rundown_fields);
    const auto null_if_empty = [](nlohmann::json& field) {
        if (field == "") {
            field = nullptr;
        }
    };
    const QVariantList playing = facade_.library_show().sections()->playingIds();
    for (auto& item : items) {
        const qint64 local_id = qi(item, "id");
        item["id"] = or_null(ids.uid(k_items, local_id));
        if (item["number"] == 0) {
            item["number"] = nullptr;
        }
        null_if_empty(item["stack"]);
        null_if_empty(item["filename"]);
        nlohmann::json also = nlohmann::json::array();
        for (const auto& id : item["alsoPlay"]) {
            const std::int64_t local = id.is_number_integer() ? id.get<std::int64_t>() : -1;
            if (auto uid = ids.uid(k_items, local); !uid.empty()) {
                also.push_back(std::move(uid));
            }
        }
        item["alsoPlay"] = std::move(also);
        item["section"] = nullptr;
        if (item["type"] == model::k_item_type_divider) {
            const QVariantMap kept = rundown->divider(local_id);
            item["section"] = {
                {"playing", playing.contains(QVariant::fromValue(local_id))},
                {"intervalSec", kept.value(QStringLiteral("advanceMs")).toInt() / 1000},
                {"loop", kept.value(QStringLiteral("loop")).toBool()},
            };
        }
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

nlohmann::json SessionRemoteBridge::side_state(SideView& side,
                                               const session::StackRuntime* st) const
{
    auto& show = facade_.library_show();
    nlohmann::json slides = nlohmann::json::object();
    if (st != nullptr) {
        for (const auto& oc : st->player().outputs()) {
            slides[oc.output_id] = oc.index;
        }
    }
    WireIds ids(facade_.open_library().database());
    const int lines = side.totalLines();
    nlohmann::json body = {
        // The stack a take or a Clear names, which may arrive before the
        // stacks section says what it holds.
        {"stack", show.session().focused_stack_id()},
        {"content", st != nullptr ? content_name(st->content_kind()) : nlohmann::json()},
        {"title", st != nullptr ? or_null(show.live()->title_of_stack(*st)) : nlohmann::json()},
        {"item", st != nullptr ? item_uid(show.session(), *st, ids) : nlohmann::json()},
        {"gallery", side.freeformGallery()},
        {"line", lines > 0 ? or_null(side.lineCursor()) : nlohmann::json()},
        {"lineCount", lines},
        // The build step on the slide: "step 2 of 3".
        {"step", side.currentStep()},
        {"stepCount", side.step_count()},
        {"slides", std::move(slides)},
        {"slideText", slide_text(side, st, 0)},
        {"nextSlideText", slide_text(side, st, 1)},
        {"filename", or_null(side.currentImageFilename())},
        {"playback", nullptr},
        {"web", nullptr},
        {"liveSource", nullptr},
        {"pictureRevision", nullptr},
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
    // Only a moving picture has one: on every side it would change with each
    // clock tick, and make a client fetch pictures that have not changed.
    if (side.videoMode()) {
        body["pictureRevision"] = show.preview_revision();
    } else if (side.webMode() || side.liveSourceMode()) {
        body["pictureRevision"] = source_frames_;
    }
    return body;
}

nlohmann::json SessionRemoteBridge::slide_text(const SideView& side,
                                               const session::StackRuntime* st,
                                               int ahead) const
{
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
            label = line_label(st->player(), line);
        }
        found = true;
        text += line_text(*side.lines(), line);
    }
    if (!found) {
        return nullptr;
    }
    return {{"text", std::move(text)}, {"label", std::move(label)}};
}

nlohmann::json SessionRemoteBridge::side_lines(const SideView& side,
                                               const session::StackRuntime* st) const
{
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
                             {"label", line_label(player, line)}});
            next.push_back(or_null(player.find_next_change_line(line, +1).value_or(-1)));
            previous.push_back(
                or_null(line > 0 ? player.find_next_change_line(line, -1).value_or(0) : -1));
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

nlohmann::json SessionRemoteBridge::side_images(const session::StackRuntime* st)
{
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
    WireIds ids(facade_.open_library().database());
    keys.service = ids.uid("services", show.rundown()->service_id());
    keys.rundown = session.service_items_revision();
    // Every stack, not only the one the console shows.
    for (const auto& def : session.stack_defs()) {
        const auto* stack = session.find_stack(def.id);
        if (stack == nullptr) {
            continue;
        }
        keys.stacks.push_back({.id = def.id,
                               .live = side_keys(&stack->program),
                               .cued = side_keys(stack->side(session::StackSide::Preview)),
                               .blank = session.stack_is_blank(def.id),
                               .frozen = session.stack_is_frozen(def.id)});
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
                 st.image_mode_active() ? nlohmann::json() : line_label(st.player(), line)}};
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
    case Event::ServiceOpened: {
        auto uid = ids.uid("services", show.rundown()->service_id());
        if (uid.empty()) {
            return {{"service", nullptr}, {"name", nullptr}};
        }
        return {{"service", std::move(uid)}, {"name", or_null(show.rundown()->name())}};
    }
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

/// Whether ``command`` works what one stack is showing: the ``stack`` it
/// names, else the client's tab.
bool works_a_stack(remote::Command command)
{
    using remote::Command;
    switch (command) {
    case Command::SlideNext:
    case Command::SlidePrevious:
    case Command::SlideGoTo:
    case Command::PlaybackPlay:
    case Command::PlaybackPause:
    case Command::PlaybackSeek:
    case Command::PlaybackRestart:
    case Command::WebPageBack:
    case Command::WebPageReload:
    case Command::RundownNext:
    case Command::RundownPrevious:
        return true;
    default:
        return false;
    }
}

/// Whether ``command`` sets a strip of the Audio Mixer.
bool works_a_strip(remote::Command command)
{
    using remote::Command;
    switch (command) {
    case Command::OutputSetGain:
    case Command::OutputMute:
    case Command::OutputListen:
    case Command::StackSetGain:
    case Command::StackMute:
    case Command::StackListen:
        return true;
    default:
        return false;
    }
}

/// Whether ``command`` turns an output, a destination or Live on or off.
bool sets_up_outputs(remote::Command command)
{
    using remote::Command;
    return command == Command::ShowSetLive || command == Command::OutputSetOn
           || command == Command::DestinationSetOn;
}

} // namespace

CommandResult SessionRemoteBridge::invoke(remote::Command command,
                                          const nlohmann::json& a,
                                          remote::View& view)
{
    const std::string named = qs(a, "stack").toStdString();
    if (sent(a, "stack") && facade_.library_show().session().find_stack(named) == nullptr) {
        return refused(refusal::stack_gone());
    }
    // Picking a tab changes only the client's own.
    if (command == remote::Command::TabSelect) {
        view.stack = named;
        return CommandResult::good();
    }
    // A strip of the Audio Mixer is on no tab: its level moves under a finger,
    // and working a tab refreshes the console's.
    if (works_a_strip(command)) {
        return invoke_mixer_command(command, a);
    }
    // Nor are the outputs and where they go.
    if (sets_up_outputs(command)) {
        return invoke_setup_command(command, a);
    }
    CommandResult result = CommandResult::good();
    // Another stack named: work that one, and leave the client's tab.
    if (!named.empty() && works_a_stack(command)) {
        std::string stack = named;
        facade_.library_show().run_in_view(stack, [&] { result = invoke_command(command, a); });
        return result;
    }
    // Everything else runs against the client's tab and leaves the console's
    // focus, and every other client's tab, where it was. Content sent to
    // another stack takes this client's tab with it.
    std::string stack = shown_stack(view);
    facade_.library_show().run_in_view(stack, [&] { result = invoke_command(command, a); });
    view.stack = std::move(stack);
    return result;
}

CommandResult SessionRemoteBridge::invoke_command(remote::Command command, const nlohmann::json& a)
{
    using remote::Command;
    // A client works the library show alone: what it plays goes live there,
    // whatever the console shows.
    auto& show = facade_.library_show();
    const auto& session = show.session();
    auto* live = show.live();
    auto* stacks = show.stacks();
    WireIds ids(facade_.open_library().database());
    const QString stack = qs(a, "stack");
    const std::string stack_id = stack.toStdString();
    // The side named (the protocol checked the name): of the stack worked,
    // for a command that moves or plays what is on it.
    const bool cued = qs(a, "side") == QLatin1String("preview");
    // What is played goes past its stack's Preview.
    const bool at_once = qb(a, "live");
    SideView* side = cued ? show.preview() : show.program();
    if (cued && works_a_stack(command) && !session.focused_stack().preview) {
        return refused(refusal::no_preview());
    }

    switch (command) {
    // Moving through what is showing.
    // Running off either end does nothing, quietly, as on the console: a
    // client must not complain at the end of every song. (The web remote
    // predicts from the same per-line targets the server moves by, see
    // side_lines, so it never waits on a move that did not happen.)
    case Command::SlideNext:
        (void)side->nextSlide();
        return CommandResult::good();
    case Command::SlidePrevious:
        (void)side->prevSlide();
        return CommandResult::good();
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
    case Command::PlaybackPlay:
        return from_bool(side->mediaPlay(), tr("No video or sound is playing."));
    case Command::PlaybackPause:
        return from_bool(side->mediaPause(), tr("No video or sound is playing."));
    case Command::PlaybackSeek:
        return from_bool(side->mediaSeek(qd(a, "positionSec")),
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

    // One output
    case Command::OutputBlank:
    case Command::OutputFreeze: {
        const QString output = qs(a, "output");
        const std::string output_id = output.toStdString();
        if (model::find_output_by_id(session.outputs(), output_id) == nullptr) {
            return refused(refusal::output_gone());
        }
        if (command == Command::OutputBlank) {
            return from_bool(!to_toggle(a, session.output_is_blank(output_id))
                                 || live->toggleOutputBlank(output),
                             refusal::output_gone());
        }
        return from_bool(!to_toggle(a, session.output_is_frozen(output_id))
                             || live->toggleOutputFreeze(output),
                         refusal::output_gone());
    }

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
    case Command::OutputSetGain:
    case Command::OutputMute:
    case Command::OutputListen:
    case Command::StackSetGain:
    case Command::StackMute:
    case Command::StackListen:
    case Command::ShowSetLive:
    case Command::OutputSetOn:
    case Command::DestinationSetOn:
        break;

    // Library: play only, never change. Each lands where the console would
    // send it, unless it names a stack: cued, on a stack with a Preview.
    case Command::SongPlay:
        return from_bool(live->playSong(id_arg(ids, a, "song", "songs"), at_once, stack),
                         refusal::song_gone());
    case Command::BiblePlay:
        return from_bool(live->play_bible_ref(id_arg(ids, a, "bible", "bibles"), qs(a, "book"),
                                              arg_int(a, "chapter"), arg_int(a, "verseStart"),
                                              arg_int(a, "verseEnd"),
                                              at_once ? session::Land::Live : session::Land::Cue,
                                              stack_id),
                         refusal::passage_not_found());
    case Command::FreeformPlay:
        return from_bool(
            live->playFreeform(id_arg(ids, a, "freeform", "freeform_items"), at_once, stack),
            refusal::freeform_gone());
    case Command::ImagePlay:
        return from_bool(in_library(facade_, db::MediaKind::Image, a)
                             && live->playImage(qs(a, "filename"), at_once, stack),
                         refusal::media_file_gone());
    case Command::ImageFolderPlay:
        return from_bool(live->playImageFolder(id_arg(ids, a, "folder", "image_folders"),
                                               arg_int(a, "line", 0), at_once, stack),
                         refusal::folder_gone());
    case Command::VideoPlay:
        return from_bool(in_library(facade_, db::MediaKind::Video, a)
                             && live->playVideo(qs(a, "filename"), qb(a, "loop"), at_once, stack),
                         refusal::media_file_gone());
    case Command::AudioPlay:
        return from_bool(in_library(facade_, db::MediaKind::Audio, a)
                             && live->playAudio(qs(a, "filename"), qb(a, "loop"), at_once, stack),
                         refusal::media_file_gone());
    case Command::WebPagePlay:
        return from_bool(live->playWebPage(id_arg(ids, a, "page", "web_pages"), at_once, stack),
                         refusal::web_page_gone());
    case Command::LiveSourcePlay: {
        const auto source = source_arg(a);
        return from_bool(source && live->playLiveSource(source->kind, source->name, at_once, stack),
                         tr("That live source is no longer there."));
    }
    case Command::BibleResolve: {
        const std::int64_t bible_id = id_arg(ids, a, "bible", "bibles");
        if (bible_id < 0 || !facade_.bible_repo()) {
            return refused(refusal::no_bible_chosen());
        }
        // Stateless: a client resolving a passage must not move the
        // operator's own bible browse selection on the console.
        return resolve_bible_ref(*facade_.bible_repo(), bible_id, qs(a, "bible").toStdString(),
                                 qs(a, "reference"));
    }
    case Command::BibleSuggestBooks: {
        const std::int64_t bible_id = id_arg(ids, a, "bible", "bibles");
        if (bible_id < 0 || !facade_.bible_repo()) {
            return refused(refusal::no_bible_chosen());
        }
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
    case Command::RundownLink:
    case Command::RundownUnlink:
        return invoke_service_command(command, a);
    }
    return refused(tr("SeventhSlide does not know that command."));
}

std::string SessionRemoteBridge::glyph_sprite() const
{
    return glyphs::sprite().toStdString();
}

// ----------------------------------------------------------------- library --

std::optional<nlohmann::json> SessionRemoteBridge::library_page(
    const remote::LibraryQuery& q) const
{
    PageRows rows(q.offset, q.limit);
    // The rule every library search here follows (db::SearchQuery).
    const db::SearchQuery search(std::string_view(q.query));
    WireIds ids(facade_.open_library().database());
    const auto media = listed_media(q.kind);
    const std::string_view folders = folder_table(q.kind, media);
    const auto item_row = [](nlohmann::json row) {
        row["type"] = "item";
        return row;
    };
    const auto folder_row = [&ids, folders](std::int64_t id, const std::string& name) {
        return nlohmann::json{
            {"type", "folder"}, {"id", ids.uid(folders, id)}, {"name", name}};
    };
    // The folder listed: none for the top level. One that is not here lists
    // nothing.
    std::optional<std::int64_t> parent;
    if (!folders.empty() && !q.folder.empty()) {
        const std::int64_t id = ids.id(folders, q.folder);
        if (id < 0) {
            return std::move(rows).page();
        }
        parent = id;
    }

    // The Bible whose books, chapters or verses are listed; one that is not
    // here lists nothing.
    auto* bibles = facade_.bible_repo();
    const std::int64_t bible = bibles != nullptr ? ids.id("bibles", q.bible) : -1;

    if (q.kind == "songs") {
        // The console's own search: title, authors, songbooks, topics, key
        // and lyrics, ranked as its list ranks them; a song found by its
        // lyrics names the line.
        const QString query = QString::fromStdString(q.query);
        for (const auto& song : facade_.library()->songs()->search(query)) {
            if (!rows.take()) {
                continue;
            }
            rows.add(item_row({{"id", ids.uid("songs", song.id)},
                               {"title", song.title.toStdString()},
                               {"authors", or_null(song.authors)},
                               {"matchedLine", or_null(song.matched_line)}}));
        }
    } else if (q.kind == "freeform") {
        if (auto* repo = facade_.freeform_repo()) {
            for (const auto& folder : repo->folders().children(parent)) {
                if (folder.id && search.matches(std::string_view(folder.name)) && rows.take()) {
                    rows.add(folder_row(*folder.id, folder.name));
                }
            }
            // The browser rows: a name needs no document.
            for (const auto& item : repo->list_browser_rows(parent)) {
                if (search.matches(std::string_view(item.name)) && rows.take()) {
                    rows.add(item_row(
                        {{"id", ids.uid("freeform_items", item.id)}, {"name", item.name}}));
                }
            }
        }
    } else if (q.kind == "bibles") {
        if (bibles != nullptr) {
            for (const auto& row : bibles->list_all()) {
                // A Bible switched off in Settings is not offered anywhere.
                if (row.id && row.enabled && search.matches(std::string_view(row.name))
                    && rows.take()) {
                    rows.add(item_row({{"id", ids.uid("bibles", row.id)}, {"name", row.name}}));
                }
            }
        }
    } else if (q.kind == "bible-books") {
        if (bible >= 0) {
            for (const auto& book : bibles->list_books(bible)) {
                if (search.matches(std::string_view(book)) && rows.take()) {
                    rows.add(item_row({{"book", book}}));
                }
            }
        }
    } else if (q.kind == "bible-chapters") {
        if (bible >= 0) {
            for (const int chapter : bibles->list_chapters(bible, q.book)) {
                if (rows.take()) {
                    rows.add(item_row({{"chapter", chapter}}));
                }
            }
        }
    } else if (q.kind == "bible-verses") {
        if (bible >= 0 && q.chapter > 0) {
            for (const auto& verse : bibles->get_chapter(bible, q.book, q.chapter)) {
                if (rows.take()) {
                    rows.add(item_row({{"verse", verse.verse_num}, {"text", verse.text}}));
                }
            }
        }
    } else if (media) {
        if (auto* repo = facade_.media_repo()) {
            // Same listing the console browser shows, so the two never drift.
            const auto listing = db::list_media(*repo, *media, parent, q.query);
            for (const auto& folder : listing.folders) {
                if (folder.id && rows.take()) {
                    rows.add(folder_row(*folder.id, folder.name));
                }
            }
            for (const auto& file : listing.files) {
                if (rows.take()) {
                    rows.add(item_row({{"filename", file.filename}, {"title", file.title}}));
                }
            }
        }
    } else if (q.kind == "web-pages") {
        auto* web = facade_.webLibrary();
        if (auto* repo = web->repo()) {
            for (const auto& folder : repo->folders().children(parent)) {
                if (folder.id && search.matches(std::string_view(folder.name)) && rows.take()) {
                    rows.add(folder_row(*folder.id, folder.name));
                }
            }
            for (const auto& page : repo->list_items_in_folder(parent)) {
                if (page.id && search.matches(std::string_view(page.name)) && rows.take()) {
                    // The still is named by its look, so it is asked for again
                    // exactly when the page changes.
                    rows.add(item_row({{"id", ids.uid("web_pages", page.id)},
                                       {"name", page.name},
                                       {"url", page.url},
                                       {"revision", WebThumbs::key_of(page)}}));
                }
            }
        }
    } else if (q.kind == "live-sources") {
        auto* live = facade_.liveLibrary();
        // Read again while a client shows them; looked for until then.
        live->keep_searching_for(k_live_lease);
        const auto thumbs = live->thumbnails_revision();
        for (const QVariant& entry : live->sources()) {
            const QVariantMap source = entry.toMap();
            const auto said = [&source](const char* key) {
                return source.value(QLatin1String(key)).toString();
            };
            if (!search.matches(std::string_view(said("name").toStdString())) || !rows.take()) {
                continue;
            }
            rows.add(item_row({{"id", said("key").toStdString()},
                               {"kind", said("kind").toStdString()},
                               {"kindLabel", said("kindLabel").toStdString()},
                               {"name", said("name").toStdString()},
                               {"detail", or_null(said("detail"))},
                               {"signal", or_null(said("signal"))},
                               {"live", source.value(QStringLiteral("live")).toBool()},
                               {"url", or_null(said("url"))},
                               {"revision", thumbs}}));
        }
    } else if (q.kind == "services") {
        if (auto* repo = facade_.service_repo()) {
            const std::string tag = util::trim(q.tag);
            const std::int64_t open_id = facade_.library_show().rundown()->serviceId();
            for (const auto& service : repo->list_services()) {
                const auto tagged = [&service](const auto& is) {
                    return std::ranges::any_of(service.tags, is);
                };
                if (!service.id
                    || (!tag.empty()
                        && !tagged([&tag](const std::string& t) { return util::iequals(t, tag); }))
                    || (!search.matches(std::string_view(service.name))
                        && !tagged([&search](const std::string& t) {
                               return search.matches(std::string_view(t));
                           }))
                    || !rows.take()) {
                    continue;
                }
                rows.add(item_row({{"id", ids.uid("services", service.id)},
                                   {"name", service.name},
                                   {"serviceAt", or_null(service.service_at)},
                                   {"createdAt", or_null(service.created_at)},
                                   {"tags", service.tags},
                                   {"open", open_id >= 0 && *service.id == open_id}}));
            }
        }
    } else if (q.kind == "service-tags") {
        if (auto* repo = facade_.service_repo()) {
            for (const auto& tag : model::service_tag_counts(repo->list_services())) {
                if (search.matches(std::string_view(tag.name)) && rows.take()) {
                    rows.add(item_row({{"name", tag.name}, {"count", tag.count}}));
                }
            }
        }
    } else {
        return std::nullopt;
    }

    return std::move(rows).page();
}

// -------------------------------------------------------------- thumbnails --

remote::PendingThumb SessionRemoteBridge::thumb(const remote::ThumbRequest& r) const
{
    if (r.kind == "output") {
        const QString output_id =
            QString::fromStdString(r.name.empty() ? primary_output_id() : r.name);
        // Take the aspect from the output's own canvas rather than assuming 16:9.
        int height = r.width * 9 / 16;
        if (const auto* oc =
                model::find_output_by_id(facade_.library_show().session().outputs(), output_id.toStdString());
            oc != nullptr && oc->canvas_width > 0) {
            height = r.width * oc->canvas_height / oc->canvas_width;
        }
        // A slide is one of its stack's deck: the stack the request names,
        // else the console's; and of its Program's, unless it names the
        // Preview, whose picture without a slide is its current slide's.
        const bool named = !r.stack.empty() && facade_.library_show().session().find_stack(r.stack) != nullptr;
        const TabLens lens(facade_.library_show().session(), named ? r.stack : std::string());
        const auto side =
            r.side == "preview" ? session::StackSide::Preview : session::StackSide::Program;
        int slide = r.slide_index;
        if (side == session::StackSide::Preview && slide < 0) {
            // Its current slide on that output: lines share slides, each
            // output its own way.
            const auto* cued = facade_.library_show().session().focused_stack().side(side);
            const auto* nav = cued != nullptr ? cued->player().find_output(output_id.toStdString())
                                              : nullptr;
            slide = nav != nullptr ? nav->index : 0;
        }
        return pending(facade_.library_show().outputPreviews()->prepare_output_preview(
                           output_id, QSize(r.width, height), slide, side),
                       /*photographic=*/false);
    }

    if (r.kind == "media") {
        const QString id = QString::fromStdString(r.sub) + QLatin1Char('/')
            + QString::fromUtf8(QUrl::toPercentEncoding(QString::fromStdString(r.name)));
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
        if (id < 0) {
            return {};
        }
        return pending(
            facade_.freeformLibrary()->prepare_library_thumb(id, QSize(r.width, r.width)),
            /*photographic=*/false);
    }

    if (r.kind == "web-page") {
        auto* web = facade_.webLibrary();
        auto* repo = web->repo();
        const std::int64_t id =
            WireIds(facade_.open_library().database()).id("web_pages", r.name);
        const auto page = repo != nullptr && id >= 0 ? repo->get_item(id) : std::nullopt;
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
        const QImage still = facade_.liveLibrary()->thumbnail(QString::fromStdString(r.name));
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
