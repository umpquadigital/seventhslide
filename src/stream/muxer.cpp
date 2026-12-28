#include "muxer.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/mem.h>
}

#include <cstdint>
#include <cstring>
#include <string_view>

namespace seventhslide::stream {

Muxer::~Muxer()
{
    avio_closep(&io_);
    avformat_free_context(ctx_);
}

bool Muxer::open(Container container, const AVCodecContext& video, const AVCodecContext& sound)
{
    container_ = std::move(container);
    video_codec_ = &video;
    sound_codec_ = &sound;
    error_ = avformat_alloc_output_context2(&ctx_, nullptr, container_.name, nullptr);
    if (error_ < 0) {
        return false;
    }
    video_ = avformat_new_stream(ctx_, nullptr);
    sound_ = avformat_new_stream(ctx_, nullptr);
    if (video_ == nullptr || sound_ == nullptr) {
        error_ = AVERROR(ENOMEM);
        return false;
    }
    avcodec_parameters_from_context(video_->codecpar, &video);
    video_->time_base = video.time_base;
    video_->avg_frame_rate = video.framerate;
    avcodec_parameters_from_context(sound_->codecpar, &sound);
    sound_->time_base = sound.time_base;
    // Each container has a tag of its own for a codec. Apple's players take
    // H.265 in an MP4 only as "hvc1".
    const bool apple = video.codec_id == AV_CODEC_ID_HEVC && std::string_view(container_.name) == "mp4";
    video_->codecpar->codec_tag = apple ? MKTAG('h', 'v', 'c', '1') : 0;
    ctx_->pb = io_;
    // Each packet goes out as it is written, not when a buffer fills.
    ctx_->flags |= AVFMT_FLAG_FLUSH_PACKETS;
    return (ctx_->oformat->flags & AVFMT_GLOBALHEADER) != 0 || begin();
}

bool Muxer::begin()
{
    AVDictionary* options = nullptr;
    for (const auto& [key, value] : container_.options) {
        av_dict_set(&options, key.c_str(), value.c_str(), 0);
    }
    error_ = avformat_write_header(ctx_, &options);
    av_dict_free(&options);
    begun_ = error_ >= 0;
    return begun_;
}

bool Muxer::take_parameter_sets(const AVPacket* first)
{
    const AVBitStreamFilter* filter = av_bsf_get_by_name("extract_extradata");
    AVBSFContext* made = nullptr;
    error_ = filter != nullptr ? av_bsf_alloc(filter, &made) : AVERROR_BSF_NOT_FOUND;
    const audio::BsfPtr reader(made);
    const audio::PacketPtr packet(av_packet_clone(first));
    if (error_ >= 0 && packet == nullptr) {
        error_ = AVERROR(ENOMEM);
    }
    if (error_ >= 0) {
        error_ = avcodec_parameters_copy(reader->par_in, video_->codecpar);
    }
    if (error_ >= 0) {
        error_ = av_bsf_init(reader.get());
    }
    if (error_ >= 0) {
        error_ = av_bsf_send_packet(reader.get(), packet.get());
    }
    if (error_ >= 0) {
        error_ = av_bsf_receive_packet(reader.get(), packet.get());
    }
    if (error_ < 0) {
        return false;
    }
    std::size_t size = 0;
    const std::uint8_t* sets = av_packet_get_side_data(packet.get(), AV_PKT_DATA_NEW_EXTRADATA, &size);
    if (sets == nullptr) {
        error_ = AVERROR_INVALIDDATA;
        return false;
    }
    AVCodecParameters* par = video_->codecpar;
    av_freep(&par->extradata);
    par->extradata_size = 0;
    par->extradata = static_cast<std::uint8_t*>(av_mallocz(size + AV_INPUT_BUFFER_PADDING_SIZE));
    if (par->extradata == nullptr) {
        error_ = AVERROR(ENOMEM);
        return false;
    }
    std::memcpy(par->extradata, sets, size);
    par->extradata_size = static_cast<int>(size);
    return true;
}

bool Muxer::write(AVPacket* packet, AVStream* to, const AVRational& from)
{
    av_packet_rescale_ts(packet, from, to->time_base);
    packet->stream_index = to->index;
    error_ = av_interleaved_write_frame(ctx_, packet);
    return error_ >= 0;
}

bool Muxer::write_video(AVPacket* packet)
{
    return (begun_ || (take_parameter_sets(packet) && begin()))
           && write(packet, video_, video_codec_->time_base);
}

bool Muxer::write_sound(AVPacket* packet)
{
    return !begun_ || write(packet, sound_, sound_codec_->time_base);
}

void Muxer::finish()
{
    if (begun_ && error_ >= 0) {
        (void)av_write_trailer(ctx_);
    }
}

}  // namespace seventhslide::stream
