// Cross-check src/render/include/seventhslide/render/ndi_abi.hpp against the
// genuine NDI SDK headers.
//
// This translation unit is compiled ONLY when the developer opts in:
//
//     cmake -B build -DSEVENTHSLIDE_NDI_VERIFY_ABI=ON -DNDI_SDK_DIR=/path/to/sdk
//
// It is never part of the normal build, never part of CI, and produces no
// object code that ships. It exists so that our hand-written ABI shim - which
// lets SeventhSlide avoid vendoring or redistributing any NDI SDK material -
// can be proven correct on a machine that does have the SDK installed.
//
// Run it once after touching ndi_abi.hpp. Everything here is compile-time; a
// successful compile is a passing check.

#include <seventhslide/render/ndi_abi.hpp>

#include <Processing.NDI.Lib.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace ss = seventhslide::render::ndi;

/// Our struct ``T`` is as large as the SDK's.
#define SAME_SIZE(T) \
    static_assert(sizeof(ss::T) == sizeof(NDIlib_##T), #T " size drifted from the SDK")
/// Its field ``f`` is where the SDK's is.
#define SAME_FIELD(T, f) static_assert(offsetof(ss::T, f) == offsetof(NDIlib_##T, f))
/// Our entry point ``f`` is called as the SDK's is (see "Function signatures").
#define SAME_CALL(f) \
    static_assert(std::is_same_v<decltype(ss::Api::f), normalized_fn_t<decltype(&NDIlib_##f)>>)

// ---------------------------------------------------------------------------
// NDIlib_send_create_t
// ---------------------------------------------------------------------------
SAME_SIZE(send_create_t);
SAME_FIELD(send_create_t, p_ndi_name);
SAME_FIELD(send_create_t, p_groups);
SAME_FIELD(send_create_t, clock_video);
SAME_FIELD(send_create_t, clock_audio);

// ---------------------------------------------------------------------------
// NDIlib_video_frame_v2_t
// ---------------------------------------------------------------------------
SAME_SIZE(video_frame_v2_t);
SAME_FIELD(video_frame_v2_t, xres);
SAME_FIELD(video_frame_v2_t, yres);
SAME_FIELD(video_frame_v2_t, FourCC);
SAME_FIELD(video_frame_v2_t, frame_rate_N);
SAME_FIELD(video_frame_v2_t, frame_rate_D);
SAME_FIELD(video_frame_v2_t, picture_aspect_ratio);
SAME_FIELD(video_frame_v2_t, frame_format_type);
SAME_FIELD(video_frame_v2_t, timecode);
SAME_FIELD(video_frame_v2_t, p_data);
SAME_FIELD(video_frame_v2_t, line_stride_in_bytes);
SAME_FIELD(video_frame_v2_t, p_metadata);
SAME_FIELD(video_frame_v2_t, timestamp);

// ---------------------------------------------------------------------------
// NDIlib_audio_frame_v3_t
// ---------------------------------------------------------------------------
SAME_SIZE(audio_frame_v3_t);
SAME_FIELD(audio_frame_v3_t, sample_rate);
SAME_FIELD(audio_frame_v3_t, no_channels);
SAME_FIELD(audio_frame_v3_t, no_samples);
SAME_FIELD(audio_frame_v3_t, timecode);
SAME_FIELD(audio_frame_v3_t, FourCC);
SAME_FIELD(audio_frame_v3_t, p_data);
SAME_FIELD(audio_frame_v3_t, channel_stride_in_bytes);
SAME_FIELD(audio_frame_v3_t, p_metadata);
SAME_FIELD(audio_frame_v3_t, timestamp);

// ---------------------------------------------------------------------------
// Enum / constant values
// ---------------------------------------------------------------------------
static_assert(ss::k_fourcc_bgra == static_cast<std::int32_t>(NDIlib_FourCC_video_type_BGRA));
static_assert(ss::k_fourcc_bgrx == static_cast<std::int32_t>(NDIlib_FourCC_video_type_BGRX));
static_assert(ss::k_fourcc_fltp == static_cast<std::int32_t>(NDIlib_FourCC_audio_type_FLTP));

static_assert(ss::k_format_progressive
              == static_cast<std::int32_t>(NDIlib_frame_format_type_progressive));

static_assert(ss::k_timecode_synthesize == NDIlib_send_timecode_synthesize);

// Struct fields and a call's answer are typed as int32_t on our side; make sure
// the SDK's enums really are 4 bytes and not promoted to something wider.
static_assert(sizeof(NDIlib_FourCC_video_type_e) == 4);
static_assert(sizeof(NDIlib_frame_format_type_e) == 4);
static_assert(sizeof(NDIlib_FourCC_audio_type_e) == 4);
static_assert(sizeof(NDIlib_frame_type_e) == 4);

// ---------------------------------------------------------------------------
// Function signatures
//
// The SDK spells each handle as a pointer to an opaque struct and uses its own
// struct tags; our shim uses void* and our own tags. Those are ABI-identical
// (the layouts of the structs we define are compared here too), so we normalize
// the spelling and then compare the whole signature. That still catches the
// mistakes that actually corrupt a call: wrong return type, wrong arity, or a
// wrong scalar parameter type.
// ---------------------------------------------------------------------------
namespace {

template <typename T>
struct normalize {
    using type = T;
};
template <>
struct normalize<NDIlib_send_instance_t> {
    using type = ss::send_instance_t;
};
template <>
struct normalize<const NDIlib_send_create_t*> {
    using type = const ss::send_create_t*;
};
template <>
struct normalize<const NDIlib_video_frame_v2_t*> {
    using type = const ss::video_frame_v2_t*;
};
template <>
struct normalize<const NDIlib_audio_frame_v3_t*> {
    using type = const ss::audio_frame_v3_t*;
};
template <>
struct normalize<NDIlib_find_instance_t> {
    using type = ss::find_instance_t;
};
template <>
struct normalize<const NDIlib_find_create_t*> {
    using type = const ss::find_create_t*;
};
template <>
struct normalize<const NDIlib_source_t*> {
    using type = const ss::source_t*;
};
template <>
struct normalize<NDIlib_recv_instance_t> {
    using type = ss::recv_instance_t;
};
template <>
struct normalize<const NDIlib_recv_create_v3_t*> {
    using type = const ss::recv_create_v3_t*;
};
template <>
struct normalize<NDIlib_video_frame_v2_t*> {
    using type = ss::video_frame_v2_t*;
};
template <>
struct normalize<NDIlib_audio_frame_v3_t*> {
    using type = ss::audio_frame_v3_t*;
};
template <>
struct normalize<NDIlib_metadata_frame_t*> {
    using type = ss::metadata_frame_t*;
};
template <>
struct normalize<NDIlib_frame_type_e> {
    using type = std::int32_t;
};

template <typename T>
struct normalized_fn;
template <typename R, typename... A>
struct normalized_fn<R (*)(A...)> {
    using type = typename normalize<R>::type (*)(typename normalize<A>::type...);
};
template <typename T>
using normalized_fn_t = typename normalized_fn<T>::type;

}  // namespace

// The handle substitutions above are only sound if each handle really is a
// plain pointer.
static_assert(std::is_pointer_v<NDIlib_send_instance_t>);
static_assert(sizeof(NDIlib_send_instance_t) == sizeof(ss::send_instance_t));
static_assert(std::is_pointer_v<NDIlib_find_instance_t>);
static_assert(std::is_pointer_v<NDIlib_recv_instance_t>);

SAME_CALL(initialize);
SAME_CALL(destroy);
SAME_CALL(version);
SAME_CALL(is_supported_CPU);
SAME_CALL(send_create);
SAME_CALL(send_destroy);
SAME_CALL(send_send_video_async_v2);
SAME_CALL(send_get_no_connections);
SAME_CALL(send_send_audio_v3);

// ---------------------------------------------------------------------------
// Finding and receiving (live sources)
// ---------------------------------------------------------------------------
SAME_SIZE(source_t);
SAME_FIELD(source_t, p_ndi_name);
SAME_FIELD(source_t, p_url_address);

SAME_SIZE(find_create_t);
SAME_FIELD(find_create_t, show_local_sources);
SAME_FIELD(find_create_t, p_groups);
SAME_FIELD(find_create_t, p_extra_ips);

SAME_SIZE(recv_create_v3_t);
SAME_FIELD(recv_create_v3_t, source_to_connect_to);
SAME_FIELD(recv_create_v3_t, color_format);
SAME_FIELD(recv_create_v3_t, bandwidth);
SAME_FIELD(recv_create_v3_t, allow_video_fields);
SAME_FIELD(recv_create_v3_t, p_ndi_recv_name);
static_assert(ss::k_recv_color_bgrx_bgra == NDIlib_recv_color_format_BGRX_BGRA);
static_assert(ss::k_recv_bandwidth_lowest == NDIlib_recv_bandwidth_lowest);
static_assert(ss::k_recv_bandwidth_highest == NDIlib_recv_bandwidth_highest);

static_assert(ss::k_frame_video == NDIlib_frame_type_video);
static_assert(ss::k_frame_audio == NDIlib_frame_type_audio);
static_assert(ss::k_frame_error == NDIlib_frame_type_error);

SAME_CALL(find_create_v2);
SAME_CALL(find_destroy);
SAME_CALL(find_get_current_sources);
SAME_CALL(recv_create_v3);
SAME_CALL(recv_destroy);
SAME_CALL(recv_capture_v3);
SAME_CALL(recv_free_video_v2);
SAME_CALL(recv_free_audio_v3);

