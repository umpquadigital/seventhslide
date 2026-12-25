#pragma once

// A file of this computer's in the app data dir that keeps something for each
// library: one JSON object of maps by library id. What an entry holds is up to
// the store that stands on this.
//
// The file is a ``JsonStoreFile``: one there that cannot be read or is damaged
// reads as nothing kept, and every change is refused (false) rather than
// written over it.
//
// Seam: plain C++20 + std::filesystem + nlohmann/json (no Qt).

#include "seventhslide/library/store_file.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace seventhslide::library {

class PerLibraryStore {
public:
    [[nodiscard]] std::filesystem::path file() const { return file_.path(); }
    [[nodiscard]] const JsonStoreFile& store_file() const noexcept { return file_; }

    /// Forget a library removed from the registry, so a later library given the
    /// same id starts as new. False on I/O failure, and while the file is
    /// refused.
    bool remove_library(std::string_view library_id) const;

protected:
    /// ``maps``: what the file calls its maps; literals, as only views of
    /// them are kept.
    explicit PerLibraryStore(std::filesystem::path file, std::vector<std::string_view> maps = {"libraries"});

    /// The file's maps by name, each an object, empty while nothing is kept;
    /// none when the file is refused.
    [[nodiscard]] std::optional<nlohmann::json> read() const;
    /// Write ``doc``'s maps (as ``read`` gives them), leaving out the empty
    /// ones. False as ``remove_library``.
    [[nodiscard]] bool write(const nlohmann::json& doc) const;

private:
    JsonStoreFile file_;
    std::vector<std::string_view> maps_;
};

}  // namespace seventhslide::library
