// A stand-in for Desktop Video's libDeckLinkAPI.so, built for the tests only
// and never shipped. The SDK's own dispatch loads it as it would the real
// driver, so the probe, discovery, output, keyer, sound and input run through
// the same calls a card gets, on a machine with no card and no driver.
//
// FAKE_DECKLINK_API_VERSION is the driver version it reports, packed as the
// SDK packs it. FAKE_DECKLINK_ITERATOR (0 or 1) is whether it has the device
// iterator entry point this build's dispatch looks for.
//
// One card, "Fake DeckLink (1)", with four modes: 1080p23.98, 1080p59.94 and
// 1080p29.97, which it plays in BGRA or 8-bit YUV, and 1080i59.94, in 8-bit
// YUV only. It keys internally in its progressive modes; a test can take its
// keyers or their keying away, and say what the card answers of its input.
// Every object counts itself, so a test can see that all were released, and
// the frame buffers check that their bytes are reached only between
// StartAccess and EndAccess.

#include "fake_decklink.hpp"

#include "DeckLinkAPI.h"

#include <array>
#include <atomic>
#include <cstring>
#include <iterator>
#include <mutex>
#include <vector>

#ifndef FAKE_DECKLINK_API_VERSION
#error "FAKE_DECKLINK_API_VERSION must be defined"
#endif
#ifndef FAKE_DECKLINK_ITERATOR
#error "FAKE_DECKLINK_ITERATOR must be defined"
#endif

#define FAKE_DECKLINK_EXPORT extern "C" __attribute__((visibility("default")))

namespace {

struct State {
    std::mutex mu;
    bool plugged = true;
    bool internal_keyer = true;
    bool external_keyer = false;
    bool keyable = true;
    int refuse_keyer = 0;  // 1 internal, 2 external
    // What the card says of its input: locked (1) or not (0), or nothing
    // (-1); and the mode it detects there.
    int input_locked = -1;
    std::uint32_t input_detected = bmdModeUnknown;
    FakeDeckLinkLog log{};
    IDeckLinkInputCallback* callback = nullptr;
};

State& state()
{
    static State s;
    return s;
}

std::atomic<int> g_live{0};

void fault()
{
    std::lock_guard lock(state().mu);
    ++state().log.access_faults;
}

bool same(REFIID a, REFIID b)
{
    return std::memcmp(&a, &b, sizeof(REFIID)) == 0;
}

/// An SDK call the program never makes.
#define NOT_USED(call) \
    HRESULT call override { return E_NOTIMPL; }

/// IUnknown for one interface ``I``, known by ``Iid``: counted, deleted on its
/// last release.
// The SDK declares some interfaces (IDeckLinkIterator) with no destructor of
// their own; Counted's is virtual, and Release is the only way one is deleted.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
template <class I, const REFIID& Iid>
class Counted : public I {
public:
    Counted() { ++g_live; }
    Counted(const Counted&) = delete;
    Counted& operator=(const Counted&) = delete;

    HRESULT QueryInterface(REFIID iid, LPVOID* out) override
    {
        if (same(iid, IID_IUnknown) || same(iid, Iid)) {
            AddRef();
            *out = static_cast<I*>(this);
            return S_OK;
        }
        *out = nullptr;
        return query_other(iid, out);
    }
    ULONG AddRef() override { return ++refs_; }
    ULONG Release() override
    {
        const ULONG left = --refs_;
        if (left == 0) {
            delete this;
        } else if (left > (ULONG(1) << 30)) {
            fault();  // released more often than referenced
        }
        return left;
    }

protected:
    virtual ~Counted() { --g_live; }
    virtual HRESULT query_other(REFIID, LPVOID*) { return E_NOINTERFACE; }

private:
    std::atomic<ULONG> refs_{1};
};
#pragma GCC diagnostic pop

struct ModeInfo {
    BMDDisplayMode mode;
    const char* name;
    long width;
    long height;
    BMDTimeValue duration;
    BMDTimeScale scale;
    BMDFieldDominance fields;
};

constexpr ModeInfo k_modes[] = {
    {bmdModeHD1080p2398, "1080p23.98", 1920, 1080, 1001, 24000, bmdProgressiveFrame},
    {bmdModeHD1080p5994, "1080p59.94", 1920, 1080, 1001, 60000, bmdProgressiveFrame},
    {bmdModeHD1080i5994, "1080i59.94", 1920, 1080, 1001, 30000, bmdUpperFieldFirst},
    {bmdModeHD1080p2997, "1080p29.97", 1920, 1080, 1001, 30000, bmdProgressiveFrame},
};

const ModeInfo* find_mode(BMDDisplayMode mode)
{
    for (const auto& m : k_modes) {
        if (m.mode == mode) {
            return &m;
        }
    }
    return nullptr;
}

class FakeMode final : public Counted<IDeckLinkDisplayMode, IID_IDeckLinkDisplayMode> {
public:
    explicit FakeMode(const ModeInfo& info) : info_(info) {}
    HRESULT GetName(const char** name) override
    {
        *name = ::strdup(info_.name);
        return S_OK;
    }
    BMDDisplayMode GetDisplayMode() override { return info_.mode; }
    long GetWidth() override { return info_.width; }
    long GetHeight() override { return info_.height; }
    HRESULT GetFrameRate(BMDTimeValue* duration, BMDTimeScale* scale) override
    {
        *duration = info_.duration;
        *scale = info_.scale;
        return S_OK;
    }
    BMDFieldDominance GetFieldDominance() override { return info_.fields; }
    BMDDisplayModeFlags GetFlags() override { return 0; }

private:
    ModeInfo info_;
};

class FakeModeIterator final
    : public Counted<IDeckLinkDisplayModeIterator, IID_IDeckLinkDisplayModeIterator> {
public:
    HRESULT Next(IDeckLinkDisplayMode** mode) override
    {
        if (next_ >= std::size(k_modes)) {
            *mode = nullptr;
            return S_FALSE;
        }
        *mode = new FakeMode(k_modes[next_++]);
        return S_OK;
    }

private:
    std::size_t next_ = 0;
};

/// A frame's pixels, reachable only between StartAccess and EndAccess.
class FakeBuffer final : public Counted<IDeckLinkVideoBuffer, IID_IDeckLinkVideoBuffer> {
public:
    explicit FakeBuffer(std::size_t size) : bytes_(size, 0) {}
    HRESULT GetBytes(void** buffer) override
    {
        if (!accessed()) {
            fault();
            *buffer = nullptr;
            return E_ACCESSDENIED;
        }
        *buffer = bytes_.data();
        return S_OK;
    }
    NOT_USED(GetSize(uint64_t*))
    HRESULT StartAccess(BMDBufferAccessFlags flags) override
    {
        if (flags == 0 || flags > bmdBufferAccessReadAndWrite || accessed()) {
            fault();
            return E_INVALIDARG;
        }
        access_ = flags;
        return S_OK;
    }
    HRESULT EndAccess(BMDBufferAccessFlags flags) override
    {
        if (flags == 0 || flags != access_) {
            fault();
            return E_INVALIDARG;
        }
        access_ = 0;
        return S_OK;
    }

    [[nodiscard]] bool accessed() const { return access_ != 0; }
    std::vector<std::uint8_t>& bytes() { return bytes_; }

private:
    ~FakeBuffer() override
    {
        if (accessed()) {
            fault();
        }
    }
    std::vector<std::uint8_t> bytes_;
    /// The flags of the access started and not ended; 0 while there is none.
    BMDBufferAccessFlags access_ = 0;
};

/// What the output and input frames share: size, format and a buffer.
template <class I, const REFIID& Iid>
class FrameBase : public Counted<I, Iid> {
public:
    FrameBase(long width, long height, long row_bytes, BMDPixelFormat format)
        : width_(width), height_(height), row_bytes_(row_bytes), format_(format),
          buffer_(new FakeBuffer(std::size_t(row_bytes) * std::size_t(height)))
    {
    }
    long GetWidth() override { return width_; }
    long GetHeight() override { return height_; }
    long GetRowBytes() override { return row_bytes_; }
    BMDPixelFormat GetPixelFormat() override { return format_; }
    BMDFrameFlags GetFlags() override { return bmdFrameFlagDefault; }
    NOT_USED(GetTimecode(BMDTimecodeFormat, IDeckLinkTimecode**))
    NOT_USED(GetAncillaryData(IDeckLinkVideoFrameAncillary**))

    [[nodiscard]] FakeBuffer& buffer() { return *buffer_; }

protected:
    ~FrameBase() override { buffer_->Release(); }
    HRESULT query_other(REFIID iid, LPVOID* out) override
    {
        if (same(iid, IID_IDeckLinkVideoBuffer)) {
            buffer_->AddRef();
            *out = static_cast<IDeckLinkVideoBuffer*>(buffer_);
            return S_OK;
        }
        return E_NOINTERFACE;
    }

private:
    long width_;
    long height_;
    long row_bytes_;
    BMDPixelFormat format_;
    FakeBuffer* buffer_;
};

class FakeOutputFrame final
    : public FrameBase<IDeckLinkMutableVideoFrame, IID_IDeckLinkMutableVideoFrame> {
public:
    using FrameBase::FrameBase;
    NOT_USED(SetFlags(BMDFrameFlags))
    NOT_USED(SetTimecode(BMDTimecodeFormat, IDeckLinkTimecode*))
    NOT_USED(SetTimecodeFromComponents(BMDTimecodeFormat, uint8_t, uint8_t, uint8_t, uint8_t,
                                       BMDTimecodeFlags))
    NOT_USED(SetAncillaryData(IDeckLinkVideoFrameAncillary*))
    NOT_USED(SetTimecodeUserBits(BMDTimecodeFormat, BMDTimecodeUserBits))
    NOT_USED(SetInterfaceProvider(REFIID, IUnknown*))
};

class FakeInputFrame final
    : public FrameBase<IDeckLinkVideoInputFrame, IID_IDeckLinkVideoInputFrame> {
public:
    using FrameBase::FrameBase;
    NOT_USED(GetStreamTime(BMDTimeValue*, BMDTimeValue*, BMDTimeScale))
    NOT_USED(GetHardwareReferenceTimestamp(BMDTimeScale, BMDTimeValue*, BMDTimeValue*))
};

class FakeAudioPacket final
    : public Counted<IDeckLinkAudioInputPacket, IID_IDeckLinkAudioInputPacket> {
public:
    long GetSampleFrameCount() override { return 2; }
    HRESULT GetBytes(void** buffer) override
    {
        *buffer = samples_.data();
        return S_OK;
    }
    NOT_USED(GetPacketTime(BMDTimeValue*, BMDTimeScale))

private:
    std::array<std::int32_t, 4> samples_{1 << 30, 1 << 30, 1 << 30, 1 << 30};
};

class FakeAttributes final
    : public Counted<IDeckLinkProfileAttributes, IID_IDeckLinkProfileAttributes> {
public:
    HRESULT GetFlag(BMDDeckLinkAttributeID id, bool* value) override
    {
        if (id == BMDDeckLinkSupportsInternalKeying) {
            std::lock_guard lock(state().mu);
            *value = state().internal_keyer;
            return S_OK;
        }
        if (id == BMDDeckLinkSupportsExternalKeying) {
            std::lock_guard lock(state().mu);
            *value = state().external_keyer;
            return S_OK;
        }
        return E_NOTIMPL;
    }
    HRESULT GetInt(BMDDeckLinkAttributeID id, int64_t* value) override
    {
        if (id == BMDDeckLinkVideoIOSupport) {
            *value = bmdDeviceSupportsPlayback | bmdDeviceSupportsCapture;
            return S_OK;
        }
        return E_NOTIMPL;
    }
    NOT_USED(GetFloat(BMDDeckLinkAttributeID, double*))
    HRESULT GetString(BMDDeckLinkAttributeID id, const char** value) override
    {
        if (id == BMDDeckLinkDeviceHandle) {
            *value = ::strdup("fake:1");
            return S_OK;
        }
        return E_NOTIMPL;
    }
    NOT_USED(GetStringWithParam(BMDDeckLinkAttributeID, uint64_t, const char**))
};

class FakeKeyer final : public Counted<IDeckLinkKeyer, IID_IDeckLinkKeyer> {
public:
    HRESULT Enable(bool external) override
    {
        std::lock_guard lock(state().mu);
        if (state().refuse_keyer == (external ? 2 : 1)
            || !(external ? state().external_keyer : state().internal_keyer)) {
            return E_FAIL;
        }
        state().log.keyer = external ? 2 : 1;
        return S_OK;
    }
    HRESULT SetLevel(uint8_t level) override
    {
        std::lock_guard lock(state().mu);
        state().log.keyer_level = level;
        return S_OK;
    }
    NOT_USED(RampUp(uint32_t))
    NOT_USED(RampDown(uint32_t))
    HRESULT Disable() override
    {
        std::lock_guard lock(state().mu);
        state().log.keyer = 0;
        return S_OK;
    }
};

/// The card's settings. Only where internal keying takes captions from is
/// kept, and only while this is held, as the driver keeps what is set
/// through it until it is released.
class FakeConfiguration final : public Counted<IDeckLinkConfiguration, IID_IDeckLinkConfiguration> {
public:
    NOT_USED(SetFlag(BMDDeckLinkConfigurationID, bool))
    NOT_USED(GetFlag(BMDDeckLinkConfigurationID, bool*))
    HRESULT SetInt(BMDDeckLinkConfigurationID id, int64_t value) override
    {
        if (id != bmdDeckLinkConfigInternalKeyingAncillaryDataSource) {
            return E_NOTIMPL;
        }
        std::lock_guard lock(state().mu);
        state().log.ancillary_source = std::uint32_t(value);
        return S_OK;
    }
    NOT_USED(GetInt(BMDDeckLinkConfigurationID, int64_t*))
    NOT_USED(SetFloat(BMDDeckLinkConfigurationID, double))
    NOT_USED(GetFloat(BMDDeckLinkConfigurationID, double*))
    NOT_USED(SetString(BMDDeckLinkConfigurationID, const char*))
    NOT_USED(GetString(BMDDeckLinkConfigurationID, const char**))
    NOT_USED(SetFlagWithParam(BMDDeckLinkConfigurationID, uint64_t, bool))
    NOT_USED(GetFlagWithParam(BMDDeckLinkConfigurationID, uint64_t, bool*))
    NOT_USED(SetIntWithParam(BMDDeckLinkConfigurationID, uint64_t, int64_t))
    NOT_USED(GetIntWithParam(BMDDeckLinkConfigurationID, uint64_t, int64_t*))
    NOT_USED(SetFloatWithParam(BMDDeckLinkConfigurationID, uint64_t, double))
    NOT_USED(GetFloatWithParam(BMDDeckLinkConfigurationID, uint64_t, double*))
    NOT_USED(SetStringWithParam(BMDDeckLinkConfigurationID, uint64_t, const char*))
    NOT_USED(GetStringWithParam(BMDDeckLinkConfigurationID, uint64_t, const char**))
    NOT_USED(WriteConfigurationToPreferences())

private:
    ~FakeConfiguration() override
    {
        std::lock_guard lock(state().mu);
        state().log.ancillary_source = 0;
    }
};

/// What the card says of itself: only whether its input has a signal, and
/// the mode it detects there.
class FakeStatus final : public Counted<IDeckLinkStatus, IID_IDeckLinkStatus> {
public:
    HRESULT GetFlag(BMDDeckLinkStatusID id, bool* value) override
    {
        std::lock_guard lock(state().mu);
        if (id != bmdDeckLinkStatusVideoInputSignalLocked || state().input_locked < 0) {
            return E_NOTIMPL;
        }
        *value = state().input_locked != 0;
        return S_OK;
    }
    HRESULT GetInt(BMDDeckLinkStatusID id, int64_t* value) override
    {
        std::lock_guard lock(state().mu);
        if (id != bmdDeckLinkStatusDetectedVideoInputMode || state().input_locked < 0) {
            return E_NOTIMPL;
        }
        *value = state().input_detected;
        return S_OK;
    }
    NOT_USED(GetFloat(BMDDeckLinkStatusID, double*))
    NOT_USED(GetString(BMDDeckLinkStatusID, const char**))
    NOT_USED(GetBytes(BMDDeckLinkStatusID, void*, uint32_t*))
    NOT_USED(GetInterface(BMDDeckLinkStatusID, void**))
    NOT_USED(GetFlagWithParam(BMDDeckLinkStatusID, uint64_t, bool*))
    NOT_USED(GetIntWithParam(BMDDeckLinkStatusID, uint64_t, int64_t*))
    NOT_USED(GetFloatWithParam(BMDDeckLinkStatusID, uint64_t, double*))
    NOT_USED(GetStringWithParam(BMDDeckLinkStatusID, uint64_t, const char**))
    NOT_USED(GetBytesWithParam(BMDDeckLinkStatusID, uint64_t, void*, uint32_t*))
};

/// Whether the card plays ``mode`` in ``format``.
bool supports(BMDDisplayMode mode, BMDPixelFormat format)
{
    const ModeInfo* info = find_mode(mode);
    if (info == nullptr) {
        return false;
    }
    return format == bmdFormat8BitYUV
           || (format == bmdFormat8BitBGRA && info->fields == bmdProgressiveFrame);
}

/// Whether the card keys ``mode`` in ``format``: in BGRA, with a keyer, in a
/// mode it may key in.
bool keys(BMDDisplayMode mode, BMDPixelFormat format)
{
    std::lock_guard lock(state().mu);
    return supports(mode, format) && format == bmdFormat8BitBGRA && state().keyable
           && (state().internal_keyer || state().external_keyer);
}

class FakeOutput final : public Counted<IDeckLinkOutput, IID_IDeckLinkOutput> {
public:
    HRESULT DoesSupportVideoMode(BMDVideoConnection, BMDDisplayMode mode, BMDPixelFormat format,
                                 BMDVideoOutputConversionMode, BMDSupportedVideoModeFlags flags,
                                 BMDDisplayMode*, bool* supported) override
    {
        *supported = (flags & bmdSupportedVideoModeKeying) != 0 ? keys(mode, format)
                                                                 : supports(mode, format);
        return S_OK;
    }
    NOT_USED(GetDisplayMode(BMDDisplayMode, IDeckLinkDisplayMode**))
    HRESULT GetDisplayModeIterator(IDeckLinkDisplayModeIterator** iterator) override
    {
        *iterator = new FakeModeIterator;
        return S_OK;
    }
    NOT_USED(SetScreenPreviewCallback(IDeckLinkScreenPreviewCallback*))
    HRESULT EnableVideoOutput(BMDDisplayMode mode, BMDVideoOutputFlags) override
    {
        std::lock_guard lock(state().mu);
        if (!state().plugged || state().log.output_mode != 0 || find_mode(mode) == nullptr) {
            return E_FAIL;
        }
        state().log.output_mode = mode;
        ++state().log.video_enables;
        return S_OK;
    }
    HRESULT DisableVideoOutput() override
    {
        std::lock_guard lock(state().mu);
        state().log.output_mode = 0;
        return S_OK;
    }
    HRESULT CreateVideoFrame(int32_t width, int32_t height, int32_t row_bytes,
                             BMDPixelFormat format, BMDFrameFlags,
                             IDeckLinkMutableVideoFrame** out) override
    {
        const int32_t least = width * (format == bmdFormat8BitBGRA ? 4 : 2);
        if (width <= 0 || height <= 0 || row_bytes < least) {
            *out = nullptr;
            return E_INVALIDARG;
        }
        {
            std::lock_guard lock(state().mu);
            state().log.output_format = format;
        }
        *out = new FakeOutputFrame(width, height, row_bytes, format);
        return S_OK;
    }
    NOT_USED(CreateVideoFrameWithBuffer(int32_t, int32_t, int32_t, BMDPixelFormat, BMDFrameFlags,
                                        IDeckLinkVideoBuffer*, IDeckLinkMutableVideoFrame**))
    NOT_USED(RowBytesForPixelFormat(BMDPixelFormat, int32_t, int32_t*))
    NOT_USED(CreateAncillaryData(BMDPixelFormat, IDeckLinkVideoFrameAncillary**))
    HRESULT DisplayVideoFrameSync(IDeckLinkVideoFrame* frame) override
    {
        auto* ours = dynamic_cast<FakeOutputFrame*>(frame);
        if (ours == nullptr) {
            return E_INVALIDARG;
        }
        if (ours->buffer().accessed()) {
            // The card reads the frame as it is shown: it must be let go of first.
            fault();
            return E_FAIL;
        }
        std::lock_guard lock(state().mu);
        if (!state().plugged || state().log.output_mode == 0) {
            return E_FAIL;
        }
        ++state().log.frames_shown;
        std::memcpy(state().log.first_bytes, ours->buffer().bytes().data(), 4);
        const std::uint8_t* first = state().log.first_bytes;
        if (state().log.keyer != 0 && first[0] == 0 && first[1] == 0 && first[2] == 0
            && first[3] == 0xff) {
            ++state().log.opaque_black_keyed;
        }
        return S_OK;
    }
    NOT_USED(ScheduleVideoFrame(IDeckLinkVideoFrame*, BMDTimeValue, BMDTimeValue, BMDTimeScale))
    NOT_USED(SetScheduledFrameCompletionCallback(IDeckLinkVideoOutputCallback*))
    NOT_USED(GetBufferedVideoFrameCount(uint32_t*))
    HRESULT EnableAudioOutput(BMDAudioSampleRate rate, BMDAudioSampleType type, uint32_t channels,
                              BMDAudioOutputStreamType) override
    {
        std::lock_guard lock(state().mu);
        if (state().log.output_mode == 0 || rate != bmdAudioSampleRate48kHz
            || type != bmdAudioSampleType32bitInteger) {
            return E_FAIL;
        }
        state().log.audio_channels = int(channels);
        return S_OK;
    }
    HRESULT DisableAudioOutput() override
    {
        std::lock_guard lock(state().mu);
        state().log.audio_channels = 0;
        return S_OK;
    }
    HRESULT WriteAudioSamplesSync(void*, uint32_t frames, uint32_t* written) override
    {
        std::lock_guard lock(state().mu);
        if (state().log.audio_channels == 0) {
            return E_FAIL;
        }
        state().log.audio_frames_written += frames;
        *written = frames;
        return S_OK;
    }
    NOT_USED(BeginAudioPreroll())
    NOT_USED(EndAudioPreroll())
    NOT_USED(ScheduleAudioSamples(void*, uint32_t, BMDTimeValue, BMDTimeScale, uint32_t*))
    HRESULT GetBufferedAudioSampleFrameCount(uint32_t* buffered) override
    {
        // Played as soon as written: the sink tops it up each frame.
        *buffered = 0;
        return S_OK;
    }
    NOT_USED(FlushBufferedAudioSamples())
    NOT_USED(SetAudioCallback(IDeckLinkAudioOutputCallback*))
    NOT_USED(StartScheduledPlayback(BMDTimeValue, BMDTimeScale, double))
    NOT_USED(StopScheduledPlayback(BMDTimeValue, BMDTimeValue*, BMDTimeScale))
    NOT_USED(IsScheduledPlaybackRunning(bool*))
    NOT_USED(GetScheduledStreamTime(BMDTimeScale, BMDTimeValue*, double*))
    NOT_USED(GetReferenceStatus(BMDReferenceStatus*))
    NOT_USED(GetHardwareReferenceClock(BMDTimeScale, BMDTimeValue*, BMDTimeValue*, BMDTimeValue*))
    NOT_USED(GetFrameCompletionReferenceTimestamp(IDeckLinkVideoFrame*, BMDTimeScale,
                                                  BMDTimeValue*))
};

class FakeInput final : public Counted<IDeckLinkInput, IID_IDeckLinkInput> {
public:
    NOT_USED(DoesSupportVideoMode(BMDVideoConnection, BMDDisplayMode, BMDPixelFormat,
                                  BMDVideoInputConversionMode, BMDSupportedVideoModeFlags,
                                  BMDDisplayMode*, bool*))
    NOT_USED(GetDisplayMode(BMDDisplayMode, IDeckLinkDisplayMode**))
    NOT_USED(GetDisplayModeIterator(IDeckLinkDisplayModeIterator**))
    NOT_USED(SetScreenPreviewCallback(IDeckLinkScreenPreviewCallback*))
    HRESULT EnableVideoInput(BMDDisplayMode mode, BMDPixelFormat format,
                             BMDVideoInputFlags) override
    {
        std::lock_guard lock(state().mu);
        if (!state().plugged || find_mode(mode) == nullptr) {
            return E_FAIL;
        }
        state().log.input_mode = mode;
        state().log.input_format = format;
        return S_OK;
    }
    NOT_USED(EnableVideoInputWithAllocatorProvider(BMDDisplayMode, BMDPixelFormat,
                                                   BMDVideoInputFlags,
                                                   IDeckLinkVideoBufferAllocatorProvider*))
    HRESULT DisableVideoInput() override
    {
        std::lock_guard lock(state().mu);
        state().log.input_mode = 0;
        state().log.input_format = 0;
        return S_OK;
    }
    NOT_USED(GetAvailableVideoFrameCount(uint32_t*))
    HRESULT EnableAudioInput(BMDAudioSampleRate rate, BMDAudioSampleType type,
                             uint32_t channels) override
    {
        if (rate != bmdAudioSampleRate48kHz || type != bmdAudioSampleType32bitInteger) {
            return E_FAIL;
        }
        std::lock_guard lock(state().mu);
        state().log.input_audio_channels = int(channels);
        return S_OK;
    }
    HRESULT DisableAudioInput() override
    {
        std::lock_guard lock(state().mu);
        state().log.input_audio_channels = 0;
        return S_OK;
    }
    NOT_USED(GetAvailableAudioSampleFrameCount(uint32_t*))
    HRESULT StartStreams() override
    {
        std::lock_guard lock(state().mu);
        if (state().log.input_mode == 0) {
            return E_FAIL;
        }
        state().log.input_streaming = true;
        return S_OK;
    }
    HRESULT StopStreams() override
    {
        std::lock_guard lock(state().mu);
        state().log.input_streaming = false;
        return S_OK;
    }
    HRESULT PauseStreams() override { return StopStreams(); }
    HRESULT FlushStreams() override { return S_OK; }
    HRESULT SetCallback(IDeckLinkInputCallback* callback) override
    {
        if (callback != nullptr) {
            callback->AddRef();
        }
        IDeckLinkInputCallback* old = nullptr;
        {
            std::lock_guard lock(state().mu);
            old = state().callback;
            state().callback = callback;
        }
        if (old != nullptr) {
            old->Release();
        }
        return S_OK;
    }
    NOT_USED(GetHardwareReferenceClock(BMDTimeScale, BMDTimeValue*, BMDTimeValue*, BMDTimeValue*))
};

class FakeDevice final : public Counted<IDeckLink, IID_IDeckLink> {
public:
    HRESULT GetModelName(const char** name) override
    {
        *name = ::strdup("Fake DeckLink");
        return S_OK;
    }
    HRESULT GetDisplayName(const char** name) override
    {
        *name = ::strdup("Fake DeckLink (1)");
        return S_OK;
    }

private:
    HRESULT query_other(REFIID iid, LPVOID* out) override
    {
        if (same(iid, IID_IDeckLinkProfileAttributes)) {
            *out = static_cast<IDeckLinkProfileAttributes*>(new FakeAttributes);
        } else if (same(iid, IID_IDeckLinkOutput)) {
            *out = static_cast<IDeckLinkOutput*>(new FakeOutput);
        } else if (same(iid, IID_IDeckLinkInput)) {
            *out = static_cast<IDeckLinkInput*>(new FakeInput);
        } else if (same(iid, IID_IDeckLinkKeyer)) {
            *out = static_cast<IDeckLinkKeyer*>(new FakeKeyer);
        } else if (same(iid, IID_IDeckLinkConfiguration)) {
            *out = static_cast<IDeckLinkConfiguration*>(new FakeConfiguration);
        } else if (same(iid, IID_IDeckLinkStatus)) {
            *out = static_cast<IDeckLinkStatus*>(new FakeStatus);
        } else {
            return E_NOINTERFACE;
        }
        return S_OK;
    }
};

class FakeIterator final : public Counted<IDeckLinkIterator, IID_IDeckLinkIterator> {
public:
    HRESULT Next(IDeckLink** device) override
    {
        bool plugged = false;
        {
            std::lock_guard lock(state().mu);
            plugged = state().plugged;
        }
        if (listed_ || !plugged) {
            *device = nullptr;
            return S_FALSE;
        }
        listed_ = true;
        *device = new FakeDevice;
        return S_OK;
    }

private:
    bool listed_ = false;
};

class FakeInformation final : public Counted<IDeckLinkAPIInformation, IID_IDeckLinkAPIInformation> {
public:
    NOT_USED(GetFlag(BMDDeckLinkAPIInformationID, bool*))
    HRESULT GetInt(BMDDeckLinkAPIInformationID id, int64_t* value) override
    {
        if (id != BMDDeckLinkAPIVersion) {
            return E_NOTIMPL;
        }
        *value = FAKE_DECKLINK_API_VERSION;
        return S_OK;
    }
    NOT_USED(GetFloat(BMDDeckLinkAPIInformationID, double*))
    NOT_USED(GetString(BMDDeckLinkAPIInformationID, const char**))
};

/// The input callback, held for one call: null when no input is streaming.
IDeckLinkInputCallback* streaming_callback(BMDPixelFormat* format)
{
    std::lock_guard lock(state().mu);
    if (!state().log.input_streaming || state().callback == nullptr) {
        return nullptr;
    }
    *format = state().log.input_format;
    state().callback->AddRef();
    return state().callback;
}

FakeDeckLinkLog card_log()
{
    std::lock_guard lock(state().mu);
    FakeDeckLinkLog out = state().log;
    out.live_objects = g_live.load();
    return out;
}

void plug_card(int plugged)
{
    std::lock_guard lock(state().mu);
    state().plugged = plugged != 0;
}

int send_frame(std::uint8_t y, std::uint8_t u, std::uint8_t v)
{
    BMDPixelFormat format = 0;
    IDeckLinkInputCallback* callback = streaming_callback(&format);
    if (callback == nullptr) {
        return 0;
    }
    const bool bgra = format == bmdFormat8BitBGRA;
    auto* frame = new FakeInputFrame(2, 2, bgra ? 8 : 4, format);
    std::vector<std::uint8_t>& bytes = frame->buffer().bytes();
    for (std::size_t i = 0; i < bytes.size(); i += 4) {
        if (bgra) {
            bytes[i] = y;
            bytes[i + 1] = u;
            bytes[i + 2] = v;
            bytes[i + 3] = 0xff;
        } else {
            bytes[i] = u;
            bytes[i + 1] = y;
            bytes[i + 2] = v;
            bytes[i + 3] = y;
        }
    }
    auto* sound = new FakeAudioPacket;
    callback->VideoInputFrameArrived(frame, sound);
    sound->Release();
    frame->Release();
    callback->Release();
    return 1;
}

int change_signal(std::uint32_t mode)
{
    BMDPixelFormat format = 0;
    const ModeInfo* info = find_mode(mode);
    IDeckLinkInputCallback* callback = info != nullptr ? streaming_callback(&format) : nullptr;
    if (callback == nullptr) {
        return 0;
    }
    auto* display_mode = new FakeMode(*info);
    callback->VideoInputFormatChanged(
        bmdVideoInputDisplayModeChanged | bmdVideoInputColorspaceChanged, display_mode,
        bmdDetectedVideoInputRGB444);
    display_mode->Release();
    callback->Release();
    return 1;
}

void set_keyers(int internal, int external)
{
    std::lock_guard lock(state().mu);
    state().internal_keyer = internal != 0;
    state().external_keyer = external != 0;
}

void set_keyable(int keyable)
{
    std::lock_guard lock(state().mu);
    state().keyable = keyable != 0;
}

void refuse_keyer(int refuse)
{
    std::lock_guard lock(state().mu);
    state().refuse_keyer = refuse;
}

void set_input(int locked, std::uint32_t detected)
{
    std::lock_guard lock(state().mu);
    state().input_locked = locked;
    state().input_detected = detected;
}

constexpr FakeDeckLinkControls k_controls{
    .log = card_log,
    .plug = plug_card,
    .send_frame = send_frame,
    .signal = change_signal,
    .set_keyers = set_keyers,
    .set_keyable = set_keyable,
    .refuse_keyer = refuse_keyer,
    .set_input = set_input,
};

}  // namespace

#if FAKE_DECKLINK_ITERATOR
FAKE_DECKLINK_EXPORT IDeckLinkIterator* CreateDeckLinkIteratorInstance_0004()
{
    return new FakeIterator;
}
#endif

FAKE_DECKLINK_EXPORT IDeckLinkAPIInformation* CreateDeckLinkAPIInformationInstance_0001()
{
    return new FakeInformation;
}

FAKE_DECKLINK_EXPORT const FakeDeckLinkControls* fake_decklink_controls()
{
    return &k_controls;
}
