// The seam between the QML RichText overlays and model::reconcile_rich_lines.
// A rich TextEdit is read from its document, not its serialized HTML: Qt
// writes each block tag on its own source line, which would read as a blank
// line between paragraphs.

#include <catch2/catch_test_macros.hpp>

#include "canvas_rich_edit.hpp"
#include <seventhslide/layout/editor_html.hpp>
#include <seventhslide/model/rich_text.hpp>
#include "test_qml.hpp"
#include "test_qt_app.hpp"
#include "text_edit_tools.hpp"

#include <QColor>
#include <QObject>
#include <QQuickTextDocument>
#include <QSignalSpy>
#include <QString>
#include <QStringList>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QTextLayout>
#include <QVariantMap>

#include <string>

using seventhslide::app::CanvasRichEdit;
using seventhslide::app::TextEditTools;

TEST_CASE("TextEditTools.setLineHeight leaves a settled text alone", "[app][rich_edit]")
{
    // Any edit, even an empty one, says the text changed; the stage's boxes
    // answer that by setting the line height again.
    seventhslide::test::QmlScene scene;
    QObject* edit = scene.create("import QtQuick\nTextEdit { text: 'one\\ntwo' }");
    REQUIRE(edit != nullptr);
    TextEditTools tools;
    tools.setLineHeight(edit, 1.2);
    QSignalSpy changed(edit, SIGNAL(textChanged()));
    tools.setLineHeight(edit, 1.2);
    CHECK(changed.isEmpty());
    tools.setLineHeight(edit, 2.0);
    CHECK_FALSE(changed.isEmpty());
}

TEST_CASE("TextEditTools.plainText reads the document, not the serialized HTML", "[app][rich_edit]")
{
    seventhslide::test::QmlScene scene;
    QObject* edit = scene.create("import QtQuick\nTextEdit { textFormat: TextEdit.RichText }\n");

    TextEditTools tools;

    SECTION("a pasted &nbsp; comes back as a space")
    {
        edit->setProperty(
            "text",
            QStringLiteral(
                "<div style=\"margin:0; padding:0;\">"
                "<div style=\"padding:0; margin:0; line-height:60px;\">"
                "<span style=\"white-space:pre;\">"
                "<span style=\"font-weight:700;\">A&nbsp;Mighty&nbsp;Fortress</span>"
                "</span></div></div>"));
        REQUIRE(tools.plainText(edit)
                == QStringLiteral("A Mighty Fortress"));
    }

    SECTION("no document → empty string")
    {
        REQUIRE(tools.plainText(nullptr).isEmpty());
    }
}

TEST_CASE("CanvasRichEdit::reconcile keeps run styling across an edit", "[app][canvas_rich_edit][rich_edit]")
{
    seventhslide::test::ensure_qt_application();

    const QString lines = QStringLiteral("<b>A Mighty Fortress</b>\nHymn #506");
    const auto typed = [](const QString& markup, const QString& words) {
        CanvasRichEdit edit;
        edit.loadMarkup(markup, false, false, false);
        edit.reconcile(words);
        return edit.markup();
    };

    SECTION("unchanged text is a no-op")
    {
        CHECK(typed(lines, QStringLiteral("A Mighty Fortress\nHymn #506")) == lines);
    }

    SECTION("inserting a line leaves the later line's styling alone")
    {
        CHECK(typed(lines, QStringLiteral("A Mighty Fortress\nEin feste Burg\nHymn #506"))
              == QStringLiteral("<b>A Mighty Fortress</b>\n<b>Ein feste Burg</b>\nHymn #506"));
    }

    SECTION("typing inside a mixed line does not flatten it")
    {
        CHECK(typed(QStringLiteral("A <b>Mighty</b> Fortress"), QStringLiteral("A Migxhty Fortress"))
              == QStringLiteral("A <b>Migxhty</b> Fortress"));
    }

    SECTION("a line all of one type keeps it as it is typed on to")
    {
        CHECK(typed(QStringLiteral("<size=80><b>Hymn</b></size>"), QStringLiteral("Hymn #506"))
              == QStringLiteral("<size=80><b>Hymn #506</b></size>"));
    }
}

TEST_CASE("freeform overlay HTML wraps at word boundaries", "[app][rich_edit][wrap]")
{
    seventhslide::test::QmlScene scene;
    QObject* edit = scene.create("import QtQuick\n"
                                 "TextEdit {\n"
                                 "    textFormat: TextEdit.RichText\n"
                                 "    wrapMode: TextEdit.WordWrap\n"
                                 "    width: 160\n"
                                 "    font.pixelSize: 28\n"
                                 "}\n");

    const seventhslide::layout::EditorHtmlOptions opts{.font_size = 28};
    edit->setProperty("text",
                      QString::fromStdString(seventhslide::layout::editor_html(
                          {{seventhslide::model::TextSpan{"The Lord is my shepherd I shall not want", {}}}},
                          opts)));

    auto* wrap = edit->property("textDocument").value<QQuickTextDocument*>();
    REQUIRE(wrap != nullptr);
    QTextDocument* doc = wrap->textDocument();
    REQUIRE(doc != nullptr);
    doc->setTextWidth(160);

    int visual_lines = 0;
    bool split_inside_word = false;
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        QTextLayout* layout = block.layout();
        if (!layout) {
            continue;
        }
        const QString t = block.text();
        visual_lines += layout->lineCount();
        for (int i = 0; i < layout->lineCount(); ++i) {
            const QTextLine line = layout->lineAt(i);
            const int end = line.textStart() + line.textLength();
            if (end <= 0 || end >= t.size()) {
                continue;
            }
            // Word wrap never splits between two letters. Character wrap does.
            if (t.at(end - 1).isLetter() && t.at(end).isLetter()) {
                split_inside_word = true;
            }
        }
    }
    REQUIRE(visual_lines >= 2);
    REQUIRE_FALSE(split_inside_word);
}

TEST_CASE("CanvasRichEdit::html styles a box from its camelCase keys, or the defaults",
          "[app][canvas_rich_edit]")
{
    seventhslide::test::ensure_qt_application();
    CanvasRichEdit edit;
    edit.loadMarkup(QStringLiteral("Hello"), false, false, false);
    const QVariantMap box{{QStringLiteral("fontSize"), 60},
                          {QStringLiteral("fontColor"), QStringLiteral("#123456")},
                          {QStringLiteral("fontFamily"), QStringLiteral("Liberation Serif")},
                          {QStringLiteral("lineHeight"), 1.5},
                          {QStringLiteral("letterSpacing"), 2},
                          {QStringLiteral("lineGap"), 0}};
    const QString styled = edit.html(box, 1.0);
    CHECK(styled.contains(QStringLiteral("font-size:60px")));
    CHECK(styled.contains(QStringLiteral("color:#123456")));
    CHECK(styled.contains(QStringLiteral("Liberation Serif")));
    CHECK(styled.contains(QStringLiteral("letter-spacing:")));
    CHECK(styled.contains(QStringLiteral("line-height:90px")));  // 60 * 1.5

    // Nothing named: the canvas defaults.
    const QString plain = edit.html({}, 1.0);
    CHECK(plain.contains(QStringLiteral("font-size:48px")));
    CHECK(plain.contains(QStringLiteral("color:#ffffff")));
    CHECK(plain.contains(QStringLiteral("Liberation Sans")));
    CHECK_FALSE(plain.contains(QStringLiteral("letter-spacing:")));
}

// Places in the text are QML's, in UTF-16 units; the words are kept in UTF-8.
// Here u-umlaut and sharp s take two bytes and the clef four, two units.
TEST_CASE("A style goes to the range typed over, whichever way it was dragged", "[app][canvas_rich_edit]")
{
    const QString words = QStringLiteral("Gr\u00fc\u00dfe an\n\n\U0001D11E Hymn  ");
    CanvasRichEdit edit;
    const auto styled = [&](int start, int end, const char* key) {
        edit.loadMarkup(words, false, false, false);
        edit.applySelection(start, end, {{QString::fromLatin1(key), true}});
        return edit.markup();
    };
    const QString bold = QStringLiteral("Gr\u00fc<b>\u00dfe an</b>\n\n<b>\U0001D11E H</b>ymn  ");
    CHECK(styled(3, 14, "bold") == bold);
    CHECK(styled(14, 3, "bold") == bold);
    // Past either end is that end; the spaces a line ends in are words too.
    CHECK(styled(13, 500, "italic") == QStringLiteral("Gr\u00fc\u00dfe an\n\n\U0001D11E <i>Hymn  </i>"));
    CHECK(styled(-4, 2, "underline") == QStringLiteral("<u>Gr</u>\u00fc\u00dfe an\n\n\U0001D11E Hymn  "));
    // From between the two halves of one character is from its start.
    CHECK(styled(11, 12, "bold") == QStringLiteral("Gr\u00fc\u00dfe an\n\n<b>\U0001D11E</b> Hymn  "));
    CHECK(styled(4, 4, "bold") == words);
    CHECK(edit.plain() == words);
    // An empty line in the range has no words to style; a style on the whole
    // text is for what is typed there too.
    edit.applySelection(0, 500, {{QStringLiteral("bold"), true}});
    CHECK_FALSE(edit.styleAt(9, 40, {}, {}).value(QStringLiteral("bold")).toBool());
    edit.applyAll({{QStringLiteral("bold"), true}});
    CHECK(edit.styleAt(9, 40, {}, {}).value(QStringLiteral("bold")).toBool());
    CHECK(edit.markup() == QStringLiteral("<b>Gr\u00fc\u00dfe an</b>\n\n<b>\U0001D11E Hymn  </b>"));
}

TEST_CASE("Words typed or pasted into a line of mixed type take the type they land in",
          "[app][canvas_rich_edit]")
{
    const QString mixed = QStringLiteral(
        "<font=Liberation Serif>Sing</font> <size=150>loud</size> <color=#ff0000>now</color>");
    CanvasRichEdit edit;
    const auto typed = [&](const QString& words) {
        edit.loadMarkup(mixed, false, false, false);
        edit.reconcile(words);
        return edit.markup();
    };
    CHECK(typed(QStringLiteral("Sing loud now")) == mixed);
    CHECK(typed(QStringLiteral("Sing louder now"))
          == QStringLiteral("<font=Liberation Serif>Sing</font> <size=150>louder</size> <color=#ff0000>now</color>"));
    CHECK(typed(QStringLiteral("Sing loud now  "))
          == QStringLiteral("<font=Liberation Serif>Sing</font> <size=150>loud</size> <color=#ff0000>now  </color>"));
    // Lines pasted over "loud", one of them empty.
    CHECK(typed(QStringLiteral("Sing out  \n\nclear now"))
          == QStringLiteral("<font=Liberation Serif>Sing</font> <size=150>out  </size>\n\n"
                            "<font=Liberation Serif>clear</font> <color=#ff0000>now</color>"));
    CHECK(edit.plain() == QStringLiteral("Sing out  \n\nclear now"));
    // Everything deleted: what is typed next has the type the text began with.
    CHECK(typed(QString()) == QString());
    edit.reconcile(QStringLiteral("New"));
    CHECK(edit.markup() == QStringLiteral("<font=Liberation Serif>New</font>"));
}

TEST_CASE("A paragraph's settings go to each paragraph the range touches", "[app][canvas_rich_edit]")
{
    CanvasRichEdit edit;
    edit.loadMarkup(QStringLiteral("One\nTwo\nThree"), false, false, false);
    edit.applyParagraph(5, 5, {{QStringLiteral("align"), QStringLiteral("right")}, {QStringLiteral("before"), 20}},
                        40);
    CHECK(edit.markup() == QStringLiteral("One\n<p=align:right,before:50>Two\nThree"));
    // From inside the last back into the first; then one that ends where a
    // paragraph starts, which does not touch it.
    edit.applyParagraph(9, 2, {{QStringLiteral("lineHeight"), 1.2}}, 40);
    CHECK(edit.markup()
          == QStringLiteral("<p=line:120>One\n<p=align:right,before:50,line:120>Two\n<p=line:120>Three"));
    edit.applyParagraph(0, 4, {{QStringLiteral("indent"), 10}}, 40);
    CHECK(edit.markup()
          == QStringLiteral("<p=indent:25,line:120>One\n<p=align:right,before:50,line:120>Two\n<p=line:120>Three"));
    const auto at = edit.styleAt(5, 40, {}, {});
    CHECK(at.value(QStringLiteral("align")).toString() == QStringLiteral("right"));
    CHECK(at.value(QStringLiteral("before")).toDouble() == 20.0);
    CHECK(at.value(QStringLiteral("after")).toDouble() == -1.0);
    CHECK(at.value(QStringLiteral("lineHeight")).toDouble() == 1.2);

    // Held to what a paragraph keeps, percents of the type: 2000 and no less than none.
    edit.loadMarkup(QStringLiteral("One"), false, false, false);
    edit.applyParagraph(0, 0,
                        {{QStringLiteral("before"), 200},
                         {QStringLiteral("after"), -5},
                         {QStringLiteral("indent"), 4},
                         {QStringLiteral("lineHeight"), 30}},
                        8);
    CHECK(edit.markup() == QStringLiteral("<p=before:2000,after:0,indent:50,line:2000>One"));
    CHECK(edit.styleAt(0, 8, {}, {}).value(QStringLiteral("before")).toDouble() == 160.0);
    CHECK(edit.styleAt(0, 8, {}, {}).value(QStringLiteral("lineHeight")).toDouble() == 20.0);
    // No line height is the box's.
    edit.applyParagraph(0, 0, {{QStringLiteral("lineHeight"), -1}}, 8);
    CHECK(edit.markup() == QStringLiteral("<p=before:2000,after:0,indent:50>One"));
    CHECK(edit.styleAt(0, 8, {}, {}).value(QStringLiteral("lineHeight")).toDouble() == -1.0);
}

TEST_CASE("The type at a place is the run's there, else the box's", "[app][canvas_rich_edit]")
{
    CanvasRichEdit edit;
    edit.loadMarkup(QStringLiteral("<color=#00ff00><font=Liberation Serif><size=150><b>Loud</b></size></font></color>"
                                   " now\n\n<super><i>End</i></super>"),
                    true, true, true);
    const auto at = [&](int offset) {
        return edit.styleAt(offset, 40, QStringLiteral("#123456"), QStringLiteral("Liberation Sans"));
    };
    CHECK(at(3)
          == QVariantMap{{QStringLiteral("size"), 60},
                         {QStringLiteral("bold"), true},
                         {QStringLiteral("italic"), false},
                         {QStringLiteral("underline"), false},
                         {QStringLiteral("color"), QStringLiteral("#00ff00")},
                         {QStringLiteral("family"), QStringLiteral("Liberation Serif")},
                         {QStringLiteral("baselineRise"), 0},
                         {QStringLiteral("align"), QString()},
                         {QStringLiteral("before"), -1.0},
                         {QStringLiteral("after"), -1.0},
                         {QStringLiteral("indent"), -1.0},
                         {QStringLiteral("lineHeight"), -1.0}});
    // At the line's end, and in the empty line, which has the box's own flags.
    for (const int offset : {8, 9}) {
        INFO(offset);
        const auto there = at(offset);
        CHECK(there.value(QStringLiteral("size")).toInt() == 40);
        CHECK(there.value(QStringLiteral("bold")).toBool() == (offset == 9));
        CHECK(there.value(QStringLiteral("italic")).toBool() == (offset == 9));
        CHECK(there.value(QStringLiteral("color")).toString() == QStringLiteral("#123456"));
        CHECK(there.value(QStringLiteral("family")).toString() == QStringLiteral("Liberation Sans"));
    }
    // From the last line's start on, past the text's end too.
    for (const int offset : {10, 13, 99}) {
        INFO(offset);
        CHECK(at(offset).value(QStringLiteral("italic")).toBool());
        CHECK(at(offset).value(QStringLiteral("baselineRise")).toInt() == 40);
    }
}

TEST_CASE("A text styled alike throughout is kept as words and the box's flags", "[app][canvas_rich_edit]")
{
    CanvasRichEdit edit;
    const auto kept = [&](const char* text, bool bold, bool italic, bool underline) {
        const auto flags = edit.objectFlags();
        CHECK(flags.value(QStringLiteral("text")).toString() == QString::fromLatin1(text));
        CHECK(flags.value(QStringLiteral("bold")).toBool() == bold);
        CHECK(flags.value(QStringLiteral("italic")).toBool() == italic);
        CHECK(flags.value(QStringLiteral("underline")).toBool() == underline);
    };
    edit.loadMarkup(QStringLiteral("Loud\n\nnow"), true, false, true);
    kept("Loud\n\nnow", true, false, true);
    edit.applySelection(0, 4, {{QStringLiteral("bold"), false}});
    kept("<u>Loud</u>\n\n<b><u>now</u></b>", false, false, false);
    // An empty box's are what is typed into it next.
    edit.loadMarkup(QString(), false, true, false);
    kept("", false, true, false);
    edit.reconcile(QStringLiteral("x"));
    kept("x", false, true, false);
}

TEST_CASE("A byte order mark at the start of a line is not kept", "[app][canvas_rich_edit]")
{
    const QChar mark(0xFEFF);
    CanvasRichEdit edit;
    edit.loadMarkup(mark + QStringLiteral("One\n") + mark + QStringLiteral("Two"), false, false, false);
    CHECK(edit.plain() == QStringLiteral("One\nTwo"));
    edit.applySelection(4, 7, {{QStringLiteral("bold"), true}});
    CHECK(edit.markup() == QStringLiteral("One\n<b>Two</b>"));
    CHECK(edit.objectFlags().value(QStringLiteral("text")).toString() == QStringLiteral("One\n<b>Two</b>"));
    // Nor drawn, in a box that is not open.
    CHECK_FALSE(edit.htmlFor(mark + QStringLiteral("One"), false, false, false, {}, 1.0).contains(mark));
}

TEST_CASE("Words for a Text of styled text show as they were typed", "[app][canvas_rich_edit]")
{
    const auto shown = [](const char* text) { return CanvasRichEdit::styledText(QString::fromLatin1(text)); };
    CHECK(shown("<b>a</b> &lt;img src=x&gt; & <img src=y>")
          == QStringLiteral("<b>a</b> &lt;img src=x&gt; &amp; &lt;img src=y&gt;"));
    // Spaces in a row show, at the start of a line too.
    CHECK(shown("  a   b\n c") == QStringLiteral("&nbsp; a &nbsp; b<br>&nbsp;c"));
    CHECK(shown("").isEmpty());
}

TEST_CASE("Editing a box keeps a verse number's gap", "[rich_text][app]")
{
    CanvasRichEdit edit;
    edit.loadMarkup(QStringLiteral("<gap=40>3:16</gap> For God"), false, false, false);
    CHECK(edit.markup() == QStringLiteral("<gap=40>3:16</gap> For God"));
    edit.loadMarkup(QStringLiteral("<gap=0>3:16</gap> For God"), false, false, false);
    CHECK(edit.markup() == QStringLiteral("<gap=0>3:16</gap> For God"));
    edit.loadMarkup(QStringLiteral("For God"), false, false, false);
    CHECK(edit.markup() == QStringLiteral("For God"));
}

TEST_CASE("A verse number's gap draws as wide while its text is edited", "[app][rich_edit]")
{
    seventhslide::test::ensure_qt_application();
    const auto width_with_gap = [](int gap_pct) {
        const auto line = seventhslide::model::parse_inline_markup(
            "<gap=" + std::to_string(gap_pct) + ">3:16</gap> In");
        const seventhslide::layout::EditorHtmlOptions opts{.font_size = 40, .family = "Liberation Sans"};
        QTextDocument document;
        document.setDocumentMargin(0);
        document.setHtml(QString::fromStdString(seventhslide::layout::editor_html({line}, opts)));
        // The space is still there: places in the text do not move.
        CHECK(document.toPlainText() == QStringLiteral("3:16 In"));
        return document.idealWidth();
    };
    const double none = width_with_gap(0);
    CHECK(width_with_gap(100) - none > 37.0);
    CHECK(width_with_gap(100) - none < 43.0);
    CHECK(width_with_gap(50) - none > 17.0);
    CHECK(width_with_gap(50) - none < 23.0);
}

TEST_CASE("Editor HTML keeps a family with quotes and brackets whole", "[app][rich_edit]")
{
    seventhslide::test::ensure_qt_application();
    const std::string family = "Bad\" onclick=\"x<b>&amp;";
    seventhslide::model::TextStyle style;
    style.font_family = family;
    const seventhslide::model::RichLine line{seventhslide::model::TextSpan{"Hi", style}};
    const seventhslide::layout::EditorHtmlOptions opts{.color = "#123456"};
    QTextDocument document;
    document.setHtml(QString::fromStdString(seventhslide::layout::editor_html({line}, opts)));
    CHECK(document.toPlainText() == QStringLiteral("Hi"));
    const QTextCharFormat format = document.begin().begin().fragment().charFormat();
    CHECK(format.fontFamilies().toStringList() == QStringList{QString::fromStdString(family)});
    CHECK(format.foreground().color() == QColor(QStringLiteral("#123456")));
}

// The editor's HTML, loaded into the TextEdit typed into, reads back as the
// lines it was made from: an empty first line does not become two.
TEST_CASE("Editor HTML reads back as its lines, an empty first line included", "[app][rich_edit]")
{
    seventhslide::test::QmlScene scene;
    QObject* edit = scene.create("import QtQuick\nTextEdit { textFormat: TextEdit.RichText }\n");
    TextEditTools tools;
    const seventhslide::layout::EditorHtmlOptions opts{.font_size = 48};
    const auto read_back = [&](const std::string& markup) {
        const auto lines = seventhslide::model::parse_editor_lines(markup, false, false, false);
        edit->setProperty("text", QString::fromStdString(seventhslide::layout::editor_html(lines, opts)));
        return tools.plainText(edit);
    };
    CHECK(read_back("") == QString());
    CHECK(read_back("\nabc") == QStringLiteral("\nabc"));
    CHECK(read_back("abc\n\ndef") == QStringLiteral("abc\n\ndef"));
    CHECK(read_back("abc") == QStringLiteral("abc"));
    CHECK(read_back("<b>A Mighty Fortress</b>\nHymn #506") == QStringLiteral("A Mighty Fortress\nHymn #506"));
    CHECK(read_back("  Hello  world  ") == QStringLiteral("  Hello  world  "));
}
