#include "signed_body.hpp"

#include "checked_json.hpp"
#include "seventhslide/db/schema.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace seventhslide::sync {

using nlohmann::json;

namespace {

/// Whether ``time`` is of the form ``now_utc`` gives.
bool is_time(std::string_view time)
{
    constexpr std::string_view form = "0000-00-00T00:00:00Z";
    return std::ranges::equal(time, form, [](char c, char f) { return f == '0' ? c >= '0' && c <= '9' : c == f; });
}

}  // namespace

void refuse_file(const FileName& file, const std::string& why)
{
    throw RefusedFile("The " + std::string(file.kind) + " " + file.name + " was refused: " + why);
}

SignedFile read_signed_by(const crypto::PublicKey& key, const FileName& file, std::string_view text)
{
    auto read = read_signed(file, text);
    if (read.key != key) {
        // Anyone can sign what they changed, so this says nothing of the file
        // its writer made.
        throw DamagedFile("The " + std::string(file.kind) + " " + file.name
                          + " is damaged: it is signed with a key that is not its computer's.");
    }
    return read;
}

std::string sign_body(const FileName& file, const std::function<std::string()>& write, const crypto::SigningKey& key)
{
    std::string text;
    try {
        text = sign_file(file, write(), key);
    } catch (const json::exception& ex) {
        refuse_file(file, ex.what());  // a text that is not UTF-8
    }
    if (std::cmp_greater(text.size(), k_largest_store_file)) {
        refuse_file(file, "It is larger than any file of a library");
    }
    return text;
}

json parse_body(std::string_view body)
{
    if (body.find('\0') != std::string_view::npos) {
        refuse("It goes on after its end");  // where the parser stops
    }
    auto out = seventhslide::json::parse_limited(body, seventhslide::json::k_max_depth);
    if (!out) {
        refuse("It is not JSON");
    }
    if (seventhslide::json::repeats_a_member(body, *out)) {
        refuse("It says one thing twice");
    }
    return std::move(*out);
}

json head_to_json(int format, const FileOrigin& origin)
{
    return {{"format", format},
            {"schema", db::k_schema_version},
            {"library", origin.library},
            {"computer", origin.computer},
            {"time", origin.time}};
}

BodyHead head_from_json(const json& body, std::string_view library, int format)
{
    constexpr std::int64_t most = 1'000'000;
    BodyHead out;
    out.format = static_cast<int>(number_in(body, "format", 0, most));
    out.schema = static_cast<int>(number_in(body, "schema", 0, most));
    if (out.format < format) {
        refuse("It is of an earlier format than this SeventhSlide reads");
    }
    out.later = out.format > format || out.schema > db::k_schema_version;
    if (!out.later && out.schema < db::k_schema_version) {
        refuse("It is of an earlier library than this SeventhSlide reads");
    }
    out.origin = {text_of(member(body, "library")), text_of(member(body, "computer")), text_of(member(body, "time"))};
    if (out.origin.library != library) {
        refuse("It says it is another file");
    }
    if (!is_library_uid(library)) {
        refuse("It names no library");
    }
    if (!out.origin.computer.empty() && !is_computer_name(out.origin.computer)) {
        refuse("It names its computer by no name one may go by");
    }
    if (!is_time(out.origin.time)) {
        refuse("It says no time");
    }
    return out;
}

}  // namespace seventhslide::sync
