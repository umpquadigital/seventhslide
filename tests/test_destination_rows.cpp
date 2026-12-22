// The output dialog's destination rows (destination_rows.hpp): how the
// "add destination" menu shows each kind, how a stream's encoder is named,
// and the channels and layout of a sound on a device of its own.

#include <catch2/catch_test_macros.hpp>

#include "destination_rows.hpp"
#include "destination_text.hpp"
#include "test_qt_app.hpp"

#include <seventhslide/render/destination.hpp>
#include <seventhslide/render/virtual_camera.hpp>

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <cstddef>

using seventhslide::app::destination_kind_row;
using seventhslide::app::destination_type_rows;
using seventhslide::app::DestinationText;
using seventhslide::app::stream_encoder_text;
using seventhslide::render::DestinationKind;

TEST_CASE("The add-destination menu lists every kind in its order, each with its words",
          "[app][destinations]")
{
    seventhslide::test::ensure_qt_application();
    const QVariantList rows = destination_type_rows();
    QStringList types;
    for (const QVariant& v : rows) {
        const QVariantMap row = v.toMap();
        types << row.value(QStringLiteral("type")).toString();
        INFO(types.back().toStdString());
        CHECK_FALSE(row.value(QStringLiteral("label")).toString().isEmpty());
        CHECK_FALSE(row.value(QStringLiteral("hint")).toString().isEmpty());
        CHECK_FALSE(row.value(QStringLiteral("icon")).toString().isEmpty());
        CHECK(row.contains(QStringLiteral("available")));
        CHECK(row.contains(QStringLiteral("built")));
        // Only a virtual camera says why it cannot be added; its reason is
        // the message its own note shows.
        if (types.back() == QStringLiteral("vcam")) {
            const QString message = seventhslide::render::virtual_camera_missing_message();
            CHECK(row.value(QStringLiteral("message")).toString() == message);
            CHECK(row.value(QStringLiteral("unavailable")).toString()
                  == (row.value(QStringLiteral("available")).toBool() ? QString() : message));
        } else {
            CHECK_FALSE(row.contains(QStringLiteral("unavailable")));
        }
    }
    CHECK(types
          == QStringList{QStringLiteral("display"), QStringLiteral("window"), QStringLiteral("audio"),
                         QStringLiteral("ndi"), QStringLiteral("srt"), QStringLiteral("bmd"),
                         QStringLiteral("vcam")});

    const QVariantMap srt = destination_kind_row(DestinationKind::Srt);
    CHECK(srt.value(QStringLiteral("type")).toString() == QStringLiteral("srt"));
    CHECK(srt.value(QStringLiteral("label")).toString() == QStringLiteral("SRT"));
    CHECK(srt.value(QStringLiteral("icon")).toString() == QStringLiteral("cast"));
    CHECK(destination_kind_row(DestinationKind::Vcam).value(QStringLiteral("label")).toString()
          == QStringLiteral("Virtual camera"));
    const QVariantMap sound = destination_kind_row(DestinationKind::Audio);
    CHECK(sound.value(QStringLiteral("label")).toString() == QStringLiteral("Sound device"));
    CHECK(sound.value(QStringLiteral("icon")).toString() == QStringLiteral("audio"));
}

TEST_CASE("A sound is put on a pair or one channel of as many as its device has", "[app][destinations]")
{
    seventhslide::test::ensure_qt_application();
    const auto keys = [](int device_channels) {
        QStringList out;
        for (const QVariant& v : DestinationText::soundChannels(device_channels)) {
            out << v.toMap().value(QStringLiteral("key")).toString();
        }
        return out;
    };
    // Pairs first, then each channel alone.
    CHECK(keys(4) == QStringList{QStringLiteral("0:2"), QStringLiteral("2:2"), QStringLiteral("0:1"),
                                 QStringLiteral("1:1"), QStringLiteral("2:1"), QStringLiteral("3:1")});
    // The first pair on any device: it opens as stereo, which the system
    // plays on one channel too.
    CHECK(keys(1) == QStringList{QStringLiteral("0:2"), QStringLiteral("0:1")});
    // An odd channel over the last pair is there alone.
    CHECK(keys(3).size() == 1 + 3);
    // Not known until the device opens: 8.
    CHECK(keys(0) == keys(8));
    CHECK(keys(0).size() == 4 + 8);
    const auto pair = DestinationText::soundChannels(4).at(1).toMap();
    CHECK(pair.value(QStringLiteral("first")).toInt() == 2);
    CHECK(pair.value(QStringLiteral("channels")).toInt() == 2);
    CHECK(pair.value(QStringLiteral("label")).toString() == QStringLiteral("Channels 3–4"));
    CHECK(DestinationText::soundChannels(4).at(3).toMap().value(QStringLiteral("label")).toString()
          == QStringLiteral("Channel 2"));
}

TEST_CASE("A sound's layout is changed by its row's names, and brought into range", "[app][destinations]")
{
    using seventhslide::app::sound_layout_from;
    using seventhslide::app::sound_layout_row;
    using seventhslide::audio::SoundLayout;
    const SoundLayout plain;
    CHECK(sound_layout_row(plain)
          == QVariantMap{{QStringLiteral("first"), 0},
                         {QStringLiteral("channels"), 2},
                         {QStringLiteral("mono"), false},
                         {QStringLiteral("delayMs"), 0}});
    // Only what is given changes.
    const auto late = sound_layout_from({{QStringLiteral("delayMs"), 250}}, plain);
    REQUIRE(late);
    CHECK(late->delay_ms == 250);
    CHECK(late->channels == 2);
    const auto mono = sound_layout_from({{QStringLiteral("mono"), true}}, *late);
    REQUIRE(mono);
    CHECK(mono->mono);
    CHECK(mono->delay_ms == 250);
    // One channel alone is never mono, and a delay is at most the most.
    const auto single = sound_layout_from(
        {{QStringLiteral("first"), 3}, {QStringLiteral("channels"), 1}, {QStringLiteral("delayMs"), 99999}},
        *mono);
    REQUIRE(single);
    CHECK(single->first_channel == 3);
    CHECK(single->channels == 1);
    CHECK_FALSE(single->mono);
    CHECK(single->delay_ms == SoundLayout::k_max_delay_ms);
    // What is not a number, or a switch, is not a layout.
    CHECK_FALSE(sound_layout_from({{QStringLiteral("delayMs"), QStringLiteral("soon")}}, plain));
    CHECK_FALSE(sound_layout_from({{QStringLiteral("mono"), QStringLiteral("yes")}}, plain));
}

TEST_CASE("A stream's encoder is named as software or by its hardware's API",
          "[app][destinations]")
{
    seventhslide::test::ensure_qt_application();
    CHECK(stream_encoder_text(QStringLiteral("libx264")) == QStringLiteral("software (x264)"));
    CHECK(stream_encoder_text(QStringLiteral("libx265")) == QStringLiteral("software (x265)"));
    CHECK(stream_encoder_text(QStringLiteral("hevc_vaapi")) == QStringLiteral("hardware (VAAPI)"));
    CHECK(stream_encoder_text(QStringLiteral("h264_nvenc")) == QStringLiteral("hardware (NVENC)"));
    CHECK(stream_encoder_text(QStringLiteral("h264_qsv")) == QStringLiteral("hardware (Quick Sync)"));
    CHECK(stream_encoder_text(QStringLiteral("hevc_videotoolbox"))
          == QStringLiteral("hardware (VideoToolbox)"));
    CHECK(stream_encoder_text(QStringLiteral("h264_amf")) == QStringLiteral("hardware (amf)"));
}

TEST_CASE("Each kind is named without an editor, an unknown one as a display",
          "[app][destinations]")
{
    seventhslide::test::ensure_qt_application();
    const QVariantList kinds = DestinationText::kinds();
    REQUIRE(kinds.size() == static_cast<qsizetype>(seventhslide::app::k_destination_menu_kinds.size()));
    for (qsizetype i = 0; i < kinds.size(); ++i) {
        const auto kind = seventhslide::app::k_destination_menu_kinds.at(static_cast<std::size_t>(i));
        CHECK(kinds.at(i).toMap() == destination_kind_row(kind));
    }
    CHECK(DestinationText::kind(QStringLiteral("ndi")) == destination_kind_row(DestinationKind::Ndi));
    CHECK(DestinationText::kind(QStringLiteral("smoke-signal"))
          == destination_kind_row(DestinationKind::Display));
}
