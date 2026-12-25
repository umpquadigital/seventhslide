// SlideCuesSession: see slide_edit_session.hpp.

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
#include <seventhslide/util/strings.hpp>

#include <utility>

namespace seventhslide::app {

namespace {

[[nodiscard]] const freeform::Cue* current_cue(const freeform::Editor& editor)
{
    const auto& doc = editor.document();
    const int i = editor.cue_index();
    if (!doc.line_control || i < 0 || i >= static_cast<int>(doc.cues.size())) {
        return nullptr;
    }
    return &doc.cues[static_cast<std::size_t>(i)];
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

QString SlideCuesSession::setLinkedStyle(const QString& markup)
{
    return owner_.apply(owner_.freeform_.set_linked_edit(markup.toStdString(), 0, {}));
}

QString SlideCuesSession::linkedEditMarkup() const
{
    if (!owner_.freeform_mode()) {
        return {};
    }
    const auto& editor = owner_.freeform_;
    const auto* obj = editor.selected_item();
    const auto* deck = editor.current_deck();
    if (!obj || !deck || obj->type != freeform::ObjectType::Text || !obj->cue_linked) {
        return {};
    }
    return QString::fromStdString(freeform::linked_snapshot_markup(
        editor.document(), *deck, editor.slide_index(), *obj));
}

QVariantMap SlideCuesSession::linkedEditInfo() const
{
    if (!owner_.freeform_mode()) {
        return {};
    }
    const auto& editor = owner_.freeform_;
    const auto* obj = editor.selected_item();
    const auto* deck = editor.current_deck();
    if (!obj || !deck) {
        return {};
    }
    const auto& doc = editor.document();
    const auto edit =
        freeform::linked_edit(doc, *deck, editor.slide_index(), *obj, owner_.previews_.measurer());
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
        cues.push_back(QVariantMap{
            {QStringLiteral("length"), QString::fromUtf8(utf8).size()},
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
    return owner_.freeform_mode() && owner_.freeform_.line_control();
}

int SlideCuesSession::index() const
{
    return owner_.freeform_mode() ? owner_.freeform_.cue_index() : -1;
}

QVariantMap SlideCuesSession::current() const
{
    const auto* cue = owner_.freeform_mode() ? current_cue(owner_.freeform_) : nullptr;
    if (cue == nullptr) {
        // No cue: the fields read as a new cue would, so the ribbon shows
        // nothing of its own.
        const freeform::Cue none;
        return {
            {QStringLiteral("text"), QString()},
            {QStringLiteral("words"), QString()},
            {QStringLiteral("verse_type"), QString()},
            {QStringLiteral("verse_number"), none.verse_number},
            {QStringLiteral("chapter"), none.chapter},
            {QStringLiteral("verse"), none.verse},
            {QStringLiteral("show_ref"), none.show_ref},
            {QStringLiteral("section_start"), none.section_start},
            {QStringLiteral("can_start_section"), false},
        };
    }
    const auto& editor = owner_.freeform_;
    return {
        {QStringLiteral("text"), QString::fromStdString(cue->text)},
        {QStringLiteral("words"), cue_words(*cue)},
        {QStringLiteral("verse_type"), QString::fromStdString(cue->verse_type)},
        {QStringLiteral("verse_number"), cue->verse_number},
        {QStringLiteral("chapter"), cue->chapter},
        {QStringLiteral("verse"), cue->verse},
        {QStringLiteral("show_ref"), cue->show_ref},
        {QStringLiteral("section_start"), cue->section_start},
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
    return owner_.freeform_mode() && owner_.freeform_.can_delete_cue();
}

bool SlideCuesSession::canDisableLineControl() const
{
    return owner_.freeform_mode() && owner_.freeform_.can_disable_line_control();
}

}  // namespace seventhslide::app
