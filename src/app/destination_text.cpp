#include "destination_text.hpp"

#include "destination_rows.hpp"

#include <seventhslide/render/destination.hpp>

namespace seventhslide::app {

QVariantList DestinationText::kinds()
{
    QVariantList out;
    for (const render::DestinationKind kind : k_destination_menu_kinds) {
        out.push_back(destination_kind_row(kind));
    }
    return out;
}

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
