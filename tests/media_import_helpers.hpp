#pragma once

// Wait for work a controller does off the GUI thread and reports from the
// event loop, by the id of the request that began it; and look for the
// staging names such work writes under.

#include "export_controller.hpp"
#include "media_controller.hpp"
#include "session_facade.hpp"
#include "test_wait.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/media_repository.hpp>
#include <seventhslide/library/library.hpp>

#include <QMetaMethod>
#include <QObject>
#include <QStringList>
#include <QVariantMap>

#include <filesystem>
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

/// What export ``id`` reported, once it is done. The test fails, saying why,
/// when it did not go through.
inline QVariantMap export_ok(app::ExportController& exporter, qint64 id)
{
    const auto result = wait_for_export(exporter, id);
    INFO(result.value(QStringLiteral("errors")).toStringList().join(QStringLiteral("; ")).toStdString());
    REQUIRE(result.value(QStringLiteral("ok")).toBool());
    return result;
}

/// Whether anything in ``kind``'s media folder has a staging name.
[[nodiscard]] inline bool any_staging(const app::SessionFacade& facade, db::MediaKind kind)
{
    const auto dir = facade.media_root() / db::media_subdir(kind);
    if (!std::filesystem::exists(dir)) {
        return false;
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (library::is_staging_name(entry.path().filename().string())) {
            return true;
        }
    }
    return false;
}

}  // namespace seventhslide::test
