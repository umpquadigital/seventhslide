// The output dialog's destination rows (destination_rows.hpp): how the
// "add destination" menu shows each kind, and how a stream's encoder is
// named.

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
          == QStringList{QStringLiteral("display"), QStringLiteral("window"), QStringLiteral("ndi"),
                         QStringLiteral("srt"), QStringLiteral("bmd"), QStringLiteral("vcam")});

    const QVariantMap srt = destination_kind_row(DestinationKind::Srt);
    CHECK(srt.value(QStringLiteral("type")).toString() == QStringLiteral("srt"));
    CHECK(srt.value(QStringLiteral("label")).toString() == QStringLiteral("SRT"));
    CHECK(srt.value(QStringLiteral("icon")).toString() == QStringLiteral("cast"));
    CHECK(destination_kind_row(DestinationKind::Vcam).value(QStringLiteral("label")).toString()
          == QStringLiteral("Virtual camera"));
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
