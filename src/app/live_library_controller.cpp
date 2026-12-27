#include "live_library_controller.hpp"

#include "entry_error.hpp"
#include "refusals.hpp"
#include "ffmpeg_live_input.hpp"
#include "live_sources.hpp"
#include "off_gui.hpp"
#include "open_library.hpp"

#include <seventhslide/db/config_repository.hpp>
#include <seventhslide/db/search_text.hpp>
#include <seventhslide/render/bmd_input.hpp>
#include <seventhslide/render/media_painter.hpp>
#include <seventhslide/render/ndi_receive.hpp>
#include <seventhslide/render/ndi_runtime.hpp>

#include <nlohmann/json.hpp>

#include <QPainter>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <exception>
#include <optional>
#include <utility>

namespace seventhslide::app {
namespace {

/// How often the list is looked at again while the tab shows.
constexpr int k_poll_ms = 1000;

/// A picture's size as its quality: "1080p", "720p", "4K". By its height,
/// or its width's as if 16:9 (a wider picture is no less sharp); turned on
/// its side, the same.
QString quality_of(QSize size)
{
    const int along = std::max(size.width(), size.height());
    const int across = std::min(size.width(), size.height());
    const int lines = std::max(across, along * 9 / 16);
    if (lines >= 4320) {
        return QStringLiteral("8K");
    }
    if (lines >= 2160) {
        return QStringLiteral("4K");
    }
    for (const int standard : {1440, 1080, 720, 576, 480, 360, 240}) {
        if (lines >= standard) {
            return QStringLiteral("%1p").arg(standard);
        }
    }
    return QStringLiteral("%1p").arg(lines);
}

/// The library setting the sources of ``kind`` added by hand are kept in:
/// streams as ``[{name, url}]``, device specific ones as ``[{name}]``.
std::string_view setting_of(std::string_view kind)
{
    return kind == model::k_live_kind_stream ? "live_streams" : "live_device_specific";
}

} // namespace

LiveLibraryController::LiveLibraryController(OpenLibrary& library, LiveSources& live_sources,
                                             QObject* parent)
    : QObject(parent)
    , library_(library)
    , live_sources_(live_sources)
{
    connect(this, &LiveLibraryController::sourcesChanged, this, &LiveLibraryController::update_rows);
    scan_.setMaxThreadCount(1);
    poll_.setInterval(k_poll_ms);
    connect(&poll_, &QTimer::timeout, this, &LiveLibraryController::refresh);
    lease_.setSingleShot(true);
    connect(&lease_, &QTimer::timeout, this, &LiveLibraryController::update_searching);
    // A source going live (or off) changes its signal and, once it has a
    // picture, the size it says; live, its still is of its picture.
    connect(&live_sources_, &LiveSources::stateChanged, this, [this] {
        // Kept for when it is off again.
        for (const auto& key : live_sources_.keys()) {
            if (const auto said = signal_of(key); !said.isEmpty()) {
                signal_[key] = said == QStringLiteral("ok");
                if (!signal_[key]) {
                    stilled_.erase(key);  // looked at again once it is off
                }
            }
            if (const auto* r = live_sources_.receiver(key); r && !r->stats().size.isEmpty()) {
                sizes_[key] = r->stats().size;
                measured_.insert(key);
            }
        }
        emit sourcesChanged();
        take_stills_soon();
    });
    // A device opens for one reader: its preview stream lets go before it is
    // received live.
    connect(&live_sources_, &LiveSources::aboutToReceive, this, [this](const QString& key) {
        previews_.erase(key.toStdString());
        if (measuring_ && measuring_->key == key.toStdString()) {
            measuring_.reset();
        }
    });
    // NDI's finder is made the first time the tab looks: it listens on the
    // network from then on.
    finder_ = [this] {
        std::vector<model::LiveSource> out;
        if (!ndi_) {
            ndi_ = std::make_unique<render::NdiFinder>();
        }
        for (auto& name : ndi_->sources()) {
            out.push_back({std::string(model::k_live_kind_ndi), std::move(name)});
        }
        for (auto& device : capture_devices_recent()) {
            out.push_back({std::string(model::k_live_kind_device), std::move(device.name)});
        }
        for (const auto& card : render::bmd_list_input_devices()) {
            out.push_back({std::string(model::k_live_kind_decklink), card.name.toStdString()});
        }
        return out;
    };
}

LiveLibraryController::~LiveLibraryController()
{
    // A search under way ends before what it looks with (NDI's finder) goes,
    // and the preview streams' threads before what they report to.
    scan_.waitForDone();
    previews_.clear();
}

void LiveLibraryController::set_finder(Finder finder, bool in_background)
{
    ++finder_generation_;  // what the old finder found is not taken
    scanning_ = false;
    finder_ = std::move(finder);
    own_finder_ = false;
    in_background_ = in_background;
    refresh();
}

void LiveLibraryController::set_receiver_factory(LiveReceiverFactory factory)
{
    factory_ = std::move(factory);
    previews_.clear();
    measuring_.reset();
    measured_.clear();
    stilled_.clear();
    given_up_.clear();
    take_stills();
}

QImage LiveLibraryController::thumbnail(const QString& key) const
{
    const auto it = thumbnails_.find(key.toStdString());
    return it != thumbnails_.end() ? it->second : QImage();
}

QString LiveLibraryController::detail_of(const model::LiveSource& source) const
{
    const auto key = model::live_source_key(source);
    QStringList parts;
    // The size only from the source received in full: NDI's preview is
    // smaller.
    const auto* live = live_sources_.receiver(key);
    if (live != nullptr && !live->stats().size.isEmpty()) {
        parts << quality_of(live->stats().size);
    } else if (const auto it = sizes_.find(key); it != sizes_.end()) {
        parts << quality_of(it->second);
    }
    double rate = live != nullptr ? live->stats().frame_rate : 0.0;
    if (rate <= 0.0) {
        if (const auto it = rates_.find(key); it != rates_.end()) {
            rate = it->second;
        }
    }
    if (rate > 0.0) {
        parts << tr("%1 fps").arg(QString::number(rate, 'g', 4));
    }
    return parts.join(QStringLiteral(", "));
}

QString LiveLibraryController::signal_of(const std::string& key) const
{
    // Live: as it is now; otherwise as its still (or live) last said.
    std::optional<bool> ok;
    if (const auto* r = live_sources_.receiver(key)) {
        if (r->lost()) {
            ok = false;
        } else if (!r->frame().isNull()) {
            ok = true;
        }
    }
    if (const auto it = signal_.find(key); !ok && it != signal_.end()) {
        ok = it->second;
    }
    return !ok ? QString() : *ok ? QStringLiteral("ok") : QStringLiteral("lost");
}

std::vector<LiveSourceListModel::Row> LiveLibraryController::source_rows(
    const std::vector<model::LiveSource>& sources) const
{
    std::vector<LiveSourceListModel::Row> out;
    out.reserve(sources.size());
    for (const auto& s : sources) {
        const auto key = model::live_source_key(s);
        QString thumb;
        if (const auto still = thumbnails_.find(key); still != thumbnails_.end()) {
            thumb = QStringLiteral("image://livethumb/%1?r=%2")
                        .arg(QString::fromUtf8(QUrl::toPercentEncoding(QString::fromStdString(key))),
                             QString::number(still->second.cacheKey()));
        }
        out.push_back({.key = QString::fromStdString(key),
                       .kind = QString::fromStdString(s.kind),
                       .kind_label = s.kind == model::k_live_kind_ndi        ? tr("NDI")
                                     : s.kind == model::k_live_kind_device   ? tr("Capture")
                                     : s.kind == model::k_live_kind_decklink ? tr("DeckLink")
                                     : s.kind == model::k_live_kind_device_specific
                                         ? tr("Device-specific")
                                         : tr("Stream"),
                       .name = QString::fromStdString(s.name),
                       .url = QString::fromStdString(s.url),
                       .detail = detail_of(s),
                       .signal = signal_of(key),
                       .thumb = thumb});
    }
    return out;
}

QVariantList LiveLibraryController::sources() const
{
    return source_maps(found_);
}

QVariantList LiveLibraryController::library_sources() const
{
    return source_maps(listed(false));
}

QVariantList LiveLibraryController::source_maps(const std::vector<model::LiveSource>& sources) const
{
    QVariantList out;
    const auto live = live_sources_.keys();
    for (const auto& row : source_rows(sources)) {
        const bool on = std::ranges::find(live, row.key.toStdString()) != live.end();
        out.push_back(QVariantMap{{QStringLiteral("kind"), row.kind},
                                  {QStringLiteral("name"), row.name},
                                  {QStringLiteral("key"), row.key},
                                  {QStringLiteral("kindLabel"), row.kind_label},
                                  {QStringLiteral("url"), row.url},
                                  {QStringLiteral("detail"), row.detail},
                                  {QStringLiteral("live"), on},
                                  {QStringLiteral("signal"), row.signal}});
    }
    return out;
}

void LiveLibraryController::setSearch(const QString& search)
{
    if (search == search_) {
        return;
    }
    search_ = search;
    update_rows();
}

void LiveLibraryController::update_rows()
{
    const db::SearchQuery query(search_.trimmed());
    auto rows = source_rows(found_);
    std::erase_if(rows, [&query](const LiveSourceListModel::Row& row) { return !query.matches(row.name); });
    rows_.set_rows(std::move(rows));
}

void LiveLibraryController::take_stills()
{
    stills_due_ = false;
    // Contained in 16:9 over black.
    const auto still_of = [](const QImage& picture) {
        QImage thumb(k_thumb_w, k_thumb_h, QImage::Format_RGB32);
        QPainter p(&thumb);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        render::paint_plate(p, QRectF(thumb.rect()), &picture, "contain");
        p.end();
        return thumb;
    };
    bool moved = false;
    bool told = false;  // what a row says changed
    std::map<std::string, model::LiveSource> wanted;
    for (const auto& s : searching_ ? found_ : std::vector<model::LiveSource>{}) {
        const auto key = model::live_source_key(s);
        if (stilled_.contains(key)) {
            continue;
        }
        // Live: its picture, rather than opening it twice.
        if (const auto* live = live_sources_.receiver(key)) {
            if (const QImage picture = live->frame(); !picture.isNull() && !live->lost()) {
                thumbnails_[key] = still_of(picture);
                stilled_.insert(key);
                moved = true;
            }
            continue;
        }
        // A stream has no small preview, and may take one reader only (a
        // listener): its still is of its picture while it is live. A device
        // specific source has no picture here at all.
        if (s.kind == model::k_live_kind_stream || s.kind == model::k_live_kind_device_specific
            || given_up_.contains(key) || !factory_) {
            continue;
        }
        if (const auto it = previews_.find(key); it != previews_.end()) {
            const auto* r = it->second.receiver.get();
            if (const QImage picture = r->frame(); !picture.isNull()) {
                thumbnails_[key] = still_of(picture);
                rates_[key] = r->stats().frame_rate;
                // Only NDI's preview stream is smaller than its source.
                if (s.kind != model::k_live_kind_ndi && !r->stats().size.isEmpty()) {
                    sizes_[key] = r->stats().size;
                }
                stilled_.insert(key);
                set_signal(key, true);
                told = true;  // its frame rate, its size
                moved = true;
                continue;  // its stream closes below
            }
            if (it->second.opened.hasExpired(k_still_wait_ms)) {
                given_up_.insert(key);
                told = set_signal(key, false) || told;
                continue;
            }
        }
        if (wanted.size() < k_max_previews) {
            wanted.emplace(key, s);
        }
    }
    std::erase_if(previews_, [&](const auto& entry) { return !wanted.contains(entry.first); });
    bool pictured = false;
    for (const auto& [key, source] : wanted) {
        if (previews_.contains(key)) {
            continue;
        }
        auto receiver = factory_(source, LiveQuality::Preview);
        if (!receiver) {
            given_up_.insert(key);
            told = set_signal(key, false) || told;
            continue;
        }
        connect(receiver.get(), &LiveReceiver::frameChanged, this,
                &LiveLibraryController::take_stills_soon);
        pictured = pictured || !receiver->frame().isNull();
        Preview preview{std::move(receiver), {}};
        preview.opened.start();
        previews_.emplace(key, std::move(preview));
    }
    // Sources gone take what was kept of them. This computer's devices are
    // still here while a signage program is open, which does not list them.
    const auto gone = [&](const std::string& key) {
        const auto is = [&](const auto& s) { return model::live_source_key(s) == key; };
        return std::ranges::none_of(found_, is) && std::ranges::none_of(scanned_, is);
    };
    const auto gone_entry = [&](const auto& entry) { return gone(entry.first); };
    if (std::erase_if(thumbnails_, gone_entry) > 0) {
        moved = true;
    }
    std::erase_if(rates_, gone_entry);
    std::erase_if(signal_, gone_entry);
    std::erase_if(sizes_, gone_entry);
    std::erase_if(measured_, gone);
    if (measuring_ && gone(measuring_->key)) {
        measuring_.reset();
    }
    told = measure() || told;
    std::erase_if(stilled_, gone);
    std::erase_if(given_up_, gone);
    if (moved) {
        ++thumbs_revision_;
    }
    if (told) {
        emit sourcesChanged();
    } else if (moved) {
        update_rows();
    }
    // A preview stream with a picture as it opened gives its still now.
    if (pictured) {
        take_stills();
    }
}

bool LiveLibraryController::set_signal(const std::string& key, bool ok)
{
    const auto [it, added] = signal_.try_emplace(key, ok);
    if (!added && it->second == ok) {
        return false;
    }
    it->second = ok;
    return true;
}

bool LiveLibraryController::measure()
{
    bool learned = false;
    if (measuring_) {
        const auto* r = measuring_->receiver.get();
        const QSize size = r->stats().size;
        if (r->frame().isNull() || size.isEmpty()) {
            if (!measuring_->opened.hasExpired(k_still_wait_ms)) {
                return false;
            }
        } else {
            learned = sizes_[measuring_->key] != size;
            sizes_[measuring_->key] = size;
        }
        measured_.insert(measuring_->key);
        measuring_.reset();
    }
    if (!searching_ || !factory_) {
        return learned;
    }
    for (const auto& s : found_) {
        const auto key = model::live_source_key(s);
        // One live says its size itself.
        if (s.kind != model::k_live_kind_ndi || !stilled_.contains(key) || measured_.contains(key)
            || live_sources_.receiver(key) != nullptr) {
            continue;
        }
        auto receiver = factory_(s, LiveQuality::Full);
        if (!receiver) {
            measured_.insert(key);
            continue;
        }
        connect(receiver.get(), &LiveReceiver::frameChanged, this,
                &LiveLibraryController::take_stills_soon);
        const bool pictured = !receiver->frame().isNull();
        measuring_ = Measuring{key, std::move(receiver), {}};
        measuring_->opened.start();
        // A picture as it opened: its size now, and on to the next.
        if (pictured) {
            learned = measure() || learned;
        }
        break;
    }
    return learned;
}

void LiveLibraryController::take_stills_soon()
{
    if (stills_due_) {
        return;
    }
    stills_due_ = true;
    // Not from inside a preview stream's own signal: it may be closed.
    QTimer::singleShot(0, this, [this] {
        if (stills_due_) {
            take_stills();
        }
    });
}

void LiveLibraryController::setSearching(bool searching)
{
    tab_searching_ = searching;
    update_searching();
}

void LiveLibraryController::keep_searching_for(std::chrono::milliseconds lease)
{
    lease_.start(lease);
    update_searching();
}

void LiveLibraryController::update_searching()
{
    const bool searching = tab_searching_ || lease_.isActive();
    if (searching_ == searching) {
        return;
    }
    searching_ = searching;
    if (searching_) {
        // Stills taken again, each kept until its next one comes.
        stilled_.clear();
        given_up_.clear();
        measured_.clear();
        refresh();
        poll_.start();
    } else {
        poll_.stop();
        measuring_.reset();
        take_stills();  // closes the preview streams: the tab is hidden
    }
}

QString LiveLibraryController::unavailable() const
{
    if (!own_finder_ || render::ndi_receive_available()) {
        return {};
    }
    return render::ndi_runtime_available()
               ? tr("This NDI runtime cannot receive sources. Install a newer NDI runtime.")
               : render::ndi_missing_message();
}

void LiveLibraryController::refresh()
{
    if (!in_background_) {
        try {
            scanned_ = finder_();
        } catch (const std::exception& ex) {
            emit errorOccurred(app::report_entry_error(__func__, ex));
        }
        take_found();
        return;
    }
    // The streams kept are listed at once; what is found when the search
    // comes back. One search at a time: the poll asks again.
    take_found();
    if (scanning_) {
        return;
    }
    scanning_ = true;
    run_off_gui(
        this, scan_, finder_,
        [this, generation = finder_generation_](OffGui<std::vector<model::LiveSource>> found) {
            if (generation != finder_generation_) {
                return;
            }
            scanning_ = false;
            if (found.error) {
                emit errorOccurred(found.error_text("refresh"));
                return;
            }
            scanned_ = std::move(*found.value);
            take_found();
        });
}

std::vector<model::LiveSource> LiveLibraryController::listed(bool signage) const
{
    // A signage machine shows what is on the network and the streams, and
    // its own devices for those named for it: not this computer's.
    std::vector<model::LiveSource> found;
    for (const auto& s : scanned_) {
        if (!signage
            || (s.kind != model::k_live_kind_device && s.kind != model::k_live_kind_decklink)) {
            found.push_back(s);
        }
    }
    if (signage) {
        for (auto& source : saved(model::k_live_kind_device_specific)) {
            found.push_back(std::move(source));
        }
    }
    for (auto& stream : saved(model::k_live_kind_stream)) {
        found.push_back(std::move(stream));
    }
    // Grouped by kind (NDI, devices, DeckLink inputs, device specific,
    // streams), by name within each.
    const auto rank = [](const model::LiveSource& s) {
        return s.kind == model::k_live_kind_ndi               ? 0
               : s.kind == model::k_live_kind_device          ? 1
               : s.kind == model::k_live_kind_decklink        ? 2
               : s.kind == model::k_live_kind_device_specific ? 3
                                                              : 4;
    };
    const QCollator& collator = db::name_collator();
    std::ranges::sort(found, [&](const auto& a, const auto& b) {
        if (rank(a) != rank(b)) {
            return rank(a) < rank(b);
        }
        // Names that are one to it ("Lobby" and "lobby") keep their places too.
        const int order = collator.compare(QString::fromStdString(a.name), QString::fromStdString(b.name));
        return order != 0 ? order < 0 : a.name < b.name;
    });
    return found;
}

void LiveLibraryController::take_found()
try {
    auto found = listed(signage_);
    bool changed = found != found_;
    if (changed) {
        found_ = std::move(found);
    }
    take_stills();
    // A frame rate learned, or a size once live, changes what a row says.
    QStringList details;
    for (const auto& s : found_) {
        details << detail_of(s);
    }
    if (details != details_) {
        details_ = details;
        changed = true;
    }
    if (changed) {
        emit sourcesChanged();
    }
} catch (const std::exception& ex) {
    emit errorOccurred(app::report_entry_error(__func__, ex));
}

model::LiveSource LiveLibraryController::source_from(const QString& kind, const QString& name) const
{
    if (kind.toStdString() != model::k_live_kind_stream) {
        // Empty for a kind this build does not know, or no name.
        return model::live_source_from_item_data(
            model::live_item_data({kind.toStdString(), name.toStdString(), {}}));
    }
    // A stream by its address, under the name it is saved with.
    const auto url = model::stream_url_from_text(name.toStdString());
    if (!url) {
        return {};
    }
    for (const auto& s : saved(model::k_live_kind_stream)) {
        if (s.url == *url) {
            return s;
        }
    }
    return {std::string(model::k_live_kind_stream), model::stream_display_name(*url), *url};
}

std::vector<model::LiveSource> LiveLibraryController::saved(std::string_view kind) const
{
    std::vector<model::LiveSource> out;
    auto* config = library_.config();
    if (config == nullptr) {
        return out;
    }
    const auto stored = config->get_setting(setting_of(kind));
    if (!stored || !stored->is_array()) {
        return out;
    }
    for (auto entry : *stored) {
        if (!entry.is_object()) {
            continue;
        }
        entry["kind"] = kind;
        if (auto source = model::live_source_from_item_data(entry); !source.empty()) {
            out.push_back(std::move(source));
        }
    }
    return out;
}

void LiveLibraryController::save(std::string_view kind, const std::vector<model::LiveSource>& sources)
{
    auto* config = library_.config();
    if (config == nullptr) {
        return;
    }
    auto list = nlohmann::json::array();
    for (const auto& source : sources) {
        auto entry = model::live_item_data(source);
        entry.erase("kind");
        list.push_back(std::move(entry));
    }
    config->set_setting(setting_of(kind), list);
}

std::optional<model::LiveSource> LiveLibraryController::stream_by_id(std::string_view id) const
{
    for (auto& stream : saved(model::k_live_kind_stream)) {
        if (model::live_source_id(stream) == id) {
            return std::move(stream);
        }
    }
    return std::nullopt;
}

QString LiveLibraryController::streamUrlFromText(const QString& text) const
{
    const auto url = model::stream_url_from_text(text.toStdString());
    return url ? QString::fromStdString(*url) : QString();
}

QVariantMap LiveLibraryController::saveStream(const QString& old_url, const QString& name,
                                              const QString& url)
try {
    if (library_.config() == nullptr) {
        return {{QStringLiteral("error"), refusal::no_library()}};
    }
    const auto address = model::stream_url_from_text(url.toStdString());
    if (!address) {
        return {{QStringLiteral("error"), tr("That is not a stream address")}};
    }
    auto streams = saved(model::k_live_kind_stream);
    const auto old = model::stream_url_from_text(old_url.toStdString());
    std::erase_if(streams, [&](const auto& s) { return old && s.url == *old; });
    if (std::ranges::any_of(streams, [&](const auto& s) { return s.url == *address; })) {
        return {{QStringLiteral("error"), tr("A stream at that address is saved already")}};
    }
    // Under the name it is read back with.
    const auto stream = model::live_source_from_item_data(model::live_item_data(
        {std::string(model::k_live_kind_stream), name.trimmed().toStdString(), *address}));
    // The API names a stream by its id, which leaves its secret out.
    if (std::ranges::any_of(streams, [id = model::live_source_id(stream)](const auto& s) {
            return model::live_source_id(s) == id;
        })) {
        return {{QStringLiteral("error"),
                 tr("Only the password or key tells this stream from another one. Give it a name "
                    "of its own.")}};
    }
    streams.push_back(stream);
    save(model::k_live_kind_stream, streams);
    refresh();
    return {{QStringLiteral("key"), QString::fromStdString(model::live_source_key(stream))}};
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), app::report_entry_error(__func__, ex)}};
}

QString LiveLibraryController::deleteStream(const QString& url)
try {
    auto streams = saved(model::k_live_kind_stream);
    const auto address = model::stream_url_from_text(url.toStdString());
    const auto before = streams.size();
    std::erase_if(streams, [&](const auto& s) { return address && s.url == *address; });
    if (streams.size() == before) {
        return tr("That stream is no longer saved.");
    }
    save(model::k_live_kind_stream, streams);
    refresh();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

void LiveLibraryController::set_signage(bool signage)
{
    if (signage_ == signage) {
        return;
    }
    signage_ = signage;
    emit signageChanged();
    take_found();
}

QVariantMap LiveLibraryController::addDeviceSpecific(const QString& name)
try {
    if (library_.config() == nullptr) {
        return {{QStringLiteral("error"), refusal::no_library()}};
    }
    const auto named = name.trimmed().toStdString();
    if (named.empty()) {
        return {{QStringLiteral("error"), tr("Give it a name")}};
    }
    auto sources = saved(model::k_live_kind_device_specific);
    if (std::ranges::any_of(sources, [&](const auto& s) { return s.name == named; })) {
        return {{QStringLiteral("error"), tr("One by that name is saved already")}};
    }
    const model::LiveSource source{std::string(model::k_live_kind_device_specific), named};
    sources.push_back(source);
    save(model::k_live_kind_device_specific, sources);
    take_found();
    return {{QStringLiteral("key"), QString::fromStdString(model::live_source_key(source))}};
} catch (const std::exception& ex) {
    return {{QStringLiteral("error"), app::report_entry_error(__func__, ex)}};
}

QString LiveLibraryController::deleteDeviceSpecific(const QString& name)
try {
    auto sources = saved(model::k_live_kind_device_specific);
    const auto named = name.toStdString();
    if (std::erase_if(sources, [&](const auto& s) { return s.name == named; }) == 0) {
        return tr("That source is no longer saved.");
    }
    save(model::k_live_kind_device_specific, sources);
    take_found();
    return {};
} catch (const std::exception& ex) {
    return app::report_entry_error(__func__, ex);
}

std::optional<nlohmann::json> LiveLibraryController::item_data(const QString& kind,
                                                               const QString& name) const
{
    const auto source = source_from(kind, name);
    if (source.empty()) {
        return std::nullopt;
    }
    return model::live_item_data(source);
}

} // namespace seventhslide::app
