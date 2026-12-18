#pragma once

// Bible XML import + free-text references.
// Seam: plain C++20 + pugixml (no Qt).

#include "seventhslide/model/content.hpp"
#include "seventhslide/model/library.hpp"
#include "seventhslide/parse/verse_ref.hpp"
#include "seventhslide/util/error_text.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::parse {

/// A Bible file that cannot be read. ``what()`` is the parser's words, for
/// the log; the operator is told the file is not one SeventhSlide reads.
class BibleXmlError : public util::InternalError {
public:
    explicit BibleXmlError(const std::string& what)
        : util::InternalError(what, "This file is not a Bible SeventhSlide can read.")
    {
    }
    BibleXmlError(const std::string& what, std::string for_people)
        : util::InternalError(what, std::move(for_people))
    {
    }
};

/// Result of parsing a Zefania, OSIS or OpenSong Bible XML document.
struct ParsedBible {
    std::string name;
    std::string copyright;
    /// Flat verse rows; ``id`` / ``bible_id`` left unset for the caller to fill.
    std::vector<model::BibleVerse> verses;
};

/// The largest Bible file read. A whole Bible in XML, with Strong's numbers,
/// is well under half of it.
inline constexpr std::uintmax_t k_max_bible_file_bytes = std::uintmax_t{64} * 1024 * 1024;

/// A Bible file. UTF-16 and UTF-32 are read by their byte order mark, and
/// UTF-8 as it is or as its XML declaration says; any other bytes are read as
/// Windows-1252, as song files are. A file larger than
/// ``k_max_bible_file_bytes`` is refused unread.
[[nodiscard]] ParsedBible parse_bible_file(const std::filesystem::path& path);
/// The same, for a file's bytes already read (one in the program's resources).
[[nodiscard]] ParsedBible parse_bible_bytes(std::string_view data);

/// Resolve a free-text book token against a bible's book-name list.
/// Exact name -> exact normalized match -> alias table -> unique prefix.
/// ``nullopt`` if ambiguous or missing. A name is normalized to the
/// characters it is written with, but for spaces and punctuation, in lower
/// case; a normalized name two books share names neither. A token typed in
/// ASCII that matches no name this way is matched again against the names'
/// ASCII letters and digits alone.
[[nodiscard]] std::optional<std::string> resolve_bible_book(
    const std::vector<std::string>& books,
    std::string_view token);

/// Books whose normalized name or alias is prefixed by ``token`` (bible order),
/// normalized as ``resolve_bible_book`` does.
/// Empty token yields an empty list. Used for search autocomplete.
[[nodiscard]] std::vector<std::string> suggest_bible_books(
    const std::vector<std::string>& books,
    std::string_view token);

/// Parse ``"John 3:16"``, ``"Rom 8:28-30"``, ``"Ps 23"``, etc. against ``books``.
/// ``nullopt`` when the string or book cannot be resolved. Whole-chapter refs leave
/// ``verse_start`` / ``verse_end`` empty.
[[nodiscard]] std::optional<model::BibleRef> parse_bible_reference(
    std::string_view reference,
    const std::vector<std::string>& books);

}  // namespace seventhslide::parse
