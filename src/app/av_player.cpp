#include "av_player.hpp"

#include <seventhslide/audio/mixer.hpp>
#include <seventhslide/model/content.hpp>

#include <utility>

namespace seventhslide::app {

AvPlayer AvPlayer::make_video(std::function<void()> on_frame)
{
    AvPlayer player;
    player.picture = std::make_unique<render::MpvMediaPlayer>(std::move(on_frame));
    player.sound = std::make_unique<audio::AudioFilePlayer>();
    player.av = std::make_unique<VideoWithSound>(*player.picture, *player.sound);
    return player;
}

AvPlayer AvPlayer::make_sound()
{
    AvPlayer player;
    player.sound = std::make_unique<audio::AudioFilePlayer>();
    return player;
}

void AvPlayer::place(audio::Mixer& mixer, std::string_view stack_id)
{
    if (strip == stack_id) {
        return;
    }
    if (strip.empty()) {
        mixer.add_source(stack_id, sound.get(),
                         picture ? model::k_item_type_video : model::k_item_type_audio);
    } else if (stack_id.empty()) {
        mixer.remove_source(sound.get());
    } else {
        mixer.move_source(sound.get(), stack_id);
    }
    strip = std::string(stack_id);
}

}  // namespace seventhslide::app
