// A snapshot's index: written, read back by another computer, and refused when
// it says what no computer would.
#include "test_qt_app.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/encoding.hpp>
#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/sync/replicated_state.hpp>
#include <seventhslide/sync/snapshot_file.hpp>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using nlohmann::json;
namespace crypto = seventhslide::crypto;
namespace db = seventhslide::db;
using crypto::SigningKey;
using seventhslide::sync::DamagedFile;
using seventhslide::sync::k_snapshot_file_format;
using seventhslide::sync::read_snapshot_index;
using seventhslide::sync::RefusedFile;
using seventhslide::sync::SnapshotLabel;
using seventhslide::sync::SnapshotName;
using seventhslide::sync::Stamp;
using seventhslide::sync::write_snapshot_index;

namespace {

// Not outside, where the system has a function of that name.
namespace sync = seventhslide::sync;

const std::string k_library = "0a1b2c3d0a1b2c3d0a1b2c3d0a1b2c3d";
const std::string k_part = "0123456789abcdef0123456789abcdeffedcba9876543210fedcba9876543210";
const std::string k_other_part = "fedcba9876543210fedcba98765432100123456789abcdef0123456789abcdef";
const std::string k_signature = crypto::to_base64(std::string(crypto::PublicKey::k_signature_size, 'a'));
const Stamp k_stamp{k_part, k_signature};
const SnapshotName k_name{"office", 58};

const SigningKey& key()
{
    static const auto made = SigningKey::from_seed(std::string(SigningKey::k_seed_size, 'a')).value();
    return made;
}

SnapshotLabel sample()
{
    SnapshotLabel out;
    out.schema = db::k_schema_version;
    out.origin = {k_library, "Office Mac", "2026-12-25T10:00:00Z"};
    out.machine = "office";
    out.counter = 812;
    out.files = {{"laptop", {17, k_stamp, {}}}, {"office", {41, k_stamp, {{"laptop", 16}}}}};
    out.parts = {{k_part, 4190211}, {k_other_part, 1}};
    return out;
}

/// The body ``sample`` is written as.
json sample_body()
{
    const auto text = write_snapshot_index(sample(), key());
    return json::parse(text.substr(text.find('\n') + 1));
}

/// ``body`` read as ``name``, signed by its writer.
SnapshotLabel read_body(std::string_view body, const SnapshotName& name = k_name)
{
    const auto text = sync::sign_file(sync::snapshot_file_name(k_library, name), body, key());
    return read_snapshot_index(k_library, name, key().public_key(), text);
}

/// ``body``, whoever read it, is refused, and saying ``why``.
void refuses(std::string_view body, std::string_view why, const SnapshotName& name = k_name)
{
    INFO(body.substr(0, 2000));
    INFO("should be refused as: " << why);
    try {
        (void)read_body(body, name);
        FAIL_CHECK("it was taken");
    } catch (const RefusedFile& ex) {
        INFO(ex.what());
        CHECK(std::string_view(ex.what()).find(why) != std::string_view::npos);
    }
}

using Change = std::function<void(json& body)>;

/// ``sample`` with ``change`` made to its body is refused, and saying ``why``.
void refuses(const Change& change, std::string_view why)
{
    auto body = sample_body();
    change(body);
    refuses(body.dump(), why);
}

/// ``count`` computers in a snapshot, with a file of each.
SnapshotLabel of_computers(std::size_t count)
{
    auto out = sample();
    out.files.clear();
    for (std::size_t i = 0; i < count; ++i) {
        out.files["m" + std::to_string(i)] = {1, k_stamp, {}};
    }
    return out;
}

SnapshotLabel of_parts(std::size_t count)
{
    auto out = sample();
    out.parts.clear();
    for (std::size_t i = 0; i < count; ++i) {
        out.parts.push_back({crypto::sha256_hex(std::to_string(i)), 1});
    }
    return out;
}

}  // namespace

TEST_CASE("A snapshot's index does not change its bytes", "[sync][snapshot]")
{
    seventhslide::test::ensure_qt_application();
    // What every computer reads: another text here is another format.
    const auto stamp = R"("digest":")" + k_part + R"(","signature":")" + k_signature + "\"";
    const auto body = R"({"computer":"Office Mac","counter":812,)"
                      R"("files":{"laptop":{"count":17,)" + stamp
                      + R"(},"office":{"built_on":{"laptop":16},"count":41,)" + stamp
                      + R"(}},"format":5,"library":"0a1b2c3d0a1b2c3d0a1b2c3d0a1b2c3d","machine":"office",)"
                        R"("parts":[{"sha256":")" + k_part + R"(","size":4190211},{"sha256":")" + k_other_part
                      + R"(","size":1}],"schema":)" + std::to_string(db::k_schema_version)
                      + R"(,"time":"2026-12-25T10:00:00Z"})";
    const auto text = sync::sign_file({"snapshot", k_library + "/office/58"}, body, key());
    CHECK(sample().name() == k_name);
    CHECK(write_snapshot_index(sample(), key()) == text);
    CHECK(read_snapshot_index(k_library, k_name, key().public_key(), text) == sample());
}

TEST_CASE("A snapshot may be of a computer that has sent nothing, and hold nothing", "[sync][snapshot]")
{
    // One that just joined writes one too; and files may say nothing.
    seventhslide::test::ensure_qt_application();
    auto label = sample();
    label.machine = "tablet";
    label.origin.computer = "";
    label.parts.clear();
    const auto text = write_snapshot_index(label, key());
    CHECK(read_snapshot_index(k_library, {"tablet", 58}, key().public_key(), text) == label);
}

TEST_CASE("A later SeventhSlide's index is read, but for what it adds", "[sync][snapshot]")
{
    seventhslide::test::ensure_qt_application();
    auto body = sample_body();
    auto label = sample();
    SECTION("of a later format") { label.format = k_snapshot_file_format + 1; }
    SECTION("of a later schema") { label.schema = db::k_schema_version + 1; }
    body["format"] = label.format;
    body["schema"] = label.schema;
    body["pages"] = {1, 2};
    body["files"]["office"]["note"] = "a member added";
    body["parts"][0]["kind"] = 3;
    CHECK(read_body(body.dump()) == label);

    // What a label says is held to the same whatever comes after it.
    for (const auto& [change, why] : std::vector<std::pair<Change, std::string_view>>{
             {[](json& b) { b.erase("counter"); }, "No counter"},
             {[](json& b) { b["files"]["office"].erase("digest"); }, "No digest"},
             {[](json& b) { b["files"]["office"]["built_on"]["tablet"] = 1; }, "holds none of"},
             {[](json& b) { b["parts"][1] = b["parts"][0]; }, "A part named twice"},
         }) {
        auto bad = body;
        change(bad);
        refuses(bad.dump(), why);
    }
}

TEST_CASE("An index of an earlier format or schema is refused", "[sync][snapshot]")
{
    seventhslide::test::ensure_qt_application();
    refuses([](json& b) { b["format"] = k_snapshot_file_format - 1; }, "an earlier format");
    refuses([](json& b) { b["schema"] = db::k_schema_version - 1; }, "an earlier library");
}

TEST_CASE("An index says which snapshot it is, and nothing no computer would", "[sync][snapshot]")
{
    seventhslide::test::ensure_qt_application();
    constexpr std::string_view another = "says it is another file";
    constexpr std::string_view no_number = "is no number it may be";
    constexpr std::string_view no_stamp = "No stamp of a file";
    const std::vector<std::pair<Change, std::string_view>> cases{
        {[](json& b) { b = json::array({1}); }, "no snapshot's index"},
        // 2^32 and this one.
        {[](json& b) { b["format"] = 4294967296 + k_snapshot_file_format; }, no_number},
        {[](json& b) { b["schema"] = 4294967296 + db::k_schema_version; }, no_number},
        {[](json& b) { b["note"] = 1; }, "A member this format does not have"},
        {[](json& b) { b["library"] = std::string(32, 'f'); }, another},
        {[](json& b) { b["computer"] = "Office\nMac"; }, "no name one may go by"},
        {[](json& b) { b["time"] = "yesterday"; }, "no time"},
        {[](json& b) { b["machine"] = "laptop"; }, another},
        {[](json& b) { b["counter"] = 0; }, no_number},
        {[](json& b) { b["counter"] = 58 * 1024 + 1; }, no_number},

        {[](json& b) { b.erase("files"); }, another},
        {[](json& b) { b["files"] = json::object(); }, "files holds nothing"},
        {[](json& b) { b["files"] = json::array({1}); }, "files holds nothing"},
        {[](json& b) { b["files"]["office"]["count"] = 42; }, another},
        {[](json& b) { b["files"]["office"]["count"] = 0; }, no_number},
        {[](json& b) { b["files"]["office"]["count"] = sync::k_max_sequence; }, no_number},
        {[](json& b) { b["files"]["office"] = 41; }, "Not what it holds"},
        {[](json& b) { b["files"]["office"]["note"] = 1; }, "A member this format does not have"},
        {[](json& b) { b["files"]["../laptop"] = b["files"]["laptop"]; }, "No computer"},

        {[](json& b) { b["files"]["office"].erase("signature"); }, "No signature"},
        {[](json& b) { b["files"]["office"]["digest"] = "abc"; }, no_stamp},
        {[](json& b) { b["files"]["office"]["digest"] = std::string(64, 'A'); }, no_stamp},
        {[](json& b) { b["files"]["office"]["signature"] = ""; }, no_stamp},
        {[](json& b) { b["files"]["office"]["signature"] = "not base64"; }, no_stamp},
        {[](json& b) { b["files"]["office"]["signature"] = crypto::to_base64("short"); }, no_stamp},
        // Another text of the same bytes.
        {[](json& b) {
             auto text = k_signature;
             text[text.size() - 3] = 'R';
             b["files"]["office"]["signature"] = text;
         },
         no_stamp},

        {[](json& b) { b["files"]["office"]["built_on"] = json::object(); }, "built_on holds nothing"},
        {[](json& b) { b["files"]["office"]["built_on"]["laptop"] = 0; }, "Not a computer's count"},
        {[](json& b) { b["files"]["office"]["built_on"]["office"] = 40; }, "holds none of"},
        {[](json& b) { b["files"]["office"]["built_on"]["tablet"] = 1; }, "holds none of"},

        {[](json& b) { b["parts"] = json::array(); }, "parts holds nothing"},
        {[](json& b) { b["parts"][0] = k_part; }, "Not a part"},
        {[](json& b) { b["parts"][0]["note"] = 1; }, "A member this format does not have"},
        {[](json& b) { b["parts"][0]["sha256"] = "../" + k_part.substr(3); }, "No name of a part"},
        {[](json& b) { b["parts"][1]["sha256"] = k_part; }, "A part named twice"},
        {[](json& b) { b["parts"][0]["size"] = 0; }, no_number},
        {[](json& b) { b["parts"][0]["size"] = sync::k_largest_store_file + 1; }, no_number},
    };
    for (const auto& [change, why] : cases) {
        refuses(change, why);
    }

    auto text = sample_body().dump();
    text.back() = ',';
    refuses(text + R"("counter":813})", "one thing twice");
    refuses("{", "not JSON");

    auto none = sample_body();
    none.erase("files");
    refuses(none.dump(), "holds no files", {"office", 0});
    auto nowhere = sample_body();
    nowhere["machine"] = "../office";
    refuses(nowhere.dump(), "names no computer", {"../office", 58});
}

TEST_CASE("An index goes up to its bounds", "[sync][snapshot]")
{
    seventhslide::test::ensure_qt_application();
    auto label = sample();
    label.counter = 58 * 1024;
    label.parts[0].size = sync::k_largest_store_file;
    CHECK_NOTHROW(write_snapshot_index(label, key()));
    CHECK_NOTHROW(write_snapshot_index(of_parts(sync::k_most_snapshot_parts), key()));
    CHECK_NOTHROW(write_snapshot_index(of_computers(sync::k_most_computers), key()));

    // The most files there can be still have counters.
    auto most = of_computers(sync::k_most_computers);
    for (auto& [machine, writer] : most.files) {
        writer.count = sync::k_max_sequence - 1;
    }
    most.counter = sync::most_counter(most.name().files);
    CHECK(most.counter < sync::k_max_counter);
    CHECK_NOTHROW(write_snapshot_index(most, key()));
}

TEST_CASE("No index is written that others would refuse", "[sync][snapshot]")
{
    seventhslide::test::ensure_qt_application();
    CHECK_THROWS_AS(write_snapshot_index(of_parts(sync::k_most_snapshot_parts + 1), key()), RefusedFile);
    CHECK_THROWS_AS(write_snapshot_index(of_computers(sync::k_most_computers + 1), key()), RefusedFile);
    for (const auto& change : std::vector<std::function<void(SnapshotLabel&)>>{
             [](SnapshotLabel& l) { l.counter = 58 * 1024 + 1; },
             [](SnapshotLabel& l) { l.files["office"].stamp = {}; },
             [](SnapshotLabel& l) { l.files["office"].built_on["tablet"] = 1; },
             [](SnapshotLabel& l) { l.files.clear(); },
             [](SnapshotLabel& l) { l.origin.computer = "Office \xff"; },
             // Of a format that this build does not write.
             [](SnapshotLabel& l) { l.format = k_snapshot_file_format + 1; },
         }) {
        auto label = sample();
        change(label);
        CHECK_THROWS_AS(write_snapshot_index(label, key()), RefusedFile);
    }

    // Nor one larger than a store takes: each computer built on every other.
    auto large = of_computers(sync::k_most_computers);
    for (auto& [machine, writer] : large.files) {
        for (const auto& [other, files] : large.files) {
            if (other != machine) {
                writer.built_on[other] = sync::k_max_counter - 1;
            }
        }
    }
    CHECK_THROWS_AS(write_snapshot_index(large, key()), RefusedFile);
}

TEST_CASE("An index another signed, or of another name, is damaged", "[sync][snapshot]")
{
    seventhslide::test::ensure_qt_application();
    const auto text = write_snapshot_index(sample(), key());
    const auto mine = key().public_key();
    CHECK_THROWS_AS(read_snapshot_index(k_library, k_name, SigningKey::generate().public_key(), text), DamagedFile);
    CHECK_THROWS_AS(read_snapshot_index(k_library, {"office", 57}, mine, text), DamagedFile);
    CHECK_THROWS_AS(read_snapshot_index(k_library, {"laptop", 58}, mine, text), DamagedFile);
    CHECK_THROWS_AS(read_snapshot_index(std::string(32, 'f'), k_name, mine, text), DamagedFile);
    CHECK_THROWS_AS(read_snapshot_index(k_library, k_name, mine, text.substr(0, text.size() - 1)), DamagedFile);
}

TEST_CASE("An index says what files were made with, but of computers it holds none of", "[sync][snapshot]")
{
    seventhslide::test::ensure_qt_application();
    sync::ReplicatedState state;
    state.absorbed = {{"laptop", 17}, {"office", 41}};
    // What "tablet" wrote has not come, though the office had it.
    state.built_on = {{"laptop", {{"tablet", 3}}}, {"office", {{"laptop", 16}, {"tablet", 4}}}};
    const Stamp other{k_other_part, k_signature};
    const auto files = files_in(state, {{{"laptop", 17}, k_stamp}, {{"office", 41}, other}, {{"tablet", 4}, other}});
    CHECK(files
          == std::map<std::string, sync::WriterFiles>{{"laptop", {17, k_stamp, {}}},
                                                      {"office", {41, other, {{"laptop", 16}}}}});
    auto label = sample();
    label.files = files;
    CHECK_NOTHROW(write_snapshot_index(label, key()));
    // The stamp of each computer's last file, no other.
    CHECK_THROWS_AS(files_in(state, {{{"laptop", 17}, k_stamp}, {{"office", 40}, other}}), std::out_of_range);
}
