// A stand-in for Desktop Video's libDeckLinkAPI.so, built for the tests only
// and never shipped. The SDK's own dispatch loads it as it would the real
// driver, so the probe, discovery, output, keyer, sound and input run through
// the same calls a card gets, on a machine with no card and no driver.
//
// FAKE_DECKLINK_API_VERSION is the driver version it reports, packed as the
// SDK packs it. FAKE_DECKLINK_ITERATOR (0 or 1) is whether it has the device
// iterator entry point this build's dispatch looks for. Below version 16.0 it
// answers only the interfaces a driver of that age had of those the build
// uses: IUnknown and IDeckLink.
//
// One card, "Fake DeckLink (1)", with three modes: 1080p59.94 and 1080p29.97,
// which it plays in BGRA or 8-bit YUV, and 1080i59.94, in 8-bit YUV only. It
// keys internally in its progressive modes; a test can take its keyers or
// their keying away, and say what the card answers of its input.
// Every object counts itself, so a test can see that all were released, and
// the frame buffers check that their bytes are reached only between
// StartAccess and EndAccess.

#include "fake_decklink.hpp"

#include "DeckLinkAPI.h"

#include <atomic>
#include <cstdlib>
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

/// The interfaces this build calls were last changed in SDK 16.0; an older
/// driver does not know them.
constexpr bool k_current = FAKE_DECKLINK_API_VERSION >= 0x10000000;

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

/// IUnknown for one interface ``I``: counted, deleted on its last release.
// The SDK declares some interfaces (IDeckLinkIterator) with no destructor of
// their own; Counted's is virtual, and Release is the only way one is deleted.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
template <class I>
class Counted : public I {
public:
    Counted() { ++g_live; }
    Counted(const Counted&) = delete;
    Counted& operator=(const Counted&) = delete;

    HRESULT QueryInterface(REFIID iid, LPVOID* out) override
    {
        if (out == nullptr) {
            return E_POINTER;
        }
        if (same(iid, IID_IUnknown) || same(iid, own_iid())) {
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
    [[nodiscard]] virtual REFIID own_iid() const = 0;
    virtual HRESULT query_other(REFIID, LPVOID*) { return E_NOINTERFACE; }

private:
    std::atomic<ULONG> refs_{1};
};
#pragma GCC diagnostic pop

const char* copy_string(const char* s)
{
    // The SDK's strings on Linux are malloc'd, for the caller to free.
    const std::size_t n = std::strlen(s) + 1;
    auto* out = static_cast<char*>(std::malloc(n));
    std::memcpy(out, s, n);
    return out;
}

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

class FakeMode final : public Counted<IDeckLinkDisplayMode> {
public:
    explicit FakeMode(const ModeInfo& info) : info_(info) {}
    HRESULT GetName(const char** name) override
    {
        *name = copy_string(info_.name);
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
    REFIID own_iid() const override { return IID_IDeckLinkDisplayMode; }
    ModeInfo info_;
};

class FakeModeIterator final : public Counted<IDeckLinkDisplayModeIterator> {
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
    REFIID own_iid() const override { return IID_IDeckLinkDisplayModeIterator; }
    std::size_t next_ = 0;
};

/// A frame's pixels, reachable only between StartAccess and EndAccess.
class FakeBuffer final : public Counted<IDeckLinkVideoBuffer> {
public:
    explicit FakeBuffer(std::size_t size) : bytes_(size, 0) {}
    HRESULT GetBytes(void** buffer) override
    {
        if (accesses_ <= 0) {
            fault();
            *buffer = nullptr;
            return E_ACCESSDENIED;
        }
        *buffer = bytes_.data();
        return S_OK;
    }
    HRESULT GetSize(uint64_t* size) override
    {
        *size = bytes_.size();
        return S_OK;
    }
    HRESULT StartAccess(BMDBufferAccessFlags flags) override
    {
        if (flags == 0 || flags > bmdBufferAccessReadAndWrite) {
            fault();
            return E_INVALIDARG;
        }
        std::lock_guard lock(mu_);
        ++by_flags_[flags];
        ++accesses_;
        return S_OK;
    }
    HRESULT EndAccess(BMDBufferAccessFlags flags) override
    {
        // Each end matches a start with the same flags.
        std::lock_guard lock(mu_);
        if (flags == 0 || flags > bmdBufferAccessReadAndWrite || by_flags_[flags] <= 0) {
            fault();
            return E_INVALIDARG;
        }
        --by_flags_[flags];
        --accesses_;
        return S_OK;
    }

    [[nodiscard]] bool accessed() const { return accesses_ > 0; }
    std::vector<std::uint8_t>& bytes() { return bytes_; }

private:
    ~FakeBuffer() override
    {
        if (accesses_ > 0) {
            fault();
        }
    }
    REFIID own_iid() const override { return IID_IDeckLinkVideoBuffer; }
    std::vector<std::uint8_t> bytes_;
    std::atomic<int> accesses_{0};
    std::mutex mu_;
    /// Accesses started and not ended, by their flags.
    int by_flags_[bmdBufferAccessReadAndWrite + 1] = {};
};

/// What the output and input frames share: size, format and a buffer.
template <class I>
class FrameBase : public Counted<I> {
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
    HRESULT GetTimecode(BMDTimecodeFormat, IDeckLinkTimecode** timecode) override
    {
        *timecode = nullptr;
        return E_NOTIMPL;
    }
    HRESULT GetAncillaryData(IDeckLinkVideoFrameAncillary** ancillary) override
    {
        *ancillary = nullptr;
        return E_NOTIMPL;
    }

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

class FakeOutputFrame final : public FrameBase<IDeckLinkMutableVideoFrame> {
public:
    using FrameBase::FrameBase;
    HRESULT SetFlags(BMDFrameFlags) override { return S_OK; }
    HRESULT SetTimecode(BMDTimecodeFormat, IDeckLinkTimecode*) override { return E_NOTIMPL; }
    HRESULT SetTimecodeFromComponents(BMDTimecodeFormat, uint8_t, uint8_t, uint8_t, uint8_t,
                                      BMDTimecodeFlags) override
    {
        return E_NOTIMPL;
    }
    HRESULT SetAncillaryData(IDeckLinkVideoFrameAncillary*) override { return E_NOTIMPL; }
    HRESULT SetTimecodeUserBits(BMDTimecodeFormat, BMDTimecodeUserBits) override
    {
        return E_NOTIMPL;
    }
    HRESULT SetInterfaceProvider(REFIID, IUnknown*) override { return E_NOTIMPL; }

private:
    REFIID own_iid() const override { return IID_IDeckLinkMutableVideoFrame; }
};

class FakeInputFrame final : public FrameBase<IDeckLinkVideoInputFrame> {
public:
    using FrameBase::FrameBase;
    HRESULT GetStreamTime(BMDTimeValue*, BMDTimeValue*, BMDTimeScale) override { return E_NOTIMPL; }
    HRESULT GetHardwareReferenceTimestamp(BMDTimeScale, BMDTimeValue*, BMDTimeValue*) override
    {
        return E_NOTIMPL;
    }

private:
    REFIID own_iid() const override { return IID_IDeckLinkVideoInputFrame; }
};

class FakeAudioPacket final : public Counted<IDeckLinkAudioInputPacket> {
public:
    FakeAudioPacket(long frames, int channels)
        : frames_(frames), samples_(std::size_t(frames) * std::size_t(channels), 1 << 30)
    {
    }
    long GetSampleFrameCount() override { return frames_; }
    HRESULT GetBytes(void** buffer) override
    {
        *buffer = samples_.data();
        return S_OK;
    }
    HRESULT GetPacketTime(BMDTimeValue*, BMDTimeScale) override { return E_NOTIMPL; }

private:
    REFIID own_iid() const override { return IID_IDeckLinkAudioInputPacket; }
    long frames_;
    std::vector<std::int32_t> samples_;
};

class FakeAttributes final : public Counted<IDeckLinkProfileAttributes> {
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
        if (id == BMDDeckLinkPersistentID) {
            *value = 0x5e7e;
            return S_OK;
        }
        return E_NOTIMPL;
    }
    HRESULT GetFloat(BMDDeckLinkAttributeID, double*) override { return E_NOTIMPL; }
    HRESULT GetString(BMDDeckLinkAttributeID id, const char** value) override
    {
        if (id == BMDDeckLinkDeviceHandle) {
            *value = copy_string("fake:1");
            return S_OK;
        }
        return E_NOTIMPL;
    }
    HRESULT GetStringWithParam(BMDDeckLinkAttributeID, uint64_t, const char**) override
    {
        return E_NOTIMPL;
    }

private:
    REFIID own_iid() const override { return IID_IDeckLinkProfileAttributes; }
};

class FakeKeyer final : public Counted<IDeckLinkKeyer> {
public:
    HRESULT Enable(bool external) override
    {
        std::lock_guard lock(state().mu);
        if ((state().refuse_keyer & (external ? 2 : 1)) != 0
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
    HRESULT RampUp(uint32_t) override { return E_NOTIMPL; }
    HRESULT RampDown(uint32_t) override { return E_NOTIMPL; }
    HRESULT Disable() override
    {
        std::lock_guard lock(state().mu);
        state().log.keyer = 0;
        return S_OK;
    }

private:
    REFIID own_iid() const override { return IID_IDeckLinkKeyer; }
};

/// The card's settings. Only where internal keying takes captions from is
/// kept, and only while this is held, as the driver keeps what is set
/// through it until it is released.
class FakeConfiguration final : public Counted<IDeckLinkConfiguration> {
public:
    HRESULT SetFlag(BMDDeckLinkConfigurationID, bool) override { return E_NOTIMPL; }
    HRESULT GetFlag(BMDDeckLinkConfigurationID, bool*) override { return E_NOTIMPL; }
    HRESULT SetInt(BMDDeckLinkConfigurationID id, int64_t value) override
    {
        if (id != bmdDeckLinkConfigInternalKeyingAncillaryDataSource) {
            return E_NOTIMPL;
        }
        std::lock_guard lock(state().mu);
        state().log.ancillary_source = std::uint32_t(value);
        return S_OK;
    }
    HRESULT GetInt(BMDDeckLinkConfigurationID, int64_t*) override { return E_NOTIMPL; }
    HRESULT SetFloat(BMDDeckLinkConfigurationID, double) override { return E_NOTIMPL; }
    HRESULT GetFloat(BMDDeckLinkConfigurationID, double*) override { return E_NOTIMPL; }
    HRESULT SetString(BMDDeckLinkConfigurationID, const char*) override { return E_NOTIMPL; }
    HRESULT GetString(BMDDeckLinkConfigurationID, const char**) override { return E_NOTIMPL; }
    HRESULT SetFlagWithParam(BMDDeckLinkConfigurationID, uint64_t, bool) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetFlagWithParam(BMDDeckLinkConfigurationID, uint64_t, bool*) override
    {
        return E_NOTIMPL;
    }
    HRESULT SetIntWithParam(BMDDeckLinkConfigurationID, uint64_t, int64_t) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetIntWithParam(BMDDeckLinkConfigurationID, uint64_t, int64_t*) override
    {
        return E_NOTIMPL;
    }
    HRESULT SetFloatWithParam(BMDDeckLinkConfigurationID, uint64_t, double) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetFloatWithParam(BMDDeckLinkConfigurationID, uint64_t, double*) override
    {
        return E_NOTIMPL;
    }
    HRESULT SetStringWithParam(BMDDeckLinkConfigurationID, uint64_t, const char*) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetStringWithParam(BMDDeckLinkConfigurationID, uint64_t, const char**) override
    {
        return E_NOTIMPL;
    }
    HRESULT WriteConfigurationToPreferences() override { return E_NOTIMPL; }

private:
    ~FakeConfiguration() override
    {
        std::lock_guard lock(state().mu);
        state().log.ancillary_source = 0;
    }
    REFIID own_iid() const override { return IID_IDeckLinkConfiguration; }
};

/// What the card says of itself: only whether its input has a signal, and
/// the mode it detects there.
class FakeStatus final : public Counted<IDeckLinkStatus> {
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
    HRESULT GetFloat(BMDDeckLinkStatusID, double*) override { return E_NOTIMPL; }
    HRESULT GetString(BMDDeckLinkStatusID, const char**) override { return E_NOTIMPL; }
    HRESULT GetBytes(BMDDeckLinkStatusID, void*, uint32_t*) override { return E_NOTIMPL; }
    HRESULT GetInterface(BMDDeckLinkStatusID, void**) override { return E_NOTIMPL; }
    HRESULT GetFlagWithParam(BMDDeckLinkStatusID, uint64_t, bool*) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetIntWithParam(BMDDeckLinkStatusID, uint64_t, int64_t*) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetFloatWithParam(BMDDeckLinkStatusID, uint64_t, double*) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetStringWithParam(BMDDeckLinkStatusID, uint64_t, const char**) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetBytesWithParam(BMDDeckLinkStatusID, uint64_t, void*, uint32_t*) override
    {
        return E_NOTIMPL;
    }

private:
    REFIID own_iid() const override { return IID_IDeckLinkStatus; }
};

/// Whether the card plays or takes ``mode`` in ``format``.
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

class FakeOutput final : public Counted<IDeckLinkOutput> {
public:
    HRESULT DoesSupportVideoMode(BMDVideoConnection, BMDDisplayMode mode, BMDPixelFormat format,
                                 BMDVideoOutputConversionMode, BMDSupportedVideoModeFlags flags,
                                 BMDDisplayMode* actual, bool* supported) override
    {
        if (supported == nullptr) {
            return E_INVALIDARG;
        }
        *supported = (flags & bmdSupportedVideoModeKeying) != 0 ? keys(mode, format)
                                                                 : supports(mode, format);
        if (actual != nullptr) {
            *actual = *supported ? mode : BMDDisplayMode(bmdModeUnknown);
        }
        return S_OK;
    }
    HRESULT GetDisplayMode(BMDDisplayMode mode, IDeckLinkDisplayMode** out) override
    {
        const ModeInfo* info = find_mode(mode);
        *out = info != nullptr ? new FakeMode(*info) : nullptr;
        return info != nullptr ? S_OK : E_INVALIDARG;
    }
    HRESULT GetDisplayModeIterator(IDeckLinkDisplayModeIterator** iterator) override
    {
        *iterator = new FakeModeIterator;
        return S_OK;
    }
    HRESULT SetScreenPreviewCallback(IDeckLinkScreenPreviewCallback*) override
    {
        return E_NOTIMPL;
    }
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
    HRESULT CreateVideoFrameWithBuffer(int32_t, int32_t, int32_t, BMDPixelFormat, BMDFrameFlags,
                                       IDeckLinkVideoBuffer*,
                                       IDeckLinkMutableVideoFrame** out) override
    {
        *out = nullptr;
        return E_NOTIMPL;
    }
    HRESULT RowBytesForPixelFormat(BMDPixelFormat, int32_t, int32_t*) override { return E_NOTIMPL; }
    HRESULT CreateAncillaryData(BMDPixelFormat, IDeckLinkVideoFrameAncillary**) override
    {
        return E_NOTIMPL;
    }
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
    HRESULT ScheduleVideoFrame(IDeckLinkVideoFrame*, BMDTimeValue, BMDTimeValue,
                               BMDTimeScale) override
    {
        return E_NOTIMPL;
    }
    HRESULT SetScheduledFrameCompletionCallback(IDeckLinkVideoOutputCallback*) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetBufferedVideoFrameCount(uint32_t*) override { return E_NOTIMPL; }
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
    HRESULT WriteAudioSamplesSync(void* buffer, uint32_t frames, uint32_t* written) override
    {
        std::lock_guard lock(state().mu);
        if (buffer == nullptr || state().log.audio_channels == 0) {
            return E_FAIL;
        }
        state().log.audio_frames_written += frames;
        if (written != nullptr) {
            *written = frames;
        }
        return S_OK;
    }
    HRESULT BeginAudioPreroll() override { return E_NOTIMPL; }
    HRESULT EndAudioPreroll() override { return E_NOTIMPL; }
    HRESULT ScheduleAudioSamples(void*, uint32_t, BMDTimeValue, BMDTimeScale, uint32_t*) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetBufferedAudioSampleFrameCount(uint32_t* buffered) override
    {
        // Played as soon as written: the sink tops it up each frame.
        *buffered = 0;
        return S_OK;
    }
    HRESULT FlushBufferedAudioSamples() override { return S_OK; }
    HRESULT SetAudioCallback(IDeckLinkAudioOutputCallback*) override { return E_NOTIMPL; }
    HRESULT StartScheduledPlayback(BMDTimeValue, BMDTimeScale, double) override { return E_NOTIMPL; }
    HRESULT StopScheduledPlayback(BMDTimeValue, BMDTimeValue*, BMDTimeScale) override
    {
        return E_NOTIMPL;
    }
    HRESULT IsScheduledPlaybackRunning(bool*) override { return E_NOTIMPL; }
    HRESULT GetScheduledStreamTime(BMDTimeScale, BMDTimeValue*, double*) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetReferenceStatus(BMDReferenceStatus*) override { return E_NOTIMPL; }
    HRESULT GetHardwareReferenceClock(BMDTimeScale, BMDTimeValue*, BMDTimeValue*,
                                      BMDTimeValue*) override
    {
        return E_NOTIMPL;
    }
    HRESULT GetFrameCompletionReferenceTimestamp(IDeckLinkVideoFrame*, BMDTimeScale,
                                                 BMDTimeValue*) override
    {
        return E_NOTIMPL;
    }

private:
    REFIID own_iid() const override { return IID_IDeckLinkOutput; }
};

class FakeInput final : public Counted<IDeckLinkInput> {
public:
    HRESULT DoesSupportVideoMode(BMDVideoConnection, BMDDisplayMode mode, BMDPixelFormat format,
                                 BMDVideoInputConversionMode, BMDSupportedVideoModeFlags,
                                 BMDDisplayMode* actual, bool* supported) override
    {
        if (supported == nullptr) {
            return E_INVALIDARG;
        }
        *supported = supports(mode, format);
        if (actual != nullptr) {
            *actual = *supported ? mode : BMDDisplayMode(bmdModeUnknown);
        }
        return S_OK;
    }
    HRESULT GetDisplayMode(BMDDisplayMode mode, IDeckLinkDisplayMode** out) override
    {
        const ModeInfo* info = find_mode(mode);
        *out = info != nullptr ? new FakeMode(*info) : nullptr;
        return info != nullptr ? S_OK : E_INVALIDARG;
    }
    HRESULT GetDisplayModeIterator(IDeckLinkDisplayModeIterator** iterator) override
    {
        *iterator = new FakeModeIterator;
        return S_OK;
    }
    HRESULT SetScreenPreviewCallback(IDeckLinkScreenPreviewCallback*) override
    {
        return E_NOTIMPL;
    }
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
    HRESULT EnableVideoInputWithAllocatorProvider(BMDDisplayMode, BMDPixelFormat,
                                                  BMDVideoInputFlags,
                                                  IDeckLinkVideoBufferAllocatorProvider*) override
    {
        return E_NOTIMPL;
    }
    HRESULT DisableVideoInput() override
    {
        std::lock_guard lock(state().mu);
        state().log.input_mode = 0;
        state().log.input_format = 0;
        return S_OK;
    }
    HRESULT GetAvailableVideoFrameCount(uint32_t*) override { return E_NOTIMPL; }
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
    HRESULT GetAvailableAudioSampleFrameCount(uint32_t*) override { return E_NOTIMPL; }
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
    HRESULT PauseStreams() override
    {
        std::lock_guard lock(state().mu);
        state().log.input_streaming = false;
        return S_OK;
    }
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
    HRESULT GetHardwareReferenceClock(BMDTimeScale, BMDTimeValue*, BMDTimeValue*,
                                      BMDTimeValue*) override
    {
        return E_NOTIMPL;
    }

private:
    REFIID own_iid() const override { return IID_IDeckLinkInput; }
};

class FakeDevice final : public Counted<IDeckLink> {
public:
    HRESULT GetModelName(const char** name) override
    {
        *name = copy_string("Fake DeckLink");
        return S_OK;
    }
    HRESULT GetDisplayName(const char** name) override
    {
        *name = copy_string("Fake DeckLink (1)");
        return S_OK;
    }

private:
    REFIID own_iid() const override { return IID_IDeckLink; }
    HRESULT query_other(REFIID iid, LPVOID* out) override
    {
        if (!k_current) {
            return E_NOINTERFACE;
        }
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

class FakeIterator final : public Counted<IDeckLinkIterator> {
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
    REFIID own_iid() const override { return IID_IDeckLinkIterator; }
    bool listed_ = false;
};

class FakeInformation final : public Counted<IDeckLinkAPIInformation> {
public:
    HRESULT GetFlag(BMDDeckLinkAPIInformationID, bool*) override { return E_NOTIMPL; }
    HRESULT GetInt(BMDDeckLinkAPIInformationID id, int64_t* value) override
    {
        if (id != BMDDeckLinkAPIVersion) {
            return E_NOTIMPL;
        }
        *value = FAKE_DECKLINK_API_VERSION;
        return S_OK;
    }
    HRESULT GetFloat(BMDDeckLinkAPIInformationID, double*) override { return E_NOTIMPL; }
    HRESULT GetString(BMDDeckLinkAPIInformationID, const char**) override { return E_NOTIMPL; }

private:
    REFIID own_iid() const override { return IID_IDeckLinkAPIInformation; }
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

FAKE_DECKLINK_EXPORT FakeDeckLinkLog fake_decklink_log()
{
    std::lock_guard lock(state().mu);
    FakeDeckLinkLog out = state().log;
    out.live_objects = g_live.load();
    return out;
}

FAKE_DECKLINK_EXPORT void fake_decklink_plug(int plugged)
{
    std::lock_guard lock(state().mu);
    state().plugged = plugged != 0;
}

FAKE_DECKLINK_EXPORT int fake_decklink_send_frame(std::uint8_t y, std::uint8_t u, std::uint8_t v)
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
    auto* sound = new FakeAudioPacket(2, 2);
    callback->VideoInputFrameArrived(frame, sound);
    sound->Release();
    frame->Release();
    callback->Release();
    return 1;
}

FAKE_DECKLINK_EXPORT int fake_decklink_signal(std::uint32_t mode, int rgb)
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
        rgb != 0 ? bmdDetectedVideoInputRGB444 : bmdDetectedVideoInputYCbCr422);
    display_mode->Release();
    callback->Release();
    return 1;
}

FAKE_DECKLINK_EXPORT void fake_decklink_set_keyers(int internal, int external)
{
    std::lock_guard lock(state().mu);
    state().internal_keyer = internal != 0;
    state().external_keyer = external != 0;
}

FAKE_DECKLINK_EXPORT void fake_decklink_set_keyable(int keyable)
{
    std::lock_guard lock(state().mu);
    state().keyable = keyable != 0;
}

FAKE_DECKLINK_EXPORT void fake_decklink_refuse_keyer(int refuse)
{
    std::lock_guard lock(state().mu);
    state().refuse_keyer = refuse;
}

FAKE_DECKLINK_EXPORT void fake_decklink_set_input(int locked, std::uint32_t detected)
{
    std::lock_guard lock(state().mu);
    state().input_locked = locked;
    state().input_detected = detected;
}
