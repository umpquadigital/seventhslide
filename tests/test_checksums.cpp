// The checksums a download is held to: a SHA2-256SUMS file read as
// sha256sum writes it, a file's own SHA-256, and minisign's signatures,
// which a release's checksums carry.
#include <catch2/catch_test_macros.hpp>

#include "signed_release.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/crypto/encoding.hpp>
#include <seventhslide/crypto/minisign.hpp>
#include <seventhslide/crypto/sha256.hpp>

#include <atomic>
#include <fstream>
#include <string>
#include <string_view>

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

    // Asked to stop: no digest of a part.
    std::atomic<bool> cancelled = false;
    CHECK(sha256_hex_of_file(tmp.path / "big.bin", &cancelled) == sha256_hex(big));
    cancelled = true;
    CHECK_FALSE(sha256_hex_of_file(tmp.path / "big.bin", &cancelled).has_value());
}

namespace {

// Made with minisign 0.12 itself (minisign -G -W, then minisign -S -t
// "SeventhSlide 9.0.0"), from a throwaway key whose secret half was
// deleted: proof that what the app checks is what minisign writes.
constexpr std::string_view k_minisign_key = "RWSzY8JAFVR4P75K2FPs1lICJOAYstVsbbX5oH+IaMDp6jXwzf+HTKkZ";
constexpr std::string_view k_minisign_message =
    "0000000000000000000000000000000000000000000000000000000000000001  "
    "seventhslide-ubuntu-24.04-amd64.deb\n"
    "00000000000000000000000000000000000000000000000000000000000000ff  "
    "SeventhSlide-Windows-x64-Setup.exe\n";
constexpr std::string_view k_minisign_signature =
    "untrusted comment: signature from minisign secret key\n"
    "RUSzY8JAFVR4P8Pit2E+jGp5jFQPWDkS0Msy8RpNzWiKuFHNTg+on1d+ao35Cwi/1J8IDou/xFQsq1xjRvFbUYi8hpfrVDeNZA8=\n"
    "trusted comment: SeventhSlide 9.0.0\n"
    "KrYJuvyuBDWU97QTLl5dPOcQoHrunZHofv7ej/jpxxlwUVWT19HToMNm7zAzFj5OfOIUqRc1fo95ToCCBKevAA==\n";

} // namespace

TEST_CASE("BLAKE2b-512 is the digest RFC 7693 gives", "[crypto][minisign]")
{
    CHECK(seventhslide::crypto::to_hex(blake2b512("abc"))
          == "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
             "7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923");
}

TEST_CASE("A signature minisign made is taken, with its trusted comment", "[crypto][minisign]")
{
    const auto key = MinisignKey::from_base64(k_minisign_key);
    REQUIRE(key);
    CHECK(key->base64() == k_minisign_key);
    // minisign shows the id the other way round: 3F78541540C263B3.
    CHECK(seventhslide::crypto::to_hex(key->id()) == "b363c2401554783f");
    CHECK(key->verify(k_minisign_message, k_minisign_signature) == "SeventhSlide 9.0.0");
    // A Windows line end on each line changes nothing.
    std::string crlf;
    for (const char c : k_minisign_signature) {
        crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
    }
    CHECK(key->verify(k_minisign_message, crlf) == "SeventhSlide 9.0.0");
    // Nor does a last line without its line end.
    CHECK(key->verify(k_minisign_message, k_minisign_signature.substr(0, k_minisign_signature.size() - 1))
          == "SeventhSlide 9.0.0");
}

TEST_CASE("One byte changed in the file, its signature or its trusted comment is refused",
          "[crypto][minisign]")
{
    const auto key = MinisignKey::from_base64(k_minisign_key);
    REQUIRE(key);
    std::string message(k_minisign_message);
    message[63] = '2';
    CHECK_FALSE(key->verify(message, k_minisign_signature));

    std::string comment(k_minisign_signature);
    comment.replace(comment.find("9.0.0"), 5, "9.0.1");
    CHECK_FALSE(key->verify(k_minisign_message, comment));

    std::string signature(k_minisign_signature);
    const auto line = signature.find('\n') + 1;
    signature[line + 20] = signature[line + 20] == 'A' ? 'B' : 'A';
    CHECK_FALSE(key->verify(k_minisign_message, signature));

    // Lines missing, added, or out of their places.
    const std::string whole(k_minisign_signature);
    CHECK_FALSE(key->verify(k_minisign_message, whole.substr(0, whole.rfind('\n', whole.size() - 2) + 1)));
    CHECK_FALSE(key->verify(k_minisign_message, whole + "extra\n"));
    CHECK_FALSE(key->verify(k_minisign_message, whole + "\n"));
    CHECK_FALSE(key->verify(k_minisign_message, "trusted comment: x\n" + whole.substr(whole.find('\n') + 1)));
    CHECK_FALSE(key->verify(k_minisign_message, ""));
}

TEST_CASE("Another key's signature, and the legacy form, are refused", "[crypto][minisign]")
{
    const seventhslide::test::TestReleaseKey ours;
    const seventhslide::test::TestReleaseKey theirs;
    const std::string message = "a file";
    CHECK(ours.key().verify(message, ours.sign(message, "c")) == "c");
    CHECK_FALSE(ours.key().verify(message, theirs.sign(message, "c")));
    // The same id on another key: the signature, not the id, decides.
    const auto impostor = MinisignKey::from_key(theirs.key().key(), ours.key().id());
    REQUIRE(impostor);
    CHECK_FALSE(impostor->verify(message, ours.sign(message, "c")));
    // Signed whole, as minisign did before 0.11: not taken.
    CHECK_FALSE(ours.key().verify(message, ours.sign(message, "c", "Ed")));
}

TEST_CASE("A minisign key is read only from its own line", "[crypto][minisign]")
{
    const auto key = MinisignKey::from_base64(k_minisign_key);
    REQUIRE(key);
    CHECK(MinisignKey::from_base64(key->base64()));
    // Not "Ed" first: a signature line is not a key.
    CHECK_FALSE(MinisignKey::from_base64(
        "RUSzY8JAFVR4P8Pit2E+jGp5jFQPWDkS0Msy8RpNzWiKuFHNTg+on1d+ao35Cwi/1J8IDou/xFQsq1xjRvFbUYi8hpfrVDeNZA8="));
    CHECK_FALSE(MinisignKey::from_base64(""));
    CHECK_FALSE(MinisignKey::from_base64(std::string(k_minisign_key) + "\n"));
    CHECK_FALSE(MinisignKey::from_base64(seventhslide::crypto::to_base64("Ed12345678short")));
    CHECK_FALSE(MinisignKey::from_key(key->key(), "short"));
}
