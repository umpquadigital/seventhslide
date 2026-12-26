#pragma once

// libmpv backend for IMediaPlayer: a video's picture, its frames rendered in
// software to QImage for QPainter outputs, on a thread of the player's own.
// No call waits for mpv: a player's core is made on another thread, and every
// call is answered from what mpv last said. A player that goes leaves its core
// to that thread too, which closes its file: before deleting one, wait for it
// (wait_for_files_closed). mpv plays no sound: a video's sound plays through
// the Audio Mixer (audio::AudioFilePlayer), and the app keeps the picture in
// step with it (set_speed).
// Seam: Qt Gui + libmpv.

#include "seventhslide/media/media_player.hpp"

#include <QImage>

#include <chrono>
#include <functional>
#include <memory>
#include <string_view>
#include <thread>

namespace seventhslide::render {

/**
 * libmpv player. Inject via ``Session::set_players``; Session never sees mpv types.
 * Made, used and let go on the window's thread; a call from another is not safe.
 */
class MpvMediaPlayer final : public media::IMediaPlayer {
public:
    /// ``on_frame`` is called on the window's thread soon after a new
    /// ``current_frame``, once for several close together, and never once the
    /// player has gone. A file's first picture is drawn only once
    /// ``current_frame`` has asked for it, so ask until it comes. Ask at one
    /// size everywhere: a frame asked for at another is drawn, and told of,
    /// again.
    explicit MpvMediaPlayer(std::function<void()> on_frame = {});
    ~MpvMediaPlayer() override;

    void play() override;
    void pause() override;
    void seek(double position_sec) override;
    void restart() override;
    void unload() override;

    [[nodiscard]] bool has_media() const override;
    [[nodiscard]] bool is_playing() const override;
    [[nodiscard]] bool ended() const override;
    [[nodiscard]] double position_sec() const override;
    [[nodiscard]] double duration_sec() const override;
    [[nodiscard]] bool loop() const override;

    /// The newest frame (ARGB32_Premultiplied), at most ``max_w`` by
    /// ``max_h``; null until the first. Frames are rendered on a thread of
    /// the player's own as mpv makes them; this only takes the newest. A
    /// size other than the last asked for comes a moment later.
    [[nodiscard]] QImage current_frame(int max_w = 1920, int max_h = 1080) const;

    /// Play faster or slower than real time (1 is real time), so the picture
    /// can follow its sound's clock.
    void set_speed(double speed);
    /// Frames per second, as the file says; 0 until known. ``position_sec``
    /// moves a frame at a time.
    [[nodiscard]] double frame_rate() const;
    /// The picture is moving: playing, past any start or seek, and its
    /// position has moved since (mpv stops being idle a moment before its
    /// first frame moves).
    [[nodiscard]] bool clock_running() const;
    /// The player's mpv core is still being made (from its first load until
    /// a call takes the core up). Nothing has started until it is. As of
    /// the last call: this one reads nothing new from mpv.
    [[nodiscard]] bool making_core() const;

    /// Make and drop one mpv core on the thread that makes them, so the
    /// first video of the program does not wait while mpv readies its
    /// libraries (up to a third of a second on macOS). Returns at once; the
    /// application's end waits for it, as for every core being made.
    static void warm_up();

    /// Wait, at most ``limit``, until the thread that makes and destroys mpv
    /// cores is idle: every player gone by now has then closed its file. True
    /// once it is. A player still there may hold its file open.
    [[nodiscard]] static bool wait_for_files_closed(std::chrono::milliseconds limit);

    // ---- For tests ----
    /// While on, no mpv core starts, as if mpv could not.
    static void fail_cores_for_tests(bool fail);
    /// The mpv cores that exist: players', those on their way to one, the
    /// warm-up's, and those being dropped.
    [[nodiscard]] static int mpv_cores_for_tests();
    /// The thread the last mpv core to go was destroyed on; none before the
    /// first.
    [[nodiscard]] static std::thread::id last_core_gone_on_for_tests();

private:
    /// Starts opening ``path`` and returns at once, its first frame the one
    /// at ``start_sec``. The player's first load makes its mpv core on a
    /// thread of its own, and what the player is told meanwhile waits for
    /// it, in order. ``current_frame`` stays null until that frame decodes;
    /// ``has_media`` turns false if mpv cannot open it, or cannot start.
    bool do_load(std::string_view path, bool loop, double start_sec) override;

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace seventhslide::render
