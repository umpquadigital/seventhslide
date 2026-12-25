// The Convert dialog's menus: what it offers, from ConvertText, for what
// the probe read.

#include <catch2/catch_test_macros.hpp>

#include "test_qml.hpp"

#include <QCoreApplication>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

namespace {

QObject* convert_dialog(seventhslide::test::QmlScene& scene)
{
    auto* window = qobject_cast<QQuickWindow*>(scene.create(R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    width: 600; height: 600
    property alias dialog: dialog
    Ui.ConvertDialog { id: dialog }
}
)QML",
        QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR "/"))));
    REQUIRE(window != nullptr);
    QCoreApplication::processEvents();
    auto* dialog = window->property("dialog").value<QObject*>();
    REQUIRE(dialog != nullptr);
    return dialog;
}

QVariantList options(QObject* dialog, const char* function)
{
    QVariant out;
    REQUIRE(QMetaObject::invokeMethod(dialog, function, Q_RETURN_ARG(QVariant, out)));
    return out.toList();
}

QStringList strings(const QVariantList& options, const QString& key)
{
    QStringList out;
    for (const QVariant& option : options) {
        out << option.toMap().value(key).toString();
    }
    return out;
}

QVariantMap one_video()
{
    return {{QStringLiteral("title"), QStringLiteral("Sunrise")},
            {QStringLiteral("filename"), QStringLiteral("sunrise.mov")}};
}

} // namespace

TEST_CASE("Convert offers a video sound formats only when there is sound", "[ui][convert]")
{
    seventhslide::test::QmlScene scene;
    QObject* dialog = convert_dialog(scene);
    const QString value = QStringLiteral("value");
    const QStringList video{"mp4", "webm", "mov", "mkv"};
    const QStringList audio{"mp3", "m4a", "wav", "flac", "ogg"};

    dialog->setProperty("kind", QStringLiteral("video"));
    dialog->setProperty("sources", QVariantList{one_video()});
    dialog->setProperty("probe", QVariantMap{{QStringLiteral("hasVideo"), true},
                                             {QStringLiteral("hasAudio"), false}});
    CHECK(strings(options(dialog, "formatOptions"), value) == video);

    // Until the probe says, and with sound, it can become sound alone.
    dialog->setProperty("probing", true);
    CHECK(strings(options(dialog, "formatOptions"), value) == video + audio);
    dialog->setProperty("probing", false);
    dialog->setProperty("probe", QVariantMap{{QStringLiteral("hasVideo"), true},
                                             {QStringLiteral("hasAudio"), true}});
    CHECK(strings(options(dialog, "formatOptions"), value) == video + audio);

    // Several files: the first one's probe does not speak for the rest.
    dialog->setProperty("probe", QVariantMap{{QStringLiteral("hasAudio"), false}});
    dialog->setProperty("sources", QVariantList{one_video(), one_video()});
    CHECK(strings(options(dialog, "formatOptions"), value) == video + audio);

    dialog->setProperty("kind", QStringLiteral("audio"));
    CHECK(strings(options(dialog, "formatOptions"), value) == audio);
    dialog->setProperty("kind", QStringLiteral("image"));
    CHECK(strings(options(dialog, "formatOptions"), value) == QStringList{"jpg", "png", "webp"});
    CHECK(strings(options(dialog, "formatOptions"), QStringLiteral("label"))
          == QStringList{"JPEG", "PNG", "WebP"});
}

TEST_CASE("Convert offers Keep at the source's frame rate, then each rate", "[ui][convert]")
{
    seventhslide::test::QmlScene scene;
    QObject* dialog = convert_dialog(scene);
    dialog->setProperty("kind", QStringLiteral("video"));
    dialog->setProperty("sources", QVariantList{one_video()});
    dialog->setProperty("probe", QVariantMap{{QStringLiteral("fps"), 29.97002997}});

    const QVariantList fps = options(dialog, "fpsOptions");
    CHECK(strings(fps, QStringLiteral("value")) == QStringList{"0", "24", "25", "30", "50", "60"});
    CHECK(strings(fps, QStringLiteral("label"))
          == QStringList{"Keep (29.97 fps)", "24 fps", "25 fps", "30 fps", "50 fps", "60 fps"});

    // Several files have no one rate to keep.
    dialog->setProperty("sources", QVariantList{one_video(), one_video()});
    CHECK(options(dialog, "fpsOptions").front().toMap().value(QStringLiteral("label"))
          == QStringLiteral("Keep"));
}

namespace {

const QString k_value = QStringLiteral("value");
const QString k_kind_video = QStringLiteral("video");

QVariantMap video_with_sound()
{
    return {{QStringLiteral("width"), 1920}, {QStringLiteral("height"), 1080},
            {QStringLiteral("hasVideo"), true}, {QStringLiteral("hasAudio"), true}};
}

/// The dialog open on one file of ``kind``, its file read, for an ffmpeg that
/// lacks ``missing``.
QObject* open_on(seventhslide::test::QmlScene& scene, const QString& kind, const QVariantMap& probe,
                 const QStringList& missing)
{
    QObject* dialog = convert_dialog(scene);
    dialog->setProperty("missingEncoders", missing);
    REQUIRE(QMetaObject::invokeMethod(dialog, "openFor", Q_ARG(QVariant, kind),
                                      Q_ARG(QVariant, QVariantList{one_video()})));
    REQUIRE(QMetaObject::invokeMethod(dialog, "setProbe", Q_ARG(QVariant, probe),
                                      Q_ARG(QVariant, QString{})));
    return dialog;
}

void set_format(QObject* dialog, const char* format)
{
    REQUIRE(QMetaObject::invokeMethod(dialog, "setFormat",
                                      Q_ARG(QVariant, QString::fromLatin1(format))));
}

QStringList codecs(QObject* dialog, const char* function)
{
    QVariant out;
    REQUIRE(QMetaObject::invokeMethod(dialog, function, Q_RETURN_ARG(QVariant, out),
                                      Q_ARG(QVariant, dialog->property("format"))));
    return out.toStringList();
}

QVariantMap choice_of(QObject* dialog)
{
    return dialog->property("choice").toMap();
}

} // namespace

TEST_CASE("Convert is as it was with an ffmpeg that has every encoder", "[ui][convert]")
{
    seventhslide::test::QmlScene scene;
    QObject* dialog = open_on(scene, k_kind_video, video_with_sound(), {});
    CHECK(dialog->property("format").toString() == QStringLiteral("mp4"));
    CHECK(dialog->property("acceptEnabled").toBool());
    CHECK(dialog->property("refusal").toString().isEmpty());
    CHECK(dialog->property("automaticNote").toString().isEmpty());
    CHECK(codecs(dialog, "videoCodecs") == QStringList{"auto", "copy", "h264", "h265", "av1"});
    CHECK(codecs(dialog, "audioCodecs")
          == QStringList{"auto", "copy", "aac", "mp3", "opus", "alac"});
    CHECK(choice_of(dialog).value(QStringLiteral("videoCodec")) == QStringLiteral("auto"));
    CHECK(choice_of(dialog).value(QStringLiteral("audioCodec")) == QStringLiteral("auto"));
    set_format(dialog, "mov");
    CHECK_FALSE(dialog->property("soundIsLossy").toBool());
    set_format(dialog, "mkv");
    CHECK(dialog->property("soundIsLossy").toBool());
    set_format(dialog, "m4a");
    CHECK(dialog->property("soundIsLossy").toBool());
}

TEST_CASE("Convert leaves out what an ffmpeg without libx264 cannot make", "[ui][convert]")
{
    seventhslide::test::QmlScene scene;
    QObject* dialog =
        open_on(scene, k_kind_video, video_with_sound(), {"libx264", "libx265"});
    CHECK(strings(options(dialog, "formatOptions"), k_value)
          == QStringList{"mp4", "webm", "mov", "mkv", "mp3", "m4a", "wav", "flac", "ogg"});
    CHECK(codecs(dialog, "videoCodecs") == QStringList{"auto", "copy", "av1"});
    // Automatic says what it stands for, and that is what is asked for.
    CHECK(dialog->property("automaticNote").toString() == QStringLiteral("Video codec: AV1"));
    CHECK(choice_of(dialog).value(QStringLiteral("videoCodec")) == QStringLiteral("av1"));
    CHECK(dialog->property("autoTitle").toString() == QStringLiteral("Sunrise (MP4, AV1).mp4"));
    CHECK(dialog->property("acceptEnabled").toBool());
    set_format(dialog, "mov");
    CHECK(codecs(dialog, "videoCodecs") == QStringList{"auto", "copy", "prores"});
    CHECK(dialog->property("automaticNote").toString().isEmpty());

    // A codec chosen, and one kept as it is.
    set_format(dialog, "mkv");
    dialog->setProperty("videoCodec", QStringLiteral("copy"));
    CHECK(choice_of(dialog).value(QStringLiteral("videoCodec")) == QStringLiteral("copy"));
    CHECK(dialog->property("acceptEnabled").toBool());
    // One that is not offered, however it was chosen, is not asked for.
    dialog->setProperty("videoCodec", QStringLiteral("h264"));
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    dialog->setProperty("format", QStringLiteral("avi"));
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
}

TEST_CASE("Convert starts on a format that can be made", "[ui][convert]")
{
    seventhslide::test::QmlScene scene;
    const QString format = QStringLiteral("format");
    {
        // Nothing MP4 holds, nor MP3, nor WebM's sound.
        QObject* dialog = open_on(scene, k_kind_video, video_with_sound(),
                                  {"libx264", "libx265", "libsvtav1", "libmp3lame", "libopus",
                                   "libvorbis"});
        CHECK(strings(options(dialog, "formatOptions"), k_value)
              == QStringList{"mov", "mkv", "m4a", "wav", "flac"});
        CHECK(dialog->property("format").toString() == QStringLiteral("mov"));
        CHECK(dialog->property("acceptEnabled").toBool());
        // With no sound to make, WebM can be.
        QVariantMap silent = video_with_sound();
        silent[QStringLiteral("hasAudio")] = false;
        REQUIRE(QMetaObject::invokeMethod(dialog, "setProbe", Q_ARG(QVariant, silent),
                                          Q_ARG(QVariant, QString{})));
        CHECK(strings(options(dialog, "formatOptions"), k_value)
              == QStringList{"webm", "mov", "mkv"});
        set_format(dialog, "webm");
        CHECK(dialog->property("acceptEnabled").toBool());
    }
    {
        QObject* dialog = open_on(scene, QStringLiteral("audio"),
                                  {{QStringLiteral("hasAudio"), true}}, {"libmp3lame", "aac"});
        CHECK(dialog->property("format").toString() == QStringLiteral("m4a"));
        CHECK(choice_of(dialog).value(QStringLiteral("codec")) == QStringLiteral("alac"));
        CHECK(dialog->property("automaticNote").toString()
              == QStringLiteral("Codec: ALAC, lossless"));
        // Lossless, so no bit rate to choose.
        CHECK_FALSE(dialog->property("soundIsLossy").toBool());
    }
    QObject* dialog =
        open_on(scene, QStringLiteral("image"), {{QStringLiteral("hasVideo"), true}}, {"mjpeg"});
    CHECK(strings(options(dialog, "formatOptions"), k_value) == QStringList{"png", "webp"});
    CHECK(dialog->property("format").toString() == QStringLiteral("png"));
    CHECK(dialog->property("acceptEnabled").toBool());
}

TEST_CASE("Convert waits for ffmpeg's encoders, then drops what cannot be made", "[ui][convert]")
{
    seventhslide::test::QmlScene scene;
    QObject* dialog = convert_dialog(scene);
    dialog->setProperty("readingEncoders", true);
    REQUIRE(QMetaObject::invokeMethod(dialog, "openFor", Q_ARG(QVariant, k_kind_video),
                                      Q_ARG(QVariant, QVariantList{one_video()})));
    REQUIRE(QMetaObject::invokeMethod(dialog, "setProbe", Q_ARG(QVariant, video_with_sound()),
                                      Q_ARG(QVariant, QString{})));
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    CHECK(dialog->property("format").toString() == QStringLiteral("mp4"));
    dialog->setProperty("videoCodec", QStringLiteral("h264"));
    dialog->setProperty("missingEncoders", QStringList{"libx264"});
    CHECK(dialog->property("videoCodec").toString() == QStringLiteral("h264"));
    dialog->setProperty("readingEncoders", false);
    CHECK(dialog->property("videoCodec").toString() == QStringLiteral("auto"));
    CHECK(choice_of(dialog).value(QStringLiteral("videoCodec")) == QStringLiteral("h265"));
    CHECK(dialog->property("acceptEnabled").toBool());

    // Another answer while it is open.
    dialog->setProperty("missingEncoders", QStringList{"libx264", "libx265", "libsvtav1"});
    CHECK(dialog->property("format").toString() == QStringLiteral("webm"));
    CHECK(dialog->property("acceptEnabled").toBool());
}

TEST_CASE("Convert says why when nothing can be made", "[ui][convert]")
{
    seventhslide::test::QmlScene scene;
    QObject* dialog = open_on(scene, QStringLiteral("image"), {{QStringLiteral("hasVideo"), true}},
                              {"mjpeg", "png", "libwebp"});
    CHECK(options(dialog, "formatOptions").isEmpty());
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    CHECK(dialog->property("refusal").toString().contains(QStringLiteral("no encoder")));

    // Several files, the first not read: there is no card to say why.
    dialog->setProperty("encodersError", QStringLiteral("ffmpeg was not found."));
    dialog->setProperty("probeError", QStringLiteral("ffprobe was not found."));
    CHECK(dialog->property("refusal").toString().isEmpty());
    QVariantMap second = one_video();
    second[QStringLiteral("title")] = QStringLiteral("Sunset");
    dialog->setProperty("sources", QVariantList{one_video(), second});
    CHECK(dialog->property("refusal").toString() == QStringLiteral("ffmpeg was not found."));
    dialog->setProperty("encodersError", QString{});
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    CHECK(dialog->property("refusal").toString()
          == QStringLiteral("“Sunrise” could not be read: ffprobe was not found."));
    dialog->setProperty("sources", QVariantList{one_video()});
    dialog->setProperty("probeError", QString{});

    // An ffmpeg that could not be asked.
    dialog->setProperty("missingEncoders", QStringList{});
    CHECK(dialog->property("acceptEnabled").toBool());
    dialog->setProperty("encodersError", QStringLiteral("ffmpeg did not say what it can make."));
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    CHECK(dialog->property("refusal").toString()
          == QStringLiteral("ffmpeg did not say what it can make."));
}

TEST_CASE("Convert asks for a sample rate only where the codec takes one", "[ui][convert]")
{
    seventhslide::test::QmlScene scene;
    QObject* dialog =
        open_on(scene, QStringLiteral("audio"), {{QStringLiteral("hasAudio"), true}}, {});
    dialog->setProperty("advanced", true);
    const auto asks = [dialog] {
        for (const auto* item : dialog->findChildren<QQuickItem*>()) {
            if (item->property("label").toString() == QStringLiteral("Sample rate")) {
                return item->isVisible();
            }
        }
        FAIL("The dialog has no Sample rate row");
        return false;
    };
    set_format(dialog, "flac");
    CHECK(asks());
    set_format(dialog, "ogg");
    CHECK_FALSE(asks());
    // Without Opus, Ogg's sound is Vorbis, which takes one.
    dialog->setProperty("missingEncoders", QStringList{"libopus"});
    CHECK(asks());
}

TEST_CASE("Convert says the heights it can make when an exact one is not", "[ui][convert]")
{
    seventhslide::test::QmlScene scene;
    QObject* dialog = open_on(scene, k_kind_video, video_with_sound(), {});
    dialog->setProperty("customSize", true);
    for (const int height : {10, 15, 8641, 9000}) {
        INFO(height);
        dialog->setProperty("customHeight", height);
        CHECK_FALSE(dialog->property("acceptEnabled").toBool());
        CHECK(dialog->property("sizeRefusal").toString()
              == QStringLiteral("The height can be from 16 to 8640."));
        // The choice is not what cannot be made: the formats stay.
        CHECK(dialog->property("refusal").toString().isEmpty());
    }
    for (const int height : {16, 8640}) {
        INFO(height);
        dialog->setProperty("customHeight", height);
        CHECK(dialog->property("acceptEnabled").toBool());
        CHECK(dialog->property("sizeRefusal").toString().isEmpty());
    }

    // Sound alone, or the picture as it is, has no size to ask for.
    dialog->setProperty("customHeight", 10);
    set_format(dialog, "mp3");
    CHECK(dialog->property("acceptEnabled").toBool());
    set_format(dialog, "mp4");
    CHECK_FALSE(dialog->property("acceptEnabled").toBool());
    dialog->setProperty("videoCodec", QStringLiteral("copy"));
    CHECK(dialog->property("acceptEnabled").toBool());
}
