// What each section of the state and each event's data holds, and the schema
// made from those and the command table. Names and meanings alone: the bridge
// builds the sections and the events' data.

#include <seventhslide/remote/remote_protocol.hpp>
#include <seventhslide/util/enum_names.hpp>

#include <cstddef>
#include <iterator>
#include <utility>

namespace seventhslide::remote::protocol {

namespace {

using F = FieldType;
using S = Section;

/// One side of the tab's stack: what is live, or what is cued.
std::vector<FieldSpec> side_fields()
{
    const std::vector<FieldSpec> slide_text{
        {"text", F::String, false, "The slide's lines, a newline between them."},
        {"label", F::String, true, "The first line's label, as v1, c2 or 3:16."},
    };
    return {
        {"stack", F::String, false, "The stack this is."},
        {"content", F::String, true,
         "What it holds: song, bible, freeform, image, video, audio, web or live; null for "
         "nothing."},
        {"title", F::String, true, "Its title."},
        {"item", F::String, true, "The item of the open service it came from."},
        {"gallery", F::Bool, false,
         "A Freeform item shown as a gallery: each line is a slide."},
        {"line", F::Int, true, "The current line, or picture of a picture folder."},
        {"lineCount", F::Int, false, "How many there are."},
        {"step", F::Int, false, "The slide's current build, counted from 0."},
        {"stepCount", F::Int, false, "How many builds the slide has: 1 for none."},
        {"slides", F::IntMap, false, "The slide each output shows, by the output's id."},
        {"slideText", F::Object, true,
         "The words of the slide the primary output shows, whether or not it is blank. Null for "
         "what has no lines of words, or none on that output.",
         slide_text},
        {"nextSlideText", F::Object, true, "The next slide's, in the same way; null on the last.",
         slide_text},
        {"filename", F::String, true, "The picture showing."},
        {"playback", F::Object, true, "The video or sound.",
         {
             {"playing", F::Bool, false, "It is playing, not paused."},
             {"positionSec", F::Number, false,
              "Where it is, in seconds. Sent at most four times a second."},
             {"durationSec", F::Number, false, "Its length, in seconds; 0 until it is known."},
         }},
        {"web", F::Object, true, "The web page.",
         {
             {"url", F::String, true, "The address it is on now."},
             {"loading", F::Bool, false, "It is still loading."},
             {"problem", F::String, true, "Why it does not show."},
             {"canGoBack", F::Bool, false, "There is a page before this one."},
         }},
        {"liveSource", F::Object, true, "The live source.",
         {
             {"problem", F::String, true, "Why it does not show."},
             {"lost", F::Bool, false, "Its picture stopped coming."},
         }},
    };
}

std::vector<FieldSpec> line_fields()
{
    return {
        {"stack", F::String, false, "The stack whose lines these are."},
        {"build", F::Int, false, "Changes whenever the slides do."},
        {"lines", F::ObjectArray, false, "The lines, in order.",
         {
             {"text", F::String, false, "The line's words; empty for an empty line."},
             {"label", F::String, true, "Its label, as v1, c2 or 3:16."},
             {"verse", F::String, true,
              "The verse that starts on this line, as v1, c2 or 3:16; null when none does."},
         }},
        {"slides", F::IntArrayMap, false,
         "For each output, by its id, the slide each line is on."},
        {"next", F::IntArray, false,
         "For each line, the line slide.next goes to; null at the end."},
        {"previous", F::IntArray, false,
         "For each line, the line slide.previous goes to; null at the start."},
    };
}

std::vector<FieldSpec> image_fields()
{
    return {
        {"folderName", F::String, true, "The folder's name; null for a single image."},
        {"filenames", F::StringArray, false, "The pictures, in order."},
        {"index", F::Int, true, "The picture showing; null when there are none."},
    };
}

/// A strip of the Audio Mixer.
std::vector<FieldSpec> strip_fields()
{
    return {
        {"gainDb", F::Number, false, "Its level, in decibels: 0 is the most, and -96 is silence."},
        {"muted", F::Bool, false, "It is muted."},
        {"listen", F::Bool, false, "It is heard on this computer's Listen."},
    };
}

std::vector<FieldSpec> timer_fields()
{
    return {
        {"id", F::String, false, "The timer's id."},
        {"name", F::String, false, "Its name."},
        {"kind", F::String, false,
         "What it counts: down from a length (countdown), down to a time of day (countdown_to), "
         "or up (elapsed)."},
        {"lengthSec", F::Int, false, "What a countdown counts down from, in seconds."},
        {"limitSec", F::Int, true, "What an elapsed timer counts up to, in seconds; null for no limit."},
        {"timeOfDaySec", F::Int, false,
         "The time a countdown_to counts to, in seconds from midnight."},
        {"state", F::String, false,
         "Its state: idle (not started), running or paused. A countdown_to always runs."},
        {"text", F::String, false, "What it reads, as 4:05; a countdown past its end, as -0:45."},
        {"shownSec", F::Int, false, "The same, in seconds."},
    };
}

std::vector<SectionSpec> build_sections()
{
    std::vector<FieldSpec> stack_strip = strip_fields();
    stack_strip.push_back({"preview", F::Object, true,
                           "The sound of what is cued in its Preview; null for a stack with no "
                           "Preview.",
                           strip_fields()});
    return {
        {S::Show, "What is true of the whole show.",
         {
             {"blank", F::Bool, false, "Every output that is not exempt is blank."},
             {"frozen", F::Bool, false, "Every output that is not exempt is frozen."},
             {"takeFadeMs", F::Int, false, "How long this computer's Fade takes."},
             {"message", F::String, true, "The stage message that is up."},
             {"libraryRevision", F::Int, false, "Moves when another library opens."},
         }},
        {S::Stacks, "Every stack, and what it holds.",
         {
             {"list", F::ObjectArray, false, "The stacks, in order.",
              {
                  {"id", F::String, false, "The stack's id."},
                  {"name", F::String, false, "Its name."},
                  {"icon", F::String, false, "Its icon's name."},
                  {"iconUrl", F::String, false, "Its icon, as an SVG data URL."},
                  {"iconUrlIdle", F::String, false, "Its icon, drawn for an unselected tab."},
                  {"iconUrlActive", F::String, false, "Its icon, drawn for the selected tab."},
                  {"hasPreview", F::Bool, false,
                   "What is sent to it waits in a Preview until it is taken."},
                  {"live", F::Bool, false, "Something is live on it."},
                  {"cued", F::Bool, false, "Something is cued in its Preview."},
                  {"blank", F::Bool, false, "It is blank."},
                  {"frozen", F::Bool, false, "It is frozen."},
                  {"previewBlank", F::Bool, false, "What is cued will go live blank."},
              }},
         }},
        {S::Outputs, "The outputs that are on.",
         {
             {"primary", F::String, true,
              "The primary output's id: the first output that is on, or the first output "
              "when none is."},
             {"list", F::ObjectArray, false, "The outputs, in order.",
              {
                  {"id", F::String, false, "The output's id."},
                  {"name", F::String, false, "Its name."},
                  {"blank", F::Bool, false, "It is blank."},
                  {"frozen", F::Bool, false, "It is frozen."},
              }},
         }},
        {S::Destinations,
         "Where each output of this computer goes: its destinations, those of the outputs that "
         "are off too.",
         {
             {"live", F::Bool, false,
              "The console's Live button is on: destinations that are on send."},
             {"outputs", F::ObjectArray, false, "Every output, in order.",
              {
                  {"id", F::String, false, "The output's id."},
                  {"name", F::String, false, "Its name."},
                  {"on", F::Bool, false, "It is switched on, on this computer."},
                  {"destinations", F::ObjectArray, false, "Its destinations, in order.",
                   {
                       {"id", F::String, false, "The destination's id."},
                       {"name", F::String, false, "Its name."},
                       {"type", F::String, false,
                        "What it is: display (a full screen), window, audio (a sound device), "
                        "ndi, syphon, srt, rtmp, record (a recording), bmd (Blackmagic) or vcam (a "
                        "virtual camera)."},
                       {"target", F::String, true,
                        "The screen, device, NDI or Syphon name, or stream's address it sends to, "
                        "or the name of its recordings; null for a window, and where none is "
                        "chosen."},
                       {"on", F::Bool, false, "It is switched on."},
                       {"ignoreLive", F::Bool, false, "It sends whether Live is on or off."},
                       {"state", F::String, false,
                        "Its state: off, closed, missing, held, waiting, connecting, "
                        "sending, retrying, failed or stopped."},
                       {"problem", F::String, true,
                        "What is wrong, in words, where the stream or the card says."},
                   }},
              }},
         }},
        {S::Rundown, "The open service and its items.",
         {
             {"service", F::Object, true, "The open service.",
              {
                  {"id", F::String, false, "The service's id."},
                  {"name", F::String, false, "Its name."},
              }},
             {"items", F::ObjectArray, false, "The items, in order.",
              {
                  {"id", F::String, true, "The item's id."},
                  {"title", F::String, false, "Its title."},
                  {"type", F::String, false,
                   "What it is: song, bible, freeform, image, video, audio, web, live or "
                   "divider."},
                  {"number", F::Int, true,
                   "Its number as shown, counted from 1; null for a divider."},
                  {"live", F::Bool, false, "It is live on the tab."},
                  {"cued", F::Bool, false, "It is cued on the tab."},
                  {"stack", F::String, true,
                   "The stack chosen for it; null when it goes by its type."},
                  {"actions", F::ObjectArray, false,
                   "What else happens when it is played, or its section starts, in order. Each does one "
                   "thing, and what it does not do is null. One that cannot run is left out: its stack, "
                   "item, timer or output is gone, it now plays on, clears, freezes or works the media of the item's "
                   "own stack, or its timer now counts to a time of day.",
                   {
                       {"play", F::String, true,
                        "The id of the item it plays. A divider plays its section."},
                       {"clear", F::String, true, "The id of the stack it clears."},
                       {"startTimer", F::String, true, "The id of the timer it starts."},
                       {"pauseTimer", F::String, true, "The id of the timer it pauses."},
                       {"resetTimer", F::String, true, "The id of the timer it resets."},
                       {"blank", F::Bool, true,
                        "It blanks (true) or lifts a blank (false): every output, or the one `output` "
                        "or `stack` names."},
                       {"freeze", F::Bool, true, "The same, for a freeze."},
                       {"gainDb", F::Number, true,
                        "The level it sets in the Audio Mixer, for the `output` or `stack` named, in decibels: 0 is "
                        "the most, and -96 is silence."},
                       {"mute", F::Bool, true,
                        "It mutes (true) or unmutes (false) the `output` or `stack` named."},
                       {"output", F::String, true, "The id of the output it blanks, freezes or changes."},
                       {"stack", F::String, true,
                        "The id of the stack it blanks, freezes, mutes or sets the level of."},
                       {"sendMessage", F::String, true, "The stage message it puts up."},
                       {"clearMessage", F::Bool, true, "true when it takes the stage message down."},
                       {"playMedia", F::String, true, "The id of the stack whose video or audio it plays."},
                       {"pauseMedia", F::String, true, "The id of the stack whose video or audio it pauses."},
                       {"restartMedia", F::String, true,
                        "The id of the stack whose video or audio it plays from its start."},
                       {"seekMedia", F::String, true,
                        "The id of the stack whose video or audio it moves to `seconds`."},
                       {"skipMedia", F::String, true,
                        "The id of the stack whose video or audio it moves by `seconds`."},
                       {"seconds", F::Int, true,
                        "Where `seekMedia` goes, or how far `skipMedia` does: below 0 goes back."},
                       {"showStack", F::String, true, "The id of a stack it has `output` show from then on."},
                       {"hideStack", F::String, true, "The id of a stack it has `output` leave out from then on."},
                       {"showContent", F::String, true,
                        "A content type it has `output` show from then on: an item's `type`."},
                       {"hideContent", F::String, true,
                        "A content type it has `output` leave out from then on: an item's `type`."},
                       {"headerOnly", F::Bool, true,
                        "An item that starts the section does not run it; null for an item that is not "
                        "a divider."},
                   }},
                  {"filename", F::String, true, "An image's file."},
                  {"section", F::Object, true,
                   "A divider's section, the items under it; null for any other item.",
                   {
                       {"playing", F::Bool, false, "It is being played as a whole."},
                       {"intervalSec", F::Int, false,
                        "How long each slide stays when it is, in seconds."},
                       {"loop", F::Bool, false, "It then starts again after its last item."},
                       {"playNext", F::Bool, false,
                        "After its last item, the next section plays, unless `loop` is on."},
                   }},
              }},
         }},
        {S::AutoAdvance, "Each stack's auto-advance.",
         {
             {"stacks", F::ObjectMap, false, "The settings, by the stack's id.",
              {
                  {"enabled", F::Bool, false, "It is running."},
                  {"intervalSec", F::Int, false, "How long each slide stays, in seconds."},
                  {"loop", F::Bool, false, "At the end, it starts again."},
              }},
         }},
        {S::Mixer, "The Audio Mixer: the sound of each stack, and of each output that is on.",
         {
             {"stacks", F::ObjectMap, false, "Each stack's sound, by the stack's id.",
              std::move(stack_strip)},
             {"outputs", F::ObjectMap, false, "Each output's sound, by the output's id.",
              strip_fields()},
         }},
        {S::Timers, "The timers, and what each reads now.",
         {
             {"library", F::ObjectArray, false, "The library's own, in order.", timer_fields()},
             {"service", F::ObjectArray, false, "The open service's, in order.", timer_fields()},
         }},
        {S::Program, "What is live on the tab.", side_fields()},
        {S::ProgramLines, "The lines of what is live.", line_fields()},
        {S::ProgramImages, "The picture folder that is live.", image_fields()},
        {S::Preview, "What is cued on the tab.", side_fields()},
        {S::PreviewLines, "The lines of what is cued.", line_fields()},
        {S::PreviewImages, "The picture folder that is cued.", image_fields()},
    };
}

/// What came to a stack, or ended there: item.live, item.cued, media.ended.
std::vector<FieldSpec> content_fields()
{
    return {
        {"stack", F::String, false, "The stack's id."},
        {"content", F::String, false,
         "What it is: song, bible, freeform, image, video, audio, web or live."},
        {"title", F::String, true, "Its title."},
        {"item", F::String, true,
         "The item of the open service it came from; null for one played from the library."},
    };
}

std::vector<EventSpec> build_events()
{
    using E = Event;
    const FieldSpec stack{"stack", F::String, false, "The stack's id."};
    const FieldSpec output{"output", F::String, false, "The output's id."};
    const FieldSpec blank{"blank", F::Bool, false, "It is blank now."};
    const FieldSpec frozen{"frozen", F::Bool, false, "It is frozen now."};
    return {
        {E::ItemLive,
         "Something new is live on a stack: sent there, taken from its Preview, or sent again.",
         content_fields()},
        {E::ItemCued,
         "Something new is cued in a stack's Preview: sent there, or sent back there by a take.",
         content_fields()},
        {E::SlideChanged,
         "What is live on a stack went to another line, or another build of its slide.",
         {stack,
          {"line", F::Int, false, "The line, or the picture in a picture folder, counted from 0."},
          {"step", F::Int, false, "The slide's build, counted from 0."},
          {"label", F::String, true, "The line's label, as v1, c2 or 3:16."}}},
        {E::MediaEnded,
         "A video or sound live on a stack played to its end. Never while it loops.",
         content_fields()},
        {E::StackCleared, "A side of a stack that held something holds nothing.",
         {stack,
          {"side", F::String, false,
           "Which side: program (what was live) or preview (what was cued)."}}},
        {E::StackBlanked, "A stack's blank went on or off.", {stack, blank}},
        {E::StackFrozen, "A stack's freeze went on or off.", {stack, frozen}},
        {E::OutputBlanked, "An output's blank went on or off.", {output, blank}},
        {E::OutputFrozen, "An output's freeze went on or off.", {output, frozen}},
        {E::ServiceOpened, "Another service is open, or none.",
         {{"service", F::String, true, "The service's id; null when none is open."},
          {"name", F::String, true, "Its name; null when none is open."}}},
        {E::RundownChanged,
         "The open service's items changed: added, removed, moved or edited, here or on another "
         "computer.",
         {{"service", F::String, false, "The open service's id."}}},
    };
}

constexpr util::Named<ArgType> k_arg_types[] = {
    {ArgType::Int, "int"},              {ArgType::Number, "number"},
    {ArgType::Bool, "bool"},            {ArgType::String, "string"},
    {ArgType::StringArray, "string[]"}, {ArgType::ObjectArray, "object[]"},
};
static_assert(std::size(k_arg_types) == static_cast<std::size_t>(ArgType::ObjectArray) + 1);

constexpr util::Named<F> k_field_types[] = {
    {F::Int, "int"},                 {F::Number, "number"},
    {F::Bool, "bool"},               {F::String, "string"},
    {F::StringArray, "string[]"},    {F::IntArray, "(int or null)[]"},
    {F::Object, "object"},           {F::ObjectArray, "object[]"},
    {F::IntMap, "map of int"},       {F::IntArrayMap, "map of int[]"},
    {F::ObjectMap, "map of object"},
};
static_assert(std::size(k_field_types) == static_cast<std::size_t>(F::ObjectMap) + 1);

nlohmann::json args_json(const std::vector<ArgSpec>& args)
{
    nlohmann::json out = nlohmann::json::array();
    for (const ArgSpec& arg : args) {
        nlohmann::json row{{"name", arg.key},
                           {"type", util::name_of(k_arg_types, arg.type)},
                           {"required", arg.required},
                           {"description", arg.description}};
        if (!arg.values.empty()) {
            row["values"] = arg.values;
        }
        if (!arg.fields.empty()) {
            row["fields"] = args_json(arg.fields);
        }
        out.push_back(std::move(row));
    }
    return out;
}

nlohmann::json fields_json(const std::vector<FieldSpec>& fields)
{
    nlohmann::json out = nlohmann::json::array();
    for (const FieldSpec& field : fields) {
        nlohmann::json row{{"name", field.name},
                           {"type", util::name_of(k_field_types, field.type)},
                           {"nullable", field.nullable},
                           {"description", field.description}};
        if (!field.fields.empty()) {
            row["fields"] = fields_json(field.fields);
        }
        out.push_back(std::move(row));
    }
    return out;
}

} // namespace

const std::vector<SectionSpec>& section_table()
{
    static const std::vector<SectionSpec> table = build_sections();
    return table;
}

const std::vector<EventSpec>& event_table()
{
    static const std::vector<EventSpec> table = build_events();
    return table;
}

nlohmann::json schema()
{
    nlohmann::json commands = nlohmann::json::array();
    for (const CommandSpec& command : command_table()) {
        commands.push_back({{"name", command.name},
                            {"scope", util::name_of(library::k_scopes, command.scope)},
                            {"description", command.description},
                            {"args", args_json(command.args)}});
    }
    nlohmann::json sections = nlohmann::json::array();
    for (const SectionSpec& section : section_table()) {
        sections.push_back({{"name", section_name(section.section)},
                            {"description", section.description},
                            {"fields", fields_json(section.fields)}});
    }
    nlohmann::json events = nlohmann::json::array();
    for (const EventSpec& event : event_table()) {
        events.push_back({{"name", event_name(event.event)},
                          {"description", event.description},
                          {"fields", fields_json(event.fields)}});
    }
    return {{"version", k_api_version},
            {"commands", std::move(commands)},
            {"sections", std::move(sections)},
            {"events", std::move(events)}};
}

} // namespace seventhslide::remote::protocol
