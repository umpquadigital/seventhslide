#pragma once

// A song as a printed sheet: its title and credits at the top, each section
// under a heading (VERSE 1, CHORUS) with its chords over the words, and the
// song's CCLI number and copyright at the end. What is on the sheet is decided
// here; painting it on pages is the app's (song_sheet_pdf.hpp).
// Plain C++20 (no Qt).

#include "seventhslide/layout/chords.hpp"
#include "seventhslide/model/content.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::build {

/// The order a sheet prints a song's sections in.
enum class SheetOrder {
    /// Each section once, as the song editor lists them.
    Listed,
    /// As an arrangement plays them: a chorus sung after every verse is
    /// printed after every verse.
    Arranged,
};

struct SongSheetOptions {
    /// Print the chords over the words, as the song is played (its key and
    /// transpose, never capo shapes). Off: the words alone.
    bool chords = true;
    SheetOrder order = SheetOrder::Listed;
    /// ``Arranged``: the arrangement (its id in the song's theme map) whose
    /// play order is printed. Empty, or an id the song does not have: the
    /// song's own play order, which is its current arrangement's. A song
    /// with no play order prints as ``Listed``.
    std::string arrangement_id;
};

struct SheetSection {
    /// What the section is printed under: ``VERSE 1``, or ``CHORUS`` when the
    /// song has only the one.
    std::string heading;
    /// Its lines as written, each a chord line (``layout::parse_chord_line``)
    /// with its chords spelled as printed sheets spell them (``F#m``, ``Bb``);
    /// without chords when the sheet has none.
    std::vector<layout::ChordLine> lines;

    [[nodiscard]] bool operator==(const SheetSection&) const = default;
};

struct SongSheet {
    std::string title;
    /// The writers' names, `` | `` between them; empty for none.
    std::string credits;
    /// ``Key - D`` on a sheet with chords whose song names its key; else empty.
    std::string key_line;
    std::vector<SheetSection> sections;
    /// Whether any line of it carries a chord.
    bool has_chords = false;
    /// The lines printed at the end, each centred: the song's CCLI number,
    /// its copyright as written and the church's CCLI licence, those it has.
    std::vector<std::string> footer;
    /// Whether the footer starts with the song's CCLI number, which is
    /// printed bold.
    bool footer_numbered = false;

    [[nodiscard]] bool operator==(const SongSheet&) const = default;
};

/// ``song`` as a sheet prints it, under ``options``. ``ccli_licence_number``
/// is the church's (``session::Session::ccli_licence_number``); empty for none.
[[nodiscard]] SongSheet song_sheet(const model::Song& song,
                                   const SongSheetOptions& options,
                                   std::string_view ccli_licence_number = {});

/// The play order an ``Arranged`` sheet of ``song`` prints for
/// ``arrangement_id`` (as ``SongSheetOptions`` names one): lower case, without
/// its theme changes and title slides. Empty when it has none. The song's
/// current arrangement plays the song's own order (``verse_order``).
[[nodiscard]] std::string sheet_play_order(const model::Song& song, std::string_view arrangement_id = {});

/// Whether ``song``'s lyrics hold any chord.
[[nodiscard]] bool song_has_chords(const model::Song& song);

/// A chord's label (``layout::ChordCell::chord``) as a sheet prints it: the
/// root and any minor mark (``m``, ``mi``, ``min``, ``-``) at full size, the rest of its name raised, then
/// a bass note at full size. ``A7`` is A and 7 raised; ``D7/F♯`` is D, 7
/// raised, then /F♯; ``Bm`` and ``A/C♯`` raise nothing. A label that is no
/// chord name (``x2``) is all ``base``.
struct SheetChordParts {
    std::string base;
    std::string raised;
    std::string bass;

    [[nodiscard]] bool operator==(const SheetChordParts&) const = default;
};
[[nodiscard]] SheetChordParts sheet_chord_parts(std::string_view label);

}  // namespace seventhslide::build
