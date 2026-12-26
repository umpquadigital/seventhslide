#pragma once

// What the song editor shows of a song's key - whether the Key field names
// one, the key the chords suggest, the key it is played in and the shapes a
// capo gives - from music:: and layout::, the rules the slides are drawn by.
// ``SongKeys`` in QML.

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

class SongKeys : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    using QObject::QObject;

    /// A song with Key field ``key``, moved ``transpose`` semitones and
    /// named by ``spelling`` ("", "sharps" or "flats"), as the editor shows
    /// it:
    ///
    /// - ``readable``: whether ``key`` names a key.
    /// - ``written``: that key, as shown (``F♯m``); "" when it names none.
    /// - ``suggested``, ``suggestedLabel``: with ``key`` blank, the key the
    ///   chords of ``lyrics`` suggest, as typed (``F#m``) and as shown; ""
    ///   with no chords, or chords that fit no key well.
    /// - ``from``: the key it is moved from, as typed: ``key``, or the one
    ///   suggested when ``key`` is blank; "" when neither names a key.
    /// - ``offset``: ``transpose`` as a song keeps it (music::transpose_amount).
    /// - ``moved``: whether ``offset`` moves the chords at all.
    /// - ``playing``, ``playingText``: the key it is played in, as shown and
    ///   as typed; "" when ``from`` is.
    ///
    /// ``lyrics`` is read only for a suggestion, so may be "" otherwise.
    Q_INVOKABLE [[nodiscard]] static QVariantMap describe(const QString& key,
                                                          const QString& lyrics,
                                                          int transpose,
                                                          const QString& spelling);
    /// The keys a song in ``key`` can be played in, highest first, from six
    /// semitones up to five down: ``[{steps, spelling, label}]``, the move,
    /// the ``spelling`` that names it so and the key as shown. A key with
    /// two names (F♯ and G♭) is there under each; any other, and the one it
    /// is written in, has ``spelling`` "". With no key in ``key`` every
    /// ``label`` is "".
    Q_INVOKABLE [[nodiscard]] static QVariantList playChoices(const QString& key);
    /// The key whose shapes a song in ``key`` is played in with a capo on each
    /// fret, as shown, from none ("") to music::k_max_capo; every one ""
    /// with no key in ``key``.
    Q_INVOKABLE [[nodiscard]] static QStringList capoShapes(const QString& key,
                                                            int transpose,
                                                            const QString& spelling);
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
