#pragma once

// The payload a library tab adds to a rundown, and one library item added with
// it: given to RundownController::addPayload, at ``at`` (-1: the end).

#include "rundown_controller.hpp"

#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QtTypes>

namespace seventhslide::test::rundown_adds {

/// A payload of ``kind``, ``values`` under ``key``.
inline QVariantMap payload_of(const char* kind, const char* key, const QVariantList& values)
{
    return {{QStringLiteral("kind"), QString::fromUtf8(kind)}, {QString::fromUtf8(key), values}};
}

/// Add a payload of ``kind`` naming ``value`` under ``key``.
inline bool add_one(app::RundownController& rundown,
                    const char* kind,
                    const char* key,
                    const QVariant& value,
                    int at)
{
    return rundown.addPayload(payload_of(kind, key, {value}), at);
}

inline bool add_song(app::RundownController& rundown, qint64 song_id, int at = -1)
{
    return add_one(rundown, "songs", "songIds", song_id, at);
}

/// Verses ``verse_start``-``verse_end`` of the chapter chosen in the Bibles
/// tab's browse selection.
inline bool add_passage(app::RundownController& rundown, int verse_start, int verse_end, int at = -1)
{
    return rundown.addPayload({{QStringLiteral("kind"), QStringLiteral("bible")},
                               {QStringLiteral("verseStart"), verse_start},
                               {QStringLiteral("verseEnd"), verse_end}},
                              at);
}

inline bool add_image(app::RundownController& rundown, const QString& filename, int at = -1)
{
    return add_one(rundown, "image", "filenames", filename, at);
}

inline bool add_image_folder(app::RundownController& rundown, qint64 folder_id, int at = -1)
{
    return add_one(rundown, "image_folder", "folderIds", folder_id, at);
}

inline bool add_video(app::RundownController& rundown, const QString& filename, int at = -1)
{
    return add_one(rundown, "video", "filenames", filename, at);
}

inline bool add_video_folder(app::RundownController& rundown, qint64 folder_id, int at = -1)
{
    return add_one(rundown, "video_folder", "folderIds", folder_id, at);
}

inline bool add_audio(app::RundownController& rundown, const QString& filename, int at = -1)
{
    return add_one(rundown, "audio", "filenames", filename, at);
}

inline bool add_audio_folder(app::RundownController& rundown, qint64 folder_id, int at = -1)
{
    return add_one(rundown, "audio_folder", "folderIds", folder_id, at);
}

inline bool add_freeform(app::RundownController& rundown, qint64 freeform_id, int at = -1)
{
    return rundown.addPayload({{QStringLiteral("kind"), QStringLiteral("freeform")},
                               {QStringLiteral("freeformId"), freeform_id}},
                              at);
}

inline bool add_freeform_folder(app::RundownController& rundown, qint64 folder_id, int at = -1)
{
    return add_one(rundown, "freeform_folder", "folderIds", folder_id, at);
}

inline bool add_web_page(app::RundownController& rundown, qint64 page_id, int at = -1)
{
    return add_one(rundown, "web", "pageIds", page_id, at);
}

inline bool add_web_folder(app::RundownController& rundown, qint64 folder_id, int at = -1)
{
    return add_one(rundown, "web_folder", "folderIds", folder_id, at);
}

/// Live source ``name`` of ``kind``; a stream's ``name`` is its address.
inline bool add_live_source(app::RundownController& rundown,
                            const QString& kind,
                            const QString& name,
                            int at = -1)
{
    return add_one(rundown, "live", "sources",
                   QVariantMap{{QStringLiteral("kind"), kind}, {QStringLiteral("name"), name}}, at);
}

}  // namespace seventhslide::test::rundown_adds
