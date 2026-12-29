#pragma once

// One side of a Stack: its content and line cursor. Session owns a Stack per
// defined stack (its Program, and a Preview when it has one), composites the
// Programs per output, and applies blank / freeze on top.

#include "seventhslide/build/sections.hpp"
#include "seventhslide/build/slide_builder.hpp"
#include "seventhslide/freeform/document.hpp"
#include "seventhslide/layout/text_measurer.hpp"
#include "seventhslide/media/media_player.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/output_config.hpp"
#include "seventhslide/scene/scene_builder.hpp"
#include "seventhslide/scene/scene_frame.hpp"
#include "seventhslide/session/auto_advance.hpp"
#include "seventhslide/session/player_controller.hpp"
#include "seventhslide/theme/theme_resolver.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::session {

struct LiveFreeformContent {
    std::string name;
    freeform::Document document;
    /// Library item this was played from. Empty for a rundown row, which
    /// carries its own snapshot of the document and is not tied to the library.
    std::optional<std::int64_t> library_id;
};

/// A Freeform rundown row read as it plays and as a package carries it.
struct FreeformRow {
    /// The row's ``name``, or ``model::k_untitled_freeform_name`` when it has
    /// none (nothing left once its markup is stripped).
    std::string name;
    /// The row's ``document``, a document with no decks when it holds none,
    /// named as the row is unless it has a name of its own. Nullopt when the
    /// document does not load.
    std::optional<freeform::Document> document;
};

/// ``item``, a Freeform row, as ``FreeformRow`` reads it.
[[nodiscard]] FreeformRow freeform_row(const model::ServiceItem& item);

struct LiveMediaContent {
    model::ContentKind kind = model::ContentKind::Empty;
    nlohmann::json data = nlohmann::json::object();
};

/// The images a stack steps through: a library folder's, or one alone.
struct ImagePlaylist {
    std::vector<std::string> images;
    int index = 0;

    [[nodiscard]] int count() const noexcept { return static_cast<int>(images.size()); }
    [[nodiscard]] bool empty() const noexcept { return images.empty(); }
};

/// A stack's video or audio file, and how far it has played.
struct MediaPlayback {
    /// Which piece of content this is: new with each video or audio item
    /// loaded, unique across every runtime, and kept while the item stays (a
    /// refresh of it, an edit of its service row). The session asks for its
    /// player by it, and the app files an audio item's player under it. 0
    /// with no file: such an item gets no player.
    std::uint64_t instance = 0;
    std::string filename;
    std::string title;
    bool loop = false;
    bool autoplay_intent = true;
    bool is_playing = false;
    double position_sec = 0.0;
    /// Its length as its player last said; 0 until one has.
    double duration_sec = 0.0;

    [[nodiscard]] bool empty() const noexcept { return filename.empty(); }
};

/// Something each output has its own of, by output id.
template <class T>
using ByOutput = std::map<std::string, T, std::less<>>;

struct StackBuildContext {
    layout::ITextMeasurer& measurer;
    /// The outputs on (``Session::outputs_on``): the only ones built.
    const std::vector<model::OutputConfig>& outputs;
    const std::vector<std::string>& theme_priority;
    const std::string& ccli_licence_number;
    const std::string& organization_name;
    /// The open service's theme picks (none when no service is open).
    const theme::OutputThemeMap& service_themes;
    /// The stage message up (``Session::message``), for the frames that play
    /// (``StackRuntime::scene_frames``) and not a slide's picture
    /// (``scene_frame_at``).
    std::string_view message = {};
    /// The linked words read (``SceneExtras::linked``), for the same frames.
    std::shared_ptr<const canvas::LinkedWords> linked = {};
};

/// The frames ``scene_frames`` built, and what they were built from.
/// One per runtime, used on the session's thread only.
struct FrameCache {
    /// What every output's frame is built from. Content of another kind is
    /// always another build, so the scene mode needs no field here.
    std::uint64_t build_id = 0;
    const layout::ITextMeasurer* measurer = nullptr;
    std::uint64_t measurer_revision = 0;
    scene::SceneExtras extras;
    /// The canvas and the place in the content one output's frame is for.
    struct Place {
        int canvas_width = 0;
        int canvas_height = 0;
        int slide_index = 0;
        int line_index = 0;
        int step = 0;
        bool animate_step = false;
        bool within_slide = false;
        std::optional<model::Transition> transition;

        [[nodiscard]] bool operator==(const Place&) const = default;
    };
    struct Entry {
        Place place;
        scene::SceneFrame frame;
    };
    ByOutput<Entry> entries;
};

class StackRuntime {
public:
    std::string id;

    [[nodiscard]] bool occupied() const noexcept;
    [[nodiscard]] model::ContentKind content_kind() const noexcept { return kind_; }
    [[nodiscard]] bool has_build() const noexcept { return build_id_ != 0; }
    /// Changes with every build. Unique across stacks, so it can key cached
    /// pictures of built slides. The scene extras that an image folder's place
    /// and a Bible's chrome write do not change it.
    [[nodiscard]] std::uint64_t build_id() const noexcept { return build_id_; }
    /// Names the content this runtime holds: new each time content is built
    /// from the start here (sent, sent again, cleared), kept by a refresh and
    /// by moving within it, and unique across runtimes, so a take, which swaps
    /// two runtimes, moves it with the content. 0 before anything was built.
    [[nodiscard]] std::uint64_t arrival() const noexcept { return arrival_; }

    [[nodiscard]] const PlayerController& player() const noexcept { return player_; }
    [[nodiscard]] PlayerController& player() noexcept { return player_; }
    [[nodiscard]] const build::SlideBuildResult& last_build() const noexcept { return last_build_; }
    [[nodiscard]] const scene::SceneExtras& scene_extras() const noexcept { return scene_extras_; }

    [[nodiscard]] const model::Song& song() const noexcept { return song_; }
    [[nodiscard]] const model::BiblePassage& bible() const noexcept { return bible_; }
    [[nodiscard]] const LiveFreeformContent& freeform() const noexcept { return freeform_; }
    [[nodiscard]] const LiveMediaContent& media() const noexcept { return media_; }
    [[nodiscard]] const ImagePlaylist& image_playlist() const noexcept { return image_playlist_; }
    /// The video or audio file live here; empty for anything else.
    [[nodiscard]] const MediaPlayback& playback() const noexcept { return playback_; }
    /// What this runtime's video or audio is played by is filed under
    /// (``MediaPlayback::instance``); 0 with none.
    [[nodiscard]] std::uint64_t media_instance() const noexcept { return playback_.instance; }

    /// The player this runtime's video or audio plays on, handed out by
    /// Session; null when it has none (no file, or not video or audio).
    void set_media_player(media::IMediaPlayer* player) noexcept { media_player_ = player; }
    [[nodiscard]] media::IMediaPlayer* media_player() const noexcept { return media_player_; }

    void play_song(model::Song song, const StackBuildContext& ctx);
    void play_bible(model::BiblePassage bible, const StackBuildContext& ctx);
    void play_freeform(LiveFreeformContent content, const StackBuildContext& ctx);
    /// Swap in a newer version of the library Freeform this stack is showing,
    /// keeping the stack's place. No-op (false) unless the stack is showing
    /// library item ``content.library_id``.
    bool refresh_freeform(LiveFreeformContent content, const StackBuildContext& ctx);
    void play_media(LiveMediaContent media, const StackBuildContext& ctx);
    void apply_live_from_service_item(const model::ServiceItem& item,
                                      const StackBuildContext& ctx);
    /// Re-read ``item``, the rundown item this stack is already showing (the
    /// one ``service_item_id()`` names), after an edit, without restarting it:
    /// the line cursor, image index and video or audio playback carry over. A
    /// row made another kind of item loads anew instead, as it would be sent:
    /// true then.
    bool refresh_from_service_item(const model::ServiceItem& item,
                                   const StackBuildContext& ctx);
    /// Rundown item this stack is showing, or nullopt for library / ad-hoc content.
    [[nodiscard]] std::optional<std::int64_t> service_item_id() const noexcept { return service_item_id_; }
    void clear(const StackBuildContext& ctx);
    /// Build the current content from scratch; the line cursor starts at 0.
    void rebuild(const StackBuildContext& ctx);
    /// Build the current content again after outputs, themes or settings
    /// changed, keeping the line cursor (clamped to the new line count).
    void refresh(const StackBuildContext& ctx);

    [[nodiscard]] bool image_mode_active() const noexcept { return kind_ == model::ContentKind::Image; }
    /// A video is live: there is a picture to preview.
    [[nodiscard]] bool video_mode_active() const noexcept { return kind_ == model::ContentKind::Video; }
    /// Audio is live: sound only.
    [[nodiscard]] bool audio_mode_active() const noexcept { return kind_ == model::ContentKind::Audio; }
    /// Video or audio is live, so the transport below drives it.
    [[nodiscard]] bool has_transport() const noexcept;
    /// The live file is playing. Asks the player when it has the file, so a
    /// clip that reached its end reads as stopped.
    [[nodiscard]] bool is_playing() const noexcept;
    /// Where the live file stands, and its length, in seconds: the player's
    /// when it has the file, else what this runtime was last told or read
    /// (a Preview whose player still plays out after a take). 0 when unknown.
    [[nodiscard]] double media_position_sec() const noexcept;
    [[nodiscard]] double media_duration_sec() const noexcept;
    /// A web page is live: its frames come from the app's renderer.
    [[nodiscard]] bool web_mode_active() const noexcept { return kind_ == model::ContentKind::Web; }
    /// A live source (a camera) is live: its frames come from its receiver.
    [[nodiscard]] bool live_source_active() const noexcept { return kind_ == model::ContentKind::Live; }
    [[nodiscard]] bool bible_mode_active() const noexcept { return kind_ == model::ContentKind::Bible; }
    [[nodiscard]] bool freeform_mode_active() const noexcept { return kind_ == model::ContentKind::Freeform; }

    [[nodiscard]] bool set_image_index(int index);
    [[nodiscard]] bool next_slide();
    [[nodiscard]] bool prev_slide();
    [[nodiscard]] bool jump_to_line(int line_index);
    /// ``line_index`` at build step ``step``, shown as built.
    [[nodiscard]] bool jump_to_step(int line_index, int step);
    /// ``build::find_section`` from the current line. False when there is none.
    [[nodiscard]] bool jump_to_section(std::string_view code, build::Repeat repeat);
    /// The next section, or with a negative ``direction`` the one before
    /// (``build::adjacent_section``). False at either end.
    [[nodiscard]] bool step_section(int direction);

    /// Mark its video or audio as not playing. Its player is not told: the
    /// app's next sync holds it to match.
    void hold_media() noexcept { playback_.is_playing = false; }

    // --- Transport for the side's video or audio. False when there is none. ---
    [[nodiscard]] bool media_play();
    [[nodiscard]] bool media_pause();
    [[nodiscard]] bool media_seek(double position_sec);
    [[nodiscard]] bool media_restart();
    /// Seek ``by_sec`` from where it stands, back when below 0: no further than
    /// its start, or its end once its length is known.
    [[nodiscard]] bool media_skip(double by_sec);
    /// Its video or audio played to its end and stopped there (never while
    /// it loops). False with none, or before it has a player.
    [[nodiscard]] bool media_ended() const;
    /// Read the player's position and state back into ``playback()``.
    void sync_playback();

    /// What this stack's content looks like on every output at the current
    /// line, or only on the output with id ``only_output_id`` when given.
    /// Empty before the first build. Each output's frame is built once for
    /// what it is built from, and kept until that changes.
    [[nodiscard]] std::vector<scene::SceneFrame> scene_frames(
        const StackBuildContext& ctx,
        std::string_view only_output_id = {}) const;
    /// How each output's frame of ``scene_frames`` comes in, without building
    /// the frames. Empty before the first build.
    [[nodiscard]] ByOutput<scene::FrameTiming> change_timing(const StackBuildContext& ctx) const;
    /// The video objects its slides show now, on every output, the
    /// same clip shown twice listed once. Empty before the first build.
    [[nodiscard]] std::vector<scene::SceneObjectVideo> object_videos() const;
    /// The same for one output at ``slide_index`` rather than the current line,
    /// fully built (a slide's picture), whatever step the live one is on.
    [[nodiscard]] std::optional<scene::SceneFrame> scene_frame_at(
        const StackBuildContext& ctx,
        std::string_view output_id,
        int slide_index) const;

private:
    /// What the item playing has for its theme's tokens, into ``scene_extras_``.
    void sync_values(const StackBuildContext& ctx);
    [[nodiscard]] theme::ThemeSelection theme_selection(const StackBuildContext& ctx) const;
    [[nodiscard]] build::SlideBuildInput make_build_input(const StackBuildContext& ctx) const;
    [[nodiscard]] media::IMediaPlayer* loaded_player() const noexcept
    {
        return media_player_ != nullptr && media_player_->has_media() ? media_player_ : nullptr;
    }
    /// Load what ``kind_`` plays from ``media_``. ``replaced`` is what
    /// ``reset_live_blobs`` let go.
    void engage_loaded_media(const std::optional<scene::SceneWebMedia>& replaced);
    void load_image_playlist_from_media();
    void sync_image_scene_extras();
    void load_playback_from_media();
    void sync_video_scene_extras();
    void load_web_from_media(const std::optional<scene::SceneWebMedia>& replaced);
    void load_live_from_media();
    /// Let go of the content shown. Returns the page it showed, if any.
    std::optional<scene::SceneWebMedia> reset_live_blobs();
    /// Copy a rundown item's content into the live blobs (no build).
    void load_service_item_content(const model::ServiceItem& item);
    void build(const StackBuildContext& ctx, bool keep_position);

    model::ContentKind kind_ = model::ContentKind::Empty;
    bool from_service_ = false;
    std::optional<std::int64_t> service_item_id_;

    /// The song live on this stack: a library song (``id`` set) or a rundown
    /// row's snapshot of one.
    model::Song song_;
    model::BiblePassage bible_;
    LiveFreeformContent freeform_;
    LiveMediaContent media_;
    ImagePlaylist image_playlist_;
    /// Holds a file only while the content is video or audio.
    MediaPlayback playback_;
    media::IMediaPlayer* media_player_ = nullptr;

    PlayerController player_;
    build::SlideBuildResult last_build_;
    std::uint64_t build_id_ = 0;
    std::uint64_t arrival_ = 0;
    scene::SceneExtras scene_extras_;

    mutable FrameCache frame_cache_;
};

/// A stack's two sides: what it shows live, and what is cued beside it.
enum class StackSide {
    Program,
    Preview,
};

/// One side of one stack, by the stack's id.
struct Slot {
    std::string stack_id;
    StackSide side = StackSide::Program;
};

/// One stack's blank / freeze. While frozen, ``held`` is the frame it keeps
/// showing on each output; an output with none had nothing from this stack
/// when it froze, and still has nothing.
struct StackDisplay {
    bool blank = false;
    /// The Preview's blank, which swaps with ``blank`` at the take.
    bool preview_blank = false;
    bool frozen = false;
    ByOutput<scene::SceneFrame> held;
};

/**
 * One stack: what it shows live (``program``) and, when Preview is on for it,
 * what is cued beside it (``preview``). Both sides carry the stack's id; a
 * runtime does not know which side it is on.
 */
struct Stack {
    StackRuntime program;
    std::optional<StackRuntime> preview;
    /// The service row ``program`` shows, by item id; none for other content,
    /// a row sent here off its plan, or one since taken out of the service.
    std::optional<std::int64_t> service_item;
    StackDisplay display;
    AutoAdvanceState auto_advance;

    [[nodiscard]] const std::string& id() const noexcept { return program.id; }
    /// Something is live on it, or cued: a stack the operator is working.
    [[nodiscard]] bool holds_content() const noexcept
    {
        return program.occupied() || (preview && preview->occupied());
    }
    /// ``side``'s runtime; null for a Preview the stack does not have.
    [[nodiscard]] const StackRuntime* side(StackSide side) const noexcept
    {
        if (side == StackSide::Program) {
            return &program;
        }
        return preview ? &*preview : nullptr;
    }
    [[nodiscard]] StackRuntime* side(StackSide side) noexcept
    {
        return const_cast<StackRuntime*>(std::as_const(*this).side(side));
    }
};

/// What a stack asks ``scene::build_scene_frame`` for ``rt``: its output's
/// canvas from ``outputs`` (fallback: the reference canvas) and the place
/// ``player`` is at on it.
[[nodiscard]] scene::SceneFrameRequest frame_request(const build::OutputRuntime& rt,
                                                     const std::vector<model::OutputConfig>& outputs,
                                                     const PlayerController& player,
                                                     const scene::SceneExtras& extras,
                                                     scene::SceneMode mode,
                                                     layout::ITextMeasurer* measurer);

} // namespace seventhslide::session
