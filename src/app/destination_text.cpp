#include "destination_text.hpp"

#include "destination_rows.hpp"

#include <seventhslide/render/destination.hpp>

namespace seventhslide::app {

QVariantMap DestinationText::kind(const QString& type)
{
    return destination_kind_row(
        render::destination_kind_from_name(type).value_or(render::DestinationKind::Display));
}

QVariantList DestinationText::soundChannels(int device_channels)
{
    return sound_channel_rows(device_channels);
}

} // namespace seventhslide::app
