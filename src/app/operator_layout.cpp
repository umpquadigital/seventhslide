#include "operator_layout.hpp"

#include <QSettings>

#include <algorithm>

namespace seventhslide::app {

namespace {

const QString k_tab_setting = QStringLiteral("library/tab");
const QString k_tab_order_setting = QStringLiteral("library/tabOrder");
const QString k_hidden_tabs_setting = QStringLiteral("library/hiddenTabs");
const QString k_tabs_shown_setting = QStringLiteral("library/tabsShown");
const QString k_gallery_columns_setting = QStringLiteral("controller/galleryColumns");

/// How many tabs the strip shows at once, as stored; unset or nonsense is six.
int normalized_tabs_shown(int count)
{
    return count > 0 ? count : 6;
}

/// A tab's id as stored: trimmed and lower case; unset is ``songs``. Which
/// ids exist is the panel's to know, and it shows Songs for one it has not.
QString normalized_tab(const QString& tab)
{
    const auto id = tab.trimmed().toLower();
    return id.isEmpty() ? QStringLiteral("songs") : id;
}

}  // namespace

OperatorLayout::OperatorLayout(QObject* parent)
    : QObject(parent)
    , shown_tab_(normalized_tab(QSettings().value(k_tab_setting).toString()))
    , tab_order_(QSettings().value(k_tab_order_setting).toStringList())
    , hidden_tabs_(QSettings().value(k_hidden_tabs_setting).toStringList())
    , tabs_shown_(normalized_tabs_shown(QSettings().value(k_tabs_shown_setting).toInt()))
    , gallery_columns_(std::max(0, QSettings().value(k_gallery_columns_setting).toInt()))
{
}

void OperatorLayout::setShownTab(const QString& tab)
{
    const auto next = normalized_tab(tab);
    if (shown_tab_ == next) {
        return;
    }
    shown_tab_ = next;
    QSettings().setValue(k_tab_setting, shown_tab_);
    emit shownTabChanged();
}

void OperatorLayout::setTabOrder(const QStringList& order)
{
    if (tab_order_ == order) {
        return;
    }
    tab_order_ = order;
    QSettings().setValue(k_tab_order_setting, tab_order_);
    emit tabLayoutChanged();
}

void OperatorLayout::setHiddenTabs(const QStringList& hidden)
{
    if (hidden_tabs_ == hidden) {
        return;
    }
    hidden_tabs_ = hidden;
    QSettings().setValue(k_hidden_tabs_setting, hidden_tabs_);
    emit tabLayoutChanged();
}

void OperatorLayout::setTabsShown(int count)
{
    const int next = normalized_tabs_shown(count);
    if (tabs_shown_ == next) {
        return;
    }
    tabs_shown_ = next;
    QSettings().setValue(k_tabs_shown_setting, tabs_shown_);
    emit tabLayoutChanged();
}

void OperatorLayout::setGalleryColumns(int count)
{
    const int next = std::max(0, count);
    if (gallery_columns_ == next) {
        return;
    }
    gallery_columns_ = next;
    QSettings().setValue(k_gallery_columns_setting, gallery_columns_);
    emit galleryColumnsChanged();
}

} // namespace seventhslide::app
