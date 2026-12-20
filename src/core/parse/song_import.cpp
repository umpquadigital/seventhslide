// Song files of every kind; see song_import.hpp. Each format's reader is
// its own file (song_readers.hpp); this tells them apart.

#include <seventhslide/parse/song_import.hpp>

#include "song_readers.hpp"

#include <seventhslide/music/key.hpp>
#include <seventhslide/parse/lyrics_blocks.hpp>
#include <seventhslide/parse/song_sections.hpp>
#include <seventhslide/parse/song_xml.hpp>
#include <seventhslide/util/read_file.hpp>
#include <seventhslide/util/strings.hpp>
#include <seventhslide/util/text_encoding.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace seventhslide::parse {
namespace {

constexpr const char* k_not_supported = "Format not supported";
constexpr const char* k_not_recognized = "Format not recognized";

/// No song file comes near this; a video picked by mistake is not read whole.
constexpr std::uintmax_t k_max_song_file_bytes = 64 * 1024 * 1024;

[[nodiscard]] std::string extension_of(std::string_view name)
{
    const auto slash = name.find_last_of("/\\");
    const auto leaf = slash == std::string_view::npos ? name : name.substr(slash + 1);
    const auto dot = leaf.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
        return {};
    }
    return util::to_lower(leaf.substr(dot));
}

[[nodiscard]] std::string stem_of(std::string_view name)
{
    const auto slash = name.find_last_of("/\\");
    auto leaf = slash == std::string_view::npos ? name : name.substr(slash + 1);
    const auto dot = leaf.rfind('.');
    if (dot != std::string_view::npos && dot > 0) {
        leaf = leaf.substr(0, dot);
    }
    auto stem = util::trim(leaf);
    return stem.empty() ? std::string("Untitled") : stem;
}

/// ``text`` split at its line breaks, each line as it was.
[[nodiscard]] std::vector<std::string> lines_of(std::string_view text)
{
    std::vector<std::string> out;
    std::size_t at = 0;
    while (true) {
        const auto end = text.find('\n', at);
        out.emplace_back(text.substr(at, end == std::string_view::npos ? text.npos : end - at));
        if (end == std::string_view::npos) {
            return out;
        }
        at = end + 1;
    }
}

[[nodiscard]] bool is_blank(std::string_view line)
{
    return util::trim_view(line).empty();
}

/// ``line`` without a carriage return at its end.
[[nodiscard]] std::string_view without_cr(std::string_view line)
{
    if (line.ends_with('\r')) {
        line.remove_suffix(1);
    }
    return line;
}

/// ``order`` without the tokens that play verse ``code`` (``v1``, and its
/// sections ``v1a``...).
[[nodiscard]] std::string order_without(std::string_view order, std::string_view code)
{
    std::string out;
    for (const auto token : util::split_ws(order)) {
        if (base_verse_code(util::to_lower(token)) != code) {
            out += (out.empty() ? "" : " ") + std::string(token);
        }
    }
    return out;
}

/// The section of ``lines`` whose words start at ``first`` goes when it
/// has none left: its header, and the blank lines up to the next one. The
/// verse order no longer plays it, unless another section has its code.
void drop_if_wordless(std::vector<std::string>& lines, std::size_t first, std::string& order)
{
    std::size_t header = first;
    while (header > 0 && is_blank(lines[header - 1])) {
        --header;
    }
    if (header == 0 || !is_verse_header(without_cr(lines[header - 1]))) {
        return;
    }
    --header;
    std::size_t next = first;
    while (next < lines.size() && !is_verse_header(without_cr(lines[next]))) {
        if (!is_blank(lines[next])) {
            return;
        }
        ++next;
    }
    const auto label = without_cr(lines[header]);
    const auto code = label_to_code(label.substr(4, label.size() - 8));
    lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(header),
                lines.begin() + static_cast<std::ptrdiff_t>(next));
    const bool kept = std::any_of(lines.begin(), lines.end(), [&](const std::string& line) {
        const auto other = without_cr(line);
        return is_verse_header(other) && label_to_code(other.substr(4, other.size() - 8)) == code;
    });
    if (!kept) {
        order = order_without(order, code);
    }
}

/// OpenLP writes the key a song's chords are in as a chord, ``[=G]``, and
/// moves it with them when it transposes. Before the first words it is the
/// key they are written in, so it is the song's Key, over what the file's
/// key property says; it leaves the words (and a line or section it had to
/// itself), with a note when the Key changes. One later on is a change of
/// key, which stays in the words: the chords after it are moved from that
/// key, and the slides do not show it (``music::key_change_named``).
void take_leading_key_marker(ImportedSong& imported)
{
    auto& song = imported.song;
    auto lines = lines_of(song.lyrics);
    const auto first = std::find_if(lines.begin(), lines.end(), [](const std::string& line) {
        return !is_blank(line) && !is_verse_header(without_cr(line));
    });
    if (first == lines.end()) {
        return;
    }
    std::string& line = *first;
    const auto start = line.find_first_not_of(" \t");
    if (line[start] != '[') {
        return;
    }
    const auto close = line.find(']', start);
    if (close == std::string::npos) {
        return;
    }
    const auto marker = line.substr(start, close + 1 - start);
    const auto key = music::key_change_named(std::string_view(marker).substr(1, marker.size() - 2));
    if (!key) {
        return;
    }
    // The words start where it did.
    const auto rest = std::min(line.find_first_not_of(" \t", close + 1), line.size());
    line.erase(start, rest - start);
    const auto at = static_cast<std::size_t>(first - lines.begin());
    if (is_blank(line)) {
        lines.erase(first);
        drop_if_wordless(lines, at, song.verse_order);
    }
    song.lyrics.clear();
    for (std::size_t i = 0; i < lines.size(); ++i) {
        song.lyrics += (i > 0 ? "\n" : "") + lines[i];
    }

    const auto had = music::parse_key(song.key);
    if (had && music::same_sounding_key(*had, *key)) {
        return;
    }
    const auto old = util::trim(song.key);
    song.key = music::key_text(*key);
    imported.warnings.push_back("Key " + song.key + " taken from " + marker + " in the words"
                                + (old.empty() ? "" : ", not " + old));
}

/// A line that is a ChordPro directive: ``{name}`` or ``{name: value}``,
/// the name letters and underscores (and a selector's ``-``).
[[nodiscard]] bool is_chordpro_directive(std::string_view line)
{
    const auto t = util::trim_view(line);
    if (t.size() < 3 || t.front() != '{' || t.back() != '}') {
        return false;
    }
    std::size_t i = 1;
    while (i < t.size() && (util::is_alpha(t[i]) || t[i] == '_' || t[i] == '-')) {
        ++i;
    }
    return i > 1 && (t[i] == '}' || t[i] == ':' || t[i] == ' ');
}

/// Programs whose song files this app knows of but cannot read yet, by
/// extension, as the user is told.
[[nodiscard]] std::string_view unsupported_program(std::string_view extension)
{
    static constexpr std::pair<std::string_view, std::string_view> k_programs[] = {
        {".pro4", "ProPresenter 4"}, {".pro5", "ProPresenter 5"}, {".pro6", "ProPresenter 6"},
        {".ews", "EasyWorship"},     {".ewsx", "EasyWorship"},    {".sng", "SongBeamer"},
        {".sbsong", "SongShow Plus"}, {".qsp", "Quelea"},
    };
    for (const auto& [ext, program] : k_programs) {
        if (extension == ext) {
            return program;
        }
    }
    return {};
}

/// Documents that can start out as text, whatever their extension: what
/// they are, as the user is told, or nothing.
[[nodiscard]] std::string_view document_kind(std::string_view bytes)
{
    if (bytes.starts_with("%PDF-")) {
        return "PDF";
    }
    if (bytes.starts_with("{\\rtf")) {
        return "Rich Text";
    }
    return {};
}

/// Bytes that are not text: a NUL where no UTF-16 byte order mark explains it.
[[nodiscard]] bool looks_binary(std::string_view bytes)
{
    if (bytes.size() >= 2
        && ((bytes[0] == '\xFF' && bytes[1] == '\xFE') || (bytes[0] == '\xFE' && bytes[1] == '\xFF'))) {
        return false;
    }
    return bytes.substr(0, 8192).find('\0') != std::string_view::npos;
}

[[nodiscard]] bool has_lyrics(const std::vector<ImportedSong>& songs)
{
    return std::any_of(songs.begin(), songs.end(), [](const ImportedSong& s) {
        return !util::trim_view(s.song.lyrics).empty();
    });
}

}  // namespace

std::string_view song_format_name(SongFormat format) noexcept
{
    switch (format) {
    case SongFormat::OpenLyrics:
        return "OpenLyrics";
    case SongFormat::SeventhSlide:
        return "SeventhSlide";
    case SongFormat::OpenSong:
        return "OpenSong";
    case SongFormat::ChordPro:
        return "ChordPro";
    case SongFormat::SongSelectText:
        return "SongSelect text";
    case SongFormat::SongSelectUsr:
        return "SongSelect file";
    case SongFormat::PlainText:
        return "Plain text";
    }
    return "Unknown";
}

SongFormat detect_song_format(std::string_view name, std::string_view text)
{
    const auto t = util::trim_view(text);
    if (!t.empty() && t.front() == '<') {
        if (util::contains_ci(t, "openlyrics.info") || t.find("<properties") != std::string_view::npos
            || t.find("<verse") != std::string_view::npos) {
            return t.find("createdIn=\"SeventhSlide") != std::string_view::npos ? SongFormat::SeventhSlide
                                                                                : SongFormat::OpenLyrics;
        }
        return t.find("<lyrics") != std::string_view::npos ? SongFormat::OpenSong
                                                            : SongFormat::OpenLyrics;
    }
    const auto lines = split_lines(t);
    if (!lines.empty() && util::trim_view(lines.front()) == "[File]") {
        return SongFormat::SongSelectUsr;
    }
    const auto ext = extension_of(name);
    if ((ext == ".usr" || ext == ".bin")
        && std::any_of(lines.begin(), lines.end(),
                       [](std::string_view l) { return util::starts_with_ci(l, "Words="); })) {
        return SongFormat::SongSelectUsr;
    }
    if (std::any_of(lines.begin(), lines.end(), is_chordpro_directive)) {
        return SongFormat::ChordPro;
    }
    if (ccli_footer_start(lines) < lines.size()) {
        return SongFormat::SongSelectText;
    }
    return SongFormat::PlainText;
}

SongFile read_song_bytes(std::string_view name, std::string_view bytes)
{
    SongFile out;
    out.name = std::string(name);
    const auto ext = extension_of(name);
    if (const auto program = unsupported_program(ext); !program.empty()) {
        out.format_name = std::string(program);
        out.error = k_not_supported;
        return out;
    }
    if (const auto kind = document_kind(bytes); !kind.empty()) {
        out.format_name = std::string(kind);
        out.error = k_not_supported;
        return out;
    }
    if (looks_binary(bytes)) {
        // A ChordPro .pro is text; ProPresenter 7's is not.
        if (ext == ".pro") {
            out.format_name = "ProPresenter 7";
            out.error = k_not_supported;
        } else {
            out.error = k_not_recognized;
        }
        return out;
    }
    const auto text = util::decode_text(bytes);
    const auto title = stem_of(name);
    const auto format = detect_song_format(name, text);
    try {
        switch (format) {
        case SongFormat::OpenLyrics:
        case SongFormat::SeventhSlide:
            out.songs = read_openlyrics(text, title);
            break;
        case SongFormat::OpenSong:
            out.songs = read_opensong(text, title);
            break;
        case SongFormat::ChordPro:
            out.songs = read_chordpro(text, title);
            break;
        case SongFormat::SongSelectText:
            out.songs = read_lyrics_text(text, title, true);
            break;
        case SongFormat::PlainText:
            out.songs = read_lyrics_text(text, title, false);
            break;
        case SongFormat::SongSelectUsr:
            out.songs = read_songselect_usr(text, title);
            break;
        }
    } catch (const std::exception& e) {
        out.songs.clear();
        // XML that never said it was a song (a web page) is not a broken song.
        if (text.find("<song") == std::string::npos) {
            out.error = k_not_recognized;
        } else {
            out.error = "Damaged file";
            out.detail = e.what();
        }
        return out;
    }
    for (auto& song : out.songs) {
        if (song.format == SongFormat::OpenLyrics) {
            take_leading_key_marker(song);
        }
    }
    if (!has_lyrics(out.songs)) {
        out.songs.clear();
        // XML that is no kind of song, or a song without words.
        const auto t = util::trim_view(text);
        out.error = t.starts_with('<') && t.find("<song") == std::string_view::npos
                        ? k_not_recognized
                        : "No lyrics found";
        return out;
    }
    // A file of several songs may hold an empty one (a stray {new_song}).
    std::erase_if(out.songs, [](const ImportedSong& s) { return util::trim_view(s.song.lyrics).empty(); });
    return out;
}

SongFile read_song_file(const std::filesystem::path& path)
{
    const auto name = path.filename().string();
    SongFile out;
    out.name = name;
    std::error_code size_error;
    if (const auto size = std::filesystem::file_size(path, size_error);
        !size_error && size > k_max_song_file_bytes) {
        out.error = k_not_recognized;
        return out;
    }
    out.error = "Could not read file";
    try {
        const auto bytes = util::read_file(path, k_max_song_file_bytes);
        return bytes ? read_song_bytes(name, *bytes) : out;
    } catch (const std::exception&) {
        return out;
    }
}

}  // namespace seventhslide::parse
