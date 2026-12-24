#pragma once

// Least-recently-used cache of decoded images for QQuickImageProvider
// subclasses. Providers are called from QML loader threads, hence the lock.

#include <QCache>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QString>

namespace seventhslide::app {

class ImageLruCache {
public:
    /// Holds up to ``capacity`` images, whatever their size.
    explicit ImageLruCache(int capacity) : images_(capacity) {}

    /// The cached image for ``key``, or a null image. A hit becomes most recent.
    [[nodiscard]] QImage get(const QString& key)
    {
        QMutexLocker lock(&mutex_);
        const QImage* image = images_.object(key);
        return image != nullptr ? *image : QImage();
    }

    /// Store ``image`` under ``key`` (null images are ignored), evicting the
    /// least recently used entries beyond capacity.
    void put(const QString& key, const QImage& image)
    {
        if (image.isNull()) {
            return;
        }
        QMutexLocker lock(&mutex_);
        images_.insert(key, new QImage(image));
    }

    /// Bumped by every ``clear``: an image made before a clear is stale.
    [[nodiscard]] int generation()
    {
        QMutexLocker lock(&mutex_);
        return generation_;
    }

    /// ``put``, unless the cache was cleared since ``generation``. A render
    /// started before a clear (another library opened, a theme changed) must
    /// not come back under a key that now means something else.
    void put_if_current(const QString& key, const QImage& image, int generation)
    {
        if (image.isNull()) {
            return;
        }
        QMutexLocker lock(&mutex_);
        if (generation != generation_) {
            return;
        }
        images_.insert(key, new QImage(image));
    }

    void clear()
    {
        QMutexLocker lock(&mutex_);
        images_.clear();
        ++generation_;
    }

private:
    int generation_ = 0;
    QMutex mutex_;
    QCache<QString, QImage> images_;
};

} // namespace seventhslide::app
