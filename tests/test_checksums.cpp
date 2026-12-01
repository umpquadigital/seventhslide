// The checksums a download is held to: a SHA2-256SUMS file read as
// sha256sum writes it, and a file's own SHA-256.
#include <catch2/catch_test_macros.hpp>

#include "test_temp_dir.hpp"

#include <seventhslide/crypto/sha256.hpp>

#include <fstream>
#include <string>

using namespace seventhslide::crypto;

TEST_CASE("A SHA2-256SUMS file gives each name its digest, in lower case", "[crypto]")
{
    const std::string a(64, 'a');
    const std::string b = std::string(63, 'B') + "c";
    const auto sums = parse_sha256sums(a + "  yt-dlp\n" + b + " *yt-dlp_linux\r\n"
                                       + "short  yt-dlp_macos\n" + std::string(64, 'g')
                                       + "  yt-dlp.exe\n\n");
    REQUIRE(sums.size() == 2);
    CHECK_FALSE(sums.contains("yt-dlp.exe"));
    CHECK(sums.at("yt-dlp") == a);
    CHECK(sums.at("yt-dlp_linux") == std::string(63, 'b') + "c");
    CHECK_FALSE(sums.contains("yt-dlp_macos"));
}

TEST_CASE("A file's SHA-256 is read from the file, and a missing file has none", "[crypto]")
{
    const seventhslide::test::TempDir tmp;
    // More than one piece of the read, so the pieces are joined.
    std::string big(200 * 1024, 'x');
    big[100] = 'y';
    {
        std::ofstream{tmp.path / "big.bin", std::ios::binary} << big;
        std::ofstream{tmp.path / "empty.bin", std::ios::binary};
    }
    CHECK(sha256_hex_of_file(tmp.path / "big.bin") == sha256_hex(big));
    CHECK(sha256_hex_of_file(tmp.path / "empty.bin")
          == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK_FALSE(sha256_hex_of_file(tmp.path / "missing.bin").has_value());
}
