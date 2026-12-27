#pragma once

// A real audio file for tests that play one: a WAV of a quiet tone, written
// on the spot so the suite needs no binary fixture.

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <ostream>

namespace seventhslide::test {

/// The header of a WAV file with ``data_bytes`` of samples after it. ``format``
/// is 1 for whole numbers and 3 for floats, of ``bits`` each. ``out`` is opened
/// binary.
inline void write_wav_header(std::ostream& out, int format, int channels, int rate, int bits,
                             std::uint32_t data_bytes)
{
    // Low byte first.
    const auto put = [&](std::uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out.put(static_cast<char>((v >> (8 * i)) & 0xff));
        }
    };
    const auto u32 = [&](std::uint32_t v) { put(v, 4); };
    const auto u16 = [&](int v) { put(static_cast<std::uint32_t>(v), 2); };
    const int frame_bytes = channels * (bits / 8);
    out << "RIFF";
    u32(36 + data_bytes);
    out << "WAVEfmt ";
    u32(16);
    u16(format);
    u16(channels);
    u32(static_cast<std::uint32_t>(rate));
    u32(static_cast<std::uint32_t>(rate * frame_bytes));
    u16(frame_bytes);
    u16(bits);
    out << "data";
    u32(data_bytes);
}

/// Write ``seconds`` of a 440 Hz tone, 8 kHz mono 16-bit PCM, to ``path``, its
/// folder made first.
inline void write_tone_wav(const std::filesystem::path& path, double seconds = 1.0)
{
    constexpr int rate = 8000;
    const auto samples = static_cast<std::uint32_t>(seconds * rate);
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    write_wav_header(out, 1, 1, rate, 16, samples * 2);
    for (std::uint32_t i = 0; i < samples; ++i) {
        const double t = static_cast<double>(i) / rate;
        const auto sample = static_cast<std::int16_t>(2000.0 * std::sin(2.0 * std::numbers::pi * 440.0 * t));
        out.write(reinterpret_cast<const char*>(&sample), 2);
    }
}

}  // namespace seventhslide::test
