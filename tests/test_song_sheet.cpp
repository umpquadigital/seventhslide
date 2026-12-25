// A song as a printed sheet (build/song_sheet.hpp): its sections in either
// order, with chords or without, and how a chord is set.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/build/song_sheet.hpp>
#include <seventhslide/model/rich_text.hpp>

#include <nlohmann/json.hpp>

#include <string>
#include <vector>

using seventhslide::build::SheetChordParts;
using seventhslide::build::SheetOrder;
using seventhslide::build::sheet_chord_parts;
using seventhslide::build::song_sheet;
using seventhslide::build::SongSheet;
using seventhslide::build::SongSheetOptions;
using seventhslide::model::Song;

namespace {

[[nodiscard]] Song hymn()
{
    return {.title = "Holy Holy Holy",
            .lyrics = "---[Verse:1]---\n[D]Holy [Bm]holy [A7]ho - [D]ly\nLord God [D7/F#]Almighty\n"
                      "[---][---]\nEarly in the morning\n\n"
                      "---[Chorus:1]---\n[G]Holy holy holy\n\n"
                      "---[Verse:2]---\nHoly holy holy [G]all the saints",
            .verse_order = "TH1 v1 c1 v2 c1",
            .authors = {"John Bacchus Dykes", "Reginald Heber"},
            .copyright = "Words: Public Domain",
            .ccli_song_number = "1156",
            .key = "D"};
}

/// The words of every line of ``sheet``'s section ``s``.
[[nodiscard]] std::vector<std::string> words_of(const SongSheet& sheet, std::size_t s)
{
    std::vector<std::string> out;
    for (const auto& line : sheet.sections.at(s).lines) {
        out.push_back(seventhslide::model::plain_text(seventhslide::layout::chord_items_lyric(line.items)));
    }
    return out;
}

/// The chords of ``sheet``'s section ``s``, in order.
[[nodiscard]] std::vector<std::string> chords_of(const SongSheet& sheet, std::size_t s)
{
    std::vector<std::string> out;
    for (const auto& line : sheet.sections.at(s).lines) {
        for (const auto& item : line.items) {
            if (item.kind == seventhslide::layout::ChordItemKind::Cell && item.cell.chord) {
                out.push_back(*item.cell.chord);
            }
        }
    }
    return out;
}

[[nodiscard]] std::vector<std::string> headings_of(const SongSheet& sheet)
{
    std::vector<std::string> out;
    for (const auto& section : sheet.sections) {
        out.push_back(section.heading);
    }
    return out;
}

}  // namespace

TEST_CASE("A song sheet lists each section once, as the verses list has them", "[song_sheet]")
{
    const auto sheet = song_sheet(hymn(), {}, "998877");
    CHECK(sheet.title == "Holy Holy Holy");
    CHECK(sheet.credits == "John Bacchus Dykes | Reginald Heber");
    CHECK(sheet.key_line == "Key - D");
    CHECK(sheet.has_chords);
    // A type the song has one of goes unnumbered.
    CHECK(headings_of(sheet) == std::vector<std::string>{"VERSE 1", "CHORUS", "VERSE 2"});
    // A slide break is not printed.
    CHECK(words_of(sheet, 0)
          == std::vector<std::string>{"Holy holy ho - ly", "Lord God Almighty", "Early in the morning"});
    CHECK(chords_of(sheet, 0) == std::vector<std::string>{"D", "Bm", "A7", "D", "D7/F#"});
    // The copyright is printed as the song has it.
    CHECK(sheet.footer
          == std::vector<std::string>{"CCLI Song # 1156", "Words: Public Domain", "CCLI License # 998877"});
    CHECK(sheet.footer_numbered);

    auto owned = hymn();
    owned.copyright = "2011 Some Music";
    owned.ccli_song_number.clear();
    const auto owned_sheet = song_sheet(owned, {});
    CHECK(owned_sheet.footer == std::vector<std::string>{"2011 Some Music"});
    CHECK_FALSE(owned_sheet.footer_numbered);

    // A writer without a name leaves no gap in the credits.
    owned.authors = {" ", "Reginald Heber ", "", "John Bacchus Dykes"};
    CHECK(song_sheet(owned, {}).credits == "Reginald Heber | John Bacchus Dykes");
}

TEST_CASE("A song sheet heads a section as it was written", "[song_sheet]")
{
    Song song;
    song.title = "Parts";
    // One chorus written in two parts apart is still the only chorus; a
    // section under a label of its own is headed with it.
    song.lyrics = "---[Chorus:1a]---\nOne\n\n---[Verse:1]---\nTwo\n\n---[Chorus:1b]---\nThree\n\n"
                  "---[Tag]---\nFour";
    CHECK(headings_of(song_sheet(song, {})) == std::vector<std::string>{"CHORUS", "VERSE", "CHORUS", "TAG"});

    // A play order that names nothing in the lyrics prints them as listed.
    SongSheetOptions options;
    options.order = SheetOrder::Arranged;
    song.verse_order = "b1 e1";
    CHECK(headings_of(song_sheet(song, options)) == std::vector<std::string>{"CHORUS", "VERSE", "CHORUS", "TAG"});
    // One that does plays the chorus's parts together.
    song.verse_order = "c1 v1 c1";
    const auto arranged = song_sheet(song, options);
    CHECK(headings_of(arranged) == std::vector<std::string>{"CHORUS", "VERSE", "CHORUS"});
    CHECK(words_of(arranged, 0) == std::vector<std::string>{"One", "Three"});
    // Its codes may be in capitals, and name one part of a section.
    song.verse_order = "T1a V1a C1";
    CHECK(seventhslide::build::sheet_play_order(song) == "v1a c1");
    CHECK(headings_of(song_sheet(song, options)) == std::vector<std::string>{"VERSE", "CHORUS"});

    // Lyrics without headers have no codes, and print all the same.
    song.lyrics = "One\n\nTwo";
    song.verse_order = "v1";
    CHECK(song_sheet(song, options).sections.size() == 2);
}

TEST_CASE("A song sheet in play order prints a section each time it is sung", "[song_sheet]")
{
    SongSheetOptions options;
    options.order = SheetOrder::Arranged;
    const auto sheet = song_sheet(hymn(), options);
    CHECK(headings_of(sheet) == std::vector<std::string>{"VERSE 1", "CHORUS", "VERSE 2", "CHORUS"});
    CHECK(sheet.footer == std::vector<std::string>{"CCLI Song # 1156", "Words: Public Domain"});

    // A named arrangement's order, rather than the song's own.
    auto song = hymn();
    song.theme_map = nlohmann::json::parse(R"({"active": "a1", "arrangements": [
        {"id": "a1", "name": "Default", "order": "v1 c1 v2 c1"},
        {"id": "a2", "name": "Short", "order": "TH1 c1 v2"}]})");
    options.arrangement_id = "a2";
    CHECK(headings_of(song_sheet(song, options)) == std::vector<std::string>{"CHORUS", "VERSE 2"});
    CHECK(seventhslide::build::sheet_play_order(song, "a2") == "c1 v2");
    // One it does not have plays its own order.
    options.arrangement_id = "gone";
    CHECK(headings_of(song_sheet(song, options)).size() == 4);
    // The one it plays now plays its own order, which that arrangement's
    // stored order can be behind.
    song.theme_map["arrangements"][0]["order"] = "v1";
    options.arrangement_id = "a1";
    CHECK(headings_of(song_sheet(song, options)).size() == 4);

    // No play order: as listed.
    song.verse_order.clear();
    options.arrangement_id.clear();
    CHECK(headings_of(song_sheet(song, options)) == std::vector<std::string>{"VERSE 1", "CHORUS", "VERSE 2"});
}

TEST_CASE("A song sheet without chords prints the words alone", "[song_sheet]")
{
    const auto sheet = song_sheet(hymn(), {.chords = false});
    CHECK_FALSE(sheet.has_chords);
    CHECK(sheet.key_line.empty());
    CHECK(chords_of(sheet, 0).empty());
    CHECK(words_of(sheet, 0)
          == std::vector<std::string>{"Holy holy ho - ly", "Lord God Almighty", "Early in the morning"});
    CHECK(seventhslide::build::song_has_chords(hymn()));
    auto plain = hymn();
    plain.lyrics = "---[Verse:1]---\nNo chords [here]";
    CHECK_FALSE(seventhslide::build::song_has_chords(plain));
    // A note in brackets is printed over the words, but is no chord to give
    // a key for.
    const auto noted = song_sheet(plain, {});
    CHECK_FALSE(noted.has_chords);
    CHECK(noted.key_line.empty());
    CHECK(chords_of(noted, 0) == std::vector<std::string>{"here"});
}

TEST_CASE("A song sheet prints chords in the key the song is played in", "[song_sheet]")
{
    auto song = hymn();
    song.transpose = 2;
    const auto sheet = song_sheet(song, {});
    CHECK(sheet.key_line == "Key - E");
    CHECK(chords_of(sheet, 0) == std::vector<std::string>{"E", "C#m", "B7", "E", "E7/G#"});
    song.transpose = 3;
    CHECK(song_sheet(song, {}).key_line == "Key - F");
    song.key = "Bm";
    song.transpose = 0;
    CHECK(song_sheet(song, {}).key_line == "Key - Bm");
}

TEST_CASE("A sheet raises a chord's extension and keeps its root and bass", "[song_sheet]")
{
    CHECK(sheet_chord_parts("A7") == SheetChordParts{"A", "7", ""});
    CHECK(sheet_chord_parts("Bm") == SheetChordParts{"Bm", "", ""});
    CHECK(sheet_chord_parts("D7/F♯") == SheetChordParts{"D", "7", "/F♯"});
    CHECK(sheet_chord_parts("A/C♯") == SheetChordParts{"A", "", "/C♯"});
    CHECK(sheet_chord_parts("F♯m7") == SheetChordParts{"F♯m", "7", ""});
    CHECK(sheet_chord_parts("Cmaj7") == SheetChordParts{"C", "maj7", ""});
    CHECK(sheet_chord_parts("C6/9") == SheetChordParts{"C", "6/9", ""});
    CHECK(sheet_chord_parts("B♭sus4") == SheetChordParts{"B♭", "sus4", ""});
    CHECK(sheet_chord_parts("D7/F#") == SheetChordParts{"D", "7", "/F#"});
    CHECK(sheet_chord_parts("Bbm7") == SheetChordParts{"Bbm", "7", ""});
    // Minor as the chord is read: madd9 is m + add9; ma7 is major.
    CHECK(sheet_chord_parts("Emadd9") == SheetChordParts{"Em", "add9", ""});
    CHECK(sheet_chord_parts("Cma7") == SheetChordParts{"C", "ma7", ""});
    CHECK(sheet_chord_parts("C-7") == SheetChordParts{"C-", "7", ""});
    CHECK(sheet_chord_parts("Cmin7") == SheetChordParts{"Cmin", "7", ""});
    CHECK(sheet_chord_parts("Am(maj7)") == SheetChordParts{"Am", "(maj7)", ""});
    CHECK(sheet_chord_parts("Bm7b5") == SheetChordParts{"Bm", "7b5", ""});
    // A double sharp or flat belongs to its note, in the root and in the bass.
    CHECK(sheet_chord_parts("Cbb7") == SheetChordParts{"Cbb", "7", ""});
    CHECK(sheet_chord_parts("A♭♭7") == SheetChordParts{"A♭♭", "7", ""});
    CHECK(sheet_chord_parts("F##m7") == SheetChordParts{"F##m", "7", ""});
    CHECK(sheet_chord_parts("C/Bbb") == SheetChordParts{"C", "", "/Bbb"});
    CHECK(sheet_chord_parts("Cm/Bbb") == SheetChordParts{"Cm", "", "/Bbb"});
    // One that alters the fifth does not.
    CHECK(sheet_chord_parts("Abb5") == SheetChordParts{"Ab", "b5", ""});
    CHECK(sheet_chord_parts("F♯(♯5)/A♯") == SheetChordParts{"F♯", "(♯5)", "/A♯"});
    CHECK(sheet_chord_parts(" Cmaj7 ") == SheetChordParts{"C", "maj7", ""});
    CHECK(sheet_chord_parts("(Ab)") == SheetChordParts{"(Ab)", "", ""});
    CHECK(sheet_chord_parts("x2") == SheetChordParts{"x2", "", ""});
    CHECK(sheet_chord_parts("Break") == SheetChordParts{"Break", "", ""});
}
