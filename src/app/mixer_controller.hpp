#pragma once

// The Audio Mixer of one show: every stack's and output's level, mute and
// Listen, kept where the show's setup keeps it.
//
// The library show's mixer is the AudioEngine's own, whose outputs feed their
// destinations; any other show's is Listen only. The library show's settings
// are kept on this computer, a signage program's in the program but for
// Listen, which is this computer's (IShowSetup::mix).
//
// Each show's ShowEngine owns one, and its ShowConsole exposes it as
// `show.mixer`.

#include "mixer_channel_model.hpp"
#include "show_setup.hpp"

#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/library/audio_mix_store.hpp>
#include <seventhslide/model/action.hpp>
#include <seventhslide/session/session.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QString>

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
    /// Listen starts as new, on the show's first output, where this computer
    /// has kept none for the show. ``setup`` must outlive the show's being
    /// open.
    void open(IShowSetup& setup);
    /// The show has opened with ``mix`` as its levels, which are not kept.
    void open(library::LibraryMix mix);
    /// The open show's setup changed elsewhere (by sync): what is pending
    /// here is kept, then its levels and mutes are read again. Listen is
    /// this computer's, and stays.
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
    /// Do ``action``, as setGainDb or setMuted would: why it refused, or "".
    [[nodiscard]] QString work(const model::MixerAction& action);
    /// A level as its strip's readout has it: "−12.5 dB".
    Q_INVOKABLE [[nodiscard]] QString levelText(double db) const;
    /// ``text`` as a level in dB (``media::parse_gain_db``); NaN for none.
    Q_INVOKABLE [[nodiscard]] double parseLevel(const QString& text) const;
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
    void schedule_save();
    /// Write the show's mixer; a failure is reported.
    void save_now();

    const session::Session& session_;
    audio::Mixer& mixer_;
    MixerChannelModel* stacks_ = nullptr;
    MixerChannelModel* outputs_ = nullptr;
    QTimer* save_timer_ = nullptr;
    QTimer* meter_timer_ = nullptr;
    int meter_views_ = 0;
    QString shown_tab_;

    /// What keeps ``mix_``; null while no show is open, or nothing keeps it.
    IShowSetup* setup_ = nullptr;
    library::LibraryMix mix_;
    /// What the mixer was last given; emptied when a show opens, reloads or
    /// closes, so that the next sync sets every strip and prunes none.
    audio::Routing routing_;
};

} // namespace seventhslide::app
