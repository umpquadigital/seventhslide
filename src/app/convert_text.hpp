#pragma once

// What the Convert dialog offers - the formats, sizes, frame rates and bit
// rates its menus list - and what it shows about a conversion before it runs
// - the new file's title, its size where that can be known, what the source
// is - from media::convert, the same functions the conversion names its file
// with. ``ConvertText`` in QML.
//
// A probe is the map ConvertController's probe reports: ``width``,
// ``height``, ``fps``, ``duration`` (seconds), ``size`` (bytes),
// ``hasVideo``, ``hasAudio``; a missing field is unknown. A choice is the
// map ``media::convert_choice_from_json`` reads, for ``kind`` ``video``,
// ``audio`` or ``image``.

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

class ConvertText : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    /// The sizes the dialog offers as presets, largest first: each names the
    /// picture's shorter side (``1080`` is 1080p; see ``scaledSize``).
    Q_PROPERTY(QList<int> heights READ heights CONSTANT)
    /// The frame rates offered a video.
    Q_PROPERTY(QList<int> frameRates READ frameRates CONSTANT)
    /// The bit rates (kbit/s) offered a lossy sound.
    Q_PROPERTY(QList<int> audioBitrates READ audioBitrates CONSTANT)
    /// The least and the largest exact height, in pixels.
    Q_PROPERTY(int minHeight READ minHeight CONSTANT)
    Q_PROPERTY(int maxHeight READ maxHeight CONSTANT)

public:
    using QObject::QObject;

    [[nodiscard]] static QList<int> heights();
    [[nodiscard]] static QList<int> frameRates();
    [[nodiscard]] static QList<int> audioBitrates();
    [[nodiscard]] static int minHeight();
    [[nodiscard]] static int maxHeight();

    // ``missing`` is what the ffmpeg found lacks, as
    // ConvertController::missingEncoders gives it: empty, everything is
    // offered (media::MissingEncoders).

    /// The format a file of ``kind`` is made into unless another is picked:
    /// the first its menu lists (``mp4``, ``mp3``, ``jpg``); empty for
    /// another kind.
    Q_INVOKABLE [[nodiscard]] static QString defaultFormat(const QString& kind);

    /// The formats of ``kind`` (``video``, ``audio``, ``image``) that can be
    /// made, in menu order (media::k_video_formats and the others), as
    /// ``[{value, label}]``: the format as a choice names it (``mp4``) and
    /// what it is called (``MP4``). ``silent``: the source has no sound to
    /// make. Empty for another kind.
    Q_INVOKABLE [[nodiscard]] static QVariantList formats(const QString& kind,
                                                          const QStringList& missing = {},
                                                          bool silent = false);

    /// The title the converted file gets: the source's title and what
    /// changed (``Sunrise (720p, WebM).webm``), or with ``replaceOriginal``
    /// the source's title and the new extension (``Sunrise.webm``).
    /// ``sourceFilename`` is the library file, for the source's extension.
    /// Empty for a choice that does not read.
    Q_INVOKABLE [[nodiscard]] static QString newTitle(const QString& kind,
                                                      const QString& sourceTitle,
                                                      const QString& sourceFilename,
                                                      const QVariantMap& choice,
                                                      const QVariantMap& probe,
                                                      bool replaceOriginal);

    /// The converted file's size ("4.8 MB") where the choice fixes it;
    /// empty where it depends on the picture.
    Q_INVOKABLE [[nodiscard]] static QString estimatedSize(const QString& kind,
                                                           const QVariantMap& choice,
                                                           const QVariantMap& probe);

    /// ``seconds`` as a length: ``0:12``; empty for none.
    Q_INVOKABLE [[nodiscard]] static QString durationText(double seconds);

    /// The file's codecs, as people call them, and its sound's channels,
    /// each on its own: ``["H.264", "AAC", "Stereo"]``. The container is
    /// left out, as ``filename`` shows it; so is an image's codec.
    Q_INVOKABLE [[nodiscard]] static QStringList formatTags(const QString& filename,
                                                            const QVariantMap& probe);
    /// What a file of ``kind`` is, as ``[{label, value}]`` in the order the
    /// dialog shows them: a video's Picture, Frame rate, Length, Sound and
    /// File size; a sound's Length, Sound and File size; an image's Picture
    /// and File size. Each one the probe knows, each one short.
    Q_INVOKABLE [[nodiscard]] static QVariantList details(const QString& kind,
                                                          const QVariantMap& probe);

    /// The size preset ``chosen`` makes of a source the probe read, as
    /// ``"1280 × 720"`` (media::scaled_size: a preset names the shorter
    /// side); empty when it keeps its own size or the size is unknown.
    Q_INVOKABLE [[nodiscard]] static QString scaledSize(int chosen, const QVariantMap& probe);

    /// What a source of ``kind`` becomes in ``format``: ``audio`` for a video
    /// made into a sound format, else ``kind``.
    Q_INVOKABLE [[nodiscard]] static QString outputKind(const QString& kind, const QString& format);
    /// The extension the new file gets (``.mp4``); empty for a choice that
    /// does not read.
    Q_INVOKABLE [[nodiscard]] static QString extension(const QString& kind,
                                                       const QVariantMap& choice);
    /// The picture codecs video format ``format`` holds and that can be
    /// made, by codec_key, in menu order (``auto`` and ``copy`` first).
    Q_INVOKABLE [[nodiscard]] static QStringList videoCodecs(const QString& format,
                                                             const QStringList& missing = {});
    /// The sound codecs of ``format`` - a video format, or a sound one.
    Q_INVOKABLE [[nodiscard]] static QStringList audioCodecs(const QString& format,
                                                             const QStringList& missing = {});
    /// What ``auto`` is made as in ``format``, by codec_key: ``auto``, or
    /// another codec in place of the format's own, which cannot be made
    /// (media::made_codec).
    Q_INVOKABLE [[nodiscard]] static QString automaticVideoCodec(const QString& format,
                                                                 const QStringList& missing);
    Q_INVOKABLE [[nodiscard]] static QString automaticAudioCodec(const QString& format,
                                                                 const QStringList& missing);
    /// Whether the sound of ``format`` (a video format, or a sound one) made
    /// with ``audioCodec`` (by codec_key, ``auto`` the format's own) is
    /// lossy, and so takes a bit rate (media::sound_is_lossy). False for a
    /// format or codec that does not read.
    Q_INVOKABLE [[nodiscard]] static bool soundIsLossy(const QString& format,
                                                       const QString& audioCodec);
    /// Whether a sound of ``format`` made with ``audioCodec`` (as above) takes
    /// a sample rate (media::takes_sample_rate). False for a video format too.
    Q_INVOKABLE [[nodiscard]] static bool takesSampleRate(const QString& format,
                                                          const QString& audioCodec);
    /// What a codec menu calls the codec ``key`` (codec_key): as
    /// media::codec_display_name does, or by a name that says more there
    /// (``H.265 (HEVC)``, ``PCM, uncompressed``, ``Keep as is``).
    Q_INVOKABLE [[nodiscard]] static QString codecLabel(const QString& key);
    /// ``keys`` (codec_key) as a codec menu's ``[{value, label}]``; ``auto``
    /// also names ``automatic``, what it is made as, where that is not
    /// ``auto`` itself.
    Q_INVOKABLE [[nodiscard]] static QVariantList codecOptions(const QStringList& keys,
                                                               const QString& automatic);
};

} // namespace seventhslide::app
