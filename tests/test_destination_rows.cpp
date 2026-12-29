#include <catch2/catch_test_macros.hpp>

#include "destination_rows.hpp"
#include "row_values.hpp"

#include <seventhslide/render/destination.hpp>
#include <seventhslide/render/virtual_camera.hpp>

#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

using seventhslide::app::destination_kind_row;
using seventhslide::app::destination_type_rows;
using seventhslide::app::sound_channel_rows;
using seventhslide::app::stream_encoder_text;
using seventhslide::render::DestinationKind;
using seventhslide::test::values_of;

TEST_CASE("The add-destination menu lists every kind in its order, each with its words",
          "[app][destinations]")
{
    const QVariantList rows = destination_type_rows();
    QStringList types;
    for (const QVariant& v : rows) {
        const QVariantMap row = v.toMap();
        types << row.value(QStringLiteral("type")).toString();
        INFO(types.back().toStdString());
        CHECK_FALSE(row.value(QStringLiteral("label")).toString().isEmpty());
        CHECK_FALSE(row.value(QStringLiteral("icon")).toString().isEmpty());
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
                         QStringLiteral("ndi"), QStringLiteral("syphon"), QStringLiteral("srt"),
                         QStringLiteral("rtmp"), QStringLiteral("record"), QStringLiteral("bmd"),
                         QStringLiteral("vcam")});

    const auto shown = [](DestinationKind kind) {
        const QVariantMap row = destination_kind_row(kind);
        return QStringList{row.value(QStringLiteral("label")).toString(),
                           row.value(QStringLiteral("icon")).toString()};
    };
    CHECK(shown(DestinationKind::Display) == QStringList{"Display", "display"});
    CHECK(shown(DestinationKind::Audio) == QStringList{"Sound device", "audio"});
    CHECK(shown(DestinationKind::Ndi) == QStringList{"NDI", "ndi"});
    CHECK(shown(DestinationKind::Syphon) == QStringList{"Syphon", "export"});
    CHECK(shown(DestinationKind::Srt) == QStringList{"SRT", "cast"});
    CHECK(shown(DestinationKind::Rtmp) == QStringList{"RTMP", "globe"});
    CHECK(shown(DestinationKind::Record) == QStringList{"Recording", "record"});
    CHECK(shown(DestinationKind::Bmd) == QStringList{"Blackmagic", "bmd"});
    CHECK(shown(DestinationKind::Vcam) == QStringList{"Virtual camera", "video"});
}

TEST_CASE("A sound is put on a pair or one channel of as many as its device has", "[app][destinations]")
{
    const auto keys = [](int device_channels) {
        return values_of(sound_channel_rows(device_channels), "key");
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
    const auto pair = sound_channel_rows(4).at(1).toMap();
    CHECK(pair.value(QStringLiteral("first")).toInt() == 2);
    CHECK(pair.value(QStringLiteral("channels")).toInt() == 2);
    CHECK(pair.value(QStringLiteral("label")).toString() == QStringLiteral("Channels 3–4"));
    CHECK(sound_channel_rows(4).at(3).toMap().value(QStringLiteral("label")).toString()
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
    CHECK(stream_encoder_text(QStringLiteral("libx264")) == QStringLiteral("software (x264)"));
    CHECK(stream_encoder_text(QStringLiteral("libx265")) == QStringLiteral("software (x265)"));
    CHECK(stream_encoder_text(QStringLiteral("hevc_vaapi")) == QStringLiteral("hardware (VAAPI)"));
    CHECK(stream_encoder_text(QStringLiteral("h264_nvenc")) == QStringLiteral("hardware (NVENC)"));
    CHECK(stream_encoder_text(QStringLiteral("h264_qsv")) == QStringLiteral("hardware (Quick Sync)"));
    CHECK(stream_encoder_text(QStringLiteral("hevc_videotoolbox"))
          == QStringLiteral("hardware (VideoToolbox)"));
    CHECK(stream_encoder_text(QStringLiteral("h264_amf")) == QStringLiteral("hardware (amf)"));
}
