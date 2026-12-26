#pragma once

// How a display destination finds its screen again, over plain facts about
// the screens, so it can be tested without screens that report a serial.
//
// PRIVATE to src/render - deliberately not under include/. Defined in
// device_catalog.cpp; connected_screen_facts reads QScreen into the facts.

#include <seventhslide/render/destination.hpp>

#include <QHash>
#include <QString>
#include <QVector>

#include <vector>

namespace seventhslide::render {

/// What a screen is, as the matching reads it.
struct ScreenFacts {
    /// Its key now (DeviceCatalog::screen_key).
    QString key;
    /// "serial:SN", or on macOS "display:UUID"; empty for neither.
    QString identity;
    /// Maker and model ("Dell U2720Q"); may be empty.
    QString model;
    /// QScreen::name().
    QString name;
    /// "x,y,w,h".
    QString bounds;
};

/// The key of a screen with ``identity``: the identity alone, or with
/// "@bounds" when ``shared``, as when another connected screen has the same
/// identity (two monitors with one EDID serial).
[[nodiscard]] QString identity_key(const QString& identity, const QString& bounds, bool shared);
/// The identity a ``serial:`` or ``display:`` key names, with or without its
/// "@x,y,w,h"; empty for another key. A serial may hold '@': only four
/// integers after the last one are bounds.
[[nodiscard]] QString key_identity(const QString& key);
/// The "x,y,w,h" an identity key carries; empty when it carries none.
[[nodiscard]] QString key_bounds(const QString& key);

/// The connected screens, in QGuiApplication::screens() order.
[[nodiscard]] std::vector<ScreenFacts> connected_screen_facts();

/// The index in ``screens`` of the screen display destination ``d`` was last
/// on, or -1:
/// 1. the screen whose key is ``d``'s;
/// 2. for an identity key, only screens with that identity, when one is
///    connected: the one at the key's bounds (or ``d.bounds`` for a key
///    without them), else for a key without bounds and no ``d.bounds`` the
///    first, else none. A twin unplugged does not take the other's screen;
/// 3. for a ``model:`` key, the one screen of that model with no serial
///    (moved, as screens were rearranged);
/// 4. the one screen with ``d.label`` for its name;
/// 5. the screen at ``d.bounds``.
[[nodiscard]] int match_screen_index(const Destination& d, const std::vector<ScreenFacts>& screens);

/// A display destination saved with a serial or UUID key that no screen in
/// ``screens`` has (saved before twins were told apart, or a twin since gone)
/// takes the key, bounds and name of the screen with that identity it
/// matches. Only those: one found by its name or place keeps the key it was
/// set to. True when any changed.
bool adopt_identity_keys(QVector<Destination>& dests, const std::vector<ScreenFacts>& screens);

/// A screen's key going from ``was`` to ``now`` names the same monitor: the
/// same serial, UUID, model or name, only where it is or whether a twin is
/// there changed. Not so when the system hands one screen object another
/// monitor.
[[nodiscard]] bool same_monitor(const QString& was, const QString& now);

/// Where a screen's key went.
struct KeyMove {
    QString key;
    QString bounds;
};
/// Point each display destination whose key is one in ``moves`` at the new
/// key and bounds. In one pass, so two screens trading keys trade cleanly.
/// True when any changed.
bool follow_key_moves(QVector<Destination>& dests, const QHash<QString, KeyMove>& moves);

}  // namespace seventhslide::render
