// What the web remote may do, and the one check of what anyone may.
//
// The list is what the bundled client (src/remote/web/js) does, and no more:
// a phone signed in with the PIN, or any device on the network when no PIN
// is set, holds no scopes, so a command, argument or section added to the API
// later is a token's until it is added here. tests/remote_web/commands.mjs
// holds the commands to the client's source, and a test holds the list to
// fixtures/remote/pin_access.json, so a change to what the PIN grants shows
// in review.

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
    switch (access.kind) {
    case Access::Kind::Token:
        return access.token ? scope_refusal(access.token->scopes, spec.scope)
                            : "This needs a token.";
    case Access::Kind::Remote: {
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
    case Access::Kind::None:
        break;
    }
    return "This needs a token.";
}

const std::vector<Section>& sections_of(const Access& access)
{
    static const std::vector<Section> none;
    switch (access.kind) {
    case Access::Kind::Token: return all_sections();
    case Access::Kind::Remote: return pin_access().sections;
    case Access::Kind::None: break;
    }
    return none;
}

std::string route_refusal(const Access& access, std::string_view route)
{
    switch (access.kind) {
    case Access::Kind::Token:
        return access.token ? scope_refusal(access.token->scopes, protocol::Scope::Read)
                            : "This needs a token.";
    case Access::Kind::Remote:
        if (std::ranges::find(pin_access().reads, route) != pin_access().reads.end()) {
            return {};
        }
        return "The web remote may not use this: this needs a token.";
    case Access::Kind::None:
        break;
    }
    return "This needs a token.";
}

std::string event_refusal(const Access& access, const std::vector<Event>& events)
{
    switch (access.kind) {
    case Access::Kind::Token:
        if (!access.token) {
            return "This needs a token.";
        }
        for (const Event event : events) {
            const protocol::Scope scope =
                protocol::event_table().at(static_cast<std::size_t>(event)).scope;
            if (std::string why = scope_refusal(access.token->scopes, scope); !why.empty()) {
                return why;
            }
        }
        return {};
    case Access::Kind::Remote:
        // Its bundled client listens for none.
        return "The web remote is not sent events.";
    case Access::Kind::None:
        break;
    }
    return "This needs a token.";
}

}  // namespace seventhslide::remote
