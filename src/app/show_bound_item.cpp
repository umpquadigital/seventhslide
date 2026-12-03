#include "show_bound_item.hpp"

#include "show_console.hpp"

namespace seventhslide::app {

ShowBoundItem::ShowBoundItem(QQuickItem* parent)
    : QQuickItem(parent)
{
}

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
        // A show closed first is let go of as if set to none.
        keep(connect(show, &QObject::destroyed, this, [this] { setShow(nullptr); }));
        connect_show(*show);
    }
    emit showChanged();
    show_changed();
}

}  // namespace seventhslide::app
