#pragma once

// What belongs to this computer rather than to any library: its ids, and its
// settings (model::MachineSettings).
//
// Lives beside the library registry in the app data dir, like the output
// destinations, so a library copied (or synced) to another computer never
// brings this one's setup along. The machine id names this computer to the
// others it syncs with. In each synced library it founds or joins, it writes
// under a machine id made for that library as it does (``machine_id_in``),
// which this keeps. What the settings object holds is the app's business;
// this only files it.
//
// Seam: plain C++20 + std::filesystem + nlohmann/json (no Qt).

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::library {

/// ``machine.json`` inside the app data dir.
inline constexpr std::string_view k_machine_filename = "machine.json";

/// A machine id never given before: 32 lower-case hex digits, at random.
[[nodiscard]] std::string new_machine_id();

class MachineStore {
public:
    explicit MachineStore(std::filesystem::path data_dir);

    [[nodiscard]] std::filesystem::path file() const;

    /// Read the file, and give this computer its id the first time, writing
    /// it at once. A missing or unreadable file reads as a computer never
    /// seen before.
    void load();

    /// 32 lower-case hex digits, made once per computer and kept. Empty
    /// before ``load``.
    [[nodiscard]] const std::string& machine_id() const noexcept { return machine_id_; }

    /// This computer's machine id in the synced library ``library``
    /// (``set_machine_id_in``); none when it was given none there.
    [[nodiscard]] std::optional<std::string> machine_id_in(std::string_view library) const;
    /// Give this computer ``machine`` (``new_machine_id``) as its id in
    /// ``library``, as it founds or joins it, before it writes anything
    /// there. False on I/O failure, and then nothing changes.
    [[nodiscard]] bool set_machine_id_in(std::string_view library, std::string machine);
    /// Forget this computer's machine id in ``library``, no longer synced
    /// here: joining it again gives it a new one. False on I/O failure, and
    /// then nothing changes.
    [[nodiscard]] bool forget_machine_id_in(std::string_view library);

    /// The settings object last saved, or ``std::nullopt`` when none ever
    /// was on this computer.
    [[nodiscard]] const std::optional<nlohmann::json>& settings() const noexcept
    {
        return settings_;
    }
    /// Replace the settings object. False on I/O failure, and then nothing
    /// changes.
    bool save_settings(nlohmann::json settings);

private:
    [[nodiscard]] bool write(const std::optional<nlohmann::json>& settings,
                             const std::map<std::string, std::string, std::less<>>& machine_ids) const;

    std::filesystem::path data_dir_;
    std::string machine_id_;
    std::optional<nlohmann::json> settings_;
    /// By library uid.
    std::map<std::string, std::string, std::less<>> machine_ids_;
};

}  // namespace seventhslide::library
