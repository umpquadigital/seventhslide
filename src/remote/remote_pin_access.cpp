// What the web remote may do, and the one check of what anyone may.
//
// The list is what the bundled client (src/remote/web/js) does, and no more.
// tests/remote_web/commands.mjs holds the commands to the client's source, and
// a test holds the list to fixtures/remote/pin_access.json.

#include <seventhslide/remote/remote_access.hpp>

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace seventhslide::remote {

const PinAccess& pin_access()
{
    using C = Command;
    static const PinAccess access{
        .commands =
            {
                {C::SlideNext, {}},
                {C::SlidePrevious, {}},
                {C::SlideGoTo, {"line", "side"}},
                {C::PlaybackPlay, {"side"}},
                {C::PlaybackPause, {"side"}},
                {C::PlaybackSeek, {"positionSec"}},
                {C::PlaybackRestart, {}},
                {C::WebPageBack, {}},
                {C::WebPageReload, {}},
                {C::ShowBlank, {}},
                {C::ShowFreeze, {}},
                {C::ShowClearBlankFreeze, {}},
                {C::ShowClear, {}},
                {C::ShowSetTakeFade, {"durationMs"}},
                {C::StackBlank, {"stack", "side"}},
                {C::StackFreeze, {"stack"}},
                {C::StackTake, {"stack", "transition", "durationMs"}},
                {C::StackClear, {"stack", "side"}},
                {C::StackSetAutoAdvance, {"stack", "enabled", "intervalSec", "loop"}},
                {C::TabSelect, {"stack"}},
                {C::SongPlay, {"song"}},
                {C::BiblePlay, {"bible", "book", "chapter", "verseStart", "verseEnd"}},
                {C::FreeformPlay, {"freeform"}},
                {C::ImagePlay, {"filename"}},
                {C::VideoPlay, {"filename"}},
                {C::AudioPlay, {"filename"}},
                {C::WebPagePlay, {"page"}},
                {C::LiveSourcePlay, {"source"}},
                {C::BibleResolve, {"bible", "reference"}},
                {C::BibleSuggestBooks, {"bible", "reference"}},
                {C::RundownPlay, {"item"}},
            },
        .sections = {Section::Show, Section::Stacks, Section::Outputs, Section::Rundown,
                     Section::AutoAdvance, Section::Program, Section::ProgramLines,
                     Section::ProgramImages, Section::Preview, Section::PreviewLines,
                     Section::PreviewImages},
        .reads =
            {
                "library/songs",
                "library/freeform",
                "library/bibles",
                "library/videos",
                "library/images",
                "library/audio",
                "library/web-pages",
                "library/live-sources",
                "thumbs/output/<arg>",
                "thumbs/media/<arg>/<arg>",
                "thumbs/freeform/<arg>",
                "thumbs/web-page/<arg>",
                "thumbs/live-source/<arg>",
            },
    };
    return access;
}

namespace {

constexpr const char* k_needs_token = "This needs a token.";

/// Why a token that grants ``scopes`` may not do what needs ``scope``; empty
/// when it may.
std::string scope_refusal(const std::vector<protocol::Scope>& scopes, protocol::Scope scope)
{
    if (std::ranges::find(scopes, scope) != scopes.end()) {
        return {};
    }
    return "This needs a token with the " + std::string(protocol::scope_name(scope)) + " scope.";
}

}  // namespace

nlohmann::json scope_names(const TokenGrant& grant)
{
    nlohmann::json names = nlohmann::json::array();
    for (const protocol::Scope scope : grant.scopes) {
        names.push_back(protocol::scope_name(scope));
    }
    return names;
}

std::string command_refusal(const Access& access,
                            const protocol::CommandSpec& spec,
                            const nlohmann::json& args)
{
    if (access.token) {
        return scope_refusal(access.token->scopes, spec.scope);
    }
    if (access.kind != Access::Kind::Remote) {
        return k_needs_token;
    }
    const auto& listed = pin_access().commands;
    const auto it = listed.find(spec.command);
    if (it == listed.end()) {
        return "The web remote may not run " + std::string(spec.name) + ": this needs a token.";
    }
    // An argument sent as null is one not sent, as validate_args reads it.
    for (const auto& [key, value] : args.items()) {
        if (!value.is_null() && std::ranges::find(it->second, key) == it->second.end()) {
            return "The web remote may not send " + std::string(spec.name) + " with '" + key
                   + "': this needs a token.";
        }
    }
    return {};
}

const std::vector<Section>& sections_of(const Access& access)
{
    static const std::vector<Section> none;
    if (access.token) {
        return all_sections();
    }
    return access.kind == Access::Kind::Remote ? pin_access().sections : none;
}

std::string route_refusal(const Access& access, std::string_view route)
{
    if (access.token) {
        return scope_refusal(access.token->scopes, protocol::Scope::Read);
    }
    if (access.kind != Access::Kind::Remote) {
        return k_needs_token;
    }
    const auto& reads = pin_access().reads;
    if (std::ranges::find(reads, route) != reads.end()) {
        return {};
    }
    return "The web remote may not use this: this needs a token.";
}

std::string event_refusal(const Access& access, const std::vector<Event>& events)
{
    if (!access.token) {
        // The web remote's bundled client listens for none.
        return access.kind == Access::Kind::Remote ? "The web remote is not sent events."
                                                   : k_needs_token;
    }
    for (const Event event : events) {
        const protocol::Scope scope =
            protocol::event_table().at(static_cast<std::size_t>(event)).scope;
        if (std::string why = scope_refusal(access.token->scopes, scope); !why.empty()) {
            return why;
        }
    }
    return {};
}

}  // namespace seventhslide::remote
