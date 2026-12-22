#include <seventhslide/remote/remote_bridge.hpp>

namespace seventhslide::remote {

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
    switch (s) {
    case Section::Show: return "show";
    case Section::Stacks: return "stacks";
    case Section::Outputs: return "outputs";
    case Section::Destinations: return "destinations";
    case Section::Rundown: return "rundown";
    case Section::AutoAdvance: return "autoAdvance";
    case Section::Mixer: return "mixer";
    case Section::Program: return "program";
    case Section::ProgramLines: return "programLines";
    case Section::ProgramImages: return "programImages";
    case Section::Preview: return "preview";
    case Section::PreviewLines: return "previewLines";
    case Section::PreviewImages: return "previewImages";
    }
    return "unknown";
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
    switch (event) {
    case Event::ItemLive: return "item.live";
    case Event::ItemCued: return "item.cued";
    case Event::SlideChanged: return "slide.changed";
    case Event::MediaEnded: return "media.ended";
    case Event::StackCleared: return "stack.cleared";
    case Event::StackBlanked: return "stack.blanked";
    case Event::StackFrozen: return "stack.frozen";
    case Event::OutputBlanked: return "output.blanked";
    case Event::OutputFrozen: return "output.frozen";
    case Event::ServiceOpened: return "service.opened";
    case Event::RundownChanged: return "rundown.changed";
    }
    return "unknown";
}

std::string_view error_name(ErrorCode code) noexcept
{
    switch (code) {
    case ErrorCode::UnknownCommand: return "unknown_command";
    case ErrorCode::InvalidArgs: return "invalid_args";
    case ErrorCode::Unauthorized: return "unauthorized";
    case ErrorCode::Forbidden: return "forbidden";
    case ErrorCode::Refused: return "refused";
    case ErrorCode::NotFound: return "not_found";
    case ErrorCode::TooLarge: return "too_large";
    case ErrorCode::TooMany: return "too_many";
    case ErrorCode::Busy: return "busy";
    case ErrorCode::Failed: return "failed";
    }
    return "failed";
}

} // namespace seventhslide::remote
