#pragma once

// A bridge for the remote's tests: it records what it is asked for, and
// answers what the test wants. No sockets, no facade, no Qt Quick.

#include <seventhslide/remote/remote_bridge.hpp>
#include <seventhslide/remote/remote_protocol.hpp>

#include <nlohmann/json.hpp>

#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace seventhslide::test {

class FakeBridge final : public remote::IRemoteBridge {
public:
    /// The commands sent, by name.
    std::vector<std::string> invoked;

    /// Two stacks, "console" and "lobby". A view starts on the console's;
    /// tab.select moves it, and the program section says which one a client
    /// sees.
    void settle(remote::View& tab) const override
    {
        if (tab.stack != "lobby") {
            tab.stack = "console";
        }
    }
    [[nodiscard]] nlohmann::json section(remote::Section s, const remote::View& tab) const override
    {
        nlohmann::json body{{"name", std::string(remote::section_name(s))}, {"tick", tick}};
        if (s == remote::Section::Program) {
            body["stack"] = tab.stack;
            body["exact"] = tab.exact;
        }
        return body;
    }
    [[nodiscard]] remote::CommandResult invoke(remote::Command command, const nlohmann::json& args,
                                               remote::View& tab) override
    {
        invoked.emplace_back(remote::protocol::command_spec(command).name);
        last_args = args;
        last_view = tab;
        if (throws) {
            throw std::runtime_error("database is locked");
        }
        if (refuses) {
            return remote::CommandResult::fail("Nothing is live on that stack.");
        }
        if (command == remote::Command::TabSelect) {
            tab.stack = args.at("stack").get<std::string>();
            return remote::CommandResult::good();
        }
        if (command == remote::Command::BibleResolve) {
            return remote::CommandResult::good(nlohmann::json{{"found", true}});
        }
        ++tick;
        return remote::CommandResult::good();
    }
    [[nodiscard]] std::optional<nlohmann::json> library_page(const remote::LibraryQuery& q) const override
    {
        if (throws) {
            throw std::runtime_error("database is locked");
        }
        if (q.kind == "no-such-list") {
            return std::nullopt;
        }
        return nlohmann::json{{"total", 1},
                              {"offset", q.offset},
                              {"rows", nlohmann::json::array({{{"kind", q.kind},
                                                               {"query", q.query},
                                                               {"folder", q.folder},
                                                               {"bible", q.bible},
                                                               {"book", q.book},
                                                               {"chapter", q.chapter},
                                                               {"tag", q.tag},
                                                               {"limit", q.limit}}})}};
    }
    [[nodiscard]] std::string glyph_sprite() const override
    {
        return R"(<svg><defs><symbol id="ic-song"></symbol></defs></svg>)";
    }
    [[nodiscard]] remote::PendingThumb thumb(const remote::ThumbRequest& r) const override
    {
        ++thumb_renders;
        return thumbs ? thumbs(r) : remote::PendingThumb{};
    }

    /// The view a test that dispatches by itself runs its commands for.
    remote::View view;

    int tick = 0;
    std::function<remote::PendingThumb(const remote::ThumbRequest&)> thumbs;
    mutable int thumb_renders = 0;
    /// The library and every command fail, as with a database locked.
    bool throws = false;
    /// Every command is answered no.
    bool refuses = false;
    /// What the last command was sent with, and the view it ran for.
    nlohmann::json last_args;
    remote::View last_view;
};

}  // namespace seventhslide::test
