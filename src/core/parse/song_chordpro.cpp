// ChordPro song files; see song_readers.hpp.
//
// The directives people use (chordpro.org, ChordPro 6): metadata such as
// {title: } and {key: }, sections as {start_of_verse: Verse 2} ... {end_of_verse}
// or, as SongSelect writes them, a {comment: Chorus} heading (met again with
// nothing under it, a repeat), {chorus} to repeat the chorus, and
// {new_page} for a slide break. [G] chords are the app's own chord markup.
// SongSelect ends a file with its CCLI footer, read as in its text files.

#include "song_readers.hpp"

#include <seventhslide/model/author.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/music/key.hpp>
#include <seventhslide/music/transpose.hpp>
#include <seventhslide/parse/song_sections.hpp>
#include <seventhslide/util/strings.hpp>

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <utility>

namespace seventhslide::parse {
namespace {

struct Directive {
    std::string name;
    std::string value;
    /// Its value comes after a colon.
    bool colon = false;
};

/// ``{name: value}``, ``{name value}`` or ``{name}``; nullopt for a line
/// that is not one.
[[nodiscard]] std::optional<Directive> directive_of(std::string_view line)
{
    const auto t = util::trim_view(line);
    if (t.size() < 3 || t.front() != '{' || t.back() != '}') {
        return std::nullopt;
    }
    const auto body = t.substr(1, t.size() - 2);
    std::size_t end = 0;
    while (end < body.size() && (util::is_alnum(body[end]) || body[end] == '_' || body[end] == '-')) {
        ++end;
    }
    if (end == 0 || (end < body.size() && body[end] != ':' && !util::is_space(body[end]))) {
        return std::nullopt;
    }
    Directive d{util::to_lower(body.substr(0, end)), {}};
    auto value = body.substr(end);
    if (value.starts_with(':')) {
        d.colon = true;
        value.remove_prefix(1);
    }
    d.value = util::trim(value);
    return d;
}

/// The field ``{meta: name value}`` sets; nullopt when it names none. A
/// field is never "meta" itself, so a line nests no deeper than once.
[[nodiscard]] std::optional<Directive> meta_field(std::string_view value)
{
    const auto space = value.find_first_of(" \t");
    if (space == std::string_view::npos) {
        return std::nullopt;
    }
    Directive field{util::to_lower(value.substr(0, space)), util::trim(value.substr(space + 1))};
    if (field.name == "meta") {
        return std::nullopt;
    }
    return field;
}

[[nodiscard]] bool is_any(std::string_view name, std::initializer_list<std::string_view> names)
{
    return std::find(names.begin(), names.end(), name) != names.end();
}

/// The section a ``start_of_X`` (or its short form) begins: X's type, or
/// what its label says ("{sov: Chorus}" is a chorus).
[[nodiscard]] std::optional<SectionHeading> section_start(const Directive& d)
{
    std::string kind;
    if (d.name.starts_with("start_of_")) {
        kind = d.name.substr(9);
    } else if (d.name == "sov") {
        kind = "verse";
    } else if (d.name == "soc") {
        kind = "chorus";
    } else if (d.name == "sob") {
        kind = "bridge";
    } else {
        return std::nullopt;
    }
    if (auto label = heading_label(d.value)) {
        return label;
    }
    if (auto heading = heading_label(kind)) {
        return heading;
    }
    return SectionHeading{"Other", 0};
}

/// Sections whose content is not words: tabs, grids, notation.
[[nodiscard]] bool is_non_lyric_block(std::string_view name)
{
    return is_any(name, {"start_of_tab", "sot", "start_of_grid", "sog", "start_of_abc",
                         "start_of_ly", "start_of_svg", "start_of_textblock"});
}

[[nodiscard]] bool is_block_end(std::string_view name)
{
    return name.starts_with("end_of_") || is_any(name, {"eov", "eoc", "eob", "eot", "eog"});
}

/// A directive only ChordPro writes: a block, page or song mark, or a value
/// under a name ``SongReader`` reads. A name that is also a plain word ("key",
/// "c") needs its colon. ``{chorus}`` is a heading in plain text, so not one.
[[nodiscard]] bool is_chordpro_only(const Directive& d)
{
    const auto name = std::string_view(d.name).substr(0, d.name.find('-'));
    if (name.starts_with("start_of_") || is_block_end(name)
        || is_any(name, {"sov", "soc", "sob", "sot", "sog", "new_song", "ns", "new_page", "np",
                         "new_physical_page", "npp", "column_break", "colb"})) {
        return true;
    }
    if (!d.value.empty()
        && is_any(name, {"title", "subtitle", "artist", "composer", "lyricist", "arranger",
                         "copyright", "ccli", "ccli_song_number", "meta", "comment",
                         "comment_italic", "comment_box", "define"})) {
        return true;
    }
    return d.colon
        && is_any(name, {"t", "st", "su", "author", "key", "topic", "topics", "keywords", "theme",
                         "themes", "capo", "transpose", "tempo", "time", "album", "year",
                         "duration", "c", "ci", "cb", "highlight"});
}

/// SongSelect sets chords on held syllables apart: "word - [G]" for
/// "word[G]". The dashes go.
[[nodiscard]] std::string tighten_chords(std::string_view line)
{
    // Each pass reads the line once. Taking a dash out never makes another:
    // the "[" it leaves follows no space, and the "]" is followed by none.
    std::string before;
    before.reserve(line.size());
    std::size_t from = 0;
    for (auto at = line.find(" - ["); at != std::string_view::npos; at = line.find(" - [", from)) {
        before.append(line.substr(from, at - from));
        while (!before.empty() && before.back() == ' ') {
            before.pop_back();
        }
        from = at + 3;
    }
    before.append(line.substr(from));

    std::string out;
    out.reserve(before.size());
    from = 0;
    for (auto at = before.find("] - "); at != std::string::npos; at = before.find("] - ", from)) {
        out.append(before, from, at + 1 - from);
        from = at + 4;
        while (from < before.size() && before[from] == ' ') {
            ++from;
        }
    }
    out.append(before, from);
    return out;
}

/// ``line`` without its chords, as a title from the first line of words.
[[nodiscard]] std::string without_chords(std::string_view line)
{
    std::string out;
    bool in_chord = false;
    for (const char ch : line) {
        if (ch == '[') {
            in_chord = true;
        } else if (ch == ']') {
            in_chord = false;
        } else if (!in_chord) {
            out.push_back(ch);
        }
    }
    out = util::trim(out);
    while (!out.empty() && std::string_view(".,;:!?").find(out.back()) != std::string_view::npos) {
        out.pop_back();
    }
    return out;
}

class SongReader {
public:
    explicit SongReader(std::string_view fallback_title)
        : fallback_title_(fallback_title)
    {
        imported_.format = SongFormat::ChordPro;
    }

    void directive(const Directive& d)
    {
        if (d.name.find('-') != std::string::npos) {
            return;  // a selector's variant ({title-guitar: }): the plain one wins
        }
        if (in_skipped_block_) {
            if (is_block_end(d.name)) {
                in_skipped_block_ = false;
            }
            return;
        }
        if (is_non_lyric_block(d.name)) {
            builder_.end();
            in_skipped_block_ = true;
            if (!warned_block_) {
                imported_.warnings.emplace_back("Dropped tabs and chord grids");
                warned_block_ = true;
            }
            return;
        }
        if (auto start = section_start(d)) {
            builder_.begin(start->type, start->number);
            in_environment_ = true;
            return;
        }
        if (is_block_end(d.name)) {
            builder_.end();
            in_environment_ = false;
            return;
        }
        if (d.name == "chorus") {
            const auto label = heading_label(d.value);
            builder_.begin("Chorus", label ? label->number : 0);
            builder_.end();
            return;
        }
        if (is_any(d.name, {"comment", "c", "comment_italic", "ci", "comment_box", "cb", "highlight"})) {
            if (auto heading = heading_label(d.value)) {
                builder_.begin(heading->type, heading->number);
                in_environment_ = false;
            } else if (!d.value.empty()) {
                notes_.push_back(d.value);
            }
            return;
        }
        if (is_any(d.name, {"new_page", "np", "new_physical_page", "npp", "column_break", "colb"})) {
            builder_.slide_break();
            return;
        }
        if (d.name == "meta") {
            if (const auto field = meta_field(d.value)) {
                metadata(field->name, field->value);
            }
            return;
        }
        metadata(d.name, d.value);
    }

    void line(std::string_view raw)
    {
        if (in_skipped_block_) {
            return;
        }
        const auto trimmed = util::trim_view(raw);
        if (trimmed.empty()) {
            // Outside a {start_of_...} block a blank line ends a verse.
            if (!in_environment_ && builder_.open_has_lines()) {
                builder_.end();
            }
            return;
        }
        if (trimmed.front() == '#') {
            return;
        }
        const auto tightened = tighten_chords(trimmed);
        if (first_line_.empty()) {
            first_line_ = without_chords(tightened);
        }
        builder_.line(model::escape_markup_text(std::exchange(key_change_, {}) + tightened));
    }

    void footer(const std::vector<std::string_view>& lines)
    {
        auto footer = read_ccli_footer(lines);
        model::Song& song = imported_.song;
        if (song.ccli_song_number.empty()) {
            song.ccli_song_number = footer.ccli_number;
        }
        if (song.copyright.empty()) {
            song.copyright = footer.copyright;
        }
        if (song.authors.empty()) {
            for (auto& name : footer.authors) {
                song.authors.emplace_back(std::move(name));
            }
        }
    }

    [[nodiscard]] bool empty() const { return builder_.empty() && imported_.song.title.empty(); }

    [[nodiscard]] bool has_words() const { return !builder_.empty(); }

    [[nodiscard]] ImportedSong finish()
    {
        model::Song& song = imported_.song;
        auto built = builder_.finish();
        song.lyrics = std::move(built.lyrics);
        song.verse_order = std::move(built.verse_order);
        if (song.title.empty()) {
            song.title = first_line_.empty() ? fallback_title_ : first_line_;
        }
        song.topics = model::normalize_song_topics(topics_);
        notes_.insert(notes_.begin(), info_.begin(), info_.end());
        for (std::size_t i = 0; i < notes_.size(); ++i) {
            song.comments += (i > 0 ? "\n" : "") + notes_[i];
        }
        return std::move(imported_);
    }

private:
    void add_authors(std::string_view value, std::string_view role)
    {
        model::Song& song = imported_.song;
        for (auto& name : split_names(value, true)) {
            const auto match = std::find_if(song.authors.begin(), song.authors.end(),
                                            [&](const model::Author& a) { return a.name == name; });
            model::Author& author = match != song.authors.end() ? *match : song.authors.emplace_back(std::move(name));
            if (!role.empty()) {
                author.add_role(model::AuthorRole{std::string(role), {}});
            }
        }
    }

    void metadata(const std::string& name, const std::string& value)
    {
        model::Song& song = imported_.song;
        if (value.empty()) {
            return;
        }
        if (is_any(name, {"title", "t"})) {
            if (song.title.empty()) {
                song.title = value;
            }
        } else if (is_any(name, {"subtitle", "st", "su"})) {
            info_.push_back("Subtitle: " + value);
        } else if (name == "artist") {
            add_authors(value, {});
        } else if (name == "composer") {
            add_authors(value, model::k_author_role_music);
        } else if (is_any(name, {"lyricist", "author"})) {
            add_authors(value, model::k_author_role_words);
        } else if (name == "arranger") {
            add_authors(value, model::k_author_role_arrangement);
        } else if (name == "copyright") {
            song.copyright += (song.copyright.empty() ? "" : "; ") + value;
        } else if (name == "ccli" || name == "ccli_song_number") {
            song.ccli_song_number = value;
        } else if (name == "key") {
            // The first is the song's; a later one, once the words have
            // started, changes key on the next line, as OpenLP's [=D] does
            // (unless it names the key already in force). One that names no
            // key is kept as a note.
            if (song.key.empty()) {
                song.key = value;
                key_in_force_ = music::parse_key(value);
            } else if (!builder_.empty()) {
                const auto key = music::parse_key(value);
                if (!key) {
                    info_.push_back("Key: " + value);
                } else if (!key_in_force_ || !music::same_sounding_key(*key_in_force_, *key)) {
                    key_change_ = "[" + music::key_change_text(*key) + "]";
                    key_in_force_ = key;
                }
            }
        } else if (is_any(name, {"topic", "topics", "keywords", "theme", "themes"})) {
            for (auto& topic : split_names(value, true)) {
                topics_.push_back(std::move(topic));
            }
        } else if (name == "capo") {
            // "{capo: 3}", or "3rd fret"; what names no fret is kept as a note.
            if (const auto fret = capo_fret_named(value)) {
                song.capo = *fret;
            } else {
                info_.push_back("Capo: " + value);
            }
        } else if (name == "transpose") {
            // It moves the chords after it. Before the words, that is every
            // chord, as the song's own move; part way through, the song is
            // played as written and the import says so.
            const auto semitones = util::parse_leading_int(value);
            if (!semitones) {
                return;
            }
            if (builder_.empty()) {
                song.transpose = music::transpose_amount(*semitones);
            } else if (!warned_transpose_) {
                imported_.warnings.emplace_back("Played as written: a {transpose} part way through");
                warned_transpose_ = true;
            }
        } else if (is_any(name, {"tempo", "time", "album", "year", "duration"})) {
            std::string label = name;
            label.front() = util::to_upper(label.front());
            info_.push_back(label + ": " + value);
        }
        // Everything else (chord definitions, fonts, the licence) is not the song's.
    }

    std::string fallback_title_;
    ImportedSong imported_;
    SongBuilder builder_;
    std::vector<std::string> topics_;
    /// Facts with no field (tempo, time), then notes from {comment}s.
    std::vector<std::string> info_;
    std::vector<std::string> notes_;
    std::string first_line_;
    bool in_environment_ = false;
    bool in_skipped_block_ = false;
    bool warned_block_ = false;
    bool warned_transpose_ = false;
    /// A {key} part way through, as the marker the next line starts with.
    std::string key_change_;
    /// The key the chords are in where the words have got to, as far as
    /// the {key}s say.
    std::optional<music::Key> key_in_force_;
};

[[nodiscard]] bool is_footer_line(std::string_view line)
{
    const auto t = util::trim_view(line);
    return util::starts_with_ci(t, "CCLI") || t.starts_with("©");
}

}  // namespace

bool has_chordpro_directive(const std::vector<std::string_view>& lines, bool named_chordpro)
{
    return std::ranges::any_of(lines, [&](std::string_view line) {
        const auto d = directive_of(line);
        return d && (named_chordpro || is_chordpro_only(*d));
    });
}

std::vector<ImportedSong> read_chordpro(std::string_view text, std::string_view fallback_title)
{
    const auto lines = split_lines(text);
    std::vector<ImportedSong> out;
    SongReader reader(fallback_title);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto line = lines[i];
        if (const auto d = directive_of(line)) {
            if (is_any(d->name, {"new_song", "ns"})) {
                if (!reader.empty()) {
                    out.push_back(reader.finish());
                }
                reader = SongReader(fallback_title);
                continue;
            }
            reader.directive(*d);
            continue;
        }
        // Since 2023 SongSelect puts the writers on a line of their own just
        // before "CCLI Song #".
        const bool writers_line = i + 1 < lines.size()
            && util::starts_with_ci(util::trim_view(lines[i + 1]), "CCLI Song")
            && !util::trim_view(line).empty() && (i == 0 || util::trim_view(lines[i - 1]).empty())
            && !heading_label(line);
        if (writers_line || is_footer_line(line)) {
            // Above the words it is one fact, and the song goes on.
            if (!reader.has_words()) {
                reader.footer({line});
                continue;
            }
            // The footer runs to the next song or the end.
            std::size_t end = i;
            while (end < lines.size()) {
                const auto d = directive_of(lines[end]);
                if (d && is_any(d->name, {"new_song", "ns"})) {
                    break;
                }
                ++end;
            }
            reader.footer({lines.begin() + static_cast<std::ptrdiff_t>(i),
                           lines.begin() + static_cast<std::ptrdiff_t>(end)});
            i = end - 1;
            continue;
        }
        reader.line(line);
    }
    if (!reader.empty()) {
        out.push_back(reader.finish());
    }
    return out;
}

}  // namespace seventhslide::parse
