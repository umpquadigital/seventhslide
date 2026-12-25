#pragma once

// The object a QML item draws from, held weakly, and the connections the
// item made to follow it: what the session of SessionBoundPaintedItem and
// LiveThumbItem, ShowBoundItem's show and BuildPreviewItem's animations each
// are to their items.
//
// Seam: Qt Core. GUI thread.

#include <QMetaObject>
#include <QObject>
#include <QPointer>

#include <utility>
#include <vector>

namespace seventhslide::app {

template <typename T>
class BoundLink {
public:
    [[nodiscard]] T* get() const { return object_.data(); }
    /// Hold ``next`` (null: none), letting go of every connection kept for
    /// the one before. False, and nothing changes, when it is the one held.
    /// One destroyed while held is still the one held until it is let go,
    /// so the item can let go of it as it goes.
    bool reset(T* next)
    {
        if (held_ == next) {
            return false;
        }
        for (const auto& connection : connections_) {
            QObject::disconnect(connection);
        }
        connections_.clear();
        held_ = next;
        object_ = next;
        return true;
    }
    /// Keep ``connection`` while this object is held.
    void keep(QMetaObject::Connection connection) { connections_.push_back(std::move(connection)); }

private:
    /// Which object is held; object_ says whether it is still there.
    const T* held_ = nullptr;
    QPointer<T> object_;
    std::vector<QMetaObject::Connection> connections_;
};

}  // namespace seventhslide::app
