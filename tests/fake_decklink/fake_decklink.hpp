#pragma once

// The controls of the stand-in Desktop Video (fake_decklink.cpp), which a
// test reaches with dlsym on the library it loaded. Plain functions and
// structs, so the test and the library need share nothing but this file.

#include <cstdint>

/// What the stand-in card has been asked to do so far.
struct FakeDeckLinkLog {
    /// Stand-in objects handed out and not yet released.
    int live_objects;
    /// Times a frame's bytes were asked for outside StartAccess and
    /// EndAccess, or a frame was shown or released while still accessed.
    int access_faults;

    /// The mode video output is on in, 0 while it is off.
    std::uint32_t output_mode;
    /// Times video output was turned on: a card opened again counts again.
    int video_enables;
    /// The pixel format of the last output frame made.
    std::uint32_t output_format;
    int frames_shown;
    /// The first four bytes of the last frame shown.
    std::uint8_t first_bytes[4];
    /// 0 off, 1 keyed over the card's input, 2 fill and key out.
    int keyer;
    /// Frames shown keyed whose first pixel is opaque black: what a picture
    /// painted for an output that is not keyed looks like there.
    int opaque_black_keyed;
    int keyer_level;
    /// Where internal keying takes captions and timecode from
    /// (bmdDeckLinkConfigInternalKeyingAncillaryDataSource): set while the
    /// configuration it was set through is held, 0 otherwise.
    std::uint32_t ancillary_source;
    /// The channels audio output is on with, 0 while it is off.
    int audio_channels;
    std::uint64_t audio_frames_written;

    /// The mode and pixel format video input is on in, 0 while it is off.
    std::uint32_t input_mode;
    std::uint32_t input_format;
    /// Audio input's channels, 0 while it is off.
    int input_audio_channels;
    bool input_streaming;
};

/// What a test does with the stand-in card.
struct FakeDeckLinkControls {
    /// What the card has done so far.
    FakeDeckLinkLog (*log)();
    /// The card is plugged in (1) or not (0): an unplugged card is not listed,
    /// and what was opened on it refuses to show frames.
    void (*plug)(int plugged);
    /// Hands the input callback one 2x2 frame of a single color, as 8-bit YUV
    /// (``y``, ``u``, ``v``) or, once the signal is RGB, as BGRA (blue ``y``,
    /// green ``u``, red ``v``), with two sample frames of sound at half of full
    /// scale. 0 when no input is streaming.
    int (*send_frame)(std::uint8_t y, std::uint8_t u, std::uint8_t v);
    /// Tells the input callback the signal changed to ``mode``, RGB or not.
    /// 0 when no input is streaming.
    int (*signal)(std::uint32_t mode, int rgb);
    /// Which keyers the card has (internal keys over its input, external sends
    /// fill and key out). It starts with the internal one only. Its keyer
    /// refuses to turn on as one it lacks.
    void (*set_keyers)(int internal, int external);
    /// Whether the card can key in 1080p59.94 and 1080p29.97 (it can at
    /// first). 1080i59.94, played only in YUV, never keys.
    void (*set_keyable)(int keyable);
    /// The keyer refuses to turn on though the card says it has one: as
    /// internal (1), as external (2), as either (3) or never (0).
    void (*refuse_keyer)(int refuse);
    /// What the card says of its input: a signal (1) or none (0), and the mode
    /// it detects there (bmdModeUnknown when it cannot tell); -1 says nothing,
    /// as at first.
    void (*set_input)(int locked, std::uint32_t detected);
};

class IDeckLinkAPIInformation;
class IDeckLinkIterator;

extern "C" {
// The driver's entry points that the SDK's dispatch looks up.
IDeckLinkIterator* CreateDeckLinkIteratorInstance_0004();
IDeckLinkAPIInformation* CreateDeckLinkAPIInformationInstance_0001();

/// The stand-in's own: found by its name in the library loaded.
const FakeDeckLinkControls* fake_decklink_controls();
}
