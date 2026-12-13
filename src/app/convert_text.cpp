// What the Convert dialog offers and shows; see convert_text.hpp.

#include "convert_text.hpp"

#include "qvariant_json.hpp"

#include <seventhslide/media/convert.hpp>

#include <QStringList>

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace seventhslide::app {

namespace {

media::MediaProbe probe_from_map(const QVariantMap& map)
{
    media::MediaProbe probe;
    probe.width = map.value(QStringLiteral("width")).toInt();
    probe.height = map.value(QStringLiteral("height")).toInt();
    probe.fps = map.value(QStringLiteral("fps")).toDouble();
    probe.duration_s = map.value(QStringLiteral("duration")).toDouble();
    probe.size_bytes = map.value(QStringLiteral("size")).toLongLong();
    probe.has_video = map.value(QStringLiteral("hasVideo")).toBool();
    probe.has_audio = map.value(QStringLiteral("hasAudio")).toBool();
    return probe;
}

std::optional<media::ConvertChoice> choice_from_map(const QString& kind, const QVariantMap& map)
{
    return media::convert_choice_from_json(kind.toStdString(), to_json(map));
}

media::MissingEncoders missing_from(const QStringList& list)
{
    media::MissingEncoders missing;
    for (const QString& name : list) {
        missing.push_back(name.toStdString());
    }
    return missing;
}

/// ``format`` as a video choice reads it: a video format, or a sound one.
std::optional<media::ConvertChoice> choice_of_format(const QString& format)
{
    return media::convert_choice_from_json("video",
                                           nlohmann::json{{"format", format.toStdString()}});
}

template <typename Codec>
QStringList codec_keys(const std::vector<Codec>& codecs)
{
    QStringList out;
    for (const Codec codec : codecs) {
        out << QString::fromUtf8(media::codec_key(codec));
    }
    return out;
}

/// What a choice names ``format`` by: its extension without the dot.
template <typename Format>
QString format_key(Format format)
{
    return QString::fromUtf8(media::extension_of(format).substr(1));
}

template <typename Format, std::size_t N, typename Offered>
QVariantList format_options(const std::array<Format, N>& formats, const Offered& offered)
{
    QVariantList out;
    for (const auto format : formats) {
        if (!offered(format)) {
            continue;
        }
        out.push_back(QVariantMap{
            {QStringLiteral("value"), format_key(format)},
            {QStringLiteral("label"), QString::fromUtf8(media::format_label(format))}});
    }
    return out;
}

/// What a codec menu calls ``codec``.
QString codec_label(media::VideoCodec codec)
{
    using C = media::VideoCodec;
    switch (codec) {
    case C::Auto: return ConvertText::tr("Automatic");
    case C::Copy: return ConvertText::tr("Keep as is");
    case C::H264: return ConvertText::tr("H.264");
    case C::H265: return ConvertText::tr("H.265 (HEVC)");
    case C::Vp9: return ConvertText::tr("VP9");
    case C::Av1: return ConvertText::tr("AV1");
    case C::ProRes: return ConvertText::tr("ProRes");
    }
    return {};
}

QString codec_label(media::AudioCodec codec)
{
    using C = media::AudioCodec;
    switch (codec) {
    case C::Auto: return ConvertText::tr("Automatic");
    case C::Copy: return ConvertText::tr("Keep as is");
    case C::Aac: return ConvertText::tr("AAC");
    case C::Mp3: return ConvertText::tr("MP3");
    case C::Opus: return ConvertText::tr("Opus");
    case C::Vorbis: return ConvertText::tr("Vorbis");
    case C::Flac: return ConvertText::tr("FLAC");
    case C::Pcm: return ConvertText::tr("PCM, uncompressed");
    case C::Alac: return ConvertText::tr("ALAC, lossless");
    }
    return {};
}

} // namespace

QList<int> ConvertText::heights()
{
    return {2160, 1440, 1080, 720, 480};
}

QList<int> ConvertText::frameRates()
{
    return {24, 25, 30, 50, 60};
}

QList<int> ConvertText::audioBitrates()
{
    return {64, 96, 128, 160, 192, 256, 320};
}

QVariantList ConvertText::formats(const QString& kind, const QStringList& missing, bool silent)
{
    const media::MissingEncoders lacks = missing_from(missing);
    if (kind == QLatin1String("video")) {
        return format_options(media::k_video_formats, [&](media::VideoFormat f) {
            return media::format_offered(f, lacks, silent);
        });
    }
    if (kind == QLatin1String("audio")) {
        return format_options(media::k_audio_formats, [&](media::AudioFormat f) {
            return media::format_offered(f, lacks);
        });
    }
    if (kind == QLatin1String("image")) {
        return format_options(media::k_image_formats, [&](media::ImageFormat f) {
            return media::format_offered(f, lacks);
        });
    }
    return {};
}

QString ConvertText::newTitle(const QString& kind,
                              const QString& sourceTitle,
                              const QString& sourceFilename,
                              const QVariantMap& choice,
                              const QVariantMap& probe,
                              bool replaceOriginal)
{
    const auto parsed = choice_from_map(kind, choice);
    if (!parsed) {
        return {};
    }
    const std::string title = sourceTitle.toStdString();
    if (replaceOriginal) {
        return QString::fromStdString(media::replacement_title(title, *parsed));
    }
    const std::string extension =
        std::filesystem::path(sourceFilename.toStdString()).extension().string();
    return QString::fromStdString(
        media::converted_title(title, *parsed, probe_from_map(probe), extension));
}

QString ConvertText::estimatedSize(const QString& kind,
                                   const QVariantMap& choice,
                                   const QVariantMap& probe)
{
    const auto parsed = choice_from_map(kind, choice);
    if (!parsed) {
        return {};
    }
    const auto bytes = media::estimated_bytes(*parsed, probe_from_map(probe));
    return bytes ? QString::fromStdString(media::format_file_size(*bytes)) : QString{};
}

QString ConvertText::summary(const QVariantMap& probe)
{
    const media::MediaProbe p = probe_from_map(probe);
    QStringList parts;
    if (p.width > 0 && p.height > 0) {
        parts << QStringLiteral("%1 × %2").arg(p.width).arg(p.height);
    }
    // A still image has a nominal rate too; only a film's is worth saying.
    if (p.fps > 0.0 && p.duration_s > 0.0 && p.has_video) {
        parts << tr("%1 fps").arg(QString::number(p.fps, 'g', 4));
    }
    if (const auto length = media::format_duration(p.duration_s); !length.empty()) {
        parts << QString::fromStdString(length);
    }
    if (p.size_bytes > 0) {
        parts << QString::fromStdString(media::format_file_size(p.size_bytes));
    }
    return parts.join(QStringLiteral(" · "));
}

QStringList ConvertText::formatTags(const QString& filename, const QVariantMap& probe)
{
    // The container is in the name already; an image's codec is that again.
    const auto format = QString::fromStdString(media::format_display_name(
        std::filesystem::path(filename.toStdString()).extension().string()));
    QStringList tags;
    for (const auto* key : {"videoCodec", "audioCodec"}) {
        const QString codec = probe.value(QString::fromLatin1(key)).toString();
        if (!codec.isEmpty() && codec != format && !tags.contains(codec)) {
            tags << codec;
        }
    }
    // How many channels the sound has, after its codec: Stereo.
    if (probe.value(QStringLiteral("hasAudio")).toBool()) {
        const int channels = probe.value(QStringLiteral("channels")).toInt();
        if (channels == 1) {
            tags << tr("Mono");
        } else if (channels == 2) {
            tags << tr("Stereo");
        } else if (channels > 2) {
            tags << tr("%n channels", nullptr, channels);
        }
    }
    return tags;
}

QString ConvertText::scaledSize(int chosen, const QVariantMap& probe)
{
    const auto size = media::scaled_size(chosen, probe_from_map(probe), false, false);
    if (!size || size->first <= 0) {
        return {};
    }
    return QStringLiteral("%1 × %2").arg(size->first).arg(size->second);
}

QVariantList ConvertText::details(const QString& kind, const QVariantMap& probe)
{
    const media::MediaProbe p = probe_from_map(probe);
    const int rate = probe.value(QStringLiteral("sampleRate")).toInt();
    QVariantList out;
    const auto add = [&out](const QString& label, const QString& value) {
        if (!value.isEmpty()) {
            out.push_back(
                QVariantMap{{QStringLiteral("label"), label}, {QStringLiteral("value"), value}});
        }
    };
    const bool image = kind == QLatin1String("image");
    const bool audio = kind == QLatin1String("audio");
    if (!audio && p.width > 0 && p.height > 0) {
        add(tr("Picture"), QStringLiteral("%1 × %2").arg(p.width).arg(p.height));
    }
    if (!audio && !image && p.fps > 0.0) {
        add(tr("Frame rate"), tr("%1 fps").arg(QString::number(p.fps, 'g', 4)));
    }
    if (!image) {
        add(tr("Length"), QString::fromStdString(media::format_duration(p.duration_s)));
        if (p.has_audio) {
            // The sample rate; the channels are among the format tags.
            add(tr("Sound"), rate > 0 ? tr("%1 kHz").arg(QString::number(rate / 1000.0, 'g', 3))
                                      : tr("Yes"));
        } else if (!audio && !probe.isEmpty()) {
            add(tr("Sound"), tr("None"));
        }
    }
    if (p.size_bytes > 0) {
        add(tr("File size"), QString::fromStdString(media::format_file_size(p.size_bytes)));
    }
    return out;
}

QString ConvertText::outputKind(const QString& kind, const QVariantMap& choice)
{
    const auto parsed = choice_from_map(kind, choice);
    if (!parsed) {
        return {};
    }
    if (std::holds_alternative<media::AudioConvert>(*parsed)) {
        return QStringLiteral("audio");
    }
    if (std::holds_alternative<media::ImageConvert>(*parsed)) {
        return QStringLiteral("image");
    }
    return QStringLiteral("video");
}

QString ConvertText::extension(const QString& kind, const QVariantMap& choice)
{
    const auto parsed = choice_from_map(kind, choice);
    return parsed ? QString::fromUtf8(media::extension_of(*parsed)) : QString{};
}

QStringList ConvertText::videoCodecs(const QString& format, const QStringList& missing)
{
    const auto choice = choice_of_format(format);
    const auto* video = choice ? std::get_if<media::VideoConvert>(&*choice) : nullptr;
    return video == nullptr
               ? QStringList{}
               : codec_keys(media::offered_video_codecs(video->format, missing_from(missing)));
}

QString ConvertText::defaultFormat(const QString& kind)
{
    if (kind == QLatin1String("video")) {
        return format_key(media::k_video_formats.front());
    }
    if (kind == QLatin1String("audio")) {
        return format_key(media::k_audio_formats.front());
    }
    if (kind == QLatin1String("image")) {
        return format_key(media::k_image_formats.front());
    }
    return {};
}

QStringList ConvertText::audioCodecs(const QString& format, const QStringList& missing)
{
    const auto choice = choice_of_format(format);
    if (!choice) {
        return {};
    }
    const media::MissingEncoders lacks = missing_from(missing);
    if (const auto* video = std::get_if<media::VideoConvert>(&*choice)) {
        return codec_keys(media::offered_audio_codecs(video->format, lacks));
    }
    if (const auto* audio = std::get_if<media::AudioConvert>(&*choice)) {
        return codec_keys(media::offered_audio_codecs(audio->format, lacks));
    }
    return {};
}

QString ConvertText::automaticVideoCodec(const QString& format, const QStringList& missing)
{
    const auto choice = choice_of_format(format);
    const auto* video = choice ? std::get_if<media::VideoConvert>(&*choice) : nullptr;
    const auto codec = video == nullptr ? media::VideoCodec::Auto
                                        : media::made_codec(video->format, media::VideoCodec::Auto,
                                                            missing_from(missing));
    return QString::fromUtf8(media::codec_key(codec));
}

QString ConvertText::automaticAudioCodec(const QString& format, const QStringList& missing)
{
    auto codec = media::AudioCodec::Auto;
    if (const auto choice = choice_of_format(format)) {
        const media::MissingEncoders lacks = missing_from(missing);
        if (const auto* video = std::get_if<media::VideoConvert>(&*choice)) {
            codec = media::made_codec(video->format, codec, lacks);
        } else if (const auto* audio = std::get_if<media::AudioConvert>(&*choice)) {
            codec = media::made_codec(audio->format, codec, lacks);
        }
    }
    return QString::fromUtf8(media::codec_key(codec));
}

bool ConvertText::soundIsLossy(const QString& format, const QString& audioCodec)
{
    // A video format reads its sound's codec as audioCodec, a sound one as
    // codec.
    const auto choice = media::convert_choice_from_json(
        "video", nlohmann::json{{"format", format.toStdString()},
                                {"audioCodec", audioCodec.toStdString()},
                                {"codec", audioCodec.toStdString()}});
    if (!choice) {
        return false;
    }
    if (const auto* video = std::get_if<media::VideoConvert>(&*choice)) {
        return media::sound_is_lossy(video->format, video->audio_codec);
    }
    if (const auto* audio = std::get_if<media::AudioConvert>(&*choice)) {
        return media::sound_is_lossy(audio->format, audio->codec);
    }
    return false;
}

QString ConvertText::codecLabel(const QString& key)
{
    const std::string name = key.toStdString();
    for (const auto codec : media::k_video_codecs) {
        if (media::codec_key(codec) == name) {
            return codec_label(codec);
        }
    }
    for (const auto codec : media::k_audio_codecs) {
        if (media::codec_key(codec) == name) {
            return codec_label(codec);
        }
    }
    return key;
}

QVariantList ConvertText::codecOptions(const QStringList& keys, const QString& automatic)
{
    QVariantList out;
    for (const QString& key : keys) {
        const bool named = key == QLatin1String("auto") && automatic != QLatin1String("auto");
        out.push_back(QVariantMap{
            {QStringLiteral("value"), key},
            {QStringLiteral("label"),
             named ? tr("Automatic (%1)").arg(codecLabel(automatic)) : codecLabel(key)},
        });
    }
    return out;
}

} // namespace seventhslide::app
