#include "seventhslide/util/crc32.hpp"

#include <array>
#include <cstddef>

namespace seventhslide::util {

namespace {

/// How many bytes ``update`` takes a step.
constexpr std::size_t k_step = 8;

/// ``tables[0][n]`` is the CRC of byte ``n``; ``tables[k][n]`` that of ``n``
/// with ``k`` zero bytes after it, so the bytes of a step are looked up at once
/// ("slicing by eight").
[[nodiscard]] constexpr std::array<std::array<std::uint32_t, 256>, k_step> make_crc_tables() noexcept
{
    std::array<std::array<std::uint32_t, 256>, k_step> tables{};
    for (std::uint32_t n = 0; n < 256; ++n) {
        std::uint32_t c = n;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        tables[0][n] = c;
    }
    for (std::size_t k = 1; k < k_step; ++k) {
        for (std::size_t n = 0; n < 256; ++n) {
            const auto before = tables[k - 1][n];
            tables[k][n] = tables[0][before & 0xFFu] ^ (before >> 8);
        }
    }
    return tables;
}

constexpr auto k_crc_tables = make_crc_tables();

}  // namespace

void Crc32::update(std::string_view bytes) noexcept
{
    std::uint32_t c = state_;
    for (; bytes.size() >= k_step; bytes.remove_prefix(k_step)) {
        const auto byte = [&bytes](std::size_t i) -> std::uint32_t { return static_cast<unsigned char>(bytes[i]); };
        c ^= byte(0) | byte(1) << 8 | byte(2) << 16 | byte(3) << 24;
        c = k_crc_tables[7][c & 0xFFu] ^ k_crc_tables[6][(c >> 8) & 0xFFu] ^ k_crc_tables[5][(c >> 16) & 0xFFu]
            ^ k_crc_tables[4][c >> 24] ^ k_crc_tables[3][byte(4)] ^ k_crc_tables[2][byte(5)]
            ^ k_crc_tables[1][byte(6)] ^ k_crc_tables[0][byte(7)];
    }
    for (const char ch : bytes) {
        c = k_crc_tables[0][(c ^ static_cast<unsigned char>(ch)) & 0xFFu] ^ (c >> 8);
    }
    state_ = c;
}

std::uint32_t crc32(std::string_view bytes) noexcept
{
    Crc32 crc;
    crc.update(bytes);
    return crc.value();
}

}  // namespace seventhslide::util
