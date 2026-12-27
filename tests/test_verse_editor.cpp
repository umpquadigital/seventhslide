#include <catch2/catch_test_macros.hpp>

#include "verse_editor.hpp"

#include <seventhslide/model/rich_text.hpp>

#include <QColor>
#include <QFont>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextDocumentFragment>

#include <string>

using seventhslide::app::apply_verse_editor_spacing;
using seventhslide::app::delete_verse_break_at;
using seventhslide::app::insert_verse_break;
using seventhslide::app::insert_verse_plain_text;
using seventhslide::app::load_verse_document;
using seventhslide::app::plain_lyric_preview;
using seventhslide::app::sanitize_verse_breaks;
using seventhslide::app::set_verse_chord;
using seventhslide::app::split_verse_soft_breaks;
using seventhslide::app::toggle_verse_format;
using seventhslide::app::verse_break_selection;
using seventhslide::app::verse_chord_at;
using seventhslide::app::verse_chord_marks;
using seventhslide::app::verse_document_markup;
using seventhslide::app::verse_has_format;
using seventhslide::app::verse_pos_in_break;

namespace {

/// The guided editor's document, with verses put in and read out as markup.
struct VerseDoc : QTextDocument {
    VerseDoc() { setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12)); }

    void load(const QString& verse)
    {
        load_verse_document(this, verse, QStringLiteral("Slide break"));
    }
    [[nodiscard]] QString markup() const { return verse_document_markup(this); }
};

}  // namespace

TEST_CASE("plain_lyric_preview strips tags, chords, and breaks", "[app][verse_editor]")
{
    REQUIRE(plain_lyric_preview(QString()) == QString());
    REQUIRE(plain_lyric_preview(QStringLiteral("<b>Hello</b> <i>world</i>"))
            == QStringLiteral("Hello world"));
    REQUIRE(plain_lyric_preview(QStringLiteral("[G]Amazing <u>grace</u>"))
            == QStringLiteral("Amazing grace"));
    REQUIRE(plain_lyric_preview(QStringLiteral("[G] Amazing\n[C]  Hello"))
            == QStringLiteral("Amazing\nHello"));
    REQUIRE(plain_lyric_preview(
                QStringLiteral("[D/F#] Fullness of[G] God in[Em7] helpless[D] babe!"))
            == QStringLiteral("Fullness of God in helpless babe!"));
    REQUIRE(plain_lyric_preview(QStringLiteral("Line one\n[---][---]\nLine two"))
            == QStringLiteral("Line one\nLine two"));
    REQUIRE(plain_lyric_preview(QStringLiteral("<size=80>Soft</size>"))
            == QStringLiteral("Soft"));
    REQUIRE(plain_lyric_preview(QStringLiteral("\u00a0 Amazing\t\n \u00a0\ngrace\u00a0"))
            == QStringLiteral("Amazing\ngrace"));
}

TEST_CASE("verse document round-trips markup", "[app][verse_editor]")
{
    VerseDoc doc;

    SECTION("chords stay attached")
    {
        const QString src = QStringLiteral("[G]Amazing [C]grace");
        doc.load(src);
        REQUIRE(doc.markup() == src);
        REQUIRE(verse_chord_at(&doc, 0, 0) == QStringLiteral("G"));
        apply_verse_editor_spacing(&doc, 400);
        const auto marks = verse_chord_marks(&doc);
        REQUIRE(marks.size() == 2);
        REQUIRE(marks[0].toMap().value(QStringLiteral("chord")).toString()
                == QStringLiteral("G"));
        REQUIRE(marks[0].toMap().value(QStringLiteral("length")).toInt() >= 7);
        REQUIRE(marks[1].toMap().value(QStringLiteral("chord")).toString()
                == QStringLiteral("C"));
    }

    SECTION("a later chord line has a compact top margin, the first block none")
    {
        for (const QString& src : {QStringLiteral("[G]Hello\n[C]World"),
                                   QStringLiteral("Amazing grace\n[G]How sweet")}) {
            INFO(src.toStdString());
            doc.load(src);
            apply_verse_editor_spacing(&doc, 400);
            CHECK(doc.begin().blockFormat().topMargin() == 0);
            CHECK(doc.begin().next().blockFormat().topMargin() >= 12);
            CHECK(doc.begin().next().blockFormat().topMargin() <= 16);
        }
    }

    SECTION("leading chord does not insert a space")
    {
        doc.load(QStringLiteral("[G] Amazing"));
        REQUIRE(doc.markup() == QStringLiteral("[G]Amazing"));
    }

    SECTION("mid-line spaces after chords are kept")
    {
        const QString src =
            QStringLiteral("[D/F#] Fullness of[G] God in[Em7] helpless[D] babe!");
        doc.load(src);
        REQUIRE(doc.toPlainText() == QStringLiteral("Fullness of God in helpless babe!"));
        REQUIRE(plain_lyric_preview(doc.markup())
                == QStringLiteral("Fullness of God in helpless babe!"));
    }

    SECTION("mid-line spaces survive across style spans")
    {
        doc.load(QStringLiteral("<b>of</b>[G] God"));
        REQUIRE(doc.toPlainText() == QStringLiteral("of God"));
        REQUIRE(plain_lyric_preview(doc.markup()) == QStringLiteral("of God"));
    }

    SECTION("a chord with no word after it is kept")
    {
        for (const QString& src : {QStringLiteral("I can[E]not give an a[Bsus]nswer.[E]"),
                                  QStringLiteral("[Am7][D]Lord"),
                                  QStringLiteral("[G] [D] [Em7] [Cmaj7]"),
                                  QStringLiteral("Hello\n[G]\nWorld")}) {
            doc.load(src);
            REQUIRE(doc.markup() == src);
        }
        REQUIRE(plain_lyric_preview(doc.markup()) == QStringLiteral("Hello\nWorld"));
    }

    SECTION("a chord between spaces goes on the next word without doubling a space")
    {
        doc.load(QStringLiteral("love[E/G#] for [A2] us,"));
        REQUIRE(doc.markup() == QStringLiteral("love [E/G#]for [A2]us,"));
    }

    SECTION("a chord before a styled word goes on it")
    {
        doc.load(QStringLiteral("[G]<b>Amazing</b> grace"));
        REQUIRE(doc.toPlainText() == QStringLiteral("Amazing grace"));
        REQUIRE(verse_chord_at(&doc, 0, 0) == QStringLiteral("G"));
    }

    SECTION("chords with no word are marked bare, labels show accidentals")
    {
        doc.load(QStringLiteral("[F#m7]word[Bb]"));
        const auto marks = verse_chord_marks(&doc);
        REQUIRE(marks.size() == 2);
        REQUIRE(marks[0].toMap().value(QStringLiteral("label")).toString()
                == QStringLiteral("F♯m7"));
        REQUIRE_FALSE(marks[0].toMap().value(QStringLiteral("bare")).toBool());
        REQUIRE(marks[1].toMap().value(QStringLiteral("chord")).toString()
                == QStringLiteral("Bb"));
        REQUIRE(marks[1].toMap().value(QStringLiteral("label")).toString()
                == QStringLiteral("B♭"));
        REQUIRE(marks[1].toMap().value(QStringLiteral("bare")).toBool());
    }

    SECTION("forced break")
    {
        const QString src = QStringLiteral("Hello\n[---][---]\nWorld");
        doc.load(src);
        REQUIRE(doc.markup() == src);
        QTextBlock brk = doc.begin().next();
        REQUIRE(brk.blockFormat().alignment() == Qt::AlignLeft);
        REQUIRE(seventhslide::app::verse_pos_in_break(&doc, brk.position()));
        QTextCursor cur(&doc);
        cur.setPosition(brk.position());
        cur.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        cur.insertText(QStringLiteral("Sli"));
        seventhslide::app::sanitize_verse_breaks(&doc, QStringLiteral("Slide break"));
        REQUIRE(doc.markup() == QStringLiteral("Hello\nWorld"));
    }

    SECTION("a verse comes back as it was")
    {
        for (const QString& src :
             {QStringLiteral("<b>Bold</b> <i>em</i> <u>under</u>"),
              // A '[' with no ']' after it is text.
              QStringLiteral("[G]a [b and c"),
              QStringLiteral("<font=Georgia>Amazing</font> grace"),
              QStringLiteral("<super>1</super>Amazing grace"),
              QStringLiteral("<rise=20>a</rise>b"),
              QStringLiteral("<gap=50>1</gap>Amazing"),
              QStringLiteral("<gap=0>1</gap>Amazing"),
              QStringLiteral("<p=align:center>Amazing grace"),
              QStringLiteral("<p=align:right,before:50,after:25,indent:100,line:120>Amazing"),
              QStringLiteral("<font=Georgia>[G]Amazing</font> [C]grace"),
              QStringLiteral("<color=#336699><font=Georgia><size=80><super><b>1</b></super>"
                             "</size></font></color>Amazing")}) {
            INFO(src.toStdString());
            doc.load(src);
            CHECK(doc.markup() == src);
        }
    }

    SECTION("a paragraph's settings stay on its own line")
    {
        for (const QString& src :
             {QStringLiteral("<p=align:center>Amazing\ngrace"),
              QStringLiteral("Amazing\n<p=align:center>grace\nhow sweet"),
              QStringLiteral("<p=align:center>Amazing\n[---][---]\ngrace")}) {
            doc.load(src);
            REQUIRE(doc.markup() == src);
        }
        // A line with no text has none: Enter after a line with settings
        // gives the new line them, and left empty it stays a blank line.
        doc.load(QStringLiteral("<p=align:center>"));
        REQUIRE(doc.markup().isEmpty());
        doc.load(QStringLiteral("<p=align:center>Amazing\ngrace"));
        QTextCursor enter(&doc);
        enter.setPosition(doc.begin().length() - 1);
        enter.insertBlock();
        REQUIRE(doc.markup() == QStringLiteral("<p=align:center>Amazing\n\ngrace"));
        enter.insertText(QStringLiteral("how sweet"));
        REQUIRE(doc.markup()
                == QStringLiteral("<p=align:center>Amazing\n<p=align:center>how sweet\ngrace"));
        // The next verse loaded into the same editor has none of them.
        doc.load(QStringLiteral("<p=align:center>Amazing"));
        doc.load(QStringLiteral("grace"));
        REQUIRE(doc.markup() == QStringLiteral("grace"));
    }
}

// Every field of a text style that markup stores survives the guided
// editor. The fields are listed by name, so a field added to TextStyle or
// LineFormat stops this test compiling until it is listed here and carried.
TEST_CASE("The guided verse editor carries every field of a text style", "[app][verse_editor]")
{
    using seventhslide::model::TextSpan;
    using seventhslide::model::TextStyle;
    VerseDoc doc;

    TextStyle every;
    auto& [s_bold, s_italic, s_underline, s_size_pct, s_size_px, s_rise_pct, s_color, s_font,
           s_gap_pct, s_gap_space, s_keep_case, s_line] = every;
    s_bold = true;
    s_italic = true;
    s_underline = true;
    s_size_pct = 80;
    // An exact size is not markup: stored lyrics never carry one.
    s_size_px = 0.0;
    s_rise_pct = 20;
    s_color = "#336699";
    s_font = "Georgia";
    s_gap_pct = 50;
    s_gap_space = true;
    // Nor is a kept case: only a key filled into a title has one.
    s_keep_case = false;
    auto& [l_align, l_before_pct, l_after_pct, l_indent_pct, l_line_pct] = s_line;
    l_align = "center";
    l_before_pct = 50;
    l_after_pct = 25;
    l_indent_pct = 100;
    l_line_pct = 120;

    TextStyle plain;
    plain.line = every.line;
    const seventhslide::model::RichLine line{TextSpan{"Amazing", every}, TextSpan{" grace", plain}};
    const std::string src = seventhslide::model::format_inline_markup(line);
    doc.load(QString::fromStdString(src));
    const std::string back = doc.markup().toStdString();
    CHECK(back == src);
    CHECK(seventhslide::model::parse_inline_markup(back) == line);
}

// A chord set on a word changes only the word's chord: its bold, font and
// the rest stay as they were, whatever the text before it looks like.
TEST_CASE("A chord set on a word leaves the word's formatting as it was", "[app][verse_editor]")
{
    VerseDoc doc;
    doc.load(QStringLiteral("Amazing <b><font=Georgia>grace</font></b>"));
    set_verse_chord(&doc, 8, 13, QStringLiteral("G"));
    REQUIRE(verse_chord_at(&doc, 8, 8) == QStringLiteral("G"));
    REQUIRE(doc.markup() == QStringLiteral("Amazing <font=Georgia><b>[G]grace</b></font>"));
    set_verse_chord(&doc, 8, 13, QString());
    REQUIRE(verse_chord_at(&doc, 8, 8).isEmpty());
    REQUIRE(doc.markup() == QStringLiteral("Amazing <font=Georgia><b>grace</b></font>"));

    // A word whose runs differ keeps each run's own formatting.
    doc.load(QStringLiteral("gr<b>ace</b>"));
    set_verse_chord(&doc, 0, 5, QStringLiteral("C"));
    REQUIRE(doc.markup() == QStringLiteral("[C]gr<b>ace</b>"));
}

TEST_CASE("A chord over words made alike is marked once", "[app][verse_editor]")
{
    VerseDoc doc;
    doc.load(QStringLiteral("<b>Amazing</b> <b>grace</b>"));
    toggle_verse_format(&doc, 0, 13, QStringLiteral("b"));
    set_verse_chord(&doc, 0, 13, QStringLiteral("G"));
    CHECK(verse_chord_marks(&doc).size() == 1);
}

// A slide break put inside a line with its own paragraph settings leaves them
// on the text either side of it, and the break has none.
TEST_CASE("A slide break inside a line keeps the line's paragraph settings", "[app][verse_editor]")
{
    VerseDoc doc;
    doc.load(QStringLiteral("<p=align:center>Amazing grace"));
    insert_verse_break(&doc, 8, QStringLiteral("Slide break"));
    REQUIRE(doc.markup()
            == QStringLiteral("<p=align:center>Amazing \n[---][---]\n<p=align:center>grace"));
}

TEST_CASE("the chord field changes a chord with no word", "[app][verse_editor]")
{
    VerseDoc doc;
    doc.load(QStringLiteral("word[E]"));

    // "word" then the holder: the cursor at the line's end is just after it.
    REQUIRE(verse_chord_at(&doc, 5, 5) == QStringLiteral("E"));
    set_verse_chord(&doc, 5, 5, QStringLiteral("F#"));
    REQUIRE(doc.markup() == QStringLiteral("word[F#]"));

    // Before the holder (the end of "word") it is still the chord shown.
    REQUIRE(verse_chord_at(&doc, 4, 4) == QStringLiteral("F#"));
    set_verse_chord(&doc, 4, 4, QString());
    REQUIRE(doc.markup() == QStringLiteral("word"));
    REQUIRE(doc.toPlainText() == QStringLiteral("word"));
}

TEST_CASE("The chord field shows the chord that typing in it changes", "[app][verse_editor]")
{
    struct Case {
        const char* verse;
        int start;
        int end;
        const char* shown;
        const char* changed;  // once D is typed
    };
    for (const Case& c : {
             Case{"[G]word[E]", 4, 4, "E", "[G]word[D]"},        // between a word and a chord with none
             Case{"[E][G]word", 1, 1, "E", "[D][G]word"},        // and the other way round
             Case{"[G]Ama[E]zing", 3, 7, "E", "[G]Ama[D]zing"},  // the end of a word selected
             Case{"[G]This [E]is", 4, 7, "E", "[G]This [D]is"},  // a word and the space before it
             Case{"[G]Ama[E]zing", 5, 5, "E", "[G]Ama[D]zing"},  // in a word with two chords
             Case{"[G]Ama[E]zing", 3, 3, "G", "[D]Ama[E]zing"},
             Case{"Ama[E]zing", 1, 1, "", "[D]Ama[E]zing"},      // before the word's chord
             Case{"Ama[E]zing", 3, 3, "E", "Ama[D]zing"},
         }) {
        INFO(c.verse);
        VerseDoc doc;
        doc.load(QString::fromUtf8(c.verse));
        CHECK(verse_chord_at(&doc, c.start, c.end) == QString::fromUtf8(c.shown));
        set_verse_chord(&doc, c.start, c.end, QStringLiteral("D"));
        CHECK(doc.markup() == QString::fromUtf8(c.changed));
    }

    // A chord set over two words is on the space between them too.
    VerseDoc doc;
    doc.load(QStringLiteral("This is"));
    set_verse_chord(&doc, 0, 7, QStringLiteral("C"));
    set_verse_chord(&doc, 5, 7, QStringLiteral("E"));
    CHECK(verse_chord_at(&doc, 5, 5) == QStringLiteral("E"));
}

TEST_CASE("insert verse break does not add a blank line after the break", "[app][verse_editor]")
{
    struct Case {
        const char* verse;
        int at;
        const char* second;  // the line after the break
    };
    for (const Case& c : {
             Case{"Hello\nWorld", 5, "World"},    // at the end of the first line
             Case{"Hello\nWorld", 6, "World"},    // at the start of the next line
             Case{"Hello\n\nWorld", 6, "World"},  // on a blank line between lyrics
             Case{"Hello world", 5, " world"},    // in a line: the rest goes on after it
         }) {
        INFO(c.verse << " at " << c.at);
        VerseDoc doc;
        doc.load(QString::fromUtf8(c.verse));
        insert_verse_break(&doc, c.at, QStringLiteral("Slide break"));
        const QString second = QString::fromUtf8(c.second);
        CHECK(doc.markup() == QStringLiteral("Hello\n[---][---]\n") + second);
        CHECK(doc.toPlainText() == QStringLiteral("Hello\nSlide break\n") + second);
    }
}

TEST_CASE("A slide break taken out leaves its lines as they were", "[app][verse_editor]")
{
    VerseDoc doc;
    const auto break_at = [&doc](int line) {
        return verse_pos_in_break(&doc, doc.findBlockByNumber(line).position());
    };
    const auto delete_line = [&doc](int line) {
        delete_verse_break_at(&doc, doc.findBlockByNumber(line).position());
    };

    SECTION("between two lines")
    {
        doc.load(QStringLiteral("Hello\n[---][---]\n<p=align:center>World"));
        delete_line(1);
        CHECK(doc.markup() == QStringLiteral("Hello\n<p=align:center>World"));
        CHECK(doc.blockCount() == 2);
        CHECK_FALSE(break_at(0));
        CHECK_FALSE(break_at(1));
    }

    SECTION("on the last line, with the line end before it")
    {
        doc.load(QStringLiteral("Hello\n[---][---]"));
        REQUIRE(doc.blockCount() == 2);
        delete_line(1);
        CHECK(doc.toPlainText() == QStringLiteral("Hello"));
        CHECK(doc.blockCount() == 1);
        CHECK_FALSE(break_at(0));
    }

    SECTION("after another break")
    {
        doc.load(QStringLiteral("Hello\n[---][---]\n[---][---]"));
        REQUIRE(doc.blockCount() == 3);
        delete_line(2);
        CHECK(doc.blockCount() == 2);
        CHECK(break_at(1));
    }

    SECTION("all there is")
    {
        doc.load(QStringLiteral("[---][---]"));
        REQUIRE(break_at(0));
        delete_line(0);
        CHECK(doc.toPlainText().isEmpty());
        CHECK(doc.blockCount() == 1);
        CHECK_FALSE(break_at(0));
    }

    SECTION("a line of words is left alone")
    {
        doc.load(QStringLiteral("Hello\nWorld"));
        delete_line(0);
        CHECK(doc.markup() == QStringLiteral("Hello\nWorld"));
    }

    SECTION("damaged on the last line, that line stays, empty")
    {
        doc.load(QStringLiteral("Hello\n[---][---]"));
        QTextCursor cur(&doc);
        cur.movePosition(QTextCursor::End);
        cur.deletePreviousChar();
        sanitize_verse_breaks(&doc, QStringLiteral("Slide break"));
        CHECK(doc.toPlainText() == QStringLiteral("Hello\n"));
        CHECK(doc.blockCount() == 2);
        CHECK_FALSE(break_at(1));
    }

    SECTION("typed into, its words stay as a line")
    {
        doc.load(QStringLiteral("Hello\n[---][---]\nWorld"));
        QTextCursor cur(doc.findBlockByNumber(1));
        cur.movePosition(QTextCursor::EndOfBlock);
        cur.insertText(QStringLiteral("s"));
        sanitize_verse_breaks(&doc, QStringLiteral("Slide break"));
        CHECK(doc.toPlainText() == QStringLiteral("Hello\nSlide breaks\nWorld"));
        CHECK_FALSE(break_at(1));
    }
}

TEST_CASE("A chord set over lines goes on each, up to a slide break", "[app][verse_editor]")
{
    VerseDoc doc;
    doc.load(QStringLiteral("Hel<b>lo</b>\n\nWorld\n[---][---]\nAgain"));
    set_verse_chord(&doc, 1, doc.characterCount() - 1, QStringLiteral("G"));
    CHECK(doc.markup() == QStringLiteral("H[G]el<b>lo</b>\n\n[G]World\n[---][---]\nAgain"));
}

TEST_CASE("verse format reads and toggles over the range, the caret, and breaks", "[app][verse_editor]")
{
    VerseDoc doc;
    doc.load(QStringLiteral("Hello world"));
    const QString b = QStringLiteral("b");

    toggle_verse_format(&doc, 5, 0, b);  // either way round
    REQUIRE(doc.markup() == QStringLiteral("<b>Hello</b> world"));
    CHECK(verse_has_format(&doc, 0, 5, b));
    CHECK(verse_has_format(&doc, 5, 0, b));
    CHECK_FALSE(verse_has_format(&doc, 0, 11, b));   // only part of it
    CHECK_FALSE(verse_has_format(&doc, 5, 8, b));    // "Hello" ends where this starts
    // A caret reads the style it sits in, and a toggle there writes nothing.
    CHECK(verse_has_format(&doc, 2, 2, b));
    CHECK_FALSE(verse_has_format(&doc, 8, 8, b));
    toggle_verse_format(&doc, 3, 3, b);
    CHECK(doc.markup() == QStringLiteral("<b>Hello</b> world"));
    // An unknown tag changes nothing and reads as off.
    toggle_verse_format(&doc, 0, 11, QStringLiteral("x"));
    CHECK(doc.markup() == QStringLiteral("<b>Hello</b> world"));
    CHECK_FALSE(verse_has_format(&doc, 0, 5, QStringLiteral("x")));

    // A fragment that only touches an end of the range is outside it: bold
    // " world" alone, then read ranges that start or stop at its edge.
    toggle_verse_format(&doc, 0, 5, b);
    toggle_verse_format(&doc, 5, 11, b);
    REQUIRE(doc.markup() == QStringLiteral("Hello<b> world</b>"));
    CHECK(verse_has_format(&doc, 5, 11, b));        // "Hello" ends at 5
    CHECK_FALSE(verse_has_format(&doc, 0, 5, b));   // " world" starts at 5
    toggle_verse_format(&doc, 5, 11, b);
    REQUIRE(doc.markup() == QStringLiteral("Hello world"));
    toggle_verse_format(&doc, 0, 5, b);
    REQUIRE(doc.markup() == QStringLiteral("<b>Hello</b> world"));

    // Partly on turns all of it on; all on turns it off.
    toggle_verse_format(&doc, 0, 11, b);
    CHECK(doc.markup() == QStringLiteral("<b>Hello world</b>"));
    toggle_verse_format(&doc, 11, 0, b);
    CHECK(doc.markup() == QStringLiteral("Hello world"));

    // A slide break inside the range is passed over.
    insert_verse_break(&doc, 5, QStringLiteral("Slide break"));
    const int end = doc.characterCount() - 1;
    toggle_verse_format(&doc, 0, end, QStringLiteral("i"));
    CHECK(verse_has_format(&doc, 0, end, QStringLiteral("i")));
    const QString marked = doc.markup();
    CHECK(marked.contains(QStringLiteral("[---]")));
    CHECK(marked.contains(QStringLiteral("<i>Hello</i>")));

    // A range with no words in it, a slide break's own line or empty lines,
    // reads as off.
    const auto [from, to] = verse_break_selection(&doc, doc.findBlockByNumber(1).position());
    REQUIRE(from < to);
    VerseDoc gap;
    gap.load(QStringLiteral("Hello\n\n\nWorld"));
    for (const QString& tag : {b, QStringLiteral("i"), QStringLiteral("u")}) {
        INFO(tag.toStdString());
        CHECK_FALSE(verse_has_format(&doc, from, to, tag));
        CHECK_FALSE(verse_has_format(&gap, 6, 7, tag));
    }
}

// A pasted <br> and Shift+Enter put a line separator (U+2028) inside a line,
// which the editor draws as a new line; it is made one, so it is saved as one.
TEST_CASE("A line break inside a line becomes a line of its own", "[app][verse_editor]")
{
    VerseDoc doc;

    SECTION("a pasted verse keeps its lines")
    {
        doc.load(QString());
        QTextCursor paste(&doc);
        paste.insertFragment(QTextDocumentFragment::fromHtml(
            QStringLiteral("<p>'Tis almost time,<br>I hear the <b>people</b> say,<br>"
                           "The stars are growing dim</p>")));
        REQUIRE(doc.blockCount() == 1);
        // The editor's cursor, at the start of the second line.
        QTextCursor caret(&doc);
        caret.setPosition(static_cast<int>(doc.toPlainText().indexOf(QStringLiteral("I hear"))));
        split_verse_soft_breaks(&doc);
        REQUIRE(doc.blockCount() == 3);
        REQUIRE(doc.markup()
                == QStringLiteral("'Tis almost time,\nI hear the <b>people</b> say,\n"
                                  "The stars are growing dim"));
        // It stays at the start of that line, now a line of its own.
        CHECK(caret.blockNumber() == 1);
        CHECK(caret.positionInBlock() == 0);
    }

    SECTION("Shift+Enter in a line with its own settings gives both halves them")
    {
        doc.load(QStringLiteral("<p=align:center>Amazing grace"));
        QTextCursor enter(&doc);
        enter.setPosition(7);
        enter.deleteChar();  // the space
        enter.insertText(QString(QChar::LineSeparator));
        split_verse_soft_breaks(&doc);
        REQUIRE(doc.markup() == QStringLiteral("<p=align:center>Amazing\n<p=align:center>grace"));
    }

    SECTION("a document with none is left alone")
    {
        doc.load(QStringLiteral("Amazing\ngrace"));
        int changes = 0;
        QObject::connect(&doc, &QTextDocument::contentsChanged, [&changes] { ++changes; });
        split_verse_soft_breaks(&doc);
        REQUIRE(changes == 0);
    }
}

// A paste brings its own paragraph layout, which the markup cannot hold: in
// the editor it pushed the words in from the left edge, and the next verse
// loaded into the same editor took it on too.
TEST_CASE("Pasted paragraph layout does not stay in the verse editor", "[app][verse_editor]")
{
    VerseDoc doc;
    const auto plain_layout = [](const QTextBlock& block) {
        const QTextBlockFormat f = block.blockFormat();
        return f.leftMargin() == 0 && f.rightMargin() == 0 && f.indent() == 0
               && f.textIndent() == 0 && f.alignment() == Qt::AlignLeft
               && block.textList() == nullptr;
    };
    const auto all_plain = [&](const QTextDocument& d) {
        for (QTextBlock b = d.begin(); b.isValid(); b = b.next()) {
            if (!plain_layout(b)) {
                return false;
            }
        }
        return true;
    };
    const auto paste = [&](const QString& html) {
        doc.load(QString());
        QTextCursor cursor(&doc);
        cursor.insertFragment(QTextDocumentFragment::fromHtml(html));
    };

    SECTION("blockquote, margins, indents, lists and centring go")
    {
        for (const QString& html :
             {QStringLiteral("<blockquote><p>Amazing grace</p><p>how sweet</p></blockquote>"),
              QStringLiteral("<p style=\"margin-left:40px; text-indent:20px\">Amazing grace</p>"
                             "<p style=\"-qt-block-indent:2\">how sweet</p>"),
              QStringLiteral("<ul><li>Amazing grace</li><li>how sweet</li></ul>"),
              QStringLiteral("<p align=\"center\">Amazing grace</p><p>how sweet</p>")}) {
            paste(html);
            REQUIRE_FALSE(all_plain(doc));
            apply_verse_editor_spacing(&doc, 400);
            CHECK(all_plain(doc));
            CHECK(doc.markup() == QStringLiteral("Amazing grace\nhow sweet"));
        }
    }

    SECTION("the next verse loaded starts with none of it")
    {
        paste(QStringLiteral("<blockquote><p>Amazing grace</p></blockquote>"));
        doc.load(QStringLiteral("O say\ncan you see"));
        CHECK(all_plain(doc));
    }

    SECTION("a line's own settings and a slide break stay")
    {
        const QString src = QStringLiteral("<p=align:center,indent:100>Amazing\n[---][---]\ngrace");
        doc.load(src);
        apply_verse_editor_spacing(&doc, 400);
        CHECK(doc.markup() == src);
        const QTextBlock brk = doc.begin().next();
        CHECK(seventhslide::app::verse_pos_in_break(&doc, brk.position()));
        CHECK(brk.blockFormat().background().color() == QColor(36, 32, 24));
    }
}

// The line made after a slide break at the verse's end is not in the break
// label's italic, which what is typed or pasted on it would be saved in.
TEST_CASE("Words after a slide break at the end are not italic", "[app][verse_editor]")
{
    VerseDoc doc;
    doc.load(QStringLiteral("Hello\n[---][---]"));
    const QTextBlock brk = doc.begin().next();
    REQUIRE(seventhslide::app::verse_pos_in_break(&doc, brk.position()));

    const int pos = seventhslide::app::place_after_verse_break(&doc, brk.position() + 2);
    QTextCursor typing(&doc);
    typing.setPosition(pos);
    CHECK_FALSE(typing.charFormat().fontItalic());
    typing.insertText(QStringLiteral("world"));
    CHECK(doc.markup() == QStringLiteral("Hello\n[---][---]\nworld"));

    // Between two breaks: a new line, and the second break stays whole.
    doc.load(QStringLiteral("Hello\n[---][---]\n[---][---]\nend"));
    const int between =
        seventhslide::app::place_after_verse_break(&doc, doc.begin().next().position());
    typing.setPosition(between);
    CHECK_FALSE(typing.charFormat().fontItalic());
    typing.insertText(QStringLiteral("world"));
    CHECK(doc.markup() == QStringLiteral("Hello\n[---][---]\nworld\n[---][---]\nend"));
}

// Ctrl+V puts the clipboard's words in as if typed.
TEST_CASE("Words pasted as plain text are put in as typed", "[app][verse_editor]")
{
    VerseDoc doc;

    SECTION("each line a line: Windows line ends and Word's line breaks")
    {
        doc.load(QString());
        const QString text = QStringLiteral("'Tis almost time,\r\nI hear the people say,\r\n");
        const int after = insert_verse_plain_text(&doc, 0, 0, text);
        CHECK(doc.markup() == QStringLiteral("'Tis almost time,\nI hear the people say,"));
        CHECK(doc.blockCount() == 3);
        CHECK(after == doc.characterCount() - 1);

        doc.load(QString());
        static_cast<void>(insert_verse_plain_text(
            &doc, 0, 0, QStringLiteral("'Tis almost time,\vI hear the people say,")));
        CHECK(doc.markup() == QStringLiteral("'Tis almost time,\nI hear the people say,"));
    }

    SECTION("in place of the selection, in the format of the text before it")
    {
        doc.load(QStringLiteral("<b>Amazing</b> grace"));
        const int after = insert_verse_plain_text(&doc, 7, 13, QStringLiteral("ly"));
        CHECK(doc.markup() == QStringLiteral("<b>Amazingly</b>"));
        CHECK(after == 9);
    }

    SECTION("not on the chord of the word before")
    {
        doc.load(QStringLiteral("[G]Amazing"));
        static_cast<void>(insert_verse_plain_text(&doc, 7, 7, QStringLiteral(" grace")));
        CHECK(verse_chord_at(&doc, 3, 3) == QStringLiteral("G"));
        CHECK(verse_chord_at(&doc, 10, 10).isEmpty());
    }

    SECTION("in the middle of a chord's words, which leaves it on the first")
    {
        doc.load(QStringLiteral("Amazing grace"));
        set_verse_chord(&doc, 0, 13, QStringLiteral("G"));
        CHECK(insert_verse_plain_text(&doc, 8, 8, QStringLiteral("\n")) == 9);
        CHECK(doc.markup() == QStringLiteral("[G]Amazing \ngrace"));

        // Another word with the same chord keeps its own.
        doc.load(QStringLiteral("[G]Amazing sweet [G]grace"));
        static_cast<void>(insert_verse_plain_text(&doc, 7, 14, QStringLiteral(" ")));
        CHECK(doc.markup() == QStringLiteral("[G]Amazing [G]grace"));
    }

    SECTION("lines it starts lose their leading spaces and tabs")
    {
        doc.load(QStringLiteral("Amazing"));
        static_cast<void>(insert_verse_plain_text(
            &doc, 7, 7, QStringLiteral(" grace,\n\t\thow\tsweet\n    the sound")));
        CHECK(doc.markup() == QStringLiteral("Amazing grace,\nhow sweet\nthe sound"));
        doc.load(QString());
        static_cast<void>(insert_verse_plain_text(&doc, 0, 0, QStringLiteral("  Amazing")));
        CHECK(doc.markup() == QStringLiteral("Amazing"));
    }
}
