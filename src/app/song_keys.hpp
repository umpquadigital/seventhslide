#pragma once

// What the song editor shows of a song's key - whether the Key field names
// one, the key the chords suggest, the key it is played in and the shapes a
// capo gives - from music:: and layout::, the rules the slides are drawn by.
// ``SongKeys`` in QML.

#include <QObject>
#include <QString>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

class SongKeys : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    /// The highest fret a capo is put on (music::k_max_capo).
    Q_PROPERTY(int maxCapo READ maxCapo CONSTANT)

public:
    using QObject::QObject;

    [[nodiscard]] static int maxCapo();

    /// A song with Key field ``key``, moved ``transpose`` semitones, a capo
    /// on ``capo`` and ``spelling`` ("", "sharps" or "flats"), as the editor
    /// shows it:
    ///
    /// - ``readable``: whether ``key`` names a key.
    /// - ``written``: that key, as shown (``F♯m``); "" when it names none.
    /// - ``suggested``, ``suggestedLabel``: with ``key`` blank, the key the
    ///   chords of ``lyrics`` suggest, as typed (``F#m``) and as shown; ""
    ///   with no chords, or chords that fit no key well.
    /// - ``offset``: ``transpose`` as a song keeps it (music::transpose_amount).
    /// - ``moved``: whether ``offset`` moves the chords at all.
    /// - ``playing``, ``playingText``: the key it is played in, as shown and
    ///   as typed; "" when ``key`` names none.
    /// - ``spellings``: ``[{value, label}]``, "sharps" then "flats", when
    ///   the key it is moved into has two names (F♯ and G♭); else empty.
    /// - ``shapes``: with a capo, the key whose shapes it is played in, as
    ///   shown; "" with no capo, or when ``key`` names none.
    ///
    /// ``lyrics`` is read only for a suggestion, so may be "" otherwise.
    Q_INVOKABLE [[nodiscard]] static QVariantMap describe(const QString& key,
                                                          const QString& lyrics,
                                                          int transpose,
                                                          int capo,
                                                          const QString& spelling);
    /// ``semitones`` as a song keeps a move (music::transpose_amount): 12
    /// is 0, -13 is -1.
    Q_INVOKABLE [[nodiscard]] static int transposeAmount(int semitones);
    /// ``lyrics`` with every chord written as it is played, a song in
    /// ``key`` moved ``transpose`` semitones as ``spelling`` says
    /// (layout::lyrics_as_played).
    Q_INVOKABLE [[nodiscard]] static QString lyricsAsPlayed(const QString& key,
                                                            const QString& lyrics,
                                                            int transpose,
                                                            const QString& spelling);
    /// Whether ``text`` is a chord name the chords are moved by
    /// (music::parse_chord). Other text in a chord marker shows as written.
    Q_INVOKABLE [[nodiscard]] static bool isChord(const QString& text);
    /// The key, as shown (``F♯m``), that ``text`` in a chord marker changes
    /// to (music::key_change_named: ``=D``); "" when it is no change of key.
    /// The chords after one are moved from that key, and no slide shows it.
    Q_INVOKABLE [[nodiscard]] static QString keyChangeName(const QString& text);
};

}  // namespace seventhslide::app
