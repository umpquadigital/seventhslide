#pragma once

// How the Library panel's tabs are laid out on this computer: the tab
// showing, the tabs' order, those hidden and how many the strip shows at
// once. Kept per computer, like the Audio Mixer's tab: it is how this
// operator works at this screen, not part of the library. QML reads it as
// ``session.libraryTabLayout``.

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>
#include <QStringList>

namespace seventhslide::app {

class LibraryTabLayout : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    /// The tab showing (its id: ``songs``, ``browser``, ...).
    Q_PROPERTY(QString shownTab READ shownTab WRITE setShownTab NOTIFY shownTabChanged)
    /// The tabs as Settings arranged them (their ids). See LibraryTabs.js
    /// for what is made of ids that are missing or no longer exist.
    Q_PROPERTY(QStringList tabOrder READ tabOrder WRITE setTabOrder NOTIFY tabLayoutChanged)
    Q_PROPERTY(QStringList hiddenTabs READ hiddenTabs WRITE setHiddenTabs NOTIFY tabLayoutChanged)
    /// The most tabs its strip shows at once; a narrow panel shows fewer.
    Q_PROPERTY(int tabsShown READ tabsShown WRITE setTabsShown NOTIFY tabLayoutChanged)

public:
    /// Read from this computer's settings.
    explicit LibraryTabLayout(QObject* parent = nullptr);

    [[nodiscard]] QString shownTab() const { return shown_tab_; }
    void setShownTab(const QString& tab);
    [[nodiscard]] QStringList tabOrder() const { return tab_order_; }
    void setTabOrder(const QStringList& order);
    [[nodiscard]] QStringList hiddenTabs() const { return hidden_tabs_; }
    void setHiddenTabs(const QStringList& hidden);
    [[nodiscard]] int tabsShown() const noexcept { return tabs_shown_; }
    void setTabsShown(int count);

signals:
    void shownTabChanged();
    void tabLayoutChanged();

private:
    QString shown_tab_;
    QStringList tab_order_;
    QStringList hidden_tabs_;
    int tabs_shown_;
};

} // namespace seventhslide::app
