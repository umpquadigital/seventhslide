#include <catch2/catch_test_macros.hpp>

#include "test_qt_app.hpp"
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
using seventhslide::app::insert_verse_break;
using seventhslide::app::insert_verse_plain_text;
using seventhslide::app::load_verse_document;
using seventhslide::app::plain_lyric_preview;
using seventhslide::app::set_verse_chord;
using seventhslide::app::split_verse_soft_breaks;
using seventhslide::app::toggle_verse_format;
using seventhslide::app::verse_chord_at;
using seventhslide::app::verse_chord_marks;
using seventhslide::app::verse_document_markup;
using seventhslide::app::verse_has_format;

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
}

TEST_CASE("verse document round-trips markup", "[app][verse_editor]")
{
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));

    SECTION("bold italic underline")
    {
        const QString src = QStringLiteral("<b>Bold</b> <i>em</i> <u>under</u>");
        load_verse_document(&doc, src, QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc) == src);
    }

    SECTION("chords stay attached")
    {
        const QString src = QStringLiteral("[G]Amazing [C]grace");
        load_verse_document(&doc, src, QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc) == src);
        REQUIRE(verse_chord_at(&doc, 0) == QStringLiteral("G"));
        apply_verse_editor_spacing(&doc, 400);
        const auto marks = verse_chord_marks(&doc);
        REQUIRE(marks.size() == 2);
        REQUIRE(marks[0].toMap().value(QStringLiteral("chord")).toString()
                == QStringLiteral("G"));
        REQUIRE(marks[0].toMap().value(QStringLiteral("length")).toInt() >= 7);
        REQUIRE(doc.begin().blockFormat().topMargin() == 0);
        REQUIRE(marks[1].toMap().value(QStringLiteral("chord")).toString()
                == QStringLiteral("C"));
    }

    SECTION("later chord lines keep a compact top margin")
    {
        load_verse_document(&doc, QStringLiteral("[G]Hello\n[C]World"),
                            QStringLiteral("Slide break"));
        apply_verse_editor_spacing(&doc, 400);
        REQUIRE(doc.begin().blockFormat().topMargin() == 0);
        REQUIRE(doc.begin().next().blockFormat().topMargin() >= 12);
        REQUIRE(doc.begin().next().blockFormat().topMargin() <= 16);
    }

    SECTION("second-line chord does not pad the first block")
    {
        load_verse_document(&doc, QStringLiteral("Amazing grace\n[G]How sweet"),
                            QStringLiteral("Slide break"));
        apply_verse_editor_spacing(&doc, 400);
        REQUIRE(doc.begin().blockFormat().topMargin() == 0);
        REQUIRE(doc.begin().next().blockFormat().topMargin() >= 12);
        REQUIRE(doc.begin().next().blockFormat().topMargin() <= 16);
    }

    SECTION("leading chord does not insert a space")
    {
        load_verse_document(&doc, QStringLiteral("[G] Amazing"), QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc) == QStringLiteral("[G]Amazing"));
        REQUIRE(plain_lyric_preview(verse_document_markup(&doc)) == QStringLiteral("Amazing"));
    }

    SECTION("mid-line spaces after chords are kept")
    {
        const QString src =
            QStringLiteral("[D/F#] Fullness of[G] God in[Em7] helpless[D] babe!");
        load_verse_document(&doc, src, QStringLiteral("Slide break"));
        REQUIRE(doc.toPlainText() == QStringLiteral("Fullness of God in helpless babe!"));
        REQUIRE(plain_lyric_preview(verse_document_markup(&doc))
                == QStringLiteral("Fullness of God in helpless babe!"));
    }

    SECTION("mid-line spaces survive across style spans")
    {
        load_verse_document(&doc, QStringLiteral("<b>of</b>[G] God"),
                            QStringLiteral("Slide break"));
        REQUIRE(doc.toPlainText() == QStringLiteral("of God"));
        REQUIRE(plain_lyric_preview(verse_document_markup(&doc))
                == QStringLiteral("of God"));
    }

    SECTION("a chord with no word after it is kept")
    {
        for (const QString& src : {QStringLiteral("I can[E]not give an a[Bsus]nswer.[E]"),
                                  QStringLiteral("[Am7][D]Lord"),
                                  QStringLiteral("[G] [D] [Em7] [Cmaj7]"),
                                  QStringLiteral("Hello\n[G]\nWorld")}) {
            load_verse_document(&doc, src, QStringLiteral("Slide break"));
            REQUIRE(verse_document_markup(&doc) == src);
        }
        REQUIRE(plain_lyric_preview(verse_document_markup(&doc))
                == QStringLiteral("Hello\nWorld"));
    }

    SECTION("a chord between spaces goes on the next word without doubling a space")
    {
        load_verse_document(&doc, QStringLiteral("love[E/G#] for [A2] us,"),
                            QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc) == QStringLiteral("love [E/G#]for [A2]us,"));
    }

    SECTION("a chord before a styled word goes on it")
    {
        load_verse_document(&doc, QStringLiteral("[G]<b>Amazing</b> grace"),
                            QStringLiteral("Slide break"));
        REQUIRE(doc.toPlainText() == QStringLiteral("Amazing grace"));
        REQUIRE(verse_chord_at(&doc, 0) == QStringLiteral("G"));
    }

    SECTION("an unclosed bracket is text")
    {
        // A '[' with no ']' after it used to stop the loader in its tracks.
        const QString src = QStringLiteral("[G]a [b and c");
        load_verse_document(&doc, src, QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc) == src);
    }

    SECTION("chords with no word are marked bare, labels show accidentals")
    {
        load_verse_document(&doc, QStringLiteral("[F#m7]word[Bb]"), QStringLiteral("Slide break"));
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
        load_verse_document(&doc, src, QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc) == src);
        REQUIRE(plain_lyric_preview(verse_document_markup(&doc))
                == QStringLiteral("Hello\nWorld"));
        QTextBlock brk = doc.begin().next();
        REQUIRE(brk.blockFormat().alignment() == Qt::AlignLeft);
        REQUIRE(seventhslide::app::verse_pos_in_break(&doc, brk.position()));
        QTextCursor cur(&doc);
        cur.setPosition(brk.position());
        cur.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        cur.insertText(QStringLiteral("Sli"));
        seventhslide::app::sanitize_verse_breaks(&doc, QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc) == QStringLiteral("Hello\nWorld"));
    }

    SECTION("font, raise, gap and paragraph settings")
    {
        for (const QString& src :
             {QStringLiteral("<font=Georgia>Amazing</font> grace"),
              QStringLiteral("<super>1</super>Amazing grace"),
              QStringLiteral("<rise=20>a</rise>b"),
              QStringLiteral("<gap=50>1</gap>Amazing"),
              QStringLiteral("<gap=0>1</gap>Amazing"),
              QStringLiteral("<p=align:center>Amazing grace"),
              QStringLiteral("<p=align:right,before:50,after:25,indent:100,line:120>Amazing"),
              QStringLiteral("<font=Georgia>[G]Amazing</font> [C]grace"),
              QStringLiteral("<color=#336699><font=Georgia><size=80><super><b>1</b></super>"
                             "</size></font></color>Amazing")}) {
            load_verse_document(&doc, src, QStringLiteral("Slide break"));
            REQUIRE(verse_document_markup(&doc) == src);
        }
    }

    SECTION("a paragraph's settings stay on its own line")
    {
        for (const QString& src :
             {QStringLiteral("<p=align:center>Amazing\ngrace"),
              QStringLiteral("Amazing\n<p=align:center>grace\nhow sweet"),
              QStringLiteral("<p=align:center>Amazing\n[---][---]\ngrace")}) {
            load_verse_document(&doc, src, QStringLiteral("Slide break"));
            REQUIRE(verse_document_markup(&doc) == src);
        }
        // A line with no text has none: Enter after a line with settings
        // gives the new line them, and left empty it stays a blank line.
        load_verse_document(&doc, QStringLiteral("<p=align:center>"), QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc).isEmpty());
        load_verse_document(&doc, QStringLiteral("<p=align:center>Amazing\ngrace"),
                            QStringLiteral("Slide break"));
        QTextCursor enter(&doc);
        enter.setPosition(doc.begin().length() - 1);
        enter.insertBlock();
        REQUIRE(verse_document_markup(&doc) == QStringLiteral("<p=align:center>Amazing\n\ngrace"));
        enter.insertText(QStringLiteral("how sweet"));
        REQUIRE(verse_document_markup(&doc)
                == QStringLiteral("<p=align:center>Amazing\n<p=align:center>how sweet\ngrace"));
        // The next verse loaded into the same editor has none of them.
        load_verse_document(&doc, QStringLiteral("<p=align:center>Amazing"),
                            QStringLiteral("Slide break"));
        load_verse_document(&doc, QStringLiteral("grace"), QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc) == QStringLiteral("grace"));
    }
}

// Every field of a text style that markup stores survives the guided
// editor. The fields are listed by name, so a field added to TextStyle or
// LineFormat stops this test compiling until it is listed here and carried.
TEST_CASE("The guided verse editor carries every field of a text style", "[app][verse_editor]")
{
    using seventhslide::model::TextSpan;
    using seventhslide::model::TextStyle;
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));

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
    load_verse_document(&doc, QString::fromStdString(src), QStringLiteral("Slide break"));
    const std::string back = verse_document_markup(&doc).toStdString();
    CHECK(back == src);
    CHECK(seventhslide::model::parse_inline_markup(back) == line);
}

TEST_CASE("verse editor toggles style and chords", "[app][verse_editor]")
{
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));
    load_verse_document(&doc, QStringLiteral("Hello world"), QStringLiteral("Slide break"));

    toggle_verse_format(&doc, 0, 5, QStringLiteral("b"));
    REQUIRE(verse_has_format(&doc, 0, 5, QStringLiteral("b")));
    REQUIRE(verse_document_markup(&doc) == QStringLiteral("<b>Hello</b> world"));

    set_verse_chord(&doc, 6, 11, QStringLiteral("G"));
    REQUIRE(verse_chord_at(&doc, 6) == QStringLiteral("G"));
    REQUIRE(verse_document_markup(&doc) == QStringLiteral("<b>Hello</b> [G]world"));

    set_verse_chord(&doc, 6, 11, QString());
    REQUIRE(verse_chord_at(&doc, 6).isEmpty());
    REQUIRE(verse_document_markup(&doc) == QStringLiteral("<b>Hello</b> world"));
    REQUIRE(verse_has_format(&doc, 0, 5, QStringLiteral("b")));

    insert_verse_break(&doc, 5, QStringLiteral("Slide break"));
    const QString out = verse_document_markup(&doc);
    REQUIRE(out.contains(QStringLiteral("[---][---]")));
}

// A chord set on a word changes only the word's chord: its bold, font and
// the rest stay as they were, whatever the text before it looks like.
TEST_CASE("A chord set on a word leaves the word's formatting as it was", "[app][verse_editor]")
{
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));
    load_verse_document(&doc, QStringLiteral("Amazing <b><font=Georgia>grace</font></b>"),
                        QStringLiteral("Slide break"));
    set_verse_chord(&doc, 8, 13, QStringLiteral("G"));
    REQUIRE(verse_document_markup(&doc)
            == QStringLiteral("Amazing <font=Georgia><b>[G]grace</b></font>"));
    set_verse_chord(&doc, 8, 13, QString());
    REQUIRE(verse_document_markup(&doc)
            == QStringLiteral("Amazing <font=Georgia><b>grace</b></font>"));

    // A word whose runs differ keeps each run's own formatting.
    load_verse_document(&doc, QStringLiteral("gr<b>ace</b>"), QStringLiteral("Slide break"));
    set_verse_chord(&doc, 0, 5, QStringLiteral("C"));
    REQUIRE(verse_document_markup(&doc) == QStringLiteral("[C]gr<b>ace</b>"));
}

// A slide break put inside a line with its own paragraph settings leaves them
// on the text either side of it, and the break has none.
TEST_CASE("A slide break inside a line keeps the line's paragraph settings", "[app][verse_editor]")
{
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));
    load_verse_document(&doc, QStringLiteral("<p=align:center>Amazing grace"),
                        QStringLiteral("Slide break"));
    insert_verse_break(&doc, 8, QStringLiteral("Slide break"));
    REQUIRE(verse_document_markup(&doc)
            == QStringLiteral("<p=align:center>Amazing \n[---][---]\n<p=align:center>grace"));
}

TEST_CASE("the chord field changes a chord with no word", "[app][verse_editor]")
{
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));
    load_verse_document(&doc, QStringLiteral("word[E]"), QStringLiteral("Slide break"));

    // "word" then the holder: the cursor at the line's end is just after it.
    REQUIRE(verse_chord_at(&doc, 5) == QStringLiteral("E"));
    set_verse_chord(&doc, 5, 5, QStringLiteral("F#"));
    REQUIRE(verse_document_markup(&doc) == QStringLiteral("word[F#]"));

    // Before the holder (the end of "word") it is still the chord shown.
    REQUIRE(verse_chord_at(&doc, 4) == QStringLiteral("F#"));
    set_verse_chord(&doc, 4, 4, QString());
    REQUIRE(verse_document_markup(&doc) == QStringLiteral("word"));
    REQUIRE(doc.toPlainText() == QStringLiteral("word"));
}

TEST_CASE("insert verse break does not add a blank line after the break", "[app][verse_editor]")
{
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));
    const auto empty_blocks = [](const QTextDocument& d) {
        int n = 0;
        for (QTextBlock b = d.begin(); b.isValid(); b = b.next()) {
            if (b.text().isEmpty()) {
                ++n;
            }
        }
        return n;
    };

    SECTION("between two lyric lines at end of first")
    {
        load_verse_document(&doc, QStringLiteral("Hello\nWorld"),
                            QStringLiteral("Slide break"));
        const QTextBlock first = doc.begin();
        insert_verse_break(&doc, first.position() + first.length() - 1,
                           QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc)
                == QStringLiteral("Hello\n[---][---]\nWorld"));
        REQUIRE(empty_blocks(doc) == 0);
    }

    SECTION("at the start of the next lyric line")
    {
        load_verse_document(&doc, QStringLiteral("Hello\nWorld"),
                            QStringLiteral("Slide break"));
        insert_verse_break(&doc, doc.begin().next().position(),
                           QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc)
                == QStringLiteral("Hello\n[---][---]\nWorld"));
        REQUIRE(empty_blocks(doc) == 0);
    }

    SECTION("on a blank line between lyrics")
    {
        load_verse_document(&doc, QStringLiteral("Hello\n\nWorld"),
                            QStringLiteral("Slide break"));
        insert_verse_break(&doc, doc.begin().next().position(),
                           QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc)
                == QStringLiteral("Hello\n[---][---]\nWorld"));
        REQUIRE(empty_blocks(doc) == 0);
    }

    SECTION("mid-line remainder stays on the following block")
    {
        load_verse_document(&doc, QStringLiteral("Hello world"),
                            QStringLiteral("Slide break"));
        insert_verse_break(&doc, 5, QStringLiteral("Slide break"));
        REQUIRE(verse_document_markup(&doc)
                == QStringLiteral("Hello\n[---][---]\n world"));
        REQUIRE(empty_blocks(doc) == 0);
    }
}

TEST_CASE("verse format reads and toggles over the range, the caret, and breaks", "[app][verse_editor]")
{
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));
    load_verse_document(&doc, QStringLiteral("Hello world"), QStringLiteral("Slide break"));
    const QString b = QStringLiteral("b");

    toggle_verse_format(&doc, 5, 0, b);  // either way round
    REQUIRE(verse_document_markup(&doc) == QStringLiteral("<b>Hello</b> world"));
    CHECK(verse_has_format(&doc, 0, 5, b));
    CHECK(verse_has_format(&doc, 5, 0, b));
    CHECK_FALSE(verse_has_format(&doc, 0, 11, b));   // only part of it
    CHECK_FALSE(verse_has_format(&doc, 5, 8, b));    // "Hello" ends where this starts
    // A caret reads the style it sits in, and a toggle there writes nothing.
    CHECK(verse_has_format(&doc, 2, 2, b));
    CHECK_FALSE(verse_has_format(&doc, 8, 8, b));
    toggle_verse_format(&doc, 3, 3, b);
    CHECK(verse_document_markup(&doc) == QStringLiteral("<b>Hello</b> world"));
    // An unknown tag changes nothing and reads as off.
    toggle_verse_format(&doc, 0, 11, QStringLiteral("x"));
    CHECK(verse_document_markup(&doc) == QStringLiteral("<b>Hello</b> world"));
    CHECK_FALSE(verse_has_format(&doc, 0, 5, QStringLiteral("x")));

    // A fragment that only touches an end of the range is outside it: bold
    // " world" alone, then read ranges that start or stop at its edge.
    toggle_verse_format(&doc, 0, 5, b);
    toggle_verse_format(&doc, 5, 11, b);
    REQUIRE(verse_document_markup(&doc) == QStringLiteral("Hello<b> world</b>"));
    CHECK(verse_has_format(&doc, 5, 11, b));        // "Hello" ends at 5
    CHECK_FALSE(verse_has_format(&doc, 0, 5, b));   // " world" starts at 5
    toggle_verse_format(&doc, 5, 11, b);
    REQUIRE(verse_document_markup(&doc) == QStringLiteral("Hello world"));
    toggle_verse_format(&doc, 0, 5, b);
    REQUIRE(verse_document_markup(&doc) == QStringLiteral("<b>Hello</b> world"));

    // Partly on turns all of it on; all on turns it off.
    toggle_verse_format(&doc, 0, 11, b);
    CHECK(verse_document_markup(&doc) == QStringLiteral("<b>Hello world</b>"));
    toggle_verse_format(&doc, 11, 0, b);
    CHECK(verse_document_markup(&doc) == QStringLiteral("Hello world"));

    // A slide break inside the range is passed over.
    insert_verse_break(&doc, 5, QStringLiteral("Slide break"));
    const int end = doc.characterCount() - 1;
    toggle_verse_format(&doc, 0, end, QStringLiteral("i"));
    CHECK(verse_has_format(&doc, 0, end, QStringLiteral("i")));
    const QString marked = verse_document_markup(&doc);
    CHECK(marked.contains(QStringLiteral("[---]")));
    CHECK(marked.contains(QStringLiteral("<i>Hello</i>")));
}

// A pasted <br> and Shift+Enter put a line separator (U+2028) inside a line,
// which the editor draws as a new line; it is made one, so it is saved as one.
TEST_CASE("A line break inside a line becomes a line of its own", "[app][verse_editor]")
{
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));

    SECTION("a pasted verse keeps its lines")
    {
        load_verse_document(&doc, QString(), QStringLiteral("Slide break"));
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
        REQUIRE(verse_document_markup(&doc)
                == QStringLiteral("'Tis almost time,\nI hear the <b>people</b> say,\n"
                                  "The stars are growing dim"));
        // It stays at the start of that line, now a line of its own.
        CHECK(caret.blockNumber() == 1);
        CHECK(caret.positionInBlock() == 0);
    }

    SECTION("Shift+Enter in a line with its own settings gives both halves them")
    {
        load_verse_document(&doc, QStringLiteral("<p=align:center>Amazing grace"),
                            QStringLiteral("Slide break"));
        QTextCursor enter(&doc);
        enter.setPosition(7);
        enter.deleteChar();  // the space
        enter.insertText(QString(QChar::LineSeparator));
        split_verse_soft_breaks(&doc);
        REQUIRE(verse_document_markup(&doc)
                == QStringLiteral("<p=align:center>Amazing\n<p=align:center>grace"));
    }

    SECTION("a document with none is left alone")
    {
        load_verse_document(&doc, QStringLiteral("Amazing\ngrace"), QStringLiteral("Slide break"));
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
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));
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
        load_verse_document(&doc, QString(), QStringLiteral("Slide break"));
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
            CHECK(verse_document_markup(&doc) == QStringLiteral("Amazing grace\nhow sweet"));
        }
    }

    SECTION("the next verse loaded starts with none of it")
    {
        paste(QStringLiteral("<blockquote><p>Amazing grace</p></blockquote>"));
        load_verse_document(&doc, QStringLiteral("O say\ncan you see"),
                            QStringLiteral("Slide break"));
        CHECK(all_plain(doc));
    }

    SECTION("a line's own settings and a slide break stay")
    {
        const QString src = QStringLiteral("<p=align:center,indent:100>Amazing\n[---][---]\ngrace");
        load_verse_document(&doc, src, QStringLiteral("Slide break"));
        apply_verse_editor_spacing(&doc, 400);
        CHECK(verse_document_markup(&doc) == src);
        const QTextBlock brk = doc.begin().next();
        CHECK(seventhslide::app::verse_pos_in_break(&doc, brk.position()));
        CHECK(brk.blockFormat().background().color() == QColor(36, 32, 24));
    }
}

// The line made after a slide break at the verse's end is not in the break
// label's italic, which what is typed or pasted on it would be saved in.
TEST_CASE("Words after a slide break at the end are not italic", "[app][verse_editor]")
{
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));
    load_verse_document(&doc, QStringLiteral("Hello\n[---][---]"), QStringLiteral("Slide break"));
    const QTextBlock brk = doc.begin().next();
    REQUIRE(seventhslide::app::verse_pos_in_break(&doc, brk.position()));

    const int pos = seventhslide::app::place_after_verse_break(&doc, brk.position() + 2);
    QTextCursor typing(&doc);
    typing.setPosition(pos);
    CHECK_FALSE(typing.charFormat().fontItalic());
    typing.insertText(QStringLiteral("world"));
    CHECK(verse_document_markup(&doc) == QStringLiteral("Hello\n[---][---]\nworld"));

    // Between two breaks: a new line, and the second break stays whole.
    load_verse_document(&doc, QStringLiteral("Hello\n[---][---]\n[---][---]\nend"),
                        QStringLiteral("Slide break"));
    const int between =
        seventhslide::app::place_after_verse_break(&doc, doc.begin().next().position());
    typing.setPosition(between);
    CHECK_FALSE(typing.charFormat().fontItalic());
    typing.insertText(QStringLiteral("world"));
    CHECK(verse_document_markup(&doc)
          == QStringLiteral("Hello\n[---][---]\nworld\n[---][---]\nend"));
}

// Ctrl+V puts the clipboard's words in as if typed.
TEST_CASE("Words pasted as plain text are put in as typed", "[app][verse_editor]")
{
    seventhslide::test::ensure_qt_application();
    QTextDocument doc;
    doc.setDefaultFont(QFont(QStringLiteral("Sans Serif"), 12));
    const QString label = QStringLiteral("Slide break");

    SECTION("each line a line: Windows line ends and Word's line breaks")
    {
        load_verse_document(&doc, QString(), label);
        const QString text = QStringLiteral("'Tis almost time,\r\nI hear the people say,\r\n");
        const int after = insert_verse_plain_text(&doc, 0, 0, text);
        CHECK(verse_document_markup(&doc)
              == QStringLiteral("'Tis almost time,\nI hear the people say,"));
        CHECK(doc.blockCount() == 3);
        CHECK(after == doc.characterCount() - 1);

        load_verse_document(&doc, QString(), label);
        static_cast<void>(insert_verse_plain_text(
            &doc, 0, 0, QStringLiteral("'Tis almost time,\vI hear the people say,")));
        CHECK(verse_document_markup(&doc)
              == QStringLiteral("'Tis almost time,\nI hear the people say,"));
    }

    SECTION("in place of the selection, in the format of the text before it")
    {
        load_verse_document(&doc, QStringLiteral("<b>Amazing</b> grace"), label);
        const int after = insert_verse_plain_text(&doc, 7, 13, QStringLiteral("ly"));
        CHECK(verse_document_markup(&doc) == QStringLiteral("<b>Amazingly</b>"));
        CHECK(after == 9);
    }

    SECTION("not on the chord of the word before")
    {
        load_verse_document(&doc, QStringLiteral("[G]Amazing"), label);
        static_cast<void>(insert_verse_plain_text(&doc, 7, 7, QStringLiteral(" grace")));
        CHECK(verse_chord_at(&doc, 3) == QStringLiteral("G"));
        CHECK(verse_chord_at(&doc, 10).isEmpty());
    }

    SECTION("lines it starts lose their leading spaces and tabs")
    {
        load_verse_document(&doc, QStringLiteral("Amazing"), label);
        static_cast<void>(insert_verse_plain_text(
            &doc, 7, 7, QStringLiteral(" grace,\n\t\thow\tsweet\n    the sound")));
        CHECK(verse_document_markup(&doc)
              == QStringLiteral("Amazing grace,\nhow sweet\nthe sound"));
        load_verse_document(&doc, QString(), label);
        static_cast<void>(insert_verse_plain_text(&doc, 0, 0, QStringLiteral("  Amazing")));
        CHECK(verse_document_markup(&doc) == QStringLiteral("Amazing"));
    }
}
