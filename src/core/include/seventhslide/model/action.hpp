#pragma once

// A rundown row's actions: what else happens as it is played. Each plays
// another row of the same service (a divider: the section under it), clears a
// stack, works a timer or the video or audio on a stack, blanks or freezes what
// outputs show, sends the stage message, sets a level or mute of the Audio
// Mixer, or turns a stack or a content type on or off on an output.
//
// A divider's run as its section starts: its header is used, it is played, or an
// item in it goes live after another section's (Session::section).

#include "seventhslide/media/audio_levels.hpp"
#include "seventhslide/model/content.hpp"
#include "seventhslide/model/timer.hpp"
#include "seventhslide/util/enum_names.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace seventhslide::model {

struct PlayAction {
    std::int64_t item_id = 0;

    [[nodiscard]] bool operator==(const PlayAction&) const = default;
};

struct ClearAction {
    std::string stack_id;

    [[nodiscard]] bool operator==(const ClearAction&) const = default;
};

enum class TimerWork : std::uint8_t { Start, Pause, Reset };

/// What an action that works a timer is called where one is stored.
inline constexpr util::Named<TimerWork> k_timer_works[] = {
    {TimerWork::Start, "start_timer"},
    {TimerWork::Pause, "pause_timer"},
    {TimerWork::Reset, "reset_timer"},
};

struct TimerAction {
    TimerWork work = TimerWork::Start;
    /// ``Timer::uid``: the same on every computer, and kept by a rename.
    std::string timer_uid;

    [[nodiscard]] bool operator==(const TimerAction&) const = default;
};

enum class Display : std::uint8_t { Blank, Freeze };

/// What an action that blanks or freezes is called where one is stored.
inline constexpr util::Named<Display> k_displays[] = {
    {Display::Blank, "blank"},
    {Display::Freeze, "freeze"},
};

/// Blanks or freezes, or lifts it.
struct DisplayAction {
    enum class Of : std::uint8_t {
        All,  ///< every output on that is not exempt
        Output,
        Stack,
    };

    Display what = Display::Blank;
    bool on = true;
    Of of = Of::All;
    /// The output's or the stack's; empty for all.
    std::string id;

    [[nodiscard]] bool operator==(const DisplayAction&) const = default;
};

/// Sends the stage message.
struct MessageAction {
    /// Empty takes down the one up.
    std::string text;

    [[nodiscard]] bool operator==(const MessageAction&) const = default;
};

/// The most characters a stage message has, as ``QString::size`` counts them.
inline constexpr int k_longest_message = 500;
/// Whether ``text`` is no longer than that, and one line as it is sent
/// (``QString::simplified``).
[[nodiscard]] bool message_fits(std::string_view text);

enum class MediaWork : std::uint8_t { Play, Pause, Restart, Seek, Skip };

/// What an action that works a stack's media is called where one is stored.
inline constexpr util::Named<MediaWork> k_media_works[] = {
    {MediaWork::Play, "play_media"},
    {MediaWork::Pause, "pause_media"},
    {MediaWork::Restart, "restart_media"},
    {MediaWork::Seek, "seek_media"},
    {MediaWork::Skip, "skip_media"},
};

/// Works the video or audio live on a stack.
struct MediaAction {
    MediaWork work = MediaWork::Play;
    std::string stack_id;
    /// Where Seek goes, or how far Skip does: below 0 goes back. 0 for the rest.
    int seconds = 0;

    [[nodiscard]] bool operator==(const MediaAction&) const = default;
};

/// The latest time an action goes to, and the farthest it skips: what fits in
/// 99:59:59.
inline constexpr int k_longest_seek_s = k_timer_max_length_s;
[[nodiscard]] constexpr bool takes_seconds(MediaWork work) noexcept
{
    return work == MediaWork::Seek || work == MediaWork::Skip;
}
/// Whether ``seconds`` is within that, for ``work``. A skip of 0 is none.
[[nodiscard]] constexpr bool seconds_fit(MediaWork work, int seconds) noexcept
{
    return work == MediaWork::Seek   ? seconds >= 0 && seconds <= k_longest_seek_s
           : work == MediaWork::Skip ? seconds != 0 && seconds >= -k_longest_seek_s && seconds <= k_longest_seek_s
                                     : seconds == 0;
}

/// Sets the level of a stack's or an output's strip in the Audio Mixer, or
/// mutes or unmutes it.
struct MixerAction {
    enum class Work : std::uint8_t { Level, Mute, Unmute };
    enum class Of : std::uint8_t { Stack, Output };

    Work work = Work::Level;
    Of of = Of::Stack;
    std::string id;
    /// Level's, ``level_fits``: ``media::k_fader_floor_db`` is silence. 0 for
    /// the rest.
    double gain_db = 0.0;

    [[nodiscard]] bool operator==(const MixerAction&) const = default;
};

/// Whether ``gain_db`` is a level an action can set. Infinity is not: JSON
/// has none.
[[nodiscard]] constexpr bool level_fits(double gain_db) noexcept
{
    return gain_db >= media::k_fader_floor_db && gain_db <= 0.0;
}

enum class OutputWork : std::uint8_t { ShowStack, HideStack, ShowContent, HideContent };

/// What an action that turns something on or off on an output is called where one
/// is stored.
inline constexpr util::Named<OutputWork> k_output_works[] = {
    {OutputWork::ShowStack, "show_stack"},
    {OutputWork::HideStack, "hide_stack"},
    {OutputWork::ShowContent, "show_content"},
    {OutputWork::HideContent, "hide_content"},
};

/// Turns a stack or a content type on or off on an output, for good, as the
/// output's settings do.
struct OutputAction {
    OutputWork work = OutputWork::ShowStack;
    /// The stack's id, or one of ``k_stack_type_keys``.
    std::string id;
    std::string output_id;

    [[nodiscard]] bool operator==(const OutputAction&) const = default;
};

[[nodiscard]] constexpr bool works_stack(OutputWork work) noexcept
{
    return work == OutputWork::ShowStack || work == OutputWork::HideStack;
}

struct Action : std::variant<PlayAction, ClearAction, TimerAction, DisplayAction, MessageAction, MediaAction,
                             MixerAction, OutputAction> {
    using variant::variant;

    /// A divider's: an item going live does not run it.
    bool header_only = false;

    [[nodiscard]] bool operator==(const Action&) const = default;
};

/// Whether ``action`` changes a setting, as the user would by hand: done before
/// anything goes live (``Session::set_settings_hook``), and it stays changed.
[[nodiscard]] bool changes_settings(const Action& action);

/// The most actions a row has. They all run at once as it goes live, and a
/// list from a file or another computer can be any length.
inline constexpr std::size_t k_max_actions = 100;

/// ``item``'s actions, in the order they run: the first ``k_max_actions``.
/// Anything else in its list is passed over.
[[nodiscard]] std::vector<Action> actions_of(const ServiceItem& item);

/// ``item`` keeping ``actions``, in ``data["actions"]``: ``{"play": 12}``,
/// ``{"clear": "main"}``, ``{"start_timer": "<uid>"}`` (``k_timer_works``),
/// ``{"message": "text"}``, ``{"pause_media": "main"}`` (``k_media_works``) with
/// ``"seconds"`` where it takes them, ``{"show_stack": "main", "output": "<id>"}``
/// (``k_output_works``), ``{"blank": true}`` (``k_displays``; false lifts it)
/// with ``"output"`` or ``"stack"`` for one alone, and ``{"level": -12.5}`` or
/// ``{"mute": true}`` (false unmutes) with either. Each has
/// ``"header_only": true`` too when it is. With none it keeps no list.
void set_actions(ServiceItem& item, const std::vector<Action>& actions);

/// Have ``edit`` change each of ``item``'s actions, or drop it by returning
/// false. True when anything changed.
bool edit_actions(ServiceItem& item, const std::function<bool(Action&)>& edit);

}  // namespace seventhslide::model
