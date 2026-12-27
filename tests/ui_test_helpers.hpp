#pragma once

// Finding things in a running QML scene and driving them with the mouse, the
// way an operator does. For the UI tests.

#include "test_wait.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QByteArray>
#include <QCoreApplication>
#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QVariant>
#include <QVariantMap>
#include <QWheelEvent>
#include <QtQuickTest/quicktest.h>

#include <algorithm>
#include <functional>
#include <source_location>

namespace seventhslide::test {

/// A QML-defined object (not only an item) under ``parent``, by its type name.
inline QObject* qml_object(QObject* parent, const char* type)
{
    const QByteArray prefix = QByteArray(type) + "_QMLTYPE_";
    for (QObject* o : parent->findChildren<QObject*>()) {
        if (QByteArray(o->metaObject()->className()).startsWith(prefix)) {
            return o;
        }
    }
    return nullptr;
}

/// The same, for one that must be there: fails the test when there is none.
inline QObject* need_qml_object(QObject* parent, const char* type,
                                std::source_location at = std::source_location::current())
{
    QObject* found = qml_object(parent, type);
    INFO(type << ", asked for at " << at.file_name() << ':' << at.line());
    REQUIRE(found != nullptr);
    return found;
}

/// ``found``, a look-up's answer that must be there: the test fails when it is
/// null, and names the line that asked.
template <class T>
[[nodiscard]] T* need(T* found, std::source_location at = std::source_location::current())
{
    INFO("not found, asked for at " << at.file_name() << ':' << at.line());
    REQUIRE(found != nullptr);
    return found;
}

/// A date as typed in DateParts' three fields (``parts``).
inline QVariantMap date_parts(const char* day, const char* month, const char* year)
{
    return {{QStringLiteral("D"), QString::fromLatin1(day)},
            {QStringLiteral("M"), QString::fromLatin1(month)},
            {QStringLiteral("Y"), QString::fromLatin1(year)}};
}

/// The name of a method, and the line that gives it (a name turns into one by
/// itself, so ``call`` knows who called it).
struct MethodName {
    MethodName(const char* called, std::source_location from = std::source_location::current())
        : name(called), at(from)
    {
    }

    const char* name;
    std::source_location at;
};

/// ``object.method(args...)``, a function written in QML, as QML calls it. The
/// test fails when there is none. (A signal, a C++ method and a QML function with
/// a return type give no QVariant: they are called with invokeMethod.)
template <class... Args>
QVariant call(QObject* object, const MethodName& method, const Args&... args)
{
    QVariant out;
    INFO(method.name << ", called at " << method.at.file_name() << ':' << method.at.line());
    REQUIRE(QMetaObject::invokeMethod(object, method.name, Q_RETURN_ARG(QVariant, out),
                                      Q_ARG(QVariant, QVariant(args))...));
    return out;
}

/// The dialog of a QML type that is open under ``root``; none when none is.
inline QObject* open_dialog(QObject* root, const char* type)
{
    const QByteArray prefix = QByteArray(type) + "_QMLTYPE_";
    for (QObject* o : root->findChildren<QObject*>()) {
        if (QByteArray(o->metaObject()->className()).startsWith(prefix) && o->property("open").toBool()) {
            return o;
        }
    }
    return nullptr;
}

/// Every visible item under ``root`` whose class inherits ``type``, walking
/// the visual tree (delegates are visual children, not QObject children).
inline QList<QQuickItem*> visible_items_of(QQuickItem* root, const char* type)
{
    QList<QQuickItem*> out;
    for (QQuickItem* item : root->childItems()) {
        if (!item->isVisible()) {
            continue;
        }
        if (item->inherits(type)) {
            out.push_back(item);
        }
        out += visible_items_of(item, type);
    }
    return out;
}

/// The first item on screen under ``root`` showing ``text``, found the way a
/// user finds a row; null when there is none.
inline QQuickItem* visible_text_under(QQuickItem* root, const QString& text)
{
    for (QQuickItem* item : visible_items_of(root, "QQuickItem")) {
        if (item->property("text").toString() == text && item->width() > 0) {
            return item;
        }
    }
    return nullptr;
}

/// ``visible_text_under``, waited for. The test fails when it does not come,
/// and names the line that asked.
inline QQuickItem* wait_for_text(QQuickItem* root, const QString& text,
                                 std::source_location at = std::source_location::current())
{
    QQuickItem* found = nullptr;
    (void)wait_until([&] { return (found = visible_text_under(root, text)) != nullptr; });
    return need(found, at);
}

/// The visible texts under ``root`` that hold a "<b>", each checked to show it
/// as written rather than read it as markup.
inline QStringList marks_as_written(QQuickItem* root)
{
    QStringList out;
    for (const QQuickItem* words : visible_items_of(root, "QQuickText")) {
        const QString text = words->property("text").toString();
        if (text.contains(QStringLiteral("<b>"))) {
            INFO(text.toStdString());
            CHECK(words->property("textFormat").toInt() == Qt::PlainText);
            out << text;
        }
    }
    return out;
}

/// Every visible item under ``root`` whose QML type is ``type`` (a type
/// declared in QML, which ``inherits`` cannot name), walking the visual tree.
inline QList<QQuickItem*> visible_qml_items_of(QQuickItem* root, const char* type)
{
    const QByteArray prefix = QByteArray(type) + "_QMLTYPE_";
    auto items = visible_items_of(root, "QQuickItem");
    items.removeIf([&](const QQuickItem* item) {
        return !QByteArray(item->metaObject()->className()).startsWith(prefix);
    });
    return items;
}

/// The first control of QML type ``type`` on the row of ``panel`` labelled
/// ``label``: the nearest item round the label that has one.
inline QQuickItem* control_on_row(QQuickItem* panel, const char* label, const char* type)
{
    QQuickItem* row = visible_text_under(panel, QString::fromLatin1(label));
    while (row != nullptr && visible_qml_items_of(row, type).isEmpty()) {
        row = row->parentItem();
    }
    INFO(type << " on the row " << label);
    REQUIRE(row != nullptr);
    return visible_qml_items_of(row, type).front();
}

/// Whether ``object``'s QML type is ``type`` or one built on it (a
/// RibbonButton is an AppButton).
inline bool is_qml_type(const QObject* object, const char* type)
{
    const QByteArray prefix = QByteArray(type) + "_QMLTYPE_";
    for (const QMetaObject* m = object->metaObject(); m != nullptr; m = m->superClass()) {
        if (QByteArray(m->className()).startsWith(prefix)) {
            return true;
        }
    }
    return false;
}

/// The MediaBrowser under ``root`` whose ``is_kind`` flag (isImage, isAudio,
/// isFreeform...) is set. The test fails when there is none.
inline QObject* browser_of(QObject* root, const char* is_kind)
{
    QObject* found = nullptr;
    for (QObject* o : root->findChildren<QObject*>()) {
        if (is_qml_type(o, "MediaBrowser") && o->property(is_kind).toBool()) {
            found = o;
            break;
        }
    }
    INFO("media browser " << is_kind);
    REQUIRE(found != nullptr);
    return found;
}

/// The first dialog under ``root`` titled ``title`` (an object that has both a
/// title and an ``open``), shown or not; null when there is none.
inline QObject* dialog_titled(QObject* root, const QString& title)
{
    for (QObject* o : root->findChildren<QObject*>()) {
        if (o->property("title").toString() == title && o->property("open").isValid()) {
            return o;
        }
    }
    return nullptr;
}

/// The item of ``window`` whose objectName is ``name``. The test fails when
/// there is none.
inline QQuickItem* item(QQuickWindow* window, const char* name)
{
    auto* found = window->findChild<QQuickItem*>(QString::fromLatin1(name));
    INFO(name);
    REQUIRE(found != nullptr);
    return found;
}

/// The Controller's well of what is live (its Program's), under ``root``
/// (the window): what a test of the live page, video or source looks in, as
/// a stack with Preview on has a second well beside it. The test fails when
/// there is none.
inline QQuickItem* program_well(QObject* root,
                                std::source_location at = std::source_location::current())
{
    auto* well = root->findChild<QQuickItem*>(QStringLiteral("programWell"));
    INFO("the Controller's live well, asked for at " << at.file_name() << ':' << at.line());
    REQUIRE(well != nullptr);
    return well;
}

/// The visible item under ``root`` whose objectName is ``name``; null when
/// there is none.
inline QQuickItem* visible_named(QQuickItem* root, const QString& name)
{
    for (QQuickItem* item : visible_items_of(root, "QQuickItem")) {
        if (item->objectName() == name) {
            return item;
        }
    }
    return nullptr;
}

/// The visible button (an AppButton, or a type built on it) under ``root``
/// whose objectName is ``name``; null when there is none.
inline QQuickItem* visible_button_under(QQuickItem* root, const QString& name)
{
    for (QQuickItem* item : visible_items_of(root, "QQuickItem")) {
        if (is_qml_type(item, "AppButton") && item->objectName() == name) {
            return item;
        }
    }
    return nullptr;
}

/// The first visible text input under ``root``: what a field is typed in. The
/// test fails when there is none.
inline QQuickItem* text_input_in(QObject* root,
                                 std::source_location at = std::source_location::current())
{
    for (QQuickItem* item : root->findChildren<QQuickItem*>()) {
        if (item->inherits("QQuickTextInput") && item->isVisible()) {
            return item;
        }
    }
    FAIL("no visible text input, asked for at " << at.file_name() << ':' << at.line());
    return nullptr;
}

/// The visible view (ListView, GridView or Repeater) under ``root`` that
/// shows ``model``; null when none does.
inline QQuickItem* shown_view_of(QObject* root, const QObject* model)
{
    for (QQuickItem* item : root->findChildren<QQuickItem*>()) {
        const bool view = item->inherits("QQuickItemView") || item->inherits("QQuickRepeater");
        if (view && item->isVisible() && item->property("model").value<QObject*>() == model) {
            return item;
        }
    }
    return nullptr;
}

/// ``shown_view_of``, for a view that has to be there: the test fails when
/// there is none.
inline QQuickItem* list_view_of(QObject* root, const QObject* model,
                                std::source_location at = std::source_location::current())
{
    QQuickItem* view = shown_view_of(root, model);
    INFO("a view that shows the model, asked for at " << at.file_name() << ':' << at.line());
    REQUIRE(view != nullptr);
    return view;
}

/// Wait until ``window`` has laid out what changed. A Column, a Row or a
/// Layout places its items on the window's next frame, not as they change:
/// until then an item just shown stands where it last was, perhaps over
/// another, and a click sent there reaches the wrong one. On a busy
/// computer that frame can come well after a short wait. Only what is set
/// to be laid out is waited for: not what a Timer, a Qt.callLater or a
/// queued signal is yet to change.
inline void laid_out(const QQuickWindow* window)
{
    if (window != nullptr && !QQuickTest::qWaitForPolish(window, 2000)) {
        WARN("the window still had items to lay out after 2 s: what is read of it may be stale");
    }
}

/// Row ``index`` of ``view`` if the view has made it, else null. The window is
/// not laid out first: that may make the row.
inline QQuickItem* made_row(QQuickItem* view, int index)
{
    QQuickItem* item = nullptr;
    const char* method = view->inherits("QQuickRepeater") ? "itemAt" : "itemAtIndex";
    REQUIRE(QMetaObject::invokeMethod(view, method, Q_RETURN_ARG(QQuickItem*, item),
                                      Q_ARG(int, index)));
    return item;
}

/// Row ``index`` of ``view`` (from list_view_of), once its window is laid
/// out: a view makes, moves and lets go of its rows as it lays out, so a row
/// looked up before that may be gone after.
inline QQuickItem* row_of(QQuickItem* view, int index)
{
    laid_out(view->window());
    QQuickItem* item = made_row(view, index);
    INFO("row " << index);
    REQUIRE(item != nullptr);
    return item;
}

/// The point of ``item`` that ``where`` gives for its size, in its window's
/// scene, once the window is laid out: the size is read after the layout.
/// An item a view can let go of (a row) is looked up after the layout, with
/// row_of, or it may be gone by the time this reads it.
inline QPoint point_in(QQuickItem* item, const std::function<QPointF(QSizeF)>& where)
{
    const QPointer<QQuickItem> alive(item);
    laid_out(item->window());
    INFO("an item went away as its window was laid out: look it up after the change, with row_of");
    REQUIRE(alive != nullptr);
    return item->mapToScene(where(item->size())).toPoint();
}

/// Point ``local`` of ``item`` in its window's scene, once the window is laid
/// out (as point_in for a point by the item's size).
inline QPoint point_in(QQuickItem* item, QPointF local)
{
    return point_in(item, [local](QSizeF) { return local; });
}

/// The middle of ``item`` in its window's scene, once the window is laid out.
inline QPoint centre_of(QQuickItem* item)
{
    return point_in(item, [](QSizeF size) { return QPointF(size.width() / 2, size.height() / 2); });
}

/// ``item`` scrolled into view in the page or list it is in (the nearest
/// Flickable round it), as a user scrolls to what they mean to click: an
/// item past a page's edge is still visible, but a click there lands on
/// whatever is drawn over it. ``room`` is left above it, as far as the
/// page goes.
inline QQuickItem* scrolled_to(QQuickItem* item, qreal room = 40.0)
{
    laid_out(item->window());
    for (QQuickItem* page = item->parentItem(); page != nullptr; page = page->parentItem()) {
        if (!page->inherits("QQuickFlickable")) {
            continue;
        }
        auto* content = page->property("contentItem").value<QQuickItem*>();
        REQUIRE(content != nullptr);
        const qreal top = item->mapToItem(content, QPointF(0, 0)).y();
        const qreal most = std::max(0.0, page->property("contentHeight").toReal() - page->height());
        REQUIRE(page->setProperty("contentY", std::clamp(top - room, 0.0, most)));
        laid_out(item->window());
        break;
    }
    return item;
}

/// Whether ``at``, a point in ``item``'s window, is inside the visible part of
/// the page or list ``item`` is in (the nearest Flickable round it), or of the
/// window when it is in none: where a click on it lands on it, not on what is
/// drawn past the page's edge.
inline bool in_view(QQuickItem* item, QPoint at)
{
    for (QQuickItem* page = item->parentItem(); page != nullptr; page = page->parentItem()) {
        if (page->inherits("QQuickFlickable")) {
            const QRectF shown = page->mapRectToScene(QRectF(0, 0, page->width(), page->height()));
            return shown.contains(QPointF(at));
        }
    }
    return QRect(QPoint(), item->window()->size()).contains(at);
}

/// Make ``window`` the active one, which gets the keys. The test fails when it
/// does not become so.
inline void activate(QWindow* window, std::source_location at = std::source_location::current())
{
    window->requestActivate();
    INFO("a window to be active, asked for at " << at.file_name() << ':' << at.line());
    REQUIRE(QTest::qWaitForWindowActive(window));
}

/// Click ``button`` at ``at`` with ``modifiers`` held. The window is not laid
/// out first: ``at`` was read off the window as it stood (point_in and
/// centre_of lay it out before they read), and the click lands on what stood
/// there.
inline void click(QQuickWindow* window, QPoint at, Qt::KeyboardModifiers modifiers = {},
                  Qt::MouseButton button = Qt::LeftButton)
{
    QTest::mouseClick(window, button, modifiers, at);
    QTest::qWait(10);
}

/// Work the menu that ``control`` opens as an operator may, ``is_open`` saying
/// whether it shows: a click on ``control`` opens it and the next closes it;
/// Space, Return and Enter open it, Down goes to its first row, and Escape
/// closes it and gives the keys to ``after``: ``control``, unless given.
inline void works_its_menu(QQuickWindow* window, QQuickItem* control,
                           const std::function<bool()>& is_open, QQuickItem* after = nullptr,
                           std::source_location at = std::source_location::current())
{
    INFO("asked for at " << at.file_name() << ':' << at.line());
    REQUIRE(control != nullptr);
    for (const bool open : {true, false, true}) {
        const QPoint middle = centre_of(control);
        for (const QQuickItem* row : visible_qml_items_of(window->contentItem(), "MenuItemRow")) {
            INFO("the menu covers its control: the window is too low for this");
            REQUIRE_FALSE(row->contains(row->mapFromScene(middle)));
        }
        click(window, middle);
        CHECK(is_open() == open);
    }
    QTest::keyClick(window, Qt::Key_Escape);
    CHECK_FALSE(is_open());

    for (const auto key : {Qt::Key_Space, Qt::Key_Return, Qt::Key_Enter}) {
        INFO("key " << key);
        control->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(window, key);
        CHECK(is_open());
        QTest::keyClick(window, Qt::Key_Down);
        const QQuickItem* const at_row = window->activeFocusItem();
        REQUIRE(at_row != nullptr);
        CHECK(is_qml_type(at_row, "MenuItemRow"));
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK_FALSE(is_open());
        CHECK((after != nullptr ? after : control)->hasActiveFocus());
    }
}

/// Type ``text`` (Latin-1) into what has ``window``'s focus, a key a character,
/// none with Shift held.
inline void type_text(QWindow* window, const QString& text)
{
    for (const QChar c : text) {
        QTest::keyClick(window, c.toLatin1());
    }
}

/// Replace what ``field`` (a DialogField or a NumberField) holds with ``text``,
/// typed, and stay in it.
inline void type_over(QQuickItem* field, const QString& text,
                      std::source_location at = std::source_location::current())
{
    QQuickWindow* window = need(field, at)->window();
    call(field, "focusInput");
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(window, Qt::Key_Backspace);
    type_text(window, text);
}

/// Roll the wheel over ``at``: 120 is a notch up, -120 one down.
inline void wheel(QQuickWindow* window, QPointF at, int delta,
                  Qt::KeyboardModifiers modifiers = {})
{
    QWheelEvent event(at, window->mapToGlobal(at), QPoint(), QPoint(0, delta), Qt::NoButton,
                      modifiers, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(window, &event);
}

/// Move the mouse from ``from`` to ``to`` in steps, as a hand would.
inline void move_in_steps(QWindow* window, QPoint from, QPoint to, int steps = 8)
{
    for (int i = 1; i <= steps; ++i) {
        QTest::mouseMove(window, from + (to - from) * i / steps);
        QTest::qWait(10);
    }
}

/// Press at ``from`` with ``press_modifiers`` held, move to ``to`` in steps
/// as a hand would, release with ``release_modifiers`` held (held from the
/// press, Shift would pick a range of rows instead of dragging one). As with
/// click, both points are read off the window as it stands.
inline void drag_with(QQuickWindow* window, QPoint from, QPoint to,
                      Qt::KeyboardModifiers press_modifiers,
                      Qt::KeyboardModifiers release_modifiers)
{
    QTest::mousePress(window, Qt::LeftButton, press_modifiers, from);
    move_in_steps(window, from, to);
    QTest::mouseRelease(window, Qt::LeftButton, release_modifiers, to);
    QTest::qWait(20);
}

/// Press at ``from``, move to ``to`` in steps, release, with ``modifiers``
/// held throughout.
inline void drag(QQuickWindow* window, QPoint from, QPoint to,
                 Qt::KeyboardModifiers modifiers = {})
{
    drag_with(window, from, to, modifiers, modifiers);
}

}  // namespace seventhslide::test
