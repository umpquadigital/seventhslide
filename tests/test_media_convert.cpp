// Converting media: what ffprobe says, the ffmpeg command for each choice,
// its progress, and the new file's name. Pure, but for one run of the real
// ffmpeg where it is installed.

#include <catch2/catch_test_macros.hpp>

#include "fake_ffmpeg.hpp"
#include "file_test_helpers.hpp"
#include "real_ffmpeg.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/media/convert.hpp>
#include <seventhslide/platform/paths.hpp>
#include <seventhslide/platform/tools.hpp>

#include <QByteArray>

#include <algorithm>
#include <variant>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace seventhslide::media;
using nlohmann::json;
using seventhslide::test::run_tool;

namespace {

constexpr std::string_view k_video_json = R"({
    "streams": [
        {"codec_type": "video", "codec_name": "h264", "width": 1920, "height": 1080,
         "r_frame_rate": "30000/1001", "avg_frame_rate": "30000/1001"},
        {"codec_type": "audio", "codec_name": "aac", "sample_rate": "48000", "channels": 2}
    ],
    "format": {"duration": "12.500000", "size": "4500000", "bit_rate": "2880000"}
})";

constexpr std::string_view k_audio_json = R"({
    "streams": [
        {"codec_type": "video", "codec_name": "mjpeg", "width": 600, "height": 600,
         "disposition": {"attached_pic": 1}},
        {"codec_type": "audio", "codec_name": "mp3"}
    ],
    "format": {"duration": "200.0", "size": "3200000", "bit_rate": "128000"}
})";

constexpr std::string_view k_image_json = R"({
    "streams": [{"codec_type": "video", "codec_name": "png", "width": 800, "height": 600,
                 "avg_frame_rate": "0/0", "r_frame_rate": "25/1"}],
    "format": {"size": "120000"}
})";

MediaProbe hd_video()
{
    return *parse_probe(k_video_json);
}

bool has(const std::vector<std::string>& args, std::string_view a, std::string_view b)
{
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == a && args[i + 1] == b) {
            return true;
        }
    }
    return false;
}

bool has(const std::vector<std::string>& args, std::string_view a)
{
    return std::find(args.begin(), args.end(), a) != args.end();
}

/// Whether a choice of ``format`` with these codecs is taken.
bool takes(VideoFormat format, VideoCodec video, AudioCodec audio = AudioCodec::Auto)
{
    return convert_choice_from_json("video",
                                    nlohmann::json{{"format", extension_of(format).substr(1)},
                                                   {"videoCodec", codec_key(video)},
                                                   {"audioCodec", codec_key(audio)}})
        .has_value();
}

bool takes(AudioFormat format, AudioCodec codec)
{
    return convert_choice_from_json("audio",
                                    nlohmann::json{{"format", extension_of(format).substr(1)},
                                                   {"codec", codec_key(codec)}})
        .has_value();
}

/// The format ffmpeg is told to write for ``choice``: ``-f``, just before the
/// output.
std::string muxer_of(const ConvertChoice& choice)
{
    const auto args = ffmpeg_args(choice, hd_video(), "/m/in.mov", "/m/.import-x.part");
    REQUIRE(args.size() >= 3);
    CHECK(args[args.size() - 3] == "-f");
    return args[args.size() - 2];
}

} // namespace

TEST_CASE("ffprobe's JSON reads as a probe", "[convert]")
{
    const auto video = parse_probe(k_video_json);
    REQUIRE(video.has_value());
    CHECK(video->has_video);
    CHECK(video->has_audio);
    CHECK(video->width == 1920);
    CHECK(video->height == 1080);
    CHECK(video->fps > 29.9);
    CHECK(video->fps < 30.0);
    CHECK(video->duration_s == 12.5);
    CHECK(video->size_bytes == 4500000);
    CHECK(video->video_codec == "h264");
    CHECK(video->audio_codec == "aac");
    CHECK(video->sample_rate == 48000);
    CHECK(video->channels == 2);

    // Cover art is not a picture to convert.
    const auto audio = parse_probe(k_audio_json);
    REQUIRE(audio.has_value());
    CHECK_FALSE(audio->has_video);
    CHECK(audio->has_audio);
    CHECK(audio->duration_s == 200.0);
    CHECK(audio->audio_codec == "mp3");

    const auto image = parse_probe(k_image_json);
    REQUIRE(image.has_value());
    CHECK(image->has_video);
    CHECK_FALSE(image->has_audio);
    CHECK(image->height == 600);
    CHECK(image->duration_s == 0.0);
    // 0/0 is unknown; the nominal rate stands in.
    CHECK(image->fps == 25.0);

    CHECK_FALSE(parse_probe("not json").has_value());
    CHECK_FALSE(parse_probe("{}").has_value());
    CHECK_FALSE(parse_probe("[]").has_value());

    const auto args = ffprobe_args("/m/a.mp4");
    CHECK(args.back() == "/m/a.mp4");
    CHECK(has(args, "-print_format", "json"));
    CHECK(has(args, "-show_streams"));
}

TEST_CASE("A video's ffmpeg command follows its choices", "[convert]")
{
    const MediaProbe source = hd_video();
    VideoConvert choice{.height = 720, .format = VideoFormat::Mp4, .quality = Quality::Balanced};
    auto args = ffmpeg_args(choice, source, "/m/in.mov", "/m/.import-x.part");
    CHECK(args.front() == "-hide_banner");
    CHECK(args.back() == "/m/.import-x.part");
    CHECK(has(args, "-i", "/m/in.mov"));
    CHECK(has(args, "-progress", "pipe:1"));
    CHECK(has(args, "-y"));
    CHECK_FALSE(has(args, "-nostdin"));
    CHECK(has(args, "-vf", "scale=-2:720"));
    CHECK(has(args, "-c:v", "libx264"));
    CHECK(has(args, "-crf", "23"));
    CHECK(has(args, "-movflags", "+faststart"));
    CHECK(has(args, "-c:a", "aac"));
    CHECK_FALSE(has(args, "-an"));
    CHECK_FALSE(has(args, "-r"));

    // A preset never scales up; a size typed in is used as it is.
    choice.height = 2160;
    choice.fps = 30;
    choice.quality = Quality::Smaller;
    args = ffmpeg_args(choice, source, "/m/in.mov", "/m/out");
    CHECK_FALSE(has(args, "-vf"));
    CHECK(has(args, "-r", "30"));
    CHECK(has(args, "-crf", "28"));
    choice.exact_height = true;
    args = ffmpeg_args(choice, source, "/m/in.mov", "/m/out");
    CHECK(has(args, "-vf", "scale=-2:2160"));
    CHECK_FALSE(scaled_size(2160, source, false, true).has_value());
    CHECK(scaled_size(2160, source, true, true) == std::pair{3840, 2160});
    CHECK_FALSE(scaled_size(1080, source, true, true).has_value());
    CHECK(scaled_size(480, source, false, true) == std::pair{852, 480});
    CHECK_FALSE(scaled_size(0, source, true, true).has_value());

    choice = VideoConvert{};
    choice.format = VideoFormat::Webm;
    choice.quality = Quality::Better;
    args = ffmpeg_args(choice, source, "/m/in.mov", "/m/out");
    CHECK(has(args, "-c:v", "libvpx-vp9"));
    CHECK(has(args, "-crf", "26"));
    CHECK(has(args, "-c:a", "libopus"));

    choice.format = VideoFormat::Mov;
    args = ffmpeg_args(choice, source, "/m/in.mov", "/m/out");
    CHECK(has(args, "-c:v", "prores_ks"));
    CHECK(has(args, "-profile:v", "3"));
    CHECK(has(args, "-c:a", "pcm_s16le"));

    choice.format = VideoFormat::Mkv;
    args = ffmpeg_args(choice, source, "/m/in.mov", "/m/out");
    CHECK(has(args, "-c:v", "libx264"));
    CHECK_FALSE(has(args, "-movflags"));

    // A source with no sound gets none, whatever the box says.
    MediaProbe silent = source;
    silent.has_audio = false;
    choice = VideoConvert{};
    args = ffmpeg_args(choice, silent, "/m/in.mov", "/m/out");
    CHECK(has(args, "-an"));
}

TEST_CASE("A video with an odd side is cropped to even ones for the codecs that need them",
          "[convert]")
{
    MediaProbe wide = hd_video();
    wide.width = 1919;
    MediaProbe high = hd_video();
    high.height = 1081;
    constexpr std::string_view k_crop = "crop=trunc(iw/2)*2:trunc(ih/2)*2";
    VideoConvert choice{.format = VideoFormat::Mkv};
    for (const VideoCodec codec : {VideoCodec::Auto, VideoCodec::H264, VideoCodec::H265, VideoCodec::Av1}) {
        INFO(codec_key(codec));
        choice.video_codec = codec;
        CHECK(has(ffmpeg_args(choice, wide, "/m/in.mov", "/m/out"), "-vf", k_crop));
        CHECK(has(ffmpeg_args(choice, high, "/m/in.mov", "/m/out"), "-vf", k_crop));
    }
    for (const VideoCodec codec : {VideoCodec::Vp9, VideoCodec::ProRes, VideoCodec::Copy}) {
        INFO(codec_key(codec));
        choice.video_codec = codec;
        CHECK_FALSE(has(ffmpeg_args(choice, wide, "/m/in.mov", "/m/out"), "-vf"));
    }
    // Scaled, its sides come out even by that.
    choice.video_codec = VideoCodec::H264;
    choice.height = 720;
    const auto args = ffmpeg_args(choice, high, "/m/in.mov", "/m/out");
    CHECK(has(args, "-vf", "scale=-2:720"));
    CHECK_FALSE(has(args, k_crop));
}

TEST_CASE("A tall video is named, and scaled, by its shorter side", "[convert]")
{
    // A phone's 1080p, held upright.
    MediaProbe tall = hd_video();
    std::swap(tall.width, tall.height);
    CHECK_FALSE(scaled_size(1080, tall, false, true).has_value());
    CHECK(scaled_size(720, tall, false, true) == std::pair{720, 1280});
    VideoConvert choice;
    choice.height = 720;
    auto args = ffmpeg_args(choice, tall, "/m/in.mp4", "/m/out");
    CHECK(has(args, "-vf", "scale=720:-2"));
    CHECK(converted_title("Testimony.mp4", choice, tall, ".mp4") == "Testimony (720p).mp4");
    // Its own 1080 is no change; 1920 is not offered, and would keep it.
    choice.height = 1080;
    CHECK_FALSE(has(ffmpeg_args(choice, tall, "/m/in.mp4", "/m/out"), "-vf"));
    choice.height = 2160;
    CHECK_FALSE(has(ffmpeg_args(choice, tall, "/m/in.mp4", "/m/out"), "-vf"));
    // A size typed in is the height, as it is.
    choice.height = 1280;
    choice.exact_height = true;
    args = ffmpeg_args(choice, tall, "/m/in.mp4", "/m/out");
    CHECK(has(args, "-vf", "scale=-2:1280"));
    CHECK(converted_title("Testimony.mp4", choice, tall, ".mp4") == "Testimony (720p).mp4");

    // A tall image: its shorter side, and the size it comes out at.
    const MediaProbe portrait{.has_video = true, .width = 3024, .height = 4032};
    ImageConvert image;
    image.height = 1080;
    CHECK(has(ffmpeg_args(image, portrait, "/m/in.png", "/m/out"), "-vf", "scale=1080:-1"));
    CHECK(converted_title("Choir.png", image, portrait, ".png") == "Choir (1080 \u00d7 1440, JPEG).jpg");
}

TEST_CASE("A video stored sideways reads as it plays", "[convert]")
{
    // An older phone: a rotate tag.
    auto probe = parse_probe(R"({"streams": [{"codec_type": "video", "width": 1920,
        "height": 1080, "tags": {"rotate": "90"}}], "format": {}})");
    REQUIRE(probe.has_value());
    CHECK(probe->width == 1080);
    CHECK(probe->height == 1920);
    // A newer one: a display matrix, turning the other way.
    probe = parse_probe(R"({"streams": [{"codec_type": "video", "width": 1920,
        "height": 1080, "side_data_list": [{"side_data_type": "Display Matrix",
        "rotation": -90}]}], "format": {}})");
    REQUIRE(probe.has_value());
    CHECK(probe->width == 1080);
    CHECK(probe->height == 1920);
    // Upside down is the same shape.
    probe = parse_probe(R"({"streams": [{"codec_type": "video", "width": 1920,
        "height": 1080, "side_data_list": [{"rotation": 180}]}], "format": {}})");
    REQUIRE(probe.has_value());
    CHECK(probe->width == 1920);
    CHECK(probe->height == 1080);
}

TEST_CASE("An audio file's and an image's ffmpeg commands follow their choices", "[convert]")
{
    const MediaProbe song = *parse_probe(k_audio_json);
    AudioConvert audio;
    audio.format = AudioFormat::Mp3;
    auto args = ffmpeg_args(audio, song, "/m/in.flac", "/m/out");
    CHECK(has(args, "-vn"));
    CHECK(has(args, "-c:a", "libmp3lame"));
    CHECK(has(args, "-b:a", "192k"));
    audio.bitrate_kbps = 128;
    args = ffmpeg_args(audio, song, "/m/in.flac", "/m/out");
    CHECK(has(args, "-b:a", "128k"));
    audio.format = AudioFormat::Ogg;
    audio.bitrate_kbps = 0;
    args = ffmpeg_args(audio, song, "/m/in.flac", "/m/out");
    CHECK(has(args, "-c:a", "libopus"));
    CHECK(has(args, "-b:a", "128k"));
    // Opus refuses 44.1 kHz, and plays at 48 kHz whatever it is given.
    audio.sample_rate = 44100;
    CHECK_FALSE(has(ffmpeg_args(audio, song, "/m/in.flac", "/m/out"), "-ar"));
    audio.codec = AudioCodec::Vorbis;
    CHECK(has(ffmpeg_args(audio, song, "/m/in.flac", "/m/out"), "-ar", "44100"));
    audio.codec = AudioCodec::Auto;
    audio.sample_rate = 0;
    audio.format = AudioFormat::Flac;
    audio.bitrate_kbps = 320;
    args = ffmpeg_args(audio, song, "/m/in.wav", "/m/out");
    CHECK(has(args, "-c:a", "flac"));
    CHECK_FALSE(has(args, "-b:a"));
    audio.format = AudioFormat::Wav;
    args = ffmpeg_args(audio, song, "/m/in.wav", "/m/out");
    CHECK(has(args, "-c:a", "pcm_s16le"));
    audio.format = AudioFormat::M4a;
    args = ffmpeg_args(audio, song, "/m/in.wav", "/m/out");
    CHECK(has(args, "-c:a", "aac"));

    const MediaProbe picture = *parse_probe(k_image_json);
    ImageConvert image{.format = ImageFormat::Webp, .height = 480};
    args = ffmpeg_args(image, picture, "/m/in.png", "/m/out");
    CHECK(has(args, "-vf", "scale=-1:480"));
    CHECK(has(args, "-frames:v", "1"));
    CHECK(has(args, "-c:v", "libwebp"));
    image.format = ImageFormat::Jpeg;
    image.height = 720;
    args = ffmpeg_args(image, picture, "/m/in.png", "/m/out");
    CHECK_FALSE(has(args, "-vf"));
    CHECK(has(args, "-c:v", "mjpeg"));
    image.format = ImageFormat::Png;
    args = ffmpeg_args(image, picture, "/m/in.jpg", "/m/out");
    CHECK(has(args, "-c:v", "png"));
}

TEST_CASE("The format is given with -f, so a staging name will do", "[convert]")
{
    VideoConvert video;
    video.format = VideoFormat::Mkv;
    CHECK(muxer_of(video) == "matroska");
    video.format = VideoFormat::Mp4;
    CHECK(muxer_of(video) == "mp4");
    AudioConvert audio;
    audio.format = AudioFormat::M4a;
    CHECK(muxer_of(audio) == "ipod");
    audio.format = AudioFormat::Ogg;
    CHECK(muxer_of(audio) == "ogg");
    ImageConvert image;
    CHECK(muxer_of(image) == "image2");
    image.format = ImageFormat::Webp;
    CHECK(muxer_of(image) == "webp");
}

TEST_CASE("ffmpeg's progress lines read as a fraction of the duration", "[convert]")
{
    CHECK(ffmpeg_progress("out_time_us=5000000", 10.0) == 0.5);
    CHECK(ffmpeg_progress("out_time_us=15000000", 10.0) == 1.0);
    CHECK(ffmpeg_progress("out_time_us=-1", 10.0) == 0.0);
    CHECK(ffmpeg_progress("progress=end", 10.0) == 1.0);
    CHECK(ffmpeg_progress("progress=end", 0.0) == 1.0);
    CHECK_FALSE(ffmpeg_progress("progress=continue", 10.0).has_value());
    CHECK_FALSE(ffmpeg_progress("out_time_us=N/A", 10.0).has_value());
    CHECK_FALSE(ffmpeg_progress("out_time_us=5000000", 0.0).has_value());
    CHECK_FALSE(ffmpeg_progress("frame=12", 10.0).has_value());
    CHECK_FALSE(ffmpeg_progress("", 10.0).has_value());
}

TEST_CASE("The new file is titled after the source and what changed", "[convert]")
{
    const MediaProbe source = hd_video();
    VideoConvert video{.height = 720, .format = VideoFormat::Webm};
    CHECK(converted_title("Sunrise.mp4", video, source, ".mp4") == "Sunrise (720p, WebM).webm");
    // A codec that is not the format's own says so.
    video.format = VideoFormat::Mp4;
    video.video_codec = VideoCodec::H265;
    CHECK(converted_title("Sunrise.mp4", video, source, ".mp4") == "Sunrise (720p, H.265).mp4");

    // The same format and nothing scaled: only the encoding changed.
    video = VideoConvert{};
    CHECK(converted_title("Sunrise.MP4", video, source, ".MP4") == "Sunrise (converted).mp4");
    video.fps = 30;  // the source's own rate, near enough
    CHECK(converted_title("Sunrise.mp4", video, source, ".mp4") == "Sunrise (converted).mp4");
    video.fps = 60;
    CHECK(converted_title("Sunrise.mp4", video, source, ".mp4") == "Sunrise (60 fps).mp4");

    // A title with no extension, and a title whose dot is not one.
    CHECK(converted_title("Sunrise", video, source, ".mp4") == "Sunrise (60 fps).mp4");
    CHECK(converted_title("Vol. 2 Highlights", video, source, ".mp4")
          == "Vol. 2 Highlights (60 fps).mp4");
    CHECK(converted_title("v2.0", video, source, ".mp4") == "v2.0 (60 fps).mp4");

    AudioConvert audio{.format = AudioFormat::Mp3, .bitrate_kbps = 128};
    const MediaProbe song = *parse_probe(k_audio_json);
    CHECK(converted_title("Prelude in G.flac", audio, song, ".flac")
          == "Prelude in G (MP3, 128 kbps).mp3");
    audio.format = AudioFormat::Flac;
    CHECK(converted_title("Prelude in G.flac", audio, song, ".flac")
          == "Prelude in G (converted).flac");

    ImageConvert image{.format = ImageFormat::Jpeg, .height = 480};
    const MediaProbe picture = *parse_probe(k_image_json);
    CHECK(converted_title("sunrise.jpeg", image, picture, ".jpeg") == "sunrise (640 \u00d7 480).jpg");
    CHECK(converted_title("sunrise.png", image, picture, ".png") == "sunrise (640 \u00d7 480, JPEG).jpg");
    CHECK(extension_of(ConvertChoice{image}) == ".jpg");
    CHECK(format_display_name(extension_of(ImageFormat::Webp)) == "WebP");
    CHECK(format_display_name(extension_of(AudioFormat::Ogg)) == "Ogg");
}

TEST_CASE("A dialog's choice reads from JSON", "[convert]")
{
    auto video = convert_choice_from_json(
        "video", json{{"format", "WebM"}, {"height", 720}, {"quality", "better"}, {"fps", 30},
                      {"videoCodec", "av1"}, {"audioCodec", "vorbis"}, {"audioBitrate", 160}});
    REQUIRE(video.has_value());
    REQUIRE(std::holds_alternative<VideoConvert>(*video));
    const auto& v = std::get<VideoConvert>(*video);
    CHECK(v.format == VideoFormat::Webm);
    CHECK(v.height == 720);
    CHECK(v.quality == Quality::Better);
    CHECK(v.fps == 30);
    CHECK(v.video_codec == VideoCodec::Av1);
    CHECK(v.audio_codec == AudioCodec::Vorbis);
    CHECK(v.audio_bitrate_kbps == 160);
    CHECK_FALSE(v.exact_height);

    // Defaults for what is missing.
    video = convert_choice_from_json("video", json::object());
    REQUIRE(video.has_value());
    CHECK(std::get<VideoConvert>(*video) == VideoConvert{});

    auto audio = convert_choice_from_json("audio", json{{"format", "ogg"}, {"bitrate", 96}});
    REQUIRE(audio.has_value());
    CHECK(std::get<AudioConvert>(*audio).format == AudioFormat::Ogg);
    CHECK(std::get<AudioConvert>(*audio).bitrate_kbps == 96);

    auto image = convert_choice_from_json("image", json{{"format", "jpeg"}, {"height", 1080}});
    REQUIRE(image.has_value());
    CHECK(std::get<ImageConvert>(*image).format == ImageFormat::Jpeg);
    CHECK(std::get<ImageConvert>(*image).height == 1080);
    image = convert_choice_from_json("image", json{{"format", "webp"}});
    REQUIRE(image.has_value());
    CHECK(std::get<ImageConvert>(*image).format == ImageFormat::Webp);

    CHECK_FALSE(convert_choice_from_json("video", json{{"format", "avi"}}).has_value());
    CHECK_FALSE(convert_choice_from_json("video", json{{"quality", "best"}}).has_value());
    CHECK_FALSE(convert_choice_from_json("audio", json{{"format", "mp4"}}).has_value());
    CHECK_FALSE(convert_choice_from_json("song", json::object()).has_value());
    CHECK_FALSE(convert_choice_from_json("video", json::array()).has_value());
}

TEST_CASE("A replacement keeps the title with the new extension", "[convert]")
{
    VideoConvert video;
    video.format = VideoFormat::Webm;
    CHECK(replacement_title("Sunrise.mp4", video) == "Sunrise.webm");
    CHECK(replacement_title("Sunrise", video) == "Sunrise.webm");
    CHECK(replacement_title("Vol. 2 Highlights", video) == "Vol. 2 Highlights.webm");
    ImageConvert image;
    CHECK(replacement_title("logo.PNG", image) == "logo.jpg");
}

TEST_CASE("Sizes and lengths read as the dialog shows them", "[convert]")
{
    CHECK(format_file_size(0) == "0 KB");
    CHECK(format_file_size(-5) == "0 KB");
    CHECK(format_file_size(820'000) == "820 KB");
    CHECK(format_file_size(4'500'000) == "4.5 MB");
    CHECK(format_file_size(45'000'000) == "45 MB");
    CHECK(format_file_size(1'200'000'000) == "1.2 GB");
    CHECK(format_file_size(3'000'000'000'000) == "3000 GB");

    CHECK(format_duration(0).empty());
    CHECK(format_duration(-1).empty());
    CHECK(format_duration(12.4) == "0:12");
    CHECK(format_duration(185) == "3:05");
    CHECK(format_duration(3723) == "1:02:03");
}

TEST_CASE("Each codec has its encoder, and only what its format holds is taken", "[convert]")
{
    const MediaProbe source = hd_video();
    VideoConvert v;
    v.video_codec = VideoCodec::H265;
    auto args = ffmpeg_args(v, source, "/m/in", "/m/out");
    CHECK(has(args, "-c:v", "libx265"));
    CHECK(has(args, "-crf", "28"));
    CHECK(has(args, "-tag:v", "hvc1"));
    v.format = VideoFormat::Mkv;
    CHECK_FALSE(has(ffmpeg_args(v, source, "/m/in", "/m/out"), "-tag:v"));
    v.video_codec = VideoCodec::Av1;
    args = ffmpeg_args(v, source, "/m/in", "/m/out");
    CHECK(has(args, "-c:v", "libsvtav1"));
    CHECK(has(args, "-crf", "34"));
    v.video_codec = VideoCodec::Copy;
    v.audio_codec = AudioCodec::Flac;
    args = ffmpeg_args(v, source, "/m/in", "/m/out");
    CHECK(has(args, "-c:v", "copy"));
    CHECK_FALSE(has(args, "-pix_fmt"));
    CHECK(has(args, "-c:a", "flac"));
    v.audio_codec = AudioCodec::Opus;
    v.audio_bitrate_kbps = 96;
    CHECK(has(ffmpeg_args(v, source, "/m/in", "/m/out"), "-b:a", "96k"));

    CHECK(takes(VideoFormat::Mp4, VideoCodec::H265));
    CHECK_FALSE(takes(VideoFormat::Mp4, VideoCodec::Vp9));
    CHECK_FALSE(takes(VideoFormat::Webm, VideoCodec::H264));
    CHECK(takes(VideoFormat::Mov, VideoCodec::ProRes));
    CHECK(takes(VideoFormat::Mkv, VideoCodec::Vp9));
    CHECK(takes(VideoFormat::Webm, VideoCodec::Auto, AudioCodec::Vorbis));
    CHECK_FALSE(takes(VideoFormat::Webm, VideoCodec::Auto, AudioCodec::Aac));
    CHECK(takes(VideoFormat::Mov, VideoCodec::Auto, AudioCodec::Alac));
    CHECK_FALSE(takes(VideoFormat::Mkv, VideoCodec::Auto, AudioCodec::Alac));
    CHECK(takes(AudioFormat::M4a, AudioCodec::Alac));
    CHECK_FALSE(takes(AudioFormat::Mp3, AudioCodec::Aac));
    CHECK(takes(AudioFormat::Ogg, AudioCodec::Vorbis));
    CHECK(takes(AudioFormat::Wav, AudioCodec::Copy));

    CHECK_FALSE(convert_choice_from_json("video", json{{"videoCodec", "divx"}}).has_value());
    // A picture kept as it is cannot be resized or retimed.
    CHECK_FALSE(convert_choice_from_json("video", json{{"videoCodec", "copy"}, {"height", 720}})
                    .has_value());
    CHECK(convert_choice_from_json("video", json{{"videoCodec", "copy"}}).has_value());
    // Heights: even for video, and within reason.
    CHECK(std::get<VideoConvert>(*convert_choice_from_json("video", json{{"height", 721}})).height
          == 720);
    CHECK_FALSE(convert_choice_from_json("video", json{{"height", 4}}).has_value());
    CHECK_FALSE(convert_choice_from_json("image", json{{"height", 99999}}).has_value());
}

TEST_CASE("A video can become a sound file, with the sound's own choices", "[convert]")
{
    const auto choice = convert_choice_from_json(
        "video", json{{"format", "m4a"}, {"codec", "alac"}, {"sampleRate", 48000},
                      {"channels", 1}});
    REQUIRE(choice.has_value());
    REQUIRE(std::holds_alternative<AudioConvert>(*choice));
    const auto& a = std::get<AudioConvert>(*choice);
    CHECK(a.format == AudioFormat::M4a);
    CHECK(a.codec == AudioCodec::Alac);
    CHECK(a.sample_rate == 48000);
    CHECK(a.channels == 1);

    const MediaProbe source = hd_video();
    const auto args = ffmpeg_args(*choice, source, "/m/in.mp4", "/m/out");
    CHECK(has(args, "-vn"));
    CHECK(has(args, "-c:a", "alac"));
    CHECK_FALSE(has(args, "-b:a"));
    CHECK(has(args, "-ar", "48000"));
    CHECK(has(args, "-ac", "1"));
    CHECK(converted_title("Sunrise.mp4", *choice, source, ".mp4") == "Sunrise (M4A, ALAC, mono).m4a");

    CHECK_FALSE(convert_choice_from_json("video", json{{"format", "mp3"}, {"codec", "aac"}})
                    .has_value());
    CHECK_FALSE(convert_choice_from_json("audio", json{{"channels", 6}}).has_value());
    CHECK_FALSE(convert_choice_from_json("audio", json{{"sampleRate", 100}}).has_value());
}

TEST_CASE("A lossy sound takes a bit rate; Automatic is the format's own codec", "[convert]")
{
    CHECK(sound_is_lossy(VideoFormat::Mp4, AudioCodec::Auto));
    CHECK(sound_is_lossy(VideoFormat::Webm, AudioCodec::Auto));
    CHECK_FALSE(sound_is_lossy(VideoFormat::Mov, AudioCodec::Auto));
    CHECK(sound_is_lossy(VideoFormat::Mov, AudioCodec::Aac));
    CHECK_FALSE(sound_is_lossy(VideoFormat::Mp4, AudioCodec::Alac));
    CHECK_FALSE(sound_is_lossy(VideoFormat::Mkv, AudioCodec::Copy));
    CHECK(sound_is_lossy(VideoFormat::Mkv, AudioCodec::Vorbis));
    CHECK(sound_is_lossy(AudioFormat::Mp3, AudioCodec::Auto));
    CHECK(sound_is_lossy(AudioFormat::M4a, AudioCodec::Auto));
    CHECK(sound_is_lossy(AudioFormat::Ogg, AudioCodec::Auto));
    CHECK_FALSE(sound_is_lossy(AudioFormat::Wav, AudioCodec::Auto));
    CHECK_FALSE(sound_is_lossy(AudioFormat::Flac, AudioCodec::Auto));
    CHECK_FALSE(sound_is_lossy(AudioFormat::M4a, AudioCodec::Alac));
}

TEST_CASE("Codecs and containers read as people call them", "[convert]")
{
    CHECK(codec_display_name("h264") == "H.264");
    CHECK(codec_display_name("hevc") == "H.265");
    CHECK(codec_display_name("pcm_s24le") == "PCM");
    CHECK(codec_display_name("opus") == "Opus");
    CHECK(codec_display_name("wmv3") == "WMV3");
    CHECK(codec_display_name("").empty());
    CHECK(format_display_name(".mp4") == "MP4");
    CHECK(format_display_name("webm") == "WebM");
    CHECK(format_display_name(".JPEG") == "JPEG");
    CHECK(format_display_name(".oga") == "Ogg");
    CHECK(format_display_name("").empty());

    const auto args = frame_args("/m/in.mp4", 4.25, 180, "/tmp/f.jpg");
    CHECK(has(args, "-ss", "4.250"));
    CHECK(has(args, "-frames:v", "1"));
    CHECK(has(args, "-vf", "scale=-2:180"));
    CHECK(args.back() == "/tmp/f.jpg");
}

TEST_CASE("A size is estimated only where a bit rate fixes it", "[convert]")
{
    const MediaProbe song = *parse_probe(k_audio_json);  // 200 s
    AudioConvert audio{.format = AudioFormat::Mp3, .bitrate_kbps = 128};
    CHECK(estimated_bytes(audio, song) == 3200000);
    audio.bitrate_kbps = 0;
    CHECK(estimated_bytes(audio, song) == 4800000);
    audio.format = AudioFormat::Flac;
    CHECK_FALSE(estimated_bytes(audio, song).has_value());
    audio.format = AudioFormat::M4a;
    audio.codec = AudioCodec::Alac;
    CHECK_FALSE(estimated_bytes(audio, song).has_value());
    audio.codec = AudioCodec::Copy;
    CHECK_FALSE(estimated_bytes(audio, song).has_value());
    audio.codec = AudioCodec::Auto;
    MediaProbe unknown = song;
    unknown.duration_s = 0.0;
    audio.format = AudioFormat::Mp3;
    CHECK_FALSE(estimated_bytes(audio, unknown).has_value());
    CHECK_FALSE(estimated_bytes(VideoConvert{}, hd_video()).has_value());
    CHECK_FALSE(estimated_bytes(ImageConvert{}, hd_video()).has_value());
}

TEST_CASE("ffmpeg's list of encoders says which of Convert's it lacks", "[convert]")
{
    using seventhslide::test::encoder_listing;
    CHECK(missing_encoders(encoder_listing()) == MissingEncoders{});
    // Fedora's: libx264rgb and libopenh264 are not libx264.
    CHECK(missing_encoders(encoder_listing({"libx264", "libx265"}))
          == MissingEncoders{"libx264", "libx265"});
    // Names like libvpx, prores, libwebp_anim, opus, vorbis and
    // pcm_s16le_planar stand for none of these.
    CHECK(missing_encoders(encoder_listing({"libvpx-vp9", "prores_ks", "libopus", "libvorbis",
                                            "pcm_s16le", "libwebp", "png"}))
          == MissingEncoders{"libvpx-vp9", "prores_ks", "libopus", "libvorbis", "pcm_s16le", "png",
                             "libwebp"});

    // Windows' line ends, the banner before it, and a flag more than today's.
    std::string windows = encoder_listing({"aac"});
    for (std::size_t at = 0; (at = windows.find('\n', at)) != std::string::npos; at += 2) {
        windows.replace(at, 1, "\r\n");
    }
    CHECK(missing_encoders(windows) == MissingEncoders{"aac"});
    CHECK(missing_encoders("ffmpeg version 6.1.1 Copyright (c)\n" + encoder_listing({"aac"}))
          == MissingEncoders{"aac"});
    CHECK(std::ranges::count(
              *missing_encoders("Encoders:\n V...... = Video\n -------\n V.....D png  PNG\n"), "png")
          == 0);

    // Not a list: nothing is known.
    CHECK_FALSE(missing_encoders("").has_value());
    CHECK_FALSE(missing_encoders("ffmpeg: error while loading shared libraries\n").has_value());
    CHECK_FALSE(missing_encoders("Encoders:\n V..... = Video\n ------\n").has_value());
    CHECK_FALSE(missing_encoders(" V....D libx264   libx264 H.264\n").has_value());
}

TEST_CASE("Every encoder a command names is one that is looked for", "[convert]")
{
    // Lacking everything names every encoder looked for.
    const MissingEncoders all = *missing_encoders("------\n V..... none  nothing\n");
    const MediaProbe source = hd_video();
    MissingEncoders used;
    const auto use = [&](const ConvertChoice& choice) {
        const auto args = ffmpeg_args(choice, source, "/m/in", "/m/out");
        MissingEncoders named;
        for (std::size_t i = 0; i + 1 < args.size(); ++i) {
            if ((args[i] == "-c:v" || args[i] == "-c:a") && args[i + 1] != "copy") {
                named.push_back(args[i + 1]);
            }
        }
        MissingEncoders unmet;
        for (const auto& needed : unmet_encoders(choice, source, all)) {
            unmet.push_back(needed.encoder);
        }
        CHECK(named == unmet);
        used.insert(used.end(), named.begin(), named.end());
    };
    for (const VideoFormat format : k_video_formats) {
        for (const VideoCodec video : offered_video_codecs(format, {})) {
            for (const AudioCodec audio : offered_audio_codecs(format, {})) {
                use(VideoConvert{.format = format, .video_codec = video, .audio_codec = audio});
            }
        }
    }
    for (const AudioFormat format : k_audio_formats) {
        for (const AudioCodec codec : offered_audio_codecs(format, {})) {
            use(AudioConvert{.format = format, .codec = codec});
        }
    }
    for (const ImageFormat format : k_image_formats) {
        ImageConvert c;
        c.format = format;
        use(c);
    }
    for (const auto& encoder : all) {
        INFO(encoder);
        CHECK(std::ranges::count(used, encoder) > 0);
    }
    for (const auto& encoder : used) {
        INFO(encoder);
        CHECK(std::ranges::count(all, encoder) == 1);
    }
}

TEST_CASE("With every encoder, everything is offered and nothing changes", "[convert]")
{
    const MissingEncoders none;
    for (const VideoFormat format : k_video_formats) {
        CHECK(format_offered(format, none, false));
        std::vector<VideoCodec> video;
        for (const VideoCodec c : k_video_codecs) {
            CHECK(made_codec(format, c, none) == c);
            if (takes(format, c)) {
                video.push_back(c);
            }
        }
        CHECK(offered_video_codecs(format, none) == video);
        std::vector<AudioCodec> audio;
        for (const AudioCodec c : k_audio_codecs) {
            CHECK(made_codec(format, c, none) == c);
            if (takes(format, VideoCodec::Auto, c)) {
                audio.push_back(c);
            }
        }
        CHECK(offered_audio_codecs(format, none) == audio);
    }
    for (const AudioFormat format : k_audio_formats) {
        CHECK(format_offered(format, none));
        CHECK(made_codec(format, AudioCodec::Auto, none) == AudioCodec::Auto);
        std::vector<AudioCodec> audio;
        for (const AudioCodec c : k_audio_codecs) {
            if (takes(format, c)) {
                audio.push_back(c);
            }
        }
        CHECK(offered_audio_codecs(format, none) == audio);
    }
    for (const ImageFormat format : k_image_formats) {
        CHECK(format_offered(format, none));
    }
    VideoConvert mp4;
    CHECK(made_choice(mp4, none) == ConvertChoice{mp4});
    CHECK(unmet_encoders(mp4, hd_video(), none).empty());
}

TEST_CASE("Without libx264 and libx265, H.264 and H.265 are not offered", "[convert]")
{
    const MissingEncoders fedora{"libx264", "libx265"};
    for (const VideoFormat format : k_video_formats) {
        // Each still has a codec it can be made with.
        CHECK(format_offered(format, fedora, false));
        const auto codecs = offered_video_codecs(format, fedora);
        CHECK(std::ranges::count(codecs, VideoCodec::H264) == 0);
        CHECK(std::ranges::count(codecs, VideoCodec::H265) == 0);
        CHECK(std::ranges::count(codecs, VideoCodec::Auto) == 1);
        CHECK(std::ranges::count(codecs, VideoCodec::Copy) == 1);
        // Automatic never leads to a missing encoder.
        VideoConvert c;
        c.format = format;
        CHECK(unmet_encoders(made_choice(c, fedora), hd_video(), fedora).empty());
    }
    CHECK(made_codec(VideoFormat::Mp4, VideoCodec::Auto, fedora) == VideoCodec::Av1);
    CHECK(made_codec(VideoFormat::Mkv, VideoCodec::Auto, fedora) == VideoCodec::Vp9);
    CHECK(made_codec(VideoFormat::Webm, VideoCodec::Auto, fedora) == VideoCodec::Auto);
    CHECK(made_codec(VideoFormat::Mov, VideoCodec::Auto, fedora) == VideoCodec::Auto);
    // A codec chosen is not changed for another, nor is Copy.
    CHECK(made_codec(VideoFormat::Mp4, VideoCodec::H264, fedora) == VideoCodec::H264);
    CHECK(made_codec(VideoFormat::Mp4, VideoCodec::Copy, fedora) == VideoCodec::Copy);

    // The command is the one that can be run, and the title says what it made.
    const VideoConvert mp4;
    const ConvertChoice made = made_choice(mp4, fedora);
    const auto args = ffmpeg_args(made, hd_video(), "/m/in.mov", "/m/out");
    CHECK(has(args, "-c:v", "libsvtav1"));
    CHECK(has(args, "-c:a", "aac"));
    CHECK(converted_title("Sunrise.mov", made, hd_video(), ".mov") == "Sunrise (MP4, AV1).mp4");

    VideoConvert h264;
    h264.video_codec = VideoCodec::H264;
    CHECK(unmet_encoders(h264, hd_video(), fedora)
          == std::vector<NeededEncoder>{{"H.264", "libx264"}});
    VideoConvert keep;
    keep.video_codec = VideoCodec::Copy;
    CHECK(unmet_encoders(keep, hd_video(), fedora).empty());
}

TEST_CASE("A format none of whose codecs can be made is not offered", "[convert]")
{
    // No picture codec for MP4; Copy needs no encoder, and alone does not
    // make it one to offer.
    const MissingEncoders no_mp4{"libx264", "libx265", "libsvtav1"};
    CHECK_FALSE(format_offered(VideoFormat::Mp4, no_mp4, false));
    CHECK_FALSE(format_offered(VideoFormat::Mp4, no_mp4, true));
    CHECK(offered_video_codecs(VideoFormat::Mp4, no_mp4)
          == std::vector<VideoCodec>{VideoCodec::Copy});
    CHECK(format_offered(VideoFormat::Webm, no_mp4, false));
    CHECK(made_codec(VideoFormat::Mkv, VideoCodec::Auto, no_mp4) == VideoCodec::Vp9);
    // One that gets through is named by its usual codec.
    CHECK(unmet_encoders(made_choice(VideoConvert{}, no_mp4), hd_video(), no_mp4)
          == std::vector<NeededEncoder>{{"H.264", "libx264"}});

    // No sound codec for WebM: not for a source with sound, which is not
    // left out of what it makes.
    const MissingEncoders no_webm_sound{"libopus", "libvorbis"};
    CHECK_FALSE(format_offered(VideoFormat::Webm, no_webm_sound, false));
    CHECK(format_offered(VideoFormat::Webm, no_webm_sound, true));
    CHECK(format_offered(VideoFormat::Mp4, no_webm_sound, false));
    CHECK_FALSE(format_offered(AudioFormat::Ogg, no_webm_sound));
    VideoConvert webm;
    webm.format = VideoFormat::Webm;
    MediaProbe silent = hd_video();
    silent.has_audio = false;
    CHECK(unmet_encoders(webm, silent, no_webm_sound).empty());
    CHECK(unmet_encoders(webm, hd_video(), no_webm_sound)
          == std::vector<NeededEncoder>{{"Opus", "libopus"}});

    // Sound with another codec to make it with.
    CHECK(made_codec(AudioFormat::Ogg, AudioCodec::Auto, {"libopus"}) == AudioCodec::Vorbis);
    CHECK(made_codec(AudioFormat::M4a, AudioCodec::Auto, {"aac"}) == AudioCodec::Alac);
    CHECK(made_codec(VideoFormat::Mov, AudioCodec::Auto, {"pcm_s16le"}) == AudioCodec::Aac);
    CHECK(offered_audio_codecs(AudioFormat::M4a, {"aac"})
          == std::vector<AudioCodec>{AudioCodec::Auto, AudioCodec::Copy, AudioCodec::Alac});
    // MP3 has one alone.
    CHECK_FALSE(format_offered(AudioFormat::Mp3, {"libmp3lame"}));
    CHECK(made_codec(AudioFormat::Mp3, AudioCodec::Auto, {"libmp3lame"}) == AudioCodec::Auto);
    CHECK(unmet_encoders(AudioConvert{}, hd_video(), {"libmp3lame"})
          == std::vector<NeededEncoder>{{"MP3", "libmp3lame"}});

    ImageConvert webp;
    webp.format = ImageFormat::Webp;
    CHECK_FALSE(format_offered(ImageFormat::Webp, {"libwebp"}));
    CHECK(format_offered(ImageFormat::Png, {"libwebp"}));
    CHECK(unmet_encoders(webp, hd_video(), {"libwebp"})
          == std::vector<NeededEncoder>{{"WebP", "libwebp"}});

    // With nothing at all, nothing.
    const MissingEncoders all = *missing_encoders("------\n V..... none  nothing\n");
    for (const VideoFormat format : k_video_formats) {
        CHECK_FALSE(format_offered(format, all, true));
    }
    for (const AudioFormat format : k_audio_formats) {
        CHECK_FALSE(format_offered(format, all));
    }
    for (const ImageFormat format : k_image_formats) {
        CHECK_FALSE(format_offered(format, all));
    }
}

TEST_CASE("An encoder ffmpeg does not know is read from its error", "[convert]")
{
    VideoConvert h265;
    h265.video_codec = VideoCodec::H265;
    const NeededEncoder x265{"H.265", "libx265"};
    // ffmpeg 4's words, and 6's after other lines.
    CHECK(refused_encoder(h265, hd_video(), "Unknown encoder 'libx265'") == x265);
    CHECK(refused_encoder(h265, hd_video(),
                          "a warning\n[vost#0:0 @ 0x5581] Unknown encoder 'libx265'\n"
                          "[vost#0:0 @ 0x5581] Error selecting an encoder")
          == x265);
    CHECK_FALSE(refused_encoder(h265, hd_video(), "Unknown encoder 'libx264'").has_value());
    CHECK_FALSE(refused_encoder(h265, hd_video(), "No space left on device").has_value());
}

TEST_CASE("The real ffmpeg accepts the commands", "[convert]")
{
    const seventhslide::platform::Paths paths;
    const auto search = seventhslide::platform::ToolSearch::from(paths, {});
    const auto ffmpeg = seventhslide::platform::find_tool("ffmpeg", search);
    const auto ffprobe = seventhslide::platform::find_tool("ffprobe", search);
    if (!ffmpeg || !ffprobe) {
        SKIP("no ffmpeg and ffprobe here");
    }
    if (!seventhslide::test::ffmpeg_has_encoder(ffmpeg->path, "libx264")) {
        SKIP("the ffmpeg here has no libx264, which the source, MKV and MP4 are made with");
    }
    const auto probed = [&](const fs::path& file) {
        INFO(file.string());
        std::string printed;
        REQUIRE(run_tool(ffprobe->path, ffprobe_args(file), &printed));
        const auto found = parse_probe(printed);
        REQUIRE(found.has_value());
        return *found;
    };
    const seventhslide::test::TempDir tmp;
    // A second of test pattern with a tone.
    const fs::path source = tmp.path / "src.mp4";
    REQUIRE(run_tool(ffmpeg->path,
                     {"-hide_banner", "-v", "error", "-y", "-f", "lavfi", "-i",
                      "testsrc=duration=1:size=128x96:rate=10", "-f", "lavfi", "-i",
                      "sine=duration=1", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "aac",
                      "-shortest", source.string()}));

    // A list of other files, whatever it is called, is not read as them.
    const fs::path list = tmp.path / "list.mp4";
    seventhslide::test::write_file(list, "ffconcat version 1.0\nfile src.mp4\n");
    const fs::path taken = tmp.path / "taken.part";
    CHECK_FALSE(run_tool(ffprobe->path, ffprobe_args(list)));
    CHECK_FALSE(run_tool(ffmpeg->path, frame_args(list, 0.0, 90, taken)));
    CHECK_FALSE(run_tool(ffmpeg->path, ffmpeg_args(VideoConvert{}, probed(source), list, taken)));

    // Converts ``from``, whose probe is ``of``, into ``name``, and probes the new file.
    const auto convert = [&](const ConvertChoice& choice, const MediaProbe& of, const fs::path& from,
                             const char* name) {
        INFO(name);
        const fs::path to = tmp.path / name;
        REQUIRE(run_tool(ffmpeg->path, ffmpeg_args(choice, of, from, to)));
        return probed(to);
    };

    const auto probe = probed(source);
    CHECK(probe.has_video);
    CHECK(probe.has_audio);
    CHECK(probe.height == 96);
    CHECK(probe.duration_s > 0.5);

    const VideoConvert video{.height = 120,  // above the source, typed in: used as it is
                             .exact_height = true,
                             .format = VideoFormat::Mkv};
    const auto converted = convert(video, probe, source, ".import-mkv.part");
    CHECK(converted.has_video);
    CHECK(converted.has_audio);
    CHECK(converted.height == 120);

    // Stored sideways with a note to turn it: read upright, and scaled as it
    // plays (ffmpeg turns it before the scale).
    const fs::path sideways = tmp.path / "sideways.mp4";
    REQUIRE(run_tool(ffmpeg->path,
                     {"-hide_banner", "-v", "error", "-y", "-display_rotation", "90", "-i",
                      source.string(), "-c", "copy", sideways.string()}));
    const auto upright = probed(sideways);
    CHECK(upright.width == 96);
    CHECK(upright.height == 128);
    VideoConvert smaller{.height = 48, .format = VideoFormat::Mp4};
    const auto made = convert(smaller, upright, sideways, ".import-turned.part");
    CHECK(made.width == 48);
    CHECK(made.height == 64);

    // Odd sides, which H.264 holds in this source's 4:4:4 but not in 4:2:0.
    const fs::path odd = tmp.path / "odd.mp4";
    REQUIRE(run_tool(ffmpeg->path,
                     {"-hide_banner", "-v", "error", "-y", "-f", "lavfi", "-i",
                      "testsrc=duration=1:size=127x95:rate=10", "-c:v", "libx264", "-pix_fmt",
                      "yuv444p", odd.string()}));
    const auto odd_probe = probed(odd);
    CHECK(odd_probe.width == 127);
    const fs::path evened = tmp.path / ".import-evened.part";
    REQUIRE(run_tool(ffmpeg->path, ffmpeg_args(VideoConvert{}, odd_probe, odd, evened)));
    const auto even = probed(evened);
    CHECK(even.width == 126);
    CHECK(even.height == 94);

    // A video's sound, as it is, into M4A: no picture, no re-encoding.
    AudioConvert extract{.format = AudioFormat::M4a, .codec = AudioCodec::Copy};
    const auto extracted = convert(extract, probe, source, ".import-m4a.part");
    CHECK_FALSE(extracted.has_video);
    CHECK(extracted.has_audio);
    CHECK(extracted.audio_codec == "aac");

    AudioConvert audio;
    audio.format = AudioFormat::Wav;
    const auto sound = convert(audio, probe, source, ".import-wav.part");
    CHECK_FALSE(sound.has_video);
    CHECK(sound.has_audio);

    ImageConvert image{.format = ImageFormat::Png, .height = 48};
    const auto still = convert(image, probe, source, ".import-png.part");
    CHECK(still.height == 48);
    CHECK(still.width == 64);

    // A picture's own kinds of file are read too.
    image.format = ImageFormat::Jpeg;
    CHECK(convert(image, still, tmp.path / ".import-png.part", ".import-jpg.part").height == 48);

    // A phone's photo: a JPEG with an index of the pictures in it, here of one.
    std::string photo = seventhslide::test::read_file(tmp.path / ".import-jpg.part");
    REQUIRE(photo.size() < 0x10000);
    QByteArray index = QByteArray::fromHex(
        "ffe2003c4d50460049492a0008000000020001b00400010000000100000002b0070010000000"
        "260000000000000000000320");
    index.append(static_cast<char>(photo.size() & 0xff));
    index.append(static_cast<char>(photo.size() >> 8));
    index.append(10, '\0');
    photo.insert(2, index.toStdString());
    seventhslide::test::write_file(tmp.path / "photo.jpg", photo);
    image.format = ImageFormat::Png;
    CHECK(convert(image, probed(tmp.path / "photo.jpg"), tmp.path / "photo.jpg", ".import-photo.part").height
          == 48);
}
