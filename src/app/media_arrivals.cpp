#include "media_arrivals.hpp"

#include <QString>

#include <algorithm>
#include <utility>

namespace seventhslide::app {

MediaArrivals::MediaArrivals(QObject* parent)
    : QObject(parent)
{
}

void MediaArrivals::set(std::map<std::string, FileArrival> arrivals)
{
    if (arrivals == arrivals_) {
        return;
    }
    arrivals_ = std::move(arrivals);
    ++revision_;
    emit changed();
}

void MediaArrivals::set_paused(bool paused)
{
    if (paused == paused_) {
        return;
    }
    paused_ = paused;
    ++revision_;
    emit changed();
}

void MediaArrivals::arrived(const std::vector<std::string>& paths)
{
    bool any = false;
    for (const auto& path : paths) {
        any = arrivals_.erase(path) > 0 || any;
    }
    if (any) {
        ++revision_;
        emit changed();
    }
}

bool MediaArrivals::on_its_way(const std::string& path) const
{
    const auto it = arrivals_.find(path);
    return it != arrivals_.end() && it->second.state != FileArrival::State::Nowhere;
}

QVariantMap MediaArrivals::at(const std::string& path) const
{
    const auto it = arrivals_.find(path);
    if (it == arrivals_.end()) {
        return {};
    }
    const auto& a = it->second;
    QString state;
    QString text;
    double progress = -1;
    switch (a.state) {
    case FileArrival::State::Downloading:
        state = QStringLiteral("downloading");
        if (a.size > 0) {
            progress = std::clamp(static_cast<double>(a.bytes) / static_cast<double>(a.size), 0.0, 1.0);
            const auto percent = static_cast<int>(progress * 100);
            text = paused_ ? tr("Paused at %1%").arg(percent) : tr("Downloading %1%").arg(percent);
        } else {
            text = paused_ ? tr("Paused") : tr("Downloading");
        }
        break;
    case FileArrival::State::Queued:
        state = QStringLiteral("queued");
        text = paused_ ? tr("Paused") : tr("On its way");
        break;
    case FileArrival::State::Waiting:
        state = QStringLiteral("waiting");
        text = tr("Waiting for a computer that has it");
        break;
    case FileArrival::State::Elsewhere:
        state = QStringLiteral("elsewhere");
        text = a.via.empty() ? tr("On its way to another computer")
                             : tr("On its way to %1").arg(QString::fromStdString(a.via));
        break;
    case FileArrival::State::Nowhere:
        state = QStringLiteral("missing");
        text = tr("Missing on every computer connected");
        break;
    }
    return {{QStringLiteral("state"), state},
            {QStringLiteral("progress"), progress},
            {QStringLiteral("text"), text}};
}

} // namespace seventhslide::app
