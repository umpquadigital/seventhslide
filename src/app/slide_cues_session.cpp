#include "slide_edit_session.hpp"

#include "freeform_editor_models.hpp"
#include "refusals.hpp"
#include "linked_chords.hpp"
#include "qvariant_json.hpp"
#include "text_offsets.hpp"

#include <seventhslide/canvas/property_value.hpp>
#include <seventhslide/freeform/compile.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/parse/lyrics_blocks.hpp>
#include <seventhslide/parse/verse_ref.hpp>
#include <seventhslide/util/find.hpp>
#include <seventhslide/util/strings.hpp>

#include <utility>

namespace seventhslide::app {

namespace {

[[nodiscard]] const freeform::Cue* current_cue(const freeform::Editor& editor)
{
    const auto& doc = editor.document();
    return doc.line_control ? util::at(doc.cues, editor.cue_index()) : nullptr;
}

/// ``cue``'s text as a linked box shows it, plain, line breaks left out: what
/// chord offsets count in.
[[nodiscard]] QString cue_display_plain(const freeform::Deck& deck, const freeform::Cue& cue)
{
    QString plain = QString::fromStdString(model::plain_text_lines(
        model::parse_markup_lines(freeform::cue_display_markup(deck, cue))));
    plain.remove(QLatin1Char('\n'));
    return plain;
}

/// The verse number ``box`` draws before ``cue``'s words: how many characters
/// it has, and how far it is raised. None where the cue has no number, or
/// nothing but one.
[[nodiscard]] std::pair<qsizetype, int> number_shown(const freeform::Deck& deck, const freeform::Object& box,
                                                     const freeform::Cue& cue)
{
    const auto shown = model::parse_markup_lines(freeform::box_cue_markup(deck, box, cue));
    const auto words = QString::fromStdString(model::plain_text_lines(
        model::parse_markup_lines(freeform::cue_text_markup(cue))));
    const qsizetype before = QString::fromStdString(model::plain_text_lines(shown)).size() - words.size();
    if (before <= 0 || words.isEmpty()) {
        return {0, 0};
    }
    // A space parts it from the words, and is styled as they are.
    return {before - 1, shown.front().front().style.baseline_rise_pct};
}

/// What the cue list has typed over: the cue's words, or the whole of a cue
/// that is chords alone.
[[nodiscard]] QString cue_words(const freeform::Cue& cue)
{
    const QString words = QString::fromStdString(freeform::cue_text_markup(cue));
    return words.trimmed().isEmpty() ? QString::fromStdString(cue.text) : words;
}

}  // namespace

SlideCuesSession::SlideCuesSession(SlideEditSession& owner)
    : QObject(&owner)
    , owner_(owner)
{
}

void SlideCuesSession::select(int index)
{
    if (!owner_.freeform_mode()) {
        return;
    }
    owner_.freeform_.select_cue(index);
    owner_.view_moved();
}

QString SlideCuesSession::setLineControl(bool on, bool flatten)
{
    return owner_.apply(owner_.freeform_.set_line_control(on, flatten));
}

QString SlideCuesSession::insert(const QString& text)
{
    return owner_.apply(owner_.freeform_.insert_cue(text.toStdString()));
}

QString SlideCuesSession::duplicate()
{
    return owner_.apply(owner_.freeform_.duplicate_cue());
}

QString SlideCuesSession::split(const QString& text)
{
    return owner_.apply(owner_.freeform_.split_cue(text.toStdString()));
}

QString SlideCuesSession::remove()
{
    return owner_.apply(owner_.freeform_.delete_cue());
}

QString SlideCuesSession::rename(const QString& text)
{
    return owner_.apply(owner_.freeform_.rename_cue(text.toStdString()));
}

QString SlideCuesSession::reword(const QString& words)
{
    return owner_.apply(owner_.freeform_.reword_cue(words.toStdString()));
}

QString SlideCuesSession::setVerse(const QString& type, int number)
{
    return owner_.apply(owner_.freeform_.set_cue_verse(type.toStdString(), number));
}

QString SlideCuesSession::setScripture(int chapter, int verse)
{
    return owner_.apply(owner_.freeform_.set_cue_scripture(chapter, verse));
}

QString SlideCuesSession::setRefShown(bool shown)
{
    return owner_.apply(owner_.freeform_.set_cue_ref_shown(shown));
}

QString SlideCuesSession::setSectionStart(bool on)
{
    return owner_.apply(owner_.freeform_.set_cue_section_start(on));
}

QString SlideCuesSession::setLinked(bool on)
{
    return owner_.apply(owner_.freeform_.set_cue_linked(on));
}

QVariantMap SlideCuesSession::linkedEditInfo() const
{
    const auto& editor = owner_.freeform_;
    const auto* obj = editor.selected_item();
    const auto* deck = editor.current_deck();
    if (!obj || !deck) {
        return {};
    }
    const auto& doc = editor.document();
    const auto edit = freeform::linked_edit(owner_.document_to_lay_out(), *deck, editor.slide_index(),
                                            *obj, owner_.previews_.measurer());
    if (edit.owned <= 0) {
        return {};
    }
    QVariantList cues;
    for (std::size_t i = 0; i < edit.chords.size(); ++i) {
        const auto& cue = doc.cues[static_cast<std::size_t>(edit.first_cue) + i];
        const QByteArray utf8 = cue_display_plain(*deck, cue).toUtf8();
        QVariantList chords;
        for (const auto& mark : edit.chords[i]) {
            chords.push_back(QVariantMap{
                {QStringLiteral("at"), utf16_offset(utf8, mark.at)},
                {QStringLiteral("chord"), QString::fromStdString(mark.chord)},
            });
        }
        const auto [number, rise] = number_shown(*deck, *obj, cue);
        cues.push_back(QVariantMap{
            {QStringLiteral("length"), QString::fromUtf8(utf8).size()},
            {QStringLiteral("number"), number},
            {QStringLiteral("rise"), rise},
            {QStringLiteral("before"), static_cast<qsizetype>(edit.spaces_before[i])},
            {QStringLiteral("chords"), chords},
        });
    }
    return {
        {QStringLiteral("markup"), QString::fromStdString(edit.markup)},
        {QStringLiteral("upcoming"), edit.upcoming},
        {QStringLiteral("cues"), cues},
    };
}

QString SlideCuesSession::setLinkedEdit(const QString& markup, int upcoming,
                                        const QVariantList& cues)
{
    if (!owner_.freeform_mode()) {
        return refusal::nothing_open();
    }
    const auto& editor = owner_.freeform_;
    const auto* deck = editor.current_deck();
    if (!deck) {
        return tr("This slide is in no deck.");
    }
    const auto& doc = editor.document();
    int first_cue = -1;
    if (const auto span = freeform::span_of(doc, *deck, editor.slide_index())) {
        first_cue = span->first_cue;
    }
    std::vector<std::vector<layout::ChordMark>> chords;
    for (qsizetype i = 0; i < cues.size() && first_cue >= 0; ++i) {
        const auto c = static_cast<std::size_t>(first_cue) + static_cast<std::size_t>(i);
        if (c >= doc.cues.size()) {
            break;
        }
        const QString plain = cue_display_plain(*deck, doc.cues[c]);
        std::vector<layout::ChordMark> marks;
        for (const auto& v : cues[i].toMap().value(QStringLiteral("chords")).toList()) {
            const QVariantMap m = v.toMap();
            QString name = m.value(QStringLiteral("chord")).toString();
            name.remove(QLatin1Char('['));
            name.remove(QLatin1Char(']'));
            name = name.trimmed();
            if (name.isEmpty()) {
                continue;
            }
            marks.push_back({utf8_offset(plain, m.value(QStringLiteral("at")).toInt()),
                             name.toStdString()});
        }
        chords.push_back(std::move(marks));
    }
    return owner_.apply(
        owner_.freeform_.set_linked_edit(markup.toStdString(), upcoming, std::move(chords)));
}

QVariantList SlideCuesSession::chordPlaces(const QVariantList& cues, const QString& draft)
{
    return linked_chords::places(cues, draft);
}

QVariantList SlideCuesSession::numbersAmong(const QVariantList& cues, const QString& draft, int from,
                                            int to)
{
    return linked_chords::numbers_among(cues, draft, from, to);
}

QString SlideCuesSession::chordAt(const QVariantList& cues, const QString& draft, int selStart,
                                  int selEnd)
{
    const auto slot = linked_chords::slot_at(cues, draft, selStart, selEnd);
    return slot ? linked_chords::chord_at(cues, *slot) : QString();
}

QVariantList SlideCuesSession::withChordAt(const QVariantList& cues, const QString& draft,
                                           int selStart, int selEnd, const QString& name)
{
    const auto slot = linked_chords::slot_at(cues, draft, selStart, selEnd);
    return slot ? linked_chords::with_chord(cues, *slot, name) : QVariantList();
}

bool SlideCuesSession::linkedEditAllowed(const QString& plain, int upcoming) const
{
    return owner_.freeform_mode()
        && owner_.freeform_.linked_edit_allowed(plain.toStdString(), upcoming);
}

QString SlideCuesSession::setShowUpcoming(bool on)
{
    return owner_.apply(owner_.freeform_.set_show_upcoming(on));
}

bool SlideCuesSession::lineControl() const
{
    return owner_.freeform_.line_control();
}

int SlideCuesSession::index() const
{
    return owner_.freeform_.cue_index();
}

QVariantMap SlideCuesSession::current() const
{
    const auto& editor = owner_.freeform_;
    const auto* selected = current_cue(editor);
    // With no cue the fields read as a new cue would, so the ribbon shows
    // nothing of its own.
    const freeform::Cue none;
    const auto& cue = selected != nullptr ? *selected : none;
    return {
        {QStringLiteral("text"), QString::fromStdString(cue.text)},
        {QStringLiteral("words"), cue_words(cue)},
        {QStringLiteral("verse_type"), QString::fromStdString(cue.verse_type)},
        {QStringLiteral("verse_number"), cue.verse_number},
        {QStringLiteral("chapter"), cue.chapter},
        {QStringLiteral("verse"), cue.verse},
        {QStringLiteral("show_ref"), cue.show_ref},
        {QStringLiteral("section_start"), cue.section_start},
        // The cue before has its label: only a mark can part them.
        {QStringLiteral("can_start_section"),
         freeform::can_start_section(editor.document().cues, editor.cue_index())},
    };
}

QVariantList SlideCuesSession::rows() const
{
    QVariantList out;
    if (!lineControl()) {
        return out;
    }
    for (const auto& cue : owner_.freeform_.document().cues) {
        const auto taken = layout::take_chord_marks(cue.text);
        const auto words = model::plain_text_lines(model::parse_markup_lines(taken.markup));
        out.push_back(QVariantMap{
            {QStringLiteral("code"),
             QString::fromStdString(util::to_upper(freeform::cue_label_code(cue)))},
            {QStringLiteral("words"), QString::fromStdString(words).simplified()},
            {QStringLiteral("chords"), chords_alone(taken)},
            {QStringLiteral("text"), QString::fromStdString(cue.text)},
            {QStringLiteral("chapter"), cue.chapter},
            {QStringLiteral("verse"), cue.verse},
        });
    }
    return out;
}

QStringList SlideCuesSession::verseTypes() const
{
    QStringList out;
    for (const auto& type : parse::k_verse_types) {
        out.push_back(QString::fromUtf8(type.name));
    }
    return out;
}

QVariantMap SlideCuesSession::ranges()
{
    return to_qvariant(nlohmann::json{
                           {"verse_number",
                            canvas::Range{parse::k_min_verse_number, parse::k_max_verse_number}},
                           {"chapter", canvas::Range{1, parse::k_max_bible_chapter}},
                           {"verse", canvas::Range{1, parse::k_max_bible_verse}},
                       })
        .toMap();
}

bool SlideCuesSession::canDelete() const
{
    return owner_.freeform_.can_delete_cue();
}

bool SlideCuesSession::canDisableLineControl() const
{
    return owner_.freeform_mode() && owner_.freeform_.can_disable_line_control();
}

}  // namespace seventhslide::app
