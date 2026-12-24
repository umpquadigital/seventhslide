#pragma once

// The song text rules the song editor works by - how lyrics split into verses,
// what code a label plays as - from parse::, the same functions that build the
// slides. ``SongText`` in QML.

#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

class SongText : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    /// Verse types a verse can be given, in menu order (Title is a chip, not
    /// a verse type).
    Q_PROPERTY(QStringList verseTypes READ verseTypes CONSTANT)
    /// What an arrangement the operator has not named is stored as
    /// (theme::k_default_arrangement_name). Shown as qsTr("Default").
    Q_PROPERTY(QString defaultArrangementName READ defaultArrangementName CONSTANT)
    /// What a theme change stores for a theme it leaves to the theme priority
    /// ("Above", theme::k_inherit_above). An unset one is "Previous".
    Q_PROPERTY(QString inheritAboveId READ inheritAboveId CONSTANT)
    /// The highest number a verse of one type takes (parse::k_max_verse_number).
    Q_PROPERTY(int maxVerseNumber READ maxVerseNumber CONSTANT)
    /// The credits an author can be given, one column each, in column order:
    /// ``[{key, label}]``, ``key`` as stored (model::k_author_role_types).
    Q_PROPERTY(QVariantList authorRoles READ authorRoles CONSTANT)

public:
    using QObject::QObject;

    [[nodiscard]] static QStringList verseTypes();
    [[nodiscard]] static QString defaultArrangementName();
    [[nodiscard]] static QString inheritAboveId();
    [[nodiscard]] static int maxVerseNumber();
    [[nodiscard]] static QVariantList authorRoles();

    /// ``lyrics`` as ``[{label, content}]`` (parse::labelled_verses).
    Q_INVOKABLE [[nodiscard]] static QVariantList verses(const QString& lyrics);
    /// ``[{label, content}]`` back as lyrics (parse::join_labelled_verses).
    Q_INVOKABLE [[nodiscard]] static QString lyrics(const QVariantList& verses);
    /// ``Verse:1a`` -> ``v1``; unknown labels -> ``misc``.
    Q_INVOKABLE [[nodiscard]] static QString labelToCode(const QString& label);
    /// ``v1a`` / ``V1A`` -> ``v1``; any other code comes back unchanged.
    Q_INVOKABLE [[nodiscard]] static QString baseVerseCode(const QString& code);
    /// ``T1`` / ``t1a``: a title chip. Case does not matter.
    Q_INVOKABLE [[nodiscard]] static bool isTitleCode(const QString& code);
    /// ``TH1``: a theme chip. Case does not matter.
    Q_INVOKABLE [[nodiscard]] static bool isThemeCode(const QString& code);

    // The editor's verse labels (``Verse:2``; parse::verse_display_name and
    // the functions after it). ``verses`` is ``[{label, content}]``.

    /// ``Verse:2a`` -> ``Verse 2``.
    Q_INVOKABLE [[nodiscard]] static QString verseDisplayName(const QString& label);
    /// Where the type ``label`` names sits in ``verseTypes``; 0 (Verse) for none.
    Q_INVOKABLE [[nodiscard]] static int verseTypeIndex(const QString& label);
    /// That type's name.
    Q_INVOKABLE [[nodiscard]] static QString verseTypeName(const QString& label);
    /// ``label``'s verse number, 1..99.
    Q_INVOKABLE [[nodiscard]] static int verseNumber(const QString& label);
    /// ``Type:N``, the number clamped to 1..99.
    Q_INVOKABLE [[nodiscard]] static QString makeVerseLabel(const QString& type, int number);
    /// The first ``type`` number from ``preferred`` up that no other verse
    /// uses; -1 when all 99 are taken.
    Q_INVOKABLE [[nodiscard]] static int nextFreeVerseNumber(const QVariantList& verses,
                                                             const QString& type,
                                                             int preferred,
                                                             int except = -1);
    /// Why no verse of ``type`` can be added: each number it may take is used.
    Q_INVOKABLE [[nodiscard]] static QString verseNumbersTaken(const QString& type);
    /// Verse ``index`` of ``verses`` made ``type`` ``number`` (clamped to
    /// 1..maxVerseNumber), and the play order ``order`` (its codes) following
    /// it: ``{changed, verses, order, orderChanged, swapped, error}``
    /// (``orderChanged``: a code in ``order`` changed). Where another verse
    /// of the same type has that number, the two swap numbers (``swapped``
    /// is that verse's index, else -1); where one of another type has it, the
    /// verse takes the next free number; ``error`` says why when none is
    /// free. ``changed`` is false, and nothing else is set, when the label
    /// stays as it is or ``index`` is no verse.
    Q_INVOKABLE [[nodiscard]] static QVariantMap renumberVerse(const QVariantList& verses,
                                                               const QStringList& order,
                                                               int index,
                                                               const QString& type,
                                                               int number);
    /// The codes of a typed verse order, upper-cased: ``"v1 c1"`` -> ``V1 C1``.
    Q_INVOKABLE [[nodiscard]] static QStringList orderTokens(const QString& order);
    /// The theme chip a play order (``chips``) does not have yet: ``TH`` and
    /// the lowest number none of its theme chips uses.
    [[nodiscard]] static QString next_theme_code(const QStringList& chips);
    /// Whether the first line of ``lyrics`` has a chord (layout::has_chords;
    /// a forced break, ``[---][---]``, is not one).
    Q_INVOKABLE [[nodiscard]] static bool firstLineHasChord(const QString& lyrics);
    /// What a chord marker's text shows over the words (music::chord_label):
    /// ``F#m7`` -> ``F♯m7``; text that is no chord name stays as written.
    Q_INVOKABLE [[nodiscard]] static QString chordLabel(const QString& chord);
    /// ``topics`` with ``topic`` added, as a save stores them
    /// (model::normalize_song_topics): tidied, a repeat in any case left out,
    /// no more than a song may have.
    Q_INVOKABLE [[nodiscard]] static QStringList withTopic(const QStringList& topics,
                                                           const QString& topic);

    /// The editor's arrangements of theme map ``themeMap`` (as a song's
    /// ``themeMap`` comes from C++): ``{arrangements: [{id, name, order,
    /// chips}], active}``, a name left empty read as defaultArrangementName,
    /// the titles in an order numbered (parse::number_titles) and the chips as
    /// ``chipMaps`` reads them. A map with no arrangements is one, ``a1``,
    /// playing ``order``.
    Q_INVOKABLE [[nodiscard]] static QVariantMap unpackThemeMap(const QVariantMap& themeMap,
                                                                const QString& order);
    /// Theme chip maps (``{TH1: {outputId: ...}}``) under their chips' ids
    /// as stored (theme::canonical_theme_chip_id): ``th1`` is ``TH1``, and a
    /// key that is no theme chip is left out. Each map is kept as it is.
    Q_INVOKABLE [[nodiscard]] static QVariantMap chipMaps(const QVariantMap& maps);
    /// The id a new arrangement takes beside ``arrangements``: ``a`` and the
    /// lowest number none of their ids has.
    Q_INVOKABLE [[nodiscard]] static QString nextArrangementId(const QVariantList& arrangements);
    /// The theme map the editor's ``arrangements`` store, ``active`` selected
    /// (theme::pack_song_theme_map): ``{}`` for a song with no themes of its own.
    Q_INVOKABLE [[nodiscard]] static QVariantMap packThemeMap(const QVariantList& arrangements,
                                                              const QString& active);
    /// What the theme change at ``place`` in the play order ``order`` takes
    /// for Previous ({outputId: {category: {theme, bg}}}): what the change
    /// before it played with (theme::previous_chip_picks). ``chips`` is the
    /// editor's ``{TH1: map}``. ``{}`` when no change comes before it, or
    /// ``place`` is not in the order.
    Q_INVOKABLE [[nodiscard]] static QVariantMap previousThemeMap(const QVariantMap& chips,
                                                                  const QStringList& order,
                                                                  int place);
};

}  // namespace seventhslide::app
