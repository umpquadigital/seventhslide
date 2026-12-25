// The store's signed files: a first line and the body it signs, by what the
// file is and what it holds.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <seventhslide/crypto/encoding.hpp>
#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/sync/signed_file.hpp>
#include <seventhslide/sync/sync_store.hpp>
#include <seventhslide/util/strings.hpp>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

using seventhslide::crypto::SigningKey;
using seventhslide::sync::DamagedFile;
using seventhslide::sync::FileName;
using seventhslide::sync::is_stamp;
using seventhslide::sync::read_signed;
using seventhslide::sync::same_content;
using seventhslide::sync::sign_file;

namespace {

const FileName k_file{"change file", "0a1b/office/41"};
constexpr std::string_view k_body = R"({"format":4,"words":"Holy, holy"})";

SigningKey key_of(char seed)
{
    return SigningKey::from_seed(std::string(SigningKey::k_seed_size, seed)).value();
}

/// ``k_body`` signed, with ``now`` for ``was`` in the first line.
std::string with(std::string_view was, std::string_view now)
{
    auto text = sign_file(k_file, k_body, key_of('a'));
    const auto at = text.find(was);
    REQUIRE(at < text.find('\n'));
    return text.replace(at, was.size(), now);
}

}  // namespace

TEST_CASE("A signed file is read back as it was written, with who signed it", "[sync][signed]")
{
    const auto key = key_of('a');
    // The body is any bytes: line breaks, none at all, no JSON.
    const std::string body = GENERATE(std::string(k_body), std::string(), std::string("\n\n{\0}", 5));
    const auto text = sign_file(k_file, body, key);
    const auto read = read_signed(k_file, text);
    CHECK(read.body == body);
    CHECK(read.key == key.public_key());
    CHECK(read.stamp.digest == seventhslide::crypto::sha256_hex(body));
    CHECK(sign_file(k_file, body, key) == text);
}

TEST_CASE("What a file's signature signs does not change", "[sync][signed]")
{
    // What every computer signs and checks: another text here is another
    // format.
    const auto key = key_of('a');
    const auto signature = seventhslide::crypto::to_base64(
        key.sign("SeventhSlide change file\ncomputer\n0a1b/office/41\n"
                 + seventhslide::crypto::sha256_hex(k_body)));
    CHECK(sign_file(k_file, k_body, key)
          == R"({"format":3,"signatures":[{"as":"computer","key":")" + key.public_key().base64()
                 + R"(","signature":")" + signature + "\"}]}\n" + std::string(k_body));
}

TEST_CASE("A signature given for one file is none for another", "[sync][signed]")
{
    const auto text = sign_file(k_file, k_body, key_of('a'));
    const auto other = GENERATE(FileName{"snapshot", "0a1b/office/41"},       // another kind
                                FileName{"change file", "0a1b/office/42"},    // another number
                                FileName{"change file", "0a1b/laptop/41"},    // another computer
                                FileName{"change file", "ffff/office/41"});   // another library
    CHECK_THROWS_AS(read_signed(other, text), DamagedFile);
    CHECK_FALSE(is_stamp(key_of('a').public_key(), read_signed(k_file, text).stamp, other));
}

TEST_CASE("A file changed anywhere after it was signed is damaged", "[sync][signed]")
{
    // Damage, not a file of a later format, whichever bit it is.
    const auto text = sign_file(k_file, k_body, key_of('a'));
    for (std::size_t at = 0; at < text.size(); ++at) {
        INFO("at " << at << " of " << text);
        for (int bit = 0; bit < 8; ++bit) {
            auto flipped = text;
            flipped[at] = static_cast<char>(static_cast<unsigned char>(flipped[at]) ^ (1U << bit));
            CHECK_THROWS_AS(read_signed(k_file, flipped), DamagedFile);
        }
        CHECK_THROWS_AS(read_signed(k_file, text.substr(0, at)), DamagedFile);
        CHECK_THROWS_AS(read_signed(k_file, text.substr(at + 1)), DamagedFile);
        CHECK_THROWS_AS(read_signed(k_file, std::string(text).insert(at, " ")), DamagedFile);
    }
    CHECK_THROWS_AS(read_signed(k_file, text + " "), DamagedFile);
    CHECK_THROWS_AS(read_signed(k_file, text + text), DamagedFile);
}

TEST_CASE("A first line has one form, and says one writer's signature", "[sync][signed]")
{
    CHECK(read_signed(k_file, with("computer", "computer")).body == k_body);

    // Each is the same JSON, or as good a one, and none is what was written.
    const auto key = key_of('a').public_key().base64();
    const auto other = key_of('b').public_key().base64();
    for (const auto& text : {
             with("computer", "admin"),
             with("computer", "Computer"),
             with("computer", "\\u0063omputer"),
             with(":3", ":2"),
             with(":3", ":4"),
             with(":3", ":3.0"),
             with(",", "," + std::string(100000, ' ')),
             with("{", "{\"format\":3,"),
             with("{", "{\"note\":1,"),
             with("]", ",{}]"),
             with(key, other),
             with(key, std::string(key.size(), '!')),
             std::string(k_body),
         }) {
        INFO(text.substr(0, 300));
        CHECK_THROWS_AS(read_signed(k_file, text), DamagedFile);
    }
}

TEST_CASE("A file larger than a library's may be is not read", "[sync][signed]")
{
    const auto text = [](std::int64_t size) {
        const auto around = sign_file(k_file, "", key_of('a')).size();
        return sign_file(k_file, std::string(static_cast<std::size_t>(size) - around, 'x'), key_of('a'));
    };
    CHECK_NOTHROW(read_signed(k_file, text(seventhslide::sync::k_largest_store_file)));
    CHECK_THROWS_AS(read_signed(k_file, text(seventhslide::sync::k_largest_store_file + 1)), DamagedFile);
}

TEST_CASE("A stamp proves what a file holds without the file", "[sync][signed]")
{
    const auto key = key_of('a');
    const auto stamp = read_signed(k_file, sign_file(k_file, k_body, key)).stamp;
    CHECK(is_stamp(key.public_key(), stamp, k_file));

    CHECK_FALSE(is_stamp(key_of('b').public_key(), stamp, k_file));
    CHECK_FALSE(is_stamp(key.public_key(), {seventhslide::crypto::sha256_hex("other"), stamp.signature}, k_file));
    CHECK_FALSE(is_stamp(key.public_key(), {stamp.digest, "no signature"}, k_file));
    CHECK_FALSE(is_stamp(key.public_key(), {}, k_file));

    // What its key did sign, of a digest no content has.
    for (const auto& odd : {seventhslide::util::to_upper(stamp.digest), stamp.digest.substr(1), stamp.digest + "0"}) {
        INFO(odd);
        const auto of_none = seventhslide::crypto::to_base64(
            key.sign("SeventhSlide change file\ncomputer\n" + k_file.name + "\n" + odd));
        CHECK_FALSE(is_stamp(key.public_key(), {odd, of_none}, k_file));
    }
}

TEST_CASE("A file's name holds no line break", "[sync][signed]")
{
    CHECK_THROWS_AS(sign_file({"change file", "0a1b/office\n/41"}, k_body, key_of('a')), std::logic_error);
    CHECK_THROWS_AS(sign_file({"change\nfile", "0a1b/office/41"}, k_body, key_of('a')), std::logic_error);
}

TEST_CASE("Two contents under one number are told apart, and one signed twice is not", "[sync][signed]")
{
    const auto text = sign_file(k_file, k_body, key_of('a'));
    CHECK(same_content(text, text));
    CHECK(same_content(text, sign_file(k_file, k_body, key_of('b'))));

    const auto other = sign_file(k_file, R"({"format":4,"words":"Worthy"})", key_of('a'));
    CHECK_FALSE(same_content(text, other));
    CHECK(read_signed(k_file, text).stamp.digest != read_signed(k_file, other).stamp.digest);
}
