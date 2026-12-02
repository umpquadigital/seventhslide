#pragma once

// Where each library's outputs are shown: screens, NDI names, capture cards,
// virtual cameras; and which of its outputs are switched off here.
//
// These are this machine's own: what they name is its hardware, and an output
// switched off at home stays on at church. So they live beside the library registry
// in the app data dir rather than in the library: a library folder copied to
// another machine does not bring this one's screens along, and opening one
// library never touches another's setup. Records are keyed by output id, which
// survives a rename. What a record holds is the output host's business; this
// only files them.
//
// The file is a ``JsonStoreFile``: one there that cannot be read or is damaged
// reads as nothing kept, and every change is refused (false) rather than
// written over it.
//
// Seam: plain C++20 + std::filesystem + nlohmann/json (no Qt).

#include "seventhslide/library/store_file.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace seventhslide::library {

/// ``destinations.json`` inside the app data dir.
inline constexpr std::string_view k_destinations_filename = "destinations.json";

/// One library's destination records: output id -> array of records.
using OutputDestinations = std::map<std::string, nlohmann::json>;

class DestinationStore {
public:
    explicit DestinationStore(const std::filesystem::path& data_dir);

    [[nodiscard]] std::filesystem::path file() const;
    [[nodiscard]] const JsonStoreFile& store_file() const noexcept { return file_; }

    /// ``library_id``'s records. A missing, unreadable or damaged file reads
    /// as none.
    [[nodiscard]] OutputDestinations load(std::string_view library_id) const;

    /// Replace the records of every output named in ``outputs`` (an empty array
    /// clears one). The library's other outputs, and other libraries, keep
    /// theirs. False on I/O failure, and while the file is refused.
    bool save(std::string_view library_id, const OutputDestinations& outputs) const;

    /// Forget a deleted output's records, and that it was off. False as
    /// ``save``.
    bool remove_output(std::string_view library_id, std::string_view output_id) const;

    /// The ids of ``library_id``'s outputs switched off on this machine.
    [[nodiscard]] std::set<std::string, std::less<>> outputs_off(std::string_view library_id) const;
    /// Switch ``library_id``'s output ``output_id`` on or off here. False as
    /// ``save``.
    bool set_output_on(std::string_view library_id, std::string_view output_id, bool on) const;

    /// Forget a library removed from the registry, so a later library given the
    /// same id starts clean. False as ``save``.
    bool remove_library(std::string_view library_id) const;

private:
    /// The file: ``libraries`` (library id -> output id -> records) and
    /// ``outputs_off`` (library id -> output ids), each an object; none when
    /// it is refused.
    [[nodiscard]] std::optional<nlohmann::json> read() const;
    [[nodiscard]] bool write(const nlohmann::json& doc) const;

    JsonStoreFile file_;
};

}  // namespace seventhslide::library
