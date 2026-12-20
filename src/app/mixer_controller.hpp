#pragma once

// The Audio Mixer of one show: every stack's and output's level, mute and
// Listen, kept where the show's setup keeps it.
//
// Gives the show's mixer (src/audio) the stacks and outputs there are (sync,
// after every change). The library show's mixer is the AudioEngine's own,
// whose outputs feed their destinations; any other show's is Listen only.
// Settings are kept by the show's setup (IShowSetup::mix): the library's on
// this computer, a signage program's in the program. They are read when the
// show opens (``open``):
//
// - a show opened on this computer for the first time starts with its first
//   output on Listen (LibraryMix::first_use), saved at once so the rule
//   never applies to it again;
// - every change is saved half a second after the last one, and at once when
//   the show closes or the app quits;
// - a stack or output deleted from the show loses its strip, so one made
//   later with the same id starts at the defaults.
//
// Each show's ShowEngine owns one, and its ShowConsole exposes it as
// `show.mixer`.

#include "mixer_channel_model.hpp"
#include "show_setup.hpp"

#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/library/audio_mix_store.hpp>
#include <seventhslide/session/session.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>

#include <memory>
#include <string>
#include <string_view>

class QTimer;

namespace seventhslide::app {

class MixerController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Each show has its Audio Mixer: show.mixer")

    /// The Stacks tab: a strip per stack, in the stacks' order.
    Q_PROPERTY(seventhslide::app::MixerChannelModel* stacks READ stacks CONSTANT)
    /// The Outputs tab: a strip per output, in the Outputs panel's order.
    Q_PROPERTY(seventhslide::app::MixerChannelModel* outputs READ outputs CONSTANT)
    /// The panel's tab: "stacks" or "outputs". Kept on this computer.
    Q_PROPERTY(QString shownTab READ shownTab WRITE setShownTab NOTIFY shownTabChanged)

public:
    /// How long after the last change the settings are written.
    static constexpr int k_save_delay_ms = 500;
    /// How often the meters read the mixer while one shows.
    static constexpr int k_meter_interval_ms = 33;

    /// The strips of ``session``'s stacks and outputs, on ``mixer``, which
    /// must outlive this.
    MixerController(const session::Session& session, audio::Mixer& mixer, QObject* parent = nullptr);
    /// Writes what is not saved yet.
    ~MixerController() override;

    [[nodiscard]] audio::Mixer& mixer() noexcept { return mixer_; }
    [[nodiscard]] MixerChannelModel* stacks() noexcept { return stacks_; }
    [[nodiscard]] MixerChannelModel* outputs() noexcept { return outputs_; }

    /// The show has opened (its stacks and outputs are the session's): load
    /// the mixer ``setup`` keeps, or start it as new, and set every strip.
    /// Listen starts as new where this computer has kept none for the show.
    /// With no setup, or one that keeps no mixer, the settings are not kept.
    /// ``setup`` must outlive the show's being open.
    void open(IShowSetup* setup);
    /// The show's setup changed elsewhere (by sync): what is pending here is
    /// kept, then its levels and mutes are read again. Listen is this
    /// computer's, and stays.
    void reload();
    /// Save what is pending and let the show's settings go.
    void close();
    /// Give the mixer the stacks and outputs there are now and what each
    /// output carries, refresh the tabs, and forget the strips of stacks and
    /// outputs that were deleted. Call after any change.
    void sync();
    /// Write a pending change now.
    void flush();

    /// ``kind`` is "stack" or "output". Each returns why it refused, or "".
    /// A level above 0 dB is 0 dB; below the fader's floor it is silence;
    /// NaN is refused.
    Q_INVOKABLE [[nodiscard]] QString setGainDb(const QString& kind, const QString& id, double db);
    Q_INVOKABLE [[nodiscard]] QString setMuted(const QString& kind, const QString& id, bool muted);
    Q_INVOKABLE [[nodiscard]] QString setListen(const QString& kind, const QString& id, bool listen);
    /// The fader's taper, for the view: the level at a position (0 to 1).
    Q_INVOKABLE [[nodiscard]] double faderDb(double position) const;
    /// Where ``db`` sits on the fader and on the meter, 0 to 1, for the marks
    /// of the scale they share. A strip's own level has its position in its
    /// row (``FaderPositionRole``).
    Q_INVOKABLE [[nodiscard]] double faderPosition(double db) const;

    /// A strip's meter now; silence for one not in the mixer.
    [[nodiscard]] audio::MeterReading meter(audio::StripKind kind, std::string_view id) const;
    /// A meter showing on screen: while any is, ``metersTick`` fires every
    /// k_meter_interval_ms. Each add is matched by a remove.
    void add_meter_view();
    void remove_meter_view();
    [[nodiscard]] bool meters_running() const;

    [[nodiscard]] QString shownTab() const { return shown_tab_; }
    void setShownTab(const QString& tab);

    /// What the show's mixer holds (tests).
    [[nodiscard]] const library::LibraryMix& library_mix() const noexcept { return mix_; }

signals:
    void errorOccurred(const QString& message);
    void shownTabChanged();
    /// Time for the meters showing to read the mixer again.
    void metersTick();

private:
    /// Change one strip's settings with ``edit``; "" or why not.
    template <typename Edit>
    QString change_strip(const QString& kind, const QString& id, Edit edit);
    /// The setup, when it keeps the show's mixer.
    [[nodiscard]] IShowSetup* kept_in() const;
    void schedule_save();
    /// Write the show's mixer; false (reported) on failure.
    bool save_now();

    const session::Session& session_;
    audio::Mixer& mixer_;
    MixerChannelModel* stacks_ = nullptr;
    MixerChannelModel* outputs_ = nullptr;
    QTimer* save_timer_ = nullptr;
    QTimer* meter_timer_ = nullptr;
    int meter_views_ = 0;
    QString shown_tab_;

    /// What keeps ``mix_``; null for nothing.
    IShowSetup* setup_ = nullptr;
    library::LibraryMix mix_;
    /// What the mixer was last given.
    audio::Routing routing_;
    /// The next sync sets every strip, not only new ones: the show opened.
    bool set_every_strip_ = true;
};

} // namespace seventhslide::app
