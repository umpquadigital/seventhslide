#pragma once

// What belongs to this computer rather than to any library: its ids, and its
// settings (model::MachineSettings), kept in the app data dir.
//
// The machine id names this computer to the others it syncs with. In each
// synced library the computer writes under an id made for that library
// (``machine_id_in``).

#include "seventhslide/library/store_file.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace seventhslide::library {

/// A machine id never given before: 32 lower-case hex digits, at random.
[[nodiscard]] std::string new_machine_id();

class MachineStore {
public:
    /// Its file is ``machine.json`` in ``data_dir``.
    explicit MachineStore(const std::filesystem::path& data_dir);

    [[nodiscard]] std::filesystem::path file() const { return file_.path(); }

    /// Read the file, and give this computer its id the first time (no file
    /// there), writing it at once. A file that is there but cannot be read, or
    /// is damaged (any id in it that is not one, a version this build does not
    /// know), gives no id, and ``load_error`` says why: this computer is someone,
    /// and nothing writes over the file that says who. The settings in it are
    /// read all the same when they can be.
    void load();
    /// Until the next ``load``, this computer has no id here, for ``why``
    /// (``load_error``, for the operator), and the file is not written; the
    /// settings read stand. For a run while another running program has the
    /// file.
    void hold(std::string why);
    /// Why there is no id since the last ``load``, for the operator; empty when
    /// there is one.
    [[nodiscard]] const std::string& load_error() const noexcept { return load_error_; }
    [[nodiscard]] const JsonStoreFile& store_file() const noexcept { return file_; }

    /// 32 lower-case hex digits, made once per computer and kept. Empty
    /// before ``load``, and while ``load_error`` is set.
    [[nodiscard]] const std::string& machine_id() const noexcept { return machine_id_; }

    /// This computer's machine id in the synced library ``library``
    /// (``set_machine_id_in``); none when it was given none there.
    [[nodiscard]] std::optional<std::string> machine_id_in(std::string_view library) const;
    /// Give this computer ``machine`` (``new_machine_id``) as its id in
    /// ``library``, as it founds or joins it, before it writes anything
    /// there. False on I/O failure, and then nothing changes.
    [[nodiscard]] bool set_machine_id_in(std::string_view library, std::string machine);
    /// Likewise ``machine``, the id an invite to ``library`` gives this computer,
    /// and remember that it joined by it (``joined_as``), in the same write.
    [[nodiscard]] bool join_as(std::string_view library, std::string machine);
    /// Whether this computer ever joined a library under ``machine``. The same
    /// invite gives the same id: a second copy of the library under it would give
    /// its files numbers the first one gave. Remembered whatever becomes of that
    /// copy and its id.
    [[nodiscard]] bool joined_as(std::string_view machine) const { return joined_.contains(machine); }
    /// Forget this computer's machine id in ``library``, no longer synced
    /// here: joining it again gives it a new one. False on I/O failure, and
    /// then nothing changes.
    [[nodiscard]] bool forget_machine_id_in(std::string_view library);
    /// Likewise, and that it joined under it: no other computer ever heard of
    /// it, so the same invite may be used again.
    [[nodiscard]] bool take_back_join(std::string_view library);

    /// The settings object last saved, or ``std::nullopt`` when none ever
    /// was on this computer.
    [[nodiscard]] const std::optional<nlohmann::json>& settings() const noexcept
    {
        return settings_;
    }
    /// Replace the settings object. False on I/O failure, and while the file
    /// is refused (``load``), and then nothing changes.
    bool save_settings(nlohmann::json settings);

private:
    /// Machine ids by library uid.
    using Ids = std::map<std::string, std::string, std::less<>>;
    using Joined = std::set<std::string, std::less<>>;

    /// The ids ``doc`` holds, taken; or what is wrong with it, for the
    /// operator, when one of them is not an id.
    [[nodiscard]] std::string read_ids(const nlohmann::json& doc);
    [[nodiscard]] bool write(const std::optional<nlohmann::json>& settings, const Ids& machine_ids,
                             const Joined& joined) const;
    /// Write these, and keep them once written.
    [[nodiscard]] bool keep(Ids machine_ids, Joined joined);

    JsonStoreFile file_;
    std::string load_error_;
    std::string machine_id_;
    std::optional<nlohmann::json> settings_;
    Ids machine_ids_;
    Joined joined_;
};

}  // namespace seventhslide::library
