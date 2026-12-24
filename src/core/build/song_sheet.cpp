#include "seventhslide/build/song_sheet.hpp"

#include "seventhslide/layout/song_key.hpp"
#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/music/chord.hpp"
#include "seventhslide/music/note.hpp"
#include "seventhslide/parse/lyrics_blocks.hpp"
#include "seventhslide/parse/song_sections.hpp"
#include "seventhslide/theme/song_theme_pack.hpp"
#include "seventhslide/util/find.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <set>
#include <utility>

namespace seventhslide::build {

namespace {

/// How long the accidental at the start of ``text`` is (``#``, ``b``, ``♯``
/// or ``♭``); 0 for none.
[[nodiscard]] std::size_t accidental_length(std::string_view text) noexcept
{
    if (text.starts_with(music::k_sharp_sign) || text.starts_with(music::k_flat_sign)) {
        return music::k_sharp_sign.size();
    }
    if (!text.empty() && (text.front() == '#' || text.front() == 'b')) {
        return 1;
    }
    return 0;
}

[[nodiscard]] bool is_note_letter(char c) noexcept
{
    return c >= 'A' && c <= 'G';
}

/// Whether ``text`` is a note name alone: a letter and perhaps an accidental.
[[nodiscard]] bool is_note_name(std::string_view text) noexcept
{
    return !text.empty() && is_note_letter(text.front())
           && accidental_length(text.substr(1)) == text.size() - 1;
}

/// The first of ``verses`` that ``code`` of a play order (``v1``, ``c1a``)
/// plays, as ``parse::parse_verses`` matches the two, or null.
[[nodiscard]] const parse::LabelledVerse* verse_for(std::string_view code,
                                                    const std::vector<parse::LabelledVerse>& verses)
{
    return util::find_by(verses, parse::base_verse_code(code), [](const parse::LabelledVerse& verse) {
        return parse::label_to_code(verse.label);
    });
}

/// The heading of the section ``code`` (``v1``, ``c1a``): its type, numbered
/// when ``codes``, those of all the song's sections, have more of that type;
/// else the label it was written under (``label``) as the editor shows it.
[[nodiscard]] std::string heading_of(std::string_view code,
                                     std::string_view label,
                                     const std::set<std::string>& codes)
{
    const auto named = parse::verse_label_from_code(code);
    if (named.type.empty()) {
        return util::to_upper(parse::verse_display_name(label));
    }
    const auto of_type = std::ranges::count_if(
        codes, [&](const std::string& other) { return other.front() == code.front(); });
    return util::to_upper(named.type) + (of_type > 1 ? ' ' + std::to_string(named.number) : "");
}

/// ``text`` (a chord or a key as shown) spelled as a printed sheet spells
/// it: ``#`` and ``b`` for ♯ and ♭.
[[nodiscard]] std::string printed_spelling(std::string_view text)
{
    return util::replace_all(util::replace_all(text, music::k_sharp_sign, "#"), music::k_flat_sign, "b");
}

/// The lines of a section's ``body`` as the sheet prints them: slide breaks
/// and blank lines left out, changes of key unshown, chords kept or not and
/// spelled with ``#`` and ``b``.
[[nodiscard]] std::vector<layout::ChordLine> sheet_lines(std::string_view body, bool chords)
{
    std::vector<layout::ChordLine> lines;
    for (const auto raw : parse::split_lines(body)) {
        const auto trimmed = util::trim_view(raw);
        if (trimmed.empty() || parse::is_verse_header(trimmed)
            || model::is_forced_split_marker(util::trim_view(model::strip_markup_tags(trimmed)))) {
            continue;
        }
        const auto text = layout::without_key_changes(trimmed);
        auto line = layout::parse_chord_line(chords ? text : layout::strip_chords(text));
        for (auto& item : line.items) {
            if (item.cell.chord) {
                item.cell.chord = printed_spelling(*item.cell.chord);
            }
        }
        const bool any = std::ranges::any_of(line.items, [](const layout::ChordLineItem& item) {
            return item.kind == layout::ChordItemKind::Cell
                   && (item.cell.chord.has_value() || !item.cell.syllable.empty());
        });
        if (any) {
            lines.push_back(std::move(line));
        }
    }
    return lines;
}

[[nodiscard]] std::string credits_of(const model::Song& song)
{
    std::vector<std::string> names;
    for (const auto& author : song.authors) {
        if (auto name = util::trim(author.name); !name.empty()) {
            names.push_back(std::move(name));
        }
    }
    return util::join(names, " | ");
}

[[nodiscard]] std::vector<std::string> footer_of(const model::Song& song, std::string_view licence)
{
    std::vector<std::string> out;
    if (const auto number = util::trim(song.ccli_song_number); !number.empty()) {
        out.push_back("CCLI Song # " + number);
    }
    // The copyright as the song has it, never added to.
    if (auto copyright = util::trim(song.copyright); !copyright.empty()) {
        out.push_back(std::move(copyright));
    }
    if (const auto number = util::trim(licence); !number.empty()) {
        out.push_back("CCLI License # " + number);
    }
    return out;
}

}  // namespace

SongSheet song_sheet(const model::Song& song, const SongSheetOptions& options, std::string_view ccli_licence_number)
{
    SongSheet sheet;
    sheet.title = util::trim(song.title);
    sheet.credits = credits_of(song);
    sheet.footer = footer_of(song, ccli_licence_number);
    sheet.footer_numbered = !util::trim(song.ccli_song_number).empty();

    // Chords as the song is played: its lyrics with them moved there.
    const auto lyrics = options.chords ? layout::lyrics_as_played(song) : song.lyrics;
    const auto listed = parse::labelled_verses(lyrics);
    std::set<std::string> codes;
    for (const auto& verse : listed) {
        codes.insert(parse::label_to_code(verse.label));
    }

    const auto add = [&](std::string heading, std::string_view body) {
        auto lines = sheet_lines(body, options.chords);
        if (!lines.empty()) {
            sheet.sections.push_back({std::move(heading), std::move(lines)});
        }
    };
    const auto order = options.order == SheetOrder::Arranged ? sheet_play_order(song, options.arrangement_id)
                                                              : std::string();
    // A play order that names nothing in the lyrics prints them as listed.
    if (std::ranges::any_of(util::split_ws(order), [&](std::string_view code) {
            return verse_for(code, listed) != nullptr;
        })) {
        const auto blocks = parse::parse_verses(lyrics, order, true);
        for (std::size_t i = 0; i < blocks.size(); ++i) {
            const auto& code = blocks.verse_codes[i];
            if (!parse::is_title_code(code)) {
                const auto* verse = verse_for(code, listed);
                add(heading_of(code, verse ? verse->label : code, codes), blocks.verses[i]);
            }
        }
    } else {
        for (const auto& verse : listed) {
            const auto code = parse::label_to_code(verse.label);
            if (!parse::is_title_code(code)) {
                add(heading_of(code, verse.label, codes), verse.content);
            }
        }
    }

    for (const auto& section : sheet.sections) {
        for (const auto& line : section.lines) {
            for (const auto& item : line.items) {
                // A note in brackets (``[x2]``) is printed, but is no chord.
                if (item.kind == layout::ChordItemKind::Cell && item.cell.chord
                    && music::parse_chord(*item.cell.chord)) {
                    sheet.has_chords = true;
                }
            }
        }
    }
    if (sheet.has_chords) {
        if (const auto key = layout::playing_key_text(song); !key.empty()) {
            sheet.key_line = "Key - " + printed_spelling(key);
        }
    }
    return sheet;
}

std::string sheet_play_order(const model::Song& song, std::string_view arrangement_id)
{
    // The song's own order is its current arrangement's, as it plays: that
    // arrangement's stored order can be behind it.
    std::string order = song.verse_order;
    if (!arrangement_id.empty()) {
        const auto map = theme::SongThemeMap::from_json(song.theme_map);
        const auto* named = util::find_by(map.arrangements(), arrangement_id, &theme::SongArrangement::id);
        if (named && arrangement_id != map.active()) {
            order = named->order;
        }
    }
    order = util::to_lower(order);
    auto codes = util::split_ws(order);
    std::erase_if(codes, [](std::string_view code) {
        return parse::is_title_code(code) || parse::is_theme_code(code);
    });
    return util::join(codes, " ");
}

bool song_has_chords(const model::Song& song)
{
    return layout::has_chords(song.lyrics) && !layout::chords_in(song.lyrics).empty();
}

SheetChordParts sheet_chord_parts(std::string_view label)
{
    SheetChordParts out;
    const auto ascii = printed_spelling(label);
    if (label.empty() || !is_note_letter(label.front()) || !music::parse_chord(ascii)) {
        out.base = std::string(label);
        return out;
    }
    const std::size_t root = 1 + accidental_length(label.substr(1));
    // A bass note follows the last slash; ``6/9`` has none.
    std::size_t bass = label.size();
    if (const auto slash = label.rfind('/'); slash != std::string_view::npos && slash >= root
                                             && is_note_name(label.substr(slash + 1))) {
        bass = slash;
    }
    const auto quality = label.substr(root, bass - root);
    const std::size_t minor = music::minor_mark_length(quality);
    out.base = std::string(label.substr(0, root + minor));
    out.raised = std::string(quality.substr(minor));
    out.bass = std::string(label.substr(bass));
    return out;
}

}  // namespace seventhslide::build
