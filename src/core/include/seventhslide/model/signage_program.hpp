#pragma once

// A signage program: a show of its own that a library keeps beside its
// services, made to play unattended on a signage machine. It has its own
// outputs, their themes, its stacks and its schedule, the list of entries it
// plays. Everything a program is is in this one value, which
// db::SignageRepository reads and writes.
//
// Seam: plain C++20 + nlohmann/json (no Qt).

#include "seventhslide/library/audio_mix_store.hpp"
#include "seventhslide/model/output_config.hpp"
#include "seventhslide/model/stack.hpp"
#include "seventhslide/model/theme_keys.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::model {

/// One entry of a program's schedule: a copy of a library item
/// (``signage::copy_for_program``), and when and how long it plays.
struct SignageEntry {
    /// Its row in this library file; 0 for one not stored.
    std::int64_t id = 0;
    /// Its name on every computer; empty for one not stored.
    std::string uid;
    /// The kind of content, as a service row names it.
    std::string item_type;
    /// What it plays, in the shape ``ServiceItem::data`` has for its kind,
    /// its ``stack_id`` included. Content only: how it plays is below.
    nlohmann::json data = nlohmann::json::object();
    /// When it is due from and until: local ``yyyy-MM-ddTHH:mm:ss`` in the
    /// program's time zone. Empty is Now, and Forever.
    std::string starts_at;
    std::string ends_at;
    /// How long each step shows, or the entry for content with no steps; 0
    /// is Until it ends, or To the end for video and audio.
    std::int64_t speed_ms = 0;

    [[nodiscard]] bool operator==(const SignageEntry&) const = default;
};

struct SignageProgram {
    /// Its row in this library file; 0 for one not stored.
    std::int64_t id = 0;
    /// Its name on every computer; empty for one not stored.
    std::string uid;
    std::string name;
    /// When it was made: local ``yyyy-MM-ddTHH:mm:ss``.
    std::string created_at;
    /// Where its times are: an IANA name ("Europe/London").
    std::string time_zone;
    std::vector<StackDef> stacks = normalize_stacks({});
    StackTypeDefaults stack_type_defaults{};
    /// Each stack's Loop, by stack id; a stack not named does not loop.
    std::map<std::string, bool, std::less<>> stack_loops;
    /// As the library's (``normalize_theme_priority``).
    std::vector<std::string> theme_priority = normalize_theme_priority({});
    /// Its Audio Mixer's strips, by stack and output id.
    library::LibraryMix mix;
    /// The machines that play it are sent its changes by themselves
    /// (``link::AutoSender``). The library's: no part of what they are sent.
    bool auto_send = false;
    /// Each output's id is its record's uid: 32 lower-case hex digits.
    std::vector<OutputConfig> outputs;
    /// In schedule order.
    std::vector<SignageEntry> entries;
};

/// Whether stack ``stack_id`` of ``program`` loops.
[[nodiscard]] bool stack_loops(const SignageProgram& program, std::string_view stack_id);

/// ``SignageProgram::stack_loops`` from its JSON: an object of booleans by
/// stack id. A value that is no boolean is passed over; none for a ``j``
/// that is no object.
[[nodiscard]] std::map<std::string, bool, std::less<>> stack_loops_from_json(const nlohmann::json& j);

/// Whether ``id`` can be a program output's id: 32 lower-case hex digits, as
/// a record's uid is.
[[nodiscard]] bool is_program_output_id(std::string_view id) noexcept;
/// A fresh, random program output id.
[[nodiscard]] std::string new_program_output_id();

} // namespace seventhslide::model
