#include <seventhslide/remote/remote_bridge.hpp>

namespace seventhslide::remote {

const std::vector<Section>& all_sections()
{
    static const std::vector<Section> sections{
        Section::Show,          Section::Stacks,      Section::Outputs,
        Section::Rundown,       Section::AutoAdvance, Section::Program,
        Section::ProgramLines,  Section::ProgramImages, Section::Preview,
        Section::PreviewLines,  Section::PreviewImages,
    };
    return sections;
}

std::string_view section_name(Section s) noexcept
{
    switch (s) {
    case Section::Show: return "show";
    case Section::Stacks: return "stacks";
    case Section::Outputs: return "outputs";
    case Section::Rundown: return "rundown";
    case Section::AutoAdvance: return "autoAdvance";
    case Section::Program: return "program";
    case Section::ProgramLines: return "programLines";
    case Section::ProgramImages: return "programImages";
    case Section::Preview: return "preview";
    case Section::PreviewLines: return "previewLines";
    case Section::PreviewImages: return "previewImages";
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
