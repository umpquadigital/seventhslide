#pragma once

// Wait for work a controller does off the GUI thread and reports from the
// event loop, by the id of the request that began it.

#include "export_controller.hpp"
#include "media_controller.hpp"
#include "test_wait.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QMetaMethod>
#include <QObject>
#include <QVariantMap>

#include <optional>

namespace seventhslide::test {

/// Run the event loop until ``signal`` of ``sender`` reports request ``id``, or
/// ``ms`` pass, which fails the test: what it reported. Unless given, ``ms`` is
/// ``wait_until``'s.
template <class Result, class Sender, class Signal>
[[nodiscard]] Result wait_for_reply(Sender& sender, Signal signal, qint64 id, int ms = scaled(20000))
{
    std::optional<Result> got;
    const auto connection = QObject::connect(&sender, signal, [&](qint64 request, const Result& result) {
        if (request == id) {
            got = result;
        }
    });
    (void)wait_until([&] { return got.has_value(); }, ms);
    QObject::disconnect(connection);
    INFO("waited for " << QMetaMethod::fromSignal(signal).name().constData());
    REQUIRE(got.has_value());
    return *got;
}

inline QVariantMap wait_for_import(app::MediaController& media, qint64 id)
{
    return wait_for_reply<QVariantMap>(media, &app::MediaController::importFinished, id, 30000);
}

[[nodiscard]] inline QVariantMap wait_for_export(app::ExportController& exporter, qint64 id)
{
    return wait_for_reply<QVariantMap>(exporter, &app::ExportController::exportFinished, id, 60000);
}

}  // namespace seventhslide::test
