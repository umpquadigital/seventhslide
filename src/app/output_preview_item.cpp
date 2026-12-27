#include "output_preview_item.hpp"

#include "show_console.hpp"

#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/presenter_view.hpp>

namespace seventhslide::app {

OutputPreviewItem::OutputPreviewItem(QQuickItem* parent)
    : ShowBoundItem(parent)
    , view_(new render::PresenterView(this))
{
    setClip(true);
    // Bars around a canvas of another aspect show the card behind them.
    view_->set_letterbox(Qt::transparent);
}

OutputPreviewItem::~OutputPreviewItem()
{
    detach();
}

void OutputPreviewItem::setOutputId(const QString& id)
{
    if (output_id_ == id) {
        return;
    }
    output_id_ = id;
    attach();
}

void OutputPreviewItem::connect_show(ShowConsole& show)
{
    keep(connect(&show.engine(), &ShowEngine::outputHostChanged, this, &OutputPreviewItem::attach));
}

void OutputPreviewItem::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry)
{
    ShowBoundItem::geometryChange(newGeometry, oldGeometry);
    view_->setSize(newGeometry.size());
}

void OutputPreviewItem::attach()
{
    detach();
    ShowConsole* console = show();
    render::OutputWindowHost* host = console != nullptr ? console->engine().output_host() : nullptr;
    if (host == nullptr || output_id_.isEmpty()) {
        return;
    }
    host_ = host;
    held_id_ = output_id_;
    view_->set_presenter(host->hold_presenter(held_id_));
}

void OutputPreviewItem::detach()
{
    view_->set_presenter(nullptr);
    if (host_ != nullptr) {
        host_->release_presenter(held_id_);
    }
    host_.clear();
}

} // namespace seventhslide::app
