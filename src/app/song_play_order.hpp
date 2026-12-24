#pragma once

// A song's play order as the song editor edits it: its chips (verse codes, a
// title chip ``T1``, theme changes ``TH1``), the chip picked, the theme
// change whose map is open, and each theme change's map. Each edit keeps the
// picks on the chips they were on. The song editor's state creates one
// (``SongPlayOrder {}``); its map editor, a view, loads ``themeMap()`` on
// ``themeLoaded`` and hands its map back to ``keepThemeMap``. Codes follow
// SongText (isThemeCode, isTitleCode, next_theme_code).

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

class SongPlayOrder : public QObject {
    Q_OBJECT
    QML_ELEMENT

    /// The chips in play order, as typed (``V1``, ``T1``, ``TH1``), but titles
    /// are numbered by their place (parse::number_titles).
    Q_PROPERTY(QStringList chips READ chips WRITE setChips NOTIFY chipsChanged)
    /// The chip picked, or -1.
    Q_PROPERTY(int picked READ picked WRITE setPicked NOTIFY pickedChanged)
    /// The verse the picked chip plays, upper-cased; "" when the pick is a
    /// title, a theme change or nothing. Every chip of that verse shows as
    /// picked, so picking a verse shows each place it plays.
    Q_PROPERTY(QString pickedVerse READ pickedVerse NOTIFY pickedVerseChanged)
    /// Each theme change's map, ``{TH1: {outputId: {...}}}``.
    Q_PROPERTY(QVariantMap maps READ maps WRITE setMaps NOTIFY mapsChanged)
    /// The theme change whose map is open, upper-cased; "" for none.
    Q_PROPERTY(QString themeCode READ themeCode NOTIFY themeChanged)
    /// Where in the order that change was picked (a change can play more than
    /// once), while it is still there; else its first place; -1 for none.
    Q_PROPERTY(int themePlace READ themePlace NOTIFY themePlaceChanged)
    /// A theme change was picked in the order (or added) since a verse or the
    /// title was: the editor shows the theme changes in place of the verses.
    Q_PROPERTY(bool themeOpen READ themeOpen WRITE setThemeOpen NOTIFY themeOpenChanged)
    /// ``themeOpen`` while the order has a theme change.
    Q_PROPERTY(bool showingThemes READ showingThemes NOTIFY showingThemesChanged)
    /// The theme changes in the order: ``[{code, orderIndex}]``, the code
    /// upper-cased.
    Q_PROPERTY(QVariantList themeChips READ themeChips NOTIFY themeChipsChanged)

public:
    using QObject::QObject;

    [[nodiscard]] QStringList chips() const { return chips_; }
    void setChips(QStringList chips);
    [[nodiscard]] int picked() const { return picked_; }
    void setPicked(int picked);
    [[nodiscard]] QString pickedVerse() const;
    [[nodiscard]] QVariantMap maps() const { return maps_; }
    void setMaps(const QVariantMap& maps);
    [[nodiscard]] QString themeCode() const { return theme_code_; }
    [[nodiscard]] int themePlace() const;
    [[nodiscard]] bool themeOpen() const { return theme_open_; }
    void setThemeOpen(bool open);
    [[nodiscard]] bool showingThemes() const;
    [[nodiscard]] QVariantList themeChips() const;

    /// Add ``code`` at the end and pick it there; the verses show.
    Q_INVOKABLE void append(const QString& code);
    /// Add a new theme change at the end, with an empty map, pick it and open
    /// its map; the theme changes show. Returns its code.
    Q_INVOKABLE QString appendTheme();
    /// Pick chip ``index``. A theme change opens its map and the theme changes
    /// show; anything else shows the verses. Returns the verse code the chip
    /// plays, for the editor to show that verse; "" for a title, a theme
    /// change or an ``index`` that is no chip (which picks nothing).
    Q_INVOKABLE QString pick(int index);
    /// Pick the first chip of verse ``code``, which marks every place it
    /// plays; nothing when it is not in the order.
    Q_INVOKABLE void pickVerse(const QString& code);
    /// Put ``code`` before chip ``at``, or at the end when ``at`` is -1 or
    /// past the end. The picks stay on their chips.
    Q_INVOKABLE void insert(const QString& code, int at = -1);
    /// Take chip ``index`` out. The pick there moves to the chip after it (the
    /// last, at the end). A theme change's map goes with its last place in the
    /// order; while it was the one open, the open map moves to another.
    Q_INVOKABLE void remove(int index);
    /// Move chip ``from`` to slot ``insertBefore`` (0..count, as a drop slot
    /// is). The picks move with their chips.
    Q_INVOKABLE void move(int from, int insertBefore);
    /// Open the map of the theme change open before, if the order still has
    /// it, else of its first theme change; none when it has none.
    Q_INVOKABLE void resetTheme();
    /// Show an arrangement: the order ``order`` (as typed) with its first chip
    /// picked, and the maps ``maps`` (as stored), its first theme change's
    /// open. The theme changes keep showing while it has one.
    Q_INVOKABLE void load(const QString& order, const QVariantMap& maps);
    /// The open theme change's map is ``map`` (its editor's).
    Q_INVOKABLE void keepThemeMap(const QVariantMap& map);
    /// ``maps`` with theme change ``code``'s as ``map``; ``maps`` as they are
    /// when ``code`` is no theme change.
    Q_INVOKABLE [[nodiscard]] static QVariantMap mapsWith(const QVariantMap& maps,
                                                          const QString& code,
                                                          const QVariantMap& map);
    /// The open theme change's map; {} for none.
    Q_INVOKABLE [[nodiscard]] QVariantMap themeMap() const;

signals:
    void chipsChanged();
    void pickedChanged();
    void pickedVerseChanged();
    void mapsChanged();
    void themeChanged();
    void themePlaceChanged();
    void themeOpenChanged();
    void showingThemesChanged();
    void themeChipsChanged();
    /// The theme change open changed, or was opened again: its map editor
    /// loads ``themeMap()``.
    void themeLoaded();

private:
    /// Open theme change ``code``'s map ("" or no theme change: none), as
    /// picked at ``index`` in the order; without ``index``, where it was
    /// picked stays as it was.
    void pick_theme(const QString& code);
    void pick_theme(const QString& code, int index);
    void set_theme_index(int index);
    void clear_theme();
    void ensure_theme();
    /// While the theme changes show, the pick is the open change, so the
    /// order and the list agree; with no change left, the verses show again.
    void follow_theme();
    [[nodiscard]] QStringList theme_codes() const;
    [[nodiscard]] bool is_open_theme(const QString& code) const;

    QStringList chips_;
    int picked_ = -1;
    QVariantMap maps_;
    QString theme_code_;
    int theme_index_ = -1;
    bool theme_open_ = false;
};

}  // namespace seventhslide::app
