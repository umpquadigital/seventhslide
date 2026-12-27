#pragma once

// A bridge for the remote's tests: it records what it is asked for, and
// answers what the test wants. No sockets, no facade, no Qt Quick.

#include <seventhslide/remote/remote_bridge.hpp>
#include <seventhslide/remote/remote_protocol.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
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
    [[nodiscard]] nlohmann::json meters() const override
    {
        ++meter_reads;
        return readings;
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
        return nlohmann::json{{"rows", nlohmann::json::array({{{"kind", q.kind},
                                                               {"query", q.query},
                                                               {"folder", q.folder},
                                                               {"bible", q.bible},
                                                               {"book", q.book},
                                                               {"chapter", q.chapter},
                                                               {"tag", q.tag},
                                                               {"offset", q.offset},
                                                               {"limit", q.limit}}})}};
    }
    void receive_upload(const std::string& upload, std::uint64_t offset, std::string bytes,
                        std::function<void(remote::CommandResult)> answer) override
    {
        parts.push_back({upload, offset, std::move(bytes), std::move(answer)});
        if (part_result) {
            parts.back().answer(*part_result);
        }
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
    /// What the meters read, and how often they were read.
    nlohmann::json readings{{"stacks", {{"console", {{"levelDb", {-20.0, -21.0}}}}}}};
    mutable int meter_reads = 0;
    std::function<remote::PendingThumb(const remote::ThumbRequest&)> thumbs;
    mutable int thumb_renders = 0;
    /// The parts of files sent, and what each is answered at once; none
    /// leaves them waiting, for the test to answer.
    struct Part {
        std::string upload;
        std::uint64_t offset;
        std::string bytes;
        std::function<void(remote::CommandResult)> answer;
    };
    std::vector<Part> parts;
    std::optional<remote::CommandResult> part_result = remote::CommandResult::good({{"received", 1}});
    /// The library and every command fail, as with a database locked.
    bool throws = false;
    /// Every command is answered no.
    bool refuses = false;
    /// What the last command was sent with, and the view it ran for.
    nlohmann::json last_args;
    remote::View last_view;
};

}  // namespace seventhslide::test
