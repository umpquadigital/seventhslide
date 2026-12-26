#include "parallel_image_provider.hpp"

#include <QImage>
#include <QMetaObject>
#include <QObject>
#include <QQuickTextureFactory>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <utility>

namespace seventhslide::app {
namespace {

class Response;

/// What a request and the thread drawing it share: the engine may delete the
/// response while its picture is drawn.
struct Shared {
    std::atomic<bool> canceled{false};
    std::mutex mutex;
    Response* response = nullptr;  ///< null once deleted
    QImage image;
};

class Response final : public QQuickImageResponse {
public:
    explicit Response(std::shared_ptr<Shared> shared) : shared_(std::move(shared))
    {
        shared_->response = this;
    }
    ~Response() override
    {
        const std::lock_guard lock(shared_->mutex);
        shared_->response = nullptr;
    }

    [[nodiscard]] QQuickTextureFactory* textureFactory() const override
    {
        const std::lock_guard lock(shared_->mutex);
        return QQuickTextureFactory::textureFactoryForImage(shared_->image);
    }
    void cancel() override { shared_->canceled = true; }

private:
    const std::shared_ptr<Shared> shared_;
};

/// The picture is drawn, or never will be: tell the response, if it is there.
void finish(Shared& shared, QImage image)
{
    const std::lock_guard lock(shared.mutex);
    shared.image = std::move(image);
    if (auto* response = shared.response; response != nullptr) {
        // Queued to its own thread: Qt has connected to it by then, and one
        // deleted first is not told.
        QMetaObject::invokeMethod(
            response, [response] { emit response->finished(); }, Qt::QueuedConnection);
    }
}

}  // namespace

/// What draws, until it is stopped.
class ParallelImageProvider::Drawer {
public:
    Drawer(FunctionImageProvider::Draw draw, FunctionImageProvider::Placeholder placeholder)
        : provider_(std::move(draw), std::move(placeholder))
    {
    }

    /// The picture ``id`` names; null once stopped. Any thread, several at once.
    [[nodiscard]] QImage draw(const QString& id, const QSize& requested)
    {
        {
            const std::lock_guard lock(mutex_);
            if (stopped_) {
                return {};
            }
            ++drawing_;
        }
        // It keeps an exception to itself, so what follows always runs.
        QSize size;
        QImage image = provider_.requestImage(id, &size, requested);
        {
            const std::lock_guard lock(mutex_);
            --drawing_;
        }
        idle_.notify_all();
        return image;
    }

    /// Draw no more, once what is being drawn is.
    void stop()
    {
        std::unique_lock lock(mutex_);
        stopped_ = true;
        idle_.wait(lock, [this] { return drawing_ == 0; });
    }

private:
    FunctionImageProvider provider_;
    std::mutex mutex_;
    std::condition_variable idle_;
    int drawing_ = 0;
    bool stopped_ = false;
};

ParallelImageProvider::ParallelImageProvider(QThreadPool& pool, FunctionImageProvider::Draw draw,
                                             FunctionImageProvider::Placeholder placeholder)
    : pool_(pool)
    , drawer_(std::make_shared<Drawer>(std::move(draw), std::move(placeholder)))
{
}

ParallelImageProvider::~ParallelImageProvider()
{
    drawer_->stop();
}

void ParallelImageProvider::stop_with(const QObject& engine)
{
    QObject::connect(&engine, &QObject::destroyed, [drawer = drawer_] { drawer->stop(); });
}

QQuickImageResponse* ParallelImageProvider::requestImageResponse(const QString& id,
                                                                 const QSize& requested)
{
    auto shared = std::make_shared<Shared>();
    auto* response = new Response(shared);
    constexpr int ahead = 1;
    pool_.start(
        [drawer = drawer_, shared, id, requested] {
            finish(*shared, shared->canceled ? QImage() : drawer->draw(id, requested));
        },
        ahead);
    return response;
}

}  // namespace seventhslide::app
