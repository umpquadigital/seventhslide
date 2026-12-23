#include <seventhslide/remote/remote_bridge.hpp>

#include <seventhslide/util/enum_names.hpp>

#include <cstddef>
#include <iterator>

namespace seventhslide::remote {

namespace {

constexpr util::Named<Section> k_sections[] = {
    {Section::Show, "show"},                   {Section::Stacks, "stacks"},
    {Section::Outputs, "outputs"},             {Section::Destinations, "destinations"},
    {Section::Rundown, "rundown"},             {Section::AutoAdvance, "autoAdvance"},
    {Section::Mixer, "mixer"},                 {Section::Program, "program"},
    {Section::ProgramLines, "programLines"},   {Section::ProgramImages, "programImages"},
    {Section::Preview, "preview"},             {Section::PreviewLines, "previewLines"},
    {Section::PreviewImages, "previewImages"},
};
static_assert(std::size(k_sections) == static_cast<std::size_t>(Section::PreviewImages) + 1);

constexpr util::Named<Event> k_events[] = {
    {Event::ItemLive, "item.live"},             {Event::ItemCued, "item.cued"},
    {Event::SlideChanged, "slide.changed"},     {Event::MediaEnded, "media.ended"},
    {Event::StackCleared, "stack.cleared"},     {Event::StackBlanked, "stack.blanked"},
    {Event::StackFrozen, "stack.frozen"},       {Event::OutputBlanked, "output.blanked"},
    {Event::OutputFrozen, "output.frozen"},     {Event::ServiceOpened, "service.opened"},
    {Event::RundownChanged, "rundown.changed"},
};
static_assert(std::size(k_events) == k_event_count);

constexpr util::Named<ErrorCode> k_errors[] = {
    {ErrorCode::Failed, "failed"},            {ErrorCode::UnknownCommand, "unknown_command"},
    {ErrorCode::InvalidArgs, "invalid_args"}, {ErrorCode::Unauthorized, "unauthorized"},
    {ErrorCode::Forbidden, "forbidden"},      {ErrorCode::Refused, "refused"},
    {ErrorCode::NotFound, "not_found"},       {ErrorCode::TooLarge, "too_large"},
    {ErrorCode::TooMany, "too_many"},         {ErrorCode::Busy, "busy"},
};
static_assert(std::size(k_errors) == static_cast<std::size_t>(ErrorCode::Failed) + 1);

} // namespace

const std::vector<Section>& all_sections()
{
    static const std::vector<Section> sections{
        Section::Show,          Section::Stacks,       Section::Outputs,
        Section::Destinations,  Section::Rundown,      Section::AutoAdvance,
        Section::Mixer,         Section::Program,      Section::ProgramLines,
        Section::ProgramImages, Section::Preview,      Section::PreviewLines,
        Section::PreviewImages,
    };
    return sections;
}

std::string_view section_name(Section s) noexcept
{
    return util::name_of(k_sections, s);
}

const std::vector<Event>& all_events()
{
    static const std::vector<Event> events{
        Event::ItemLive,     Event::ItemCued,      Event::SlideChanged,
        Event::MediaEnded,   Event::StackCleared,  Event::StackBlanked,
        Event::StackFrozen,  Event::OutputBlanked, Event::OutputFrozen,
        Event::ServiceOpened, Event::RundownChanged,
    };
    return events;
}

std::string_view event_name(Event event) noexcept
{
    return util::name_of(k_events, event);
}

std::string_view error_name(ErrorCode code) noexcept
{
    return util::name_of(k_errors, code);
}

} // namespace seventhslide::remote
