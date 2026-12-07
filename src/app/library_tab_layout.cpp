#include "library_tab_layout.hpp"

#include <QSettings>

namespace seventhslide::app {

namespace {

const QString k_tab_setting = QStringLiteral("library/tab");
const QString k_tab_order_setting = QStringLiteral("library/tabOrder");
const QString k_hidden_tabs_setting = QStringLiteral("library/hiddenTabs");
const QString k_tabs_shown_setting = QStringLiteral("library/tabsShown");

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

LibraryTabLayout::LibraryTabLayout(QObject* parent)
    : QObject(parent)
    , shown_tab_(normalized_tab(QSettings().value(k_tab_setting).toString()))
    , tab_order_(QSettings().value(k_tab_order_setting).toStringList())
    , hidden_tabs_(QSettings().value(k_hidden_tabs_setting).toStringList())
    , tabs_shown_(normalized_tabs_shown(QSettings().value(k_tabs_shown_setting).toInt()))
{
}

void LibraryTabLayout::setShownTab(const QString& tab)
{
    const auto next = normalized_tab(tab);
    if (shown_tab_ == next) {
        return;
    }
    shown_tab_ = next;
    QSettings().setValue(k_tab_setting, shown_tab_);
    emit shownTabChanged();
}

void LibraryTabLayout::setTabOrder(const QStringList& order)
{
    if (tab_order_ == order) {
        return;
    }
    tab_order_ = order;
    QSettings().setValue(k_tab_order_setting, tab_order_);
    emit tabLayoutChanged();
}

void LibraryTabLayout::setHiddenTabs(const QStringList& hidden)
{
    if (hidden_tabs_ == hidden) {
        return;
    }
    hidden_tabs_ = hidden;
    QSettings().setValue(k_hidden_tabs_setting, hidden_tabs_);
    emit tabLayoutChanged();
}

void LibraryTabLayout::setTabsShown(int count)
{
    const int next = normalized_tabs_shown(count);
    if (tabs_shown_ == next) {
        return;
    }
    tabs_shown_ = next;
    QSettings().setValue(k_tabs_shown_setting, tabs_shown_);
    emit tabLayoutChanged();
}

} // namespace seventhslide::app
