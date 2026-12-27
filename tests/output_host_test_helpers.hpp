#pragma once

// Opening outputs in tests the way the output dialog does, and the records a
// host keeps its destinations in.

#include "destination_rows.hpp"
#include <catch2/catch_test_macros.hpp>

#include <seventhslide/render/output_window_host.hpp>

#include <nlohmann/json.hpp>

#include <QString>
#include <QVariant>

namespace seventhslide::test {

/// Key of the first display ``host`` can see.
inline QString first_display_key(const render::OutputWindowHost& host)
{
    const auto displays = seventhslide::app::display_rows(host);
    REQUIRE_FALSE(displays.isEmpty());
    const QString key = displays.front().toMap().value(QStringLiteral("key")).toString();
    REQUIRE_FALSE(key.isEmpty());
    return key;
}

/// A new destination of ``type`` for ``output``, which must be taken: its id.
[[nodiscard]] inline QString added_destination(render::OutputWindowHost& host, const QString& output,
                                               const QString& type)
{
    const QString id = host.add_destination(output, type);
    REQUIRE_FALSE(id.isEmpty());
    return id;
}

/// Show ``output`` on the first display: add a display destination, point it
/// at that screen and enable it. Returns the destination id.
inline QString open_on_first_display(render::OutputWindowHost& host, const QString& output)
{
    const QString id =
        added_destination(host, output, render::destination_kind_name(render::DestinationKind::Display));
    REQUIRE(host.set_destination_target(id, first_display_key(host)));
    REQUIRE(host.set_destination_enabled(id, true));
    REQUIRE(host.is_open(output));
    return id;
}

/// A stored destination record of ``type``: on "out-main" and off, unless
/// ``extra`` says otherwise.
[[nodiscard]] inline nlohmann::json destination_record(const char* id, const char* type,
                                                       const nlohmann::json& extra = nlohmann::json::object())
{
    nlohmann::json record{{"id", id}, {"output", "out-main"}, {"type", type}, {"enabled", false}};
    record.update(extra);
    return record;
}

}  // namespace seventhslide::test
