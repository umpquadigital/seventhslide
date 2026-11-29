#pragma once

// The songbooks a song is printed in - one entry per hymnal, with the song's
// number there and the tune that hymnal sets it to. The same text is often
// "Hymn 108" in one book and "378" in another, under different tunes.
// Seam: plain C++20 + nlohmann/json (no Qt), same as the rest of ``model/*``.
//
// Stored in ``songs.songbooks`` and in service-item snapshots, and passed to
// QML, in one shape (``songbooks_to_json`` / ``songbooks_from_json``):
//
//   [{"name": "Seventh-day Adventist Hymnal", "entry": "108", "tune": "New Britain"}]
//
// Entries keep the order they were added in. A theme names the book whose
// number or tune it shows (``{songbook-number:Seventh-day Adventist
// Hymnal}``), and ``{songbooks}`` lists them all (layout/overlays.hpp).

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::model {

struct SongbookEntry {
    /// The book (``Seventh-day Adventist Hymnal``).
    std::string name;
    /// The song's number in it, as printed: usually digits, sometimes not
    /// (``12a``, ``S-4``).
    std::string entry;
    /// The tune the book sets the words to (``Slane``, ``Diadem``).
    std::string tune;

    [[nodiscard]] bool operator==(const SongbookEntry&) const noexcept = default;

    /// Nothing in it: no name, number or tune.
    [[nodiscard]] bool empty() const noexcept
    {
        return name.empty() && entry.empty() && tune.empty();
    }
};

/// Read ``songbooks_to_json``'s shape. Never throws: fields are trimmed, and
/// entries that are not objects or hold nothing are skipped.
[[nodiscard]] std::vector<SongbookEntry> songbooks_from_json(const nlohmann::json& value);

/// Every non-empty entry, in order, with all three fields.
[[nodiscard]] nlohmann::json songbooks_to_json(const std::vector<SongbookEntry>& songbooks);

/// ``entry`` as a list reads it: "Hymnal #12", "Hymnal", "#12", or "".
[[nodiscard]] std::string songbook_label(const SongbookEntry& entry);

}  // namespace seventhslide::model
