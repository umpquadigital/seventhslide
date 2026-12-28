#include "show_bound_item.hpp"

#include "show_console.hpp"

namespace seventhslide::app {

ShowConsole* ShowBoundItem::show() const
{
    return link_.get();
}

void ShowBoundItem::setShow(ShowConsole* show)
{
    if (!link_.reset(show)) {
        return;
    }
    if (show != nullptr) {
        keep(connect(show, &QObject::destroyed, this, [this] { setShow(nullptr); }));
        connect_show(*show);
    }
    emit showChanged();
    show_changed();
}

}  // namespace seventhslide::app
