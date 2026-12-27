#include "show_engine.hpp"

#include "advance_timer.hpp"
#include "live_sources.hpp"
#include "mixer_controller.hpp"
#include "playback_controller.hpp"
#include "preview_resources.hpp"
#include "web_sources.hpp"

#include <seventhslide/audio/audio_engine.hpp>
#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/canvas/object.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/static_media.hpp>
#include <seventhslide/render/background_painter.hpp>
#include <seventhslide/render/output_window_host.hpp>
#include <seventhslide/render/text_painter.hpp>
#include <seventhslide/session/advance_clock.hpp>

#include <nlohmann/json.hpp>

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::app {
namespace {

/// The URL of picture ``index`` of ``gallery``; nothing past either end.
[[nodiscard]] std::optional<std::string> gallery_picture_url(const session::ImagePlaylist& gallery,
                                                             int index)
{
    if (index < 0 || index >= gallery.count()) {
        return std::nullopt;
    }
    return model::static_media_url(model::k_images_subdir,
                                   gallery.images[static_cast<std::size_t>(index)]);
}

}  // namespace

ShowEngine::ShowEngine(IShowResources& resources,
                       IShowSetup& setup,
                       audio::AudioEngine& audio,
                       Sound sound,
                       QObject* parent)
    : QObject(parent)
    , resources_(resources)
    , setup_(setup)
    , audio_(audio)
    , own_mixer_(sound == Sound::ListenOnly
                     ? std::make_unique<audio::Mixer>(audio::Mixer::Feeds::ListenOnly)
                     : nullptr)
    , session_(resources.previews().measurer())
    , mixer_(std::make_unique<MixerController>(session_, audio_mixer(), this))
    , playback_(std::make_unique<PlaybackController>(session_, resources_, audio_mixer(), this))
    , web_sources_(std::make_unique<WebSources>(session_, &audio_mixer(), this))
    , live_sources_(std::make_unique<LiveSources>(session_, &audio_mixer(), this))
    , advance_(std::make_unique<AdvanceTimer>(session_, this))
    , clock_tick_(new QTimer(this))
{
    if (own_mixer_) {
        audio_.add_mixer(*own_mixer_);
    }
    web_sources_->set_factory(resources_.web_renderer_factory());
    live_sources_->set_factory(resources_.live_receiver_factory());
    // On the second, not up to a tick late: two outputs, and a timer and its
    // list, change together.
    clock_tick_->setSingleShot(true);
    clock_tick_->setTimerType(Qt::PreciseTimer);
    connect(clock_tick_, &QTimer::timeout, this, [this]() { on_clock_tick(); });
    connect(playback_.get(), &PlaybackController::repaintRequested, this, &ShowEngine::present);
    // A step that moves what is live is followed and presented here, whatever
    // works the show (or nothing at all).
    connect(advance_.get(), &AdvanceTimer::stepped, this,
            [this](const std::vector<session::StackAdvance>& steps) {
                if (std::ranges::any_of(steps, [](const auto& step) { return step.tick.did_advance; })) {
                    follow_live();
                    queue_present();
                }
            });
    mixer_->sync();
}

ShowEngine::~ShowEngine()
{
    // The host may outlive the show (main() makes the audience one first):
    // its sinks leave the mixer before the mixer goes.
    if (host_ != nullptr) {
        host_->set_audio_mixer(nullptr);
    }
    // No block reads the show's own mixer from here on; its sources leave it
    // as the players go.
    if (own_mixer_) {
        audio_.remove_mixer(*own_mixer_);
    }
}

audio::Mixer& ShowEngine::audio_mixer() noexcept
{
    return own_mixer_ ? *own_mixer_ : audio_.mixer();
}

render::OutputWindowHost* ShowEngine::output_host() const noexcept
{
    return host_;
}

void ShowEngine::set_output_host(render::OutputWindowHost* host)
{
    if (host_ == host) {
        return;
    }
    if (host_ != nullptr) {
        QObject::disconnect(host_, nullptr, this, nullptr);
        host_->set_audio_mixer(nullptr);
    }
    hand_out_output_host(host);
    if (host_ != nullptr) {
        // A host may go first (tests make it after the session): nothing here
        // reaches for it after.
        connect(host_, &QObject::destroyed, this, [this] {
            hand_out_output_host(nullptr);
            emit outputHostChanged();
        });
        // Its destinations send their output's mix.
        host_->set_audio_mixer(&audio_mixer());
        host_->set_font_faces(&resources_.previews().measurer().faces());
        if (const auto root = resources_.media_root(); !root.empty()) {
            host_->set_static_root(root);
        }
    }
    emit outputHostChanged();
}

void ShowEngine::hand_out_output_host(render::OutputWindowHost* host)
{
    host_ = host;
    playback_->set_output_host(host);
    web_sources_->set_output_host(host);
    live_sources_->set_output_host(host);
}

void ShowEngine::media_root_changed()
{
    if (host_ != nullptr) {
        host_->set_static_root(resources_.media_root());
    }
}

bool ShowEngine::restore_destinations()
{
    if (host_ == nullptr || !audience_outputs_enabled_) {
        return false;
    }
    host_->restore();
    present();
    return true;
}

void ShowEngine::push_outputs_off()
{
    if (host_ == nullptr) {
        return;
    }
    QSet<QString> off;
    for (const auto& id : session_.outputs_off()) {
        off.insert(QString::fromStdString(id));
    }
    host_->set_outputs_off(std::move(off));
}

void ShowEngine::push_output_names()
{
    if (host_ == nullptr) {
        return;
    }
    QHash<QString, QString> names;
    for (const auto& oc : session_.outputs()) {
        names.insert(QString::fromStdString(oc.id), QString::fromStdString(oc.name));
    }
    host_->set_output_names(std::move(names));
}

void ShowEngine::follow_factories()
{
    web_sources_->set_factory(resources_.web_renderer_factory());
    web_sources_->sync();
    live_sources_->set_factory(resources_.live_receiver_factory());
    live_sources_->sync();
}

void ShowEngine::follow_live()
{
    // Load and play video and audio before the previews ask for pictures, so
    // the first does not catch the hold frame's black plate.
    mixer_->sync();
    playback_->sync_backends();
    web_sources_->sync();
    live_sources_->sync();
}

void ShowEngine::clear()
{
    // mpv still holds the files of what was live.
    session_.clear_all_stacks();
    playback_->sync_backends();
    playback_->sync_background_video({});
    web_sources_->sync();
    live_sources_->sync();
}

bool ShowEngine::anything_live() const
{
    return !session_.occupied_stacks().empty();
}

std::vector<nlohmann::json> ShowEngine::live_freeform_documents() const
{
    std::vector<nlohmann::json> documents;
    for (const auto& stack : session_.stacks()) {
        for (const auto side : {session::StackSide::Program, session::StackSide::Preview}) {
            const auto* runtime = stack.side(side);
            if (runtime != nullptr && runtime->content_kind() == model::ContentKind::Freeform) {
                documents.push_back(runtime->freeform().document.to_json());
            }
        }
    }
    return documents;
}

void ShowEngine::queue_present()
{
    if (present_queued_) {
        return;
    }
    present_queued_ = true;
    QMetaObject::invokeMethod(
        this,
        [this] {
            present_queued_ = false;
            present();
        },
        Qt::QueuedConnection);
}

void ShowEngine::on_clock_tick()
{
    // Only the time or a timer moved, and only on the outputs showing a
    // clock: recompose those.
    bool any = false;
    std::vector<scene::SharedSceneFrame> frames;
    for (const auto& [output_id, frame] : shown_frames_) {
        if (!render::scene_frame_has_clock(*frame)) {
            continue;
        }
        any = true;
        if (auto fresh = session_.scene_frame(output_id)) {
            frames.push_back(scene::share_frame(std::move(*fresh)));
        }
    }
    if (any) {
        publish_frames(frames, false);
    }
}

void ShowEngine::set_clock_timers(std::shared_ptr<const scene::ClockTimers> timers)
{
    session_.set_clock_timers(std::move(timers));
    on_clock_tick();
}

void ShowEngine::present()
{
    // Compose once for this pass; every destination of an output, its preview
    // included, draws from the one presenter these go to, and the theme's
    // background video is found in the same frames.
    std::vector<scene::SharedSceneFrame> frames;
    for (auto& frame : session_.scene_frames()) {
        frames.push_back(scene::share_frame(std::move(frame)));
    }
    playback_->sync_background_video(frames);
    publish_frames(frames, true);
    prefetch_neighbour_images();
    emit composed();
}

bool ShowEngine::program_in_trouble(std::string_view stack_id) const
{
    const auto* stack = session_.find_stack(stack_id);
    if (stack == nullptr) {
        return false;
    }
    const auto& st = stack->program;
    if (st.web_mode_active()) {
        const auto& web = st.scene_extras().web;
        const auto* page = web ? web_sources_->renderer(web->source) : nullptr;
        return page == nullptr || !page->problem().isEmpty() || page->frame().isNull();
    }
    if (st.live_source_active()) {
        const auto key = model::live_source_key(model::live_source_from_item_data(st.media().data));
        const auto* source = live_sources_->receiver(key);
        return source == nullptr || !source->problem().isEmpty() || source->lost()
               || source->frame().isNull();
    }
    if (!st.playback().empty() && !st.playback().filename.empty()) {
        return !playback_->program_media_open(stack_id);
    }
    return false;
}

std::set<std::string> ShowEngine::live_media() const
{
    std::set<std::string> urls = pictures_in_use();
    const auto note = [&](std::string_view subdir, const std::string& name) {
        if (auto url = model::media_ref_url(subdir, name)) {
            urls.insert(std::move(*url));
        }
    };
    for (const auto* stack : session_.occupied_stacks()) {
        const auto& st = stack->program;
        for (const auto& image : st.image_playlist().images) {
            note(model::k_images_subdir, image);
        }
        if (!st.playback().empty()) {
            note(st.audio_mode_active() ? model::k_audio_subdir : model::k_videos_subdir,
                 st.playback().filename);
        }
        if (!st.freeform_mode_active()) {
            continue;
        }
        // The slides to come, not only the one showing.
        for (const auto& deck : st.freeform().document.decks) {
            for (const auto& slide : deck.slides) {
                if (slide.background.kind == freeform::SlideBackgroundKind::Image) {
                    note(model::k_images_subdir, slide.background.image);
                }
                for (const auto& object : slide.objects) {
                    if (auto url = canvas::object_media_url(object)) {
                        urls.insert(std::move(*url));
                    }
                    if (auto url = canvas::video_poster_url(object)) {
                        urls.insert(std::move(*url));
                    }
                    if (auto url = canvas::fill_picture_url(object.fill)) {
                        urls.insert(std::move(*url));
                    }
                }
            }
        }
    }
    std::set<std::string> out;
    for (const auto& url : urls) {
        out.insert(url.substr(model::k_static_prefix.size()));
    }
    return out;
}

std::set<std::string> ShowEngine::pictures_in_use() const
{
    std::set<std::string> urls;
    for (const auto& [output_id, frame] : shown_frames_) {
        scene::note_frame_media(*frame, urls);
    }
    for (const auto* stack : session_.occupied_stacks()) {
        if (!stack->program.image_mode_active()) {
            continue;
        }
        const auto& pl = stack->program.image_playlist();
        for (const int index : {pl.index - 1, pl.index, pl.index + 1}) {
            if (auto url = gallery_picture_url(pl, index)) {
                urls.insert(std::move(*url));
            }
        }
    }
    return urls;
}

void ShowEngine::publish_frames(const std::vector<scene::SharedSceneFrame>& frames, bool every_output)
{
    if (every_output) {
        shown_frames_.clear();
    }
    for (const auto& frame : frames) {
        shown_frames_.insert_or_assign(frame->output_id, frame);
    }

    // The clock ticks while an output shows one, as the first of them changes.
    // Set before the frames are presented: they are painted from then on, each
    // with the time it is painted at, and a second that turns over meanwhile
    // has to be painted too.
    const auto now = QDateTime::currentDateTime();
    std::optional<int> soonest;
    for (const auto& [output_id, frame] : shown_frames_) {
        if (const auto in = render::next_clock_change_ms(*frame, now)) {
            soonest = std::min(soonest.value_or(*in), *in);
        }
    }
    if (soonest) {
        // A moment past it: the times are whole milliseconds.
        clock_tick_->start(*soonest + 1);
    } else {
        clock_tick_->stop();
    }

    if (host_ != nullptr) {
        int edge = render::BackgroundImageCache::k_default_edge;
        for (const auto& output : session_.outputs()) {
            edge = std::max({edge, output.canvas_width, output.canvas_height});
        }
        // Before they are drawn, so that none drops another to make room.
        host_->keep_pictures(pictures_in_use(), edge);
        // Before the emit, so whatever it prompts sees the destinations
        // already showing this pass.
        host_->present_all(frames);
    }
    emit framesChanged();
}

void ShowEngine::prefetch_neighbour_images()
{
    if (!session_.focused_stack().program.image_mode_active()) {
        return;
    }
    const auto& pl = session_.focused_stack().program.image_playlist();
    std::vector<std::string> urls;
    for (const int index : {pl.index - 1, pl.index + 1}) {
        if (auto url = gallery_picture_url(pl, index)) {
            urls.push_back(std::move(*url));
        }
    }
    if (urls.empty()) {
        return;
    }
    // Defer so the current slide paints first.
    QTimer::singleShot(0, this, [this, urls = std::move(urls)]() {
        if (host_ != nullptr) {
            host_->prefetch_static_urls(urls);
        }
    });
}

}  // namespace seventhslide::app
