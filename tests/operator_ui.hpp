#pragma once

// The operator window as main() builds it, for tests: Main.qml from the
// SeventhSlide module with a session and a remote controller handed over.

#include "dock_layout.hpp"
#include "image_providers.hpp"
#include "remote_controller.hpp"
#include "sync_controller.hpp"
#include "facade_all.hpp"
#include "test_qml.hpp"
#include "ui_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSettings>
#include <QString>
#include <QVariant>

#include <exception>
#include <source_location>
#include <string>

namespace seventhslide::test {

// Main.qml with the context main() gives it. The remote stays off: a fresh
// library has it disabled. A test fails for anything QML warned of while its
// window was there, unless it asked for the warnings to judge them itself.
class OperatorUi {
public:
    /// With the image providers main() adds, so every image the window asks
    /// for resolves (the ones reading live state wait on this thread, which
    /// the tests' event loops serve).
    /// ``library_tab`` is the Library tab remembered from before (its id).
    /// ``sync``, when given, is the window's (main() makes one; most tests
    /// run without).
    explicit OperatorUi(app::SessionFacade& facade,
                        const QString& library_tab = QStringLiteral("songs"),
                        app::SyncController* sync = nullptr)
        : remote_(facade)
    {
        // Each window starts from the default layout: one test moving a
        // panel must not move it for the next (QSettings outlives a test).
        QSettings().remove(QString::fromLatin1(app::DockLayout::k_settings_key.data()));
        // And the Audio Mixer on its first tab, which is kept the same way.
        facade.library_show().mixer()->setShownTab(QStringLiteral("stacks"));
        // And the Library on Songs, unless the test says otherwise.
        facade.operatorLayout()->setShownTab(library_tab);
        // And the Controller's gallery at its usual size.
        facade.operatorLayout()->setGalleryColumns(0);
        app::add_image_providers(scene_.engine(), facade);
        QObject::connect(&scene_.engine(), &QQmlEngine::warnings,
                         [this](const QList<QQmlError>& errors) {
                             for (const QQmlError& e : errors) {
                                 warnings_ += e.toString().toStdString() + '\n';
                             }
                         });
        window_ = qobject_cast<QQuickWindow*>(scene_.create_from_module(
            "SeventhSlide", "Main",
            {{QStringLiteral("session"), QVariant::fromValue(&facade)},
             {QStringLiteral("remote"), QVariant::fromValue(&remote_)},
             {QStringLiteral("sync"), QVariant::fromValue(sync)}}));
        REQUIRE(window_ != nullptr);
    }

    OperatorUi(const OperatorUi&) = delete;
    OperatorUi& operator=(const OperatorUi&) = delete;

    /// Check that QML warned of nothing. Not while an exception ends the test:
    /// a CHECK throws when the run stops at its first failure, and a second
    /// exception ends the program.
    ~OperatorUi() noexcept(false)
    {
        if (!judged_ && std::uncaught_exceptions() == exceptions_) {
            INFO(warnings_);
            CHECK(warnings_.empty());
        }
    }

    [[nodiscard]] QQuickWindow* window() const { return window_; }

    /// What QML has warned of so far. A test that asks judges it itself.
    [[nodiscard]] const std::string& warnings() const
    {
        judged_ = true;
        return warnings_;
    }

    /// The window's dock layout (where its panels sit).
    [[nodiscard]] app::DockLayout* dock_layout() const
    {
        return need(window_->findChild<app::DockLayout*>());
    }

    // The first instance of a QML-defined component, by its file name. One
    // made only when first asked for (a LazyLoader named for it) is made now,
    // as opening it would. Nothing else is made: what is inside a window not
    // made yet is there once the test opens that window, as the app does.
    // Fails the test when there is none.
    [[nodiscard]] QObject* find_component(
        const char* name, std::source_location at = std::source_location::current()) const
    {
        QObject* found = component_under(window(), name);
        INFO("component " << name << ", asked for at " << at.file_name() << ':' << at.line());
        REQUIRE(found != nullptr);
        return found;
    }

    // The same under ``root``; null when there is none.
    static QObject* component_under(QObject* root, const char* name)
    {
        if (QObject* found = qml_object(root, name)) {
            return found;
        }
        for (QObject* o : root->findChildren<QObject*>(QString::fromLatin1(name))) {
            if (QString::fromLatin1(o->metaObject()->className()).startsWith(
                    QStringLiteral("LazyLoader_QMLTYPE_"))) {
                QObject* made = nullptr;
                QMetaObject::invokeMethod(o, "load", Q_RETURN_ARG(QObject*, made));
                return made;
            }
        }
        return nullptr;
    }

    // The output editor, opened on output ``name`` of the show shown, at
    // ``tab``.
    QObject* open_output(const QString& name, const QString& tab) const
    {
        QObject* dialog = find_component("OutputEditDialog");
        call(dialog, "openFor", window()->property("show"), name, tab);
        return dialog;
    }

    /// The song editor: its window and the state its panels share.
    struct SongEditor {
        QObject* dialog;
        QObject* state;
    };

    // The song editor, opened on the library's song ``id``.
    [[nodiscard]] SongEditor open_song(qint64 id) const
    {
        QObject* dialog = find_component("SongEditDialog");
        call(dialog, "openLibrary", id);
        QObject* state = need_qml_object(dialog, "SongEditState");
        return {dialog, state};
    }

    // The Library panel, showing its tab ``tab`` (an index into its ``tabs``) and
    // laid out.
    QObject* open_library_tab(int tab) const
    {
        QObject* panel = find_component("LibraryPanel");
        REQUIRE(panel->setProperty("tabIndex", tab));
        laid_out(window());
        return panel;
    }

    // Settings, opened at its page ``page`` and laid out.
    QQuickItem* open_settings(const char* page) const
    {
        auto* settings = need(qobject_cast<QQuickItem*>(find_component("AppSettingsDialog")));
        call(settings, "openPage", QString::fromLatin1(page));
        laid_out(window());
        return settings;
    }

    // The first instance of a QML-defined component made so far.
    [[nodiscard]] QObject* built_component(const char* name) const
    {
        return qml_object(window(), name);
    }

private:
    // Created before the engine so they outlive it: the remote as in main(),
    // and the warning log the engine writes to.
    seventhslide::app::RemoteController remote_;
    std::string warnings_;
    seventhslide::test::QmlScene scene_;
    QQuickWindow* window_ = nullptr;
    // Whether the test asked for the warnings, and the exceptions on their way
    // when the window was made.
    mutable bool judged_ = false;
    int exceptions_ = std::uncaught_exceptions();
};

/// The DockPanel of ``ui``'s window holding panel ``id``. The test fails when
/// there is none.
inline QQuickItem* dock_panel(const OperatorUi& ui, const QString& id)
{
    for (QQuickItem* item : ui.window()->findChildren<QQuickItem*>()) {
        if (is_qml_type(item, "DockPanel") && item->property("dockId").toString() == id) {
            return item;
        }
    }
    FAIL("no panel " << id.toStdString());
    return nullptr;
}

}  // namespace seventhslide::test
