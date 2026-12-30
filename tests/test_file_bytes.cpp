// A change file's bytes: written, read back by another computer, and refused
// when no computer would write them.
#include "change_samples.hpp"
#include "db_test_helpers.hpp"
#include "random_edits.hpp"
#include "sent_files.hpp"
#include "sync_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/sync/capture.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/file_changes.hpp>
#include <seventhslide/sync/record_json.hpp>
#include <seventhslide/sync/signed_file.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using nlohmann::json;
namespace db = seventhslide::db;
using seventhslide::crypto::SigningKey;
using seventhslide::sync::DamagedFile;
using seventhslide::sync::FileChanges;
using seventhslide::sync::FileId;
using seventhslide::sync::FileOrigin;
using seventhslide::sync::k_change_file_format;
using seventhslide::sync::read_change_file;
using seventhslide::sync::read_change_file_label;
using seventhslide::sync::RefusedFile;
using seventhslide::sync::write_change_file;

namespace {

// Not outside, where the system has a function of that name.
namespace sync = seventhslide::sync;

const std::string k_library = "0a1b2c3d0a1b2c3d0a1b2c3d0a1b2c3d";
const std::string k_song = "0123456789abcdef0123456789abcdef";
const std::string k_row = "fedcba9876543210fedcba9876543210";
const std::string k_root = k_song + k_row;
const FileOrigin k_origin{k_library, "Office Mac", "2026-12-25T10:00:00Z"};
const FileId k_file{"office", 41};

const SigningKey& key()
{
    static const auto made = SigningKey::from_seed(std::string(SigningKey::k_seed_size, 'a')).value();
    return made;
}

/// A file with something of every kind in it.
FileChanges sample()
{
    FileChanges out;
    out.file = k_file;
    out.last = 42;
    out.counter = 812;
    out.seen = {{"laptop", 17}};
    out.media = {{"images/a.png", 1234, k_root, std::nullopt}};
    auto& song = out.records[{"songs", k_song}];
    song.fields["title"].value = "Joy";
    song.words["topics"] = {
        .added = {"Hope"}, .removed = {{"Peace", {{"laptop", 3}}}}, .order = std::vector<std::string>{"Hope"}};
    out.records[{"web_folders", k_song}].fields["parent_id"] = {nullptr, true};
    out.deleted = {k_file, out.seen, 1, 2, {}};
    out.deleted->records[{"service_items", k_row}] = {{{"service_id", {"services", k_song}}}, {{"songs", k_song}}};
    return out;
}

/// The body ``sample`` is written as.
json sample_body()
{
    const auto text = write_change_file(k_origin, sample(), key()).text;
    return json::parse(text.substr(text.find('\n') + 1));
}

/// ``body`` as ``k_file``, signed by its writer.
std::string signed_body(std::string_view body)
{
    return sync::sign_file(sync::change_file_name(k_library, k_file), body, key());
}

/// ``body``, whoever read it, is refused, and saying ``why``.
void refuses(std::string_view body, std::string_view why)
{
    INFO(body.substr(0, 2000));
    INFO("should be refused as: " << why);
    try {
        (void)read_change_file(k_library, k_file, key().public_key(), signed_body(body));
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

}  // namespace

TEST_CASE("A change file's bytes do not change", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    // What every computer reads: another text here is another format.
    const auto body = R"({"computer":"Office Mac","counter":812,)"
                      R"("deleted":{"part":1,"parts":2,"records":[{"key":"fedcba9876543210fedcba9876543210",)"
                      R"("names":[["songs","0123456789abcdef0123456789abcdef"]],)"
                      R"("owners":{"service_id":"0123456789abcdef0123456789abcdef"},"table":"service_items"}]},)"
                      R"("format":4,"last":42,"library":"0a1b2c3d0a1b2c3d0a1b2c3d0a1b2c3d","machine":"office",)"
                      R"("media":[{"path":"images/a.png",)"
                      R"("root":"0123456789abcdef0123456789abcdeffedcba9876543210fedcba9876543210","size":1234}],)"
                      R"("records":[{"fields":{"title":"Joy"},"key":"0123456789abcdef0123456789abcdef",)"
                      R"("table":"songs","words":{"topics":{"add":["Hope"],"order":["Hope"],)"
                      R"("remove":{"Peace":{"laptop":3}}}}},)"
                      R"({"cut":["parent_id"],"key":"0123456789abcdef0123456789abcdef","table":"web_folders"}],)"
                      R"("schema":)" + std::to_string(db::k_schema_version)
                      + R"(,"seen":{"laptop":17},"sequence":41,"time":"2026-12-25T10:00:00Z"})";
    const auto text = sync::sign_file({"change file", k_library + "/office/41"}, body, key());
    CHECK(write_change_file(k_origin, sample(), key()).text == text);

    const auto read = read_change_file(k_library, k_file, key().public_key(), text);
    CHECK(read.label.format == 4);
    CHECK(read.label.schema == db::k_schema_version);
    CHECK(read.label.origin == k_origin);
    CHECK(read.label.file == k_file);
    CHECK(read.label.last == 42);
    CHECK(read.label.counter == 812);
    CHECK(read.label.seen == sample().seen);
    CHECK(read.label.media == sample().media);
    CHECK(read.changes == sample());
    CHECK(sync::is_stamp(key().public_key(), read.stamp, sync::change_file_name(k_library, k_file)));
}

TEST_CASE("What is sent at random is read as it was", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    const int first = seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 100);
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        seventhslide::test::ChangeSamples samples(static_cast<std::uint64_t>(seed));
        std::vector<FileChanges> there;
        const auto sent = samples.capture({"office", static_cast<std::int64_t>(1 + samples.below(50))});
        for (const auto& file : sent) {
            const auto written = write_change_file(k_origin, file, key());
            const auto read = read_change_file(k_library, file.file, key().public_key(), written.text);
            CHECK(written.stamp == read.stamp);
            // As JSON is written, whoever writes it.
            const auto body = written.text.substr(written.text.find('\n') + 1);
            CHECK(json::parse(body).dump() == body);
            CHECK(changes_of(file, written.parts) == changes_of(file));
            there.push_back(read.changes.value());
        }
        CHECK(there == sent);
        CHECK_NOTHROW(sync::check_capture(there));
    }
}

TEST_CASE("A file that says nothing is one", "[sync][file]")
{
    // What ends a capture whose last files were not stored.
    seventhslide::test::ensure_qt_application();
    FileChanges empty;
    empty.file = k_file;
    empty.last = 41;
    empty.counter = 1;
    const FileOrigin unnamed{k_library, "", k_origin.time};
    const auto read = read_change_file(k_library, k_file, key().public_key(), write_change_file(unnamed, empty, key()).text);
    CHECK(read.changes == empty);
    CHECK(read.label.origin.computer.empty());
}

TEST_CASE("Of a later SeventhSlide's file the label is read, and its media here has a folder for", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    auto body = sample_body();
    SECTION("of a later format") { body["format"] = k_change_file_format + 1; }
    SECTION("of a later schema") { body["schema"] = db::k_schema_version + 1; }
    // What it holds that this format has not is no matter, nor is what it
    // holds otherwise.
    body["pages"] = {1, 2};
    body["records"] = "in another way";
    body["deleted"] = 3;
    body["media"][0]["note"] = "a member added";
    body["media"].push_back({{"path", "scores/a.pdf"}, {"size", 5}, {"root", k_root}});
    const auto text = signed_body(body.dump());
    const auto read = read_change_file(k_library, k_file, key().public_key(), text);
    CHECK_FALSE(read.changes);
    CHECK(read.label.origin == k_origin);
    CHECK(read.label.last == 42);
    CHECK(read.label.counter == 812);
    CHECK(read.label.seen == sample().seen);
    CHECK(read.label.media == sample().media);
    CHECK(read_change_file_label(k_library, k_file, key().public_key(), text).label.media == sample().media);

    // What a label says is held to the same whatever comes after it.
    for (const auto& [change, why] : std::vector<std::pair<Change, std::string_view>>{
             {[](json& b) { b.erase("counter"); }, "No counter"},
             {[](json& b) { b["seen"]["office"] = 3; }, "seen its own files"},
             {[](json& b) { b["media"][0]["path"] = "images/../a.png"; }, "No media file"},
             {[](json& b) { b["media"][1]["path"] = "a.pdf"; }, "out of its order"},
             {[](json& b) { b["media"][1] = "scores/a.pdf"; }, "No path"},
             {[](json& b) { b["computer"] = std::string(1 << 20, 'x'); }, "no name one may go by"},
             {[](json& b) { b["time"] = ""; }, "no time"},
         }) {
        auto bad = body;
        change(bad);
        refuses(bad.dump(), why);
    }
}

TEST_CASE("A file of an earlier format or schema is refused", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    refuses([](json& b) { b["format"] = k_change_file_format - 1; }, "an earlier format");
    refuses([](json& b) { b["schema"] = db::k_schema_version - 1; }, "an earlier library");
}

TEST_CASE("A label says which file it is, and nothing no computer would", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    constexpr auto k_end = sync::k_max_sequence;
    constexpr std::string_view another = "says it is another file";
    constexpr std::string_view no_number = "is no number it may be";
    const std::vector<std::pair<Change, std::string_view>> cases{
        {[](json& b) { b = json::array({1}); }, "no change file"},
        {[](json& b) { b.erase("format"); }, "No format"},
        {[](json& b) { b["format"] = 4.0; }, no_number},
        {[](json& b) { b["schema"] = "22"; }, no_number},
        // 2^32 and this one.
        {[](json& b) { b["format"] = 4294967296 + k_change_file_format; }, no_number},
        {[](json& b) { b["schema"] = 4294967296 + db::k_schema_version; }, no_number},
        {[](json& b) { b["schema"] = 18446744073709551615U; }, no_number},
        {[](json& b) { b["library"] = std::string(32, 'f'); }, another},
        {[](json& b) { b["machine"] = "laptop"; }, another},
        {[](json& b) { b["sequence"] = 42; }, another},
        {[](json& b) { b["sequence"] = 0; }, no_number},
        {[](json& b) { b["sequence"] = sync::k_max_sequence; }, no_number},
        {[](json& b) { b["last"] = 40; }, no_number},
        {[](json& b) { b["last"] = 41 + sync::k_most_files_in_one_go; }, no_number},
        {[](json& b) { b["counter"] = 0; }, no_number},
        {[](json& b) { b["counter"] = sync::k_max_counter; }, no_number},
        {[](json& b) { b["counter"] = 9223372036854775808U; }, no_number},
        {[](json& b) { b["seen"] = json::object(); }, "seen holds nothing"},
        {[](json& b) { b["seen"]["office"] = 40; }, "seen its own files"},
        {[](json& b) { b["seen"]["../laptop"] = 1; }, "Not a computer's count"},
        {[](json& b) { b["seen"]["laptop"] = 0; }, "Not a computer's count"},
        {[](json& b) { b["seen"]["laptop"] = sync::k_max_counter; }, "Not a computer's count"},
        {[](json& b) {
             for (std::size_t i = 0; i < sync::k_most_computers; ++i) {
                 b["seen"]["m" + std::to_string(i)] = 1;
             }
         },
         "more computers than a library has"},
        {[](json& b) { b["computer"] = 7; }, "Not a text"},
        {[](json& b) { b["computer"] = "Office\nMac"; }, "no name one may go by"},
        {[](json& b) { b["computer"] = std::string(65, 'x'); }, "no name one may go by"},
        {[](json& b) { b["time"] = "yesterday"; }, "no time"},
        {[](json& b) { b["time"] = "2026-12-25T10:00:00+01:00"; }, "no time"},
        {[](json& b) { b["note"] = 1; }, "A member this format does not have"},
        {[](json& b) { b["records"] = json::array(); }, "records holds nothing"},
        {[](json& b) { b["records"] = json::object({{"a", 1}}); }, "records holds nothing"},
    };
    for (const auto& [change, why] : cases) {
        refuses(change, why);
    }
    // The last file there can be.
    const auto text = [](json body, std::int64_t last) {
        body["sequence"] = k_end - 1;
        body["last"] = last;
        return sync::sign_file(sync::change_file_name(k_library, {"office", k_end - 1}), body.dump(), key());
    };
    auto alone = sample_body();
    alone.erase("deleted");
    CHECK_NOTHROW(read_change_file(k_library, {"office", k_end - 1}, key().public_key(), text(alone, k_end - 1)));
    CHECK_THROWS_AS(read_change_file(k_library, {"office", k_end - 1}, key().public_key(), text(alone, k_end)),
                    RefusedFile);
    // Nor does its writer write one past it.
    FileChanges past;
    past.file = {"office", k_end};
    past.last = k_end;
    past.counter = 1;
    CHECK_THROWS_AS(write_change_file(k_origin, past, key()), RefusedFile);
    // Not even the writer's own store names such a library or computer.
    CHECK_THROWS_AS(write_change_file({"../library", "", k_origin.time}, sample(), key()), RefusedFile);
    auto nowhere = sample();
    nowhere.file.machine = nowhere.deleted->first.machine = "../office";
    CHECK_THROWS_AS(write_change_file(k_origin, nowhere, key()), RefusedFile);
}

TEST_CASE("Another's word of a file is no word of its writer's", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    const auto stranger = SigningKey::generate();
    const auto name = sync::change_file_name(k_library, k_file);
    for (const auto& body : {sample_body().dump(), std::string("{}"), std::string(R"({"format":5})")}) {
        INFO(body);
        const auto text = sync::sign_file(name, body, stranger);
        CHECK_THROWS_AS(read_change_file(k_library, k_file, key().public_key(), text), DamagedFile);
        CHECK_THROWS_AS(read_change_file_label(k_library, k_file, key().public_key(), text), DamagedFile);
    }
}

TEST_CASE("A body is read as one thing", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    refuses("", "not JSON");
    refuses("{", "not JSON");
    refuses("[" + std::string(100000, '[') + std::string(100001, ']'), "not JSON");
    auto text = sample_body().dump();
    refuses(text + "{}", "not JSON");
    refuses(text + std::string(1, '\0') + "{}", "after its end");
    text.back() = ',';
    refuses(text + R"("counter":813})", "one thing twice");
    refuses(text + R"("\u0063ounter":813})", "one thing twice");
}

TEST_CASE("A file declares media files of a library, each once", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    constexpr std::string_view none = "No media file of a library";
    const auto path = [](const std::string& to) { return [to](json& b) { b["media"][0]["path"] = to; }; };
    refuses(path("a.png"), none);
    refuses(path("other/a.png"), none);
    refuses(path("images/../a.png"), none);
    refuses(path("images/"), none);
    refuses(path("images/\xEF\xBB\xBF" "a.png"), none);
    refuses(path("images/a\xEF\xBF\xBE.png"), none);
    refuses([](json& b) { b["media"][0]["size"] = -1; }, "is no number it may be");
    refuses([](json& b) { b["media"][0]["size"] = (std::int64_t{1} << 42) + 1; }, "is no number it may be");
    refuses([](json& b) { b["media"][0]["root"] = "abc"; }, "No root");
    refuses([](json& b) { b["media"][0].erase("root"); }, "No root");
    refuses([](json& b) { b["media"][0]["version"] = {1, "office"}; }, "A member this format does not have");
    refuses([](json& b) { b["media"] = json::array(); }, "media holds nothing");
    refuses([](json& b) { b["media"].push_back(b["media"][0]); }, "out of its order, or declared twice");
    refuses([](json& b) { b["media"].push_back({{"path", "images/A.png"}, {"size", 1}, {"root", k_root}}); },
            "out of its order, or declared twice");
}

TEST_CASE("A file says one thing of each record", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    refuses([](json& b) { b["records"].push_back({{"table", "songs"}, {"key", k_song}, {"touched", true}}); },
            "A record written twice");
    refuses([](json& b) { b["deleted"]["records"].push_back(b["deleted"]["records"][0]); }, "A record deleted twice");
    // The rest of an entry is ``record_json``'s; that it is asked.
    refuses([](json& b) { b["records"][0]["fields"]["title"] = 5; }, "none of its column's");
    refuses([](json& b) { b["records"][0]["words"]["topics"]["remove"]["Peace"]["laptop"] = 18; }, "had not seen");
    refuses([](json& b) { b["deleted"]["records"][0]["names"][0][1] = "57"; }, "No record that syncs");
}

TEST_CASE("No file changes whose library it is", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    const std::string uid(db::k_library_uid_key);
    const auto says = [&](json entry) {
        entry["table"] = "library_meta";
        entry["key"] = uid;
        return [entry](json& b) { b["records"].push_back(entry); };
    };
    constexpr std::string_view another = "gives the library another uid";
    refuses(says({{"fields", {{"value", k_song}}}}), another);
    refuses(says({{"created", true}, {"fields", {{"value", k_song}}}}), another);
    refuses(says({{"created", true}}), another);
    refuses([&](json& b) { b["deleted"]["records"].push_back({{"table", "library_meta"}, {"key", uid}}); },
            "deletes the library's uid");

    // What a library's first file says of it.
    auto first = sample();
    auto& own = first.records[{"library_meta", uid}];
    own.created = true;
    own.fields["value"].value = k_library;
    const auto text = write_change_file(k_origin, first, key()).text;
    CHECK(read_change_file(k_library, k_file, key().public_key(), text).changes == first);
}

TEST_CASE("A delete is in as many files as were sent, and holds something", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    const auto parts = [](json part, json of) {
        return [part, of](json& b) {
            b["deleted"]["part"] = part;
            b["deleted"]["parts"] = of;
        };
    };
    constexpr std::string_view no_number = "is no number it may be";
    constexpr std::string_view more = "in more files than its writer sent";
    refuses(parts(0, 1), no_number);
    refuses(parts(2, 1), no_number);
    refuses(parts(1, 4294967297), no_number);
    refuses(parts(1, 3), more);    // the last file is 42
    refuses(parts(42, 42), more);  // this one is 41
    refuses([](json& b) { b["deleted"].erase("part"); }, "No part");
    refuses([](json& b) { b["deleted"].erase("records"); }, "Its delete holds nothing");
    refuses([](json& b) { b["deleted"]["records"] = json::array(); }, "records holds nothing");
    refuses([](json& b) { b["deleted"]["note"] = 1; }, "A member this format does not have");
    refuses([](json& b) { b["deleted"] = nullptr; }, "Not an object");
    CHECK_NOTHROW(read_change_file(k_library, k_file, key().public_key(), [&] {
        auto body = sample_body();
        parts(41, 42)(body);
        return signed_body(body.dump());
    }()));
}

TEST_CASE("A computer does not send what the others would not read as it was", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    const auto refused = [](const std::function<void(FileChanges&)>& change, std::string_view why) {
        auto file = sample();
        change(file);
        INFO("should be refused as: " << why);
        try {
            (void)write_change_file(k_origin, file, key());
            FAIL_CHECK("it was written");
        } catch (const RefusedFile& ex) {
            INFO(ex.what());
            CHECK(std::string_view(ex.what()).find(why) != std::string_view::npos);
        }
    };
    constexpr std::string_view otherwise = "would not be read as it was written";
    refused([](FileChanges& f) { f.records[{"songs", k_song}].fields["title"].value = 1.5; }, "none of its column's");
    refused([](FileChanges& f) { f.records[{"songs", k_song}].fields["title"].value = "\xFF"; }, "UTF-8");
    refused([](FileChanges& f) { f.records[{"songs", k_song}].fields["lyrics"].value = std::string(17 << 20, 'x'); },
            "larger than any file");
    refused([](FileChanges& f) { f.media[0].version = {1, "office"}; }, otherwise);
    refused([](FileChanges& f) { f.deleted->first = {"office", 40}; }, otherwise);
    refused([](FileChanges& f) { f.deleted->seen = {{"laptop", 16}}; }, otherwise);
    refused([](FileChanges& f) { f.records[{"web_folders", k_song}].fields["parent_id"].value = k_row; }, otherwise);
}

TEST_CASE("A file changed on the way is damaged, and one its writer changed is read as one thing or refused",
          "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    const int first = seventhslide::test::env_number("SEVENTHSLIDE_SEED", 1);
    const int seeds = seventhslide::test::env_number("SEVENTHSLIDE_SEEDS", 300);
    int taken = 0;
    for (int seed = first; seed < first + seeds; ++seed) {
        CAPTURE(seed);
        seventhslide::test::ChangeSamples samples(static_cast<std::uint64_t>(seed));
        const auto file = samples.one_of(samples.capture({"office", static_cast<std::int64_t>(1 + samples.below(50))}));
        const auto text = write_change_file(k_origin, file, key()).text;
        const auto name = sync::change_file_name(k_library, file.file);
        for (int times = 0; times < 20; ++times) {
            auto spoiled = text;
            const auto at = samples.below(text.size());
            const auto some = 1 + samples.below(samples.one_in(2) ? 3 : 40);
            switch (samples.below(5)) {
            case 0: spoiled[at] = static_cast<char>(samples.below(256)); break;
            case 1: spoiled[at] = samples.one_of(std::string_view("0123456789abcdef{}[],:\"tfn")); break;
            case 2: spoiled.erase(at, some); break;
            case 3: spoiled.insert(at, text.substr(samples.below(text.size()), some)); break;
            default: spoiled.resize(at); break;
            }
            if (spoiled == text) {
                continue;
            }
            CHECK_THROWS_AS(read_change_file(k_library, file.file, key().public_key(), spoiled), DamagedFile);

            // The same done to the body by its writer, who can sign it.
            const auto line = text.find('\n') + 1;
            if (at < line || spoiled.size() < line) {
                continue;
            }
            const auto body = spoiled.substr(line);
            INFO(body);
            try {
                const auto signed_again = sync::sign_file(name, body, key());
                const auto read = read_change_file(k_library, file.file, key().public_key(), signed_again);
                if (read.changes) {
                    const auto again = write_change_file(read.label.origin, *read.changes, key()).text;
                    CHECK(read_change_file(k_library, file.file, key().public_key(), again).changes == read.changes);
                    ++taken;
                }
            } catch (const RefusedFile&) {
                // As most are.
                CHECK(true);
            }
        }
    }
    CHECK(taken > 0);
}

TEST_CASE("Work is cut into files by the bytes it takes in them", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    // What the entries of ``file`` take in it, each with a comma, in order.
    const auto entries_of = [](const FileChanges& file) {
        std::vector<std::size_t> out;
        if (file.deleted) {
            for (const auto& [id, ties] : file.deleted->records) {
                out.push_back(sync::entry_size(id, ties) + 1);
            }
        }
        for (const auto& media : file.media) {
            out.push_back(sync::entry_size(media) + 1);
        }
        for (const auto& [id, change] : file.records) {
            out.push_back(sync::entry_size(id, change) + 1);
        }
        return out;
    };
    for (int seed = 1; seed <= 20; ++seed) {
        CAPTURE(seed);
        seventhslide::test::ChangeSamples samples(static_cast<std::uint64_t>(seed));
        FileChanges all;
        all.file = k_file;
        all.last = k_file.sequence;
        all.counter = 812;
        all.seen = {{"laptop", 17}};
        for (int n = 0; n < 12; ++n) {
            const auto written = samples.record();
            all.records.emplace(written, samples.changes(written, k_file, all.seen));
        }
        if (seed % 4 != 0) {
            all.deleted = {k_file, all.seen, 1, 1, {}};
            for (int n = 0; n < 8; ++n) {
                const auto gone = samples.record();
                if (!all.records.contains(gone)) {
                    all.deleted->records.emplace(gone, samples.ties(gone));
                }
            }
        }
        // As a capture finds them.
        all.media = samples.media();
        std::ranges::reverse(all.media);
        for (auto& media : all.media) {
            media.version = {7, "office"};
        }

        CHECK(split(all, 1 << 20).size() == 1);
        for (const std::size_t bytes : {1, 1000, 4000}) {
            CAPTURE(bytes);
            const auto files = seventhslide::test::capture_as_read(split(all, bytes));
            FileChanges joined;
            std::size_t before = bytes;
            for (const auto& file : files) {
                const auto entries = entries_of(file);
                REQUIRE_FALSE(entries.empty());
                // The one before had no room for its first.
                CHECK(before + entries.front() > bytes);
                before = std::accumulate(entries.begin(), entries.end(), std::size_t{0});
                CHECK((entries.size() == 1 || before <= bytes));

                auto label = file;
                label.records.clear();
                label.media.clear();
                label.deleted.reset();
                const auto size = write_change_file(k_origin, file, key()).text.size()
                                  - write_change_file(k_origin, label, key()).text.size();
                // "records", "media" and "deleted" are named besides.
                CHECK(size <= before + 100);

                // The delete, then the media, then the records.
                CHECK((!file.deleted || (joined.media.empty() && joined.records.empty())));
                CHECK((joined.records.empty() || file.media.empty()));
                joined.records.insert(file.records.begin(), file.records.end());
                joined.media.insert(joined.media.end(), file.media.begin(), file.media.end());
                if (file.deleted) {
                    joined.deleted = joined.deleted ? joined.deleted : file.deleted;
                    joined.deleted->records.insert(file.deleted->records.begin(), file.deleted->records.end());
                }
            }
            CHECK(joined.records == all.records);
            CHECK(joined.media.size() == all.media.size());
            CHECK(std::ranges::is_sorted(joined.media, {}, &db::MediaDigest::path));
            CHECK(joined.deleted.has_value() == all.deleted.has_value());
            CHECK((!all.deleted || joined.deleted->records == all.deleted->records));
        }
    }
    CHECK(split(FileChanges{}, 1000).empty());
}

TEST_CASE("The largest record there may be is sent, whoever its writer has heard from", "[sync][file]")
{
    seventhslide::test::ensure_qt_application();
    FileChanges file;
    file.file = k_file;
    file.last = k_file.sequence;
    file.counter = 1;
    for (std::size_t n = 0; n < sync::k_most_computers; ++n) {
        const auto number = std::to_string(n);
        file.seen[std::string(60 - number.size(), 'c') + number] = sync::k_max_counter - 1;
    }
    auto& song = file.records[{"songs", k_song}];
    song.fields["title"].value = "";
    song.fields["lyrics"].value = std::string(db::k_largest_record, 'x');
    song.fields["title"].value =
        std::string(db::k_largest_record + db::k_record_allowance - sync::entry_size({"songs", k_song}, song), 'x');
    CHECK(sync::entry_size({"songs", k_song}, song) == db::k_largest_record + db::k_record_allowance);
    CHECK_NOTHROW(seventhslide::test::capture_as_read(split(file, 1 << 20)));
}

TEST_CASE("The files of one go are one computer's work cut into files", "[sync][file]")
{
    // A delete in two parts, then two files of records.
    const auto files = [] {
        std::vector<FileChanges> out;
        for (std::int64_t i = 0; i < 4; ++i) {
            FileChanges file;
            file.file = {"office", 41 + i};
            file.last = 44;
            file.counter = 100 + i;
            file.seen = {{"laptop", 17}};
            if (i < 2) {
                auto& deleted = file.deleted.emplace();
                deleted.first = {"office", 41};
                deleted.seen = file.seen;
                deleted.part = static_cast<int>(i) + 1;
                deleted.parts = 2;
                deleted.records[{"songs", std::string(32, static_cast<char>('0' + i))}];
            } else {
                file.records[{"songs", std::string(32, static_cast<char>('0' + i))}].touched = true;
            }
            out.push_back(std::move(file));
        }
        return out;
    }();
    CHECK_NOTHROW(sync::check_capture(files));
    CHECK_NOTHROW(sync::check_capture({[&] {
        auto only = files[2];
        only.last = 43;
        return only;
    }()}));

    using Spoil = std::function<void(std::vector<FileChanges>&)>;
    const auto refused = [&](const Spoil& spoil, std::string_view why) {
        auto spoiled = files;
        spoil(spoiled);
        INFO("should be refused as: " << why);
        try {
            sync::check_capture(spoiled);
            FAIL_CHECK("it was taken");
        } catch (const RefusedFile& ex) {
            INFO(ex.what());
            CHECK(std::string_view(ex.what()).find(why) != std::string_view::npos);
        }
    };
    constexpr std::string_view one_go = "not of one go";
    refused([](auto& f) { f.pop_back(); }, one_go);
    refused([](auto& f) { f.erase(f.begin() + 1); }, one_go);
    refused([](auto& f) { f[1].file.machine = "laptop"; }, one_go);
    refused([](auto& f) { f[1].last = 43; }, one_go);
    refused([](auto& f) { f[2].counter = 101; }, one_go);
    refused([](auto& f) { f[2].counter = 103; }, one_go);
    refused([](auto& f) { f[3].seen = {{"laptop", 18}}; }, one_go);

    constexpr std::string_view first = "not in its first files";
    refused([](auto& f) { std::swap(f[0].deleted, f[1].deleted); }, first);
    refused([](auto& f) { f[1].deleted->parts = 3; }, first);
    refused([](auto& f) { std::swap(f[1].deleted, f[2].deleted); }, first);
    refused([](auto& f) { f[0].deleted.reset(); }, first);

    constexpr std::string_view twice = "two things of a record";
    refused([](auto& f) { f[1].deleted->records = f[0].deleted->records; }, twice);
    refused([](auto& f) { f[3].records = f[2].records; }, twice);
    refused([](auto& f) { f[2].records.emplace(f[0].deleted->records.begin()->first, sync::RecordChanges{}); }, twice);

    SECTION("a delete cut short where its writer stopped, and files that hold nothing")
    {
        constexpr std::string_view goes_on = "goes on after a delete that is not all there";
        const Spoil cut = [](auto& f) {
            f[1].deleted.reset();
            f[2].records.clear();
            f[3].records.clear();
        };
        auto ended = files;
        cut(ended);
        CHECK_NOTHROW(sync::check_capture(ended));
        refused([&](auto& f) { cut(f); f[2] = files[2]; }, goes_on);
        refused([&](auto& f) { cut(f); f[3].media = sample().media; }, goes_on);
    }
}
