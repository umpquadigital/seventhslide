#pragma once

// The media kinds as QML names them: ``MediaKind.Image``, ``MediaKind.Video``,
// ``MediaKind.Audio``. MediaController's entry points take one, so a
// misspelled kind is a qmllint error. And the kind of a service row's files.

#include <seventhslide/db/media_kind.hpp>
#include <seventhslide/model/content_kind.hpp>

#include <QObject>
#include <QtQml/qqmlregistration.h>

#include <optional>

namespace seventhslide::app::MediaKindQml {
Q_NAMESPACE
QML_NAMED_ELEMENT(MediaKind)

enum Kind : int {
    Image = int(db::MediaKind::Image),
    Video = int(db::MediaKind::Video),
    Audio = int(db::MediaKind::Audio),
};
Q_ENUM_NS(Kind)

[[nodiscard]] constexpr db::MediaKind to_db(Kind kind) noexcept
{
    return static_cast<db::MediaKind>(kind);
}

} // namespace seventhslide::app::MediaKindQml

namespace seventhslide::app {

/// The media kind a rundown row's files are, or nullopt for a row with none.
[[nodiscard]] inline std::optional<db::MediaKind> kind_of(model::ContentKind kind) noexcept
{
    switch (kind) {
    case model::ContentKind::Image:
        return db::MediaKind::Image;
    case model::ContentKind::Video:
        return db::MediaKind::Video;
    case model::ContentKind::Audio:
        return db::MediaKind::Audio;
    default:
        return std::nullopt;
    }
}

} // namespace seventhslide::app
