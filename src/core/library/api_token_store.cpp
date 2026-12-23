#include "seventhslide/library/api_token_store.hpp"

#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/crypto/random.hpp"
#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/util/strings.hpp"
#include "seventhslide/util/text_encoding.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace seventhslide::library {
namespace {

constexpr int k_store_version = 1;
constexpr std::string_view k_what = "The file that keeps this computer's API tokens";
constexpr std::string_view k_secret_prefix = "ss_";
constexpr std::size_t k_id_bytes = 8;
/// Every scope a token may hold, in the order a token lists them.
constexpr std::array<std::string_view, 5> k_scopes{k_scope_read, k_scope_control, k_scope_rundown,
                                                       k_scope_library, k_scope_setup};

/// ``read`` and those of ``given`` a token may hold, each once, in
/// ``k_scopes``' order; none when one of ``given`` is not a scope.
[[nodiscard]] std::optional<std::vector<std::string>> scopes_from(const std::vector<std::string>& given)
{
    for (const std::string& scope : given) {
        if (std::ranges::find(k_scopes, scope) == k_scopes.end()) {
            return std::nullopt;
        }
    }
    std::vector<std::string> out;
    for (const std::string_view scope : k_scopes) {
        if (scope == k_scope_read || std::ranges::find(given, scope) != given.end()) {
            out.emplace_back(scope);
        }
    }
    return out;
}

}  // namespace

ApiTokenStore::ApiTokenStore(const std::filesystem::path& data_dir)
    : file_(data_dir / std::string{k_api_tokens_filename})
{
}

std::filesystem::path ApiTokenStore::file() const
{
    return file_.path();
}

void ApiTokenStore::ensure_read() const
{
    // Refused, it is read again until it is put right or moved aside; held,
    // as the other program may have written it (a token revoked there).
    if (read_ && !held_ && !file_.refusing()) {
        return;
    }
    read_ = true;
    entries_.clear();
    newer_refusal_.clear();
    const auto got = file_.read();
    // Missing: no token made yet. Unreadable: none, and the file refuses
    // every write until it is read again.
    if (got.state != StoreFileRead::State::Read) {
        return;
    }
    // A newer SeventhSlide's is not damaged: that one reads it.
    const int version = json::int_or(got.doc, "version", 0);
    if (version != k_store_version) {
        file_.found_damaged("version " + std::to_string(version));
        if (version > k_store_version) {
            newer_refusal_ = store_file_refusal(k_what, file_.path(), version);
        }
        return;
    }
    try {
        entries_ = read_entries(got.doc);
    } catch (const nlohmann::json::exception& ex) {
        file_.found_damaged(ex.what());
    }
}

std::vector<ApiTokenStore::Entry> ApiTokenStore::read_entries(const nlohmann::json& doc)
{
    // Every token or none: one dropped would be lost at the next write, and
    // the program that holds it locked out.
    std::vector<Entry> entries;
    for (const auto& row : doc.at("tokens").get_ref<const nlohmann::json::array_t&>()) {
        entries.push_back(Entry{ApiToken{.id = row.at("id").get<std::string>(),
                                         .name = row.at("name").get<std::string>(),
                                         .scopes = row.at("scopes").get<std::vector<std::string>>(),
                                         .made = row.at("made").get<std::string>(),
                                         .last_used = json::str_or(row, "last_used")},
                                row.at("digest").get<std::string>()});
    }
    return entries;
}

bool ApiTokenStore::keep(std::vector<Entry> entries)
{
    if (held_) {
        return false;
    }
    nlohmann::json tokens = nlohmann::json::array();
    for (const Entry& e : entries) {
        nlohmann::json row{{"id", e.token.id},
                           {"name", e.token.name},
                           {"scopes", e.token.scopes},
                           {"digest", e.digest},
                           {"made", e.token.made}};
        if (!e.token.last_used.empty()) {
            row["last_used"] = e.token.last_used;
        }
        tokens.push_back(std::move(row));
    }
    if (!file_.write(nlohmann::json{{"version", k_store_version}, {"tokens", std::move(tokens)}})) {
        return false;
    }
    entries_ = std::move(entries);
    used_changed_ = false;
    return true;
}

const std::string& ApiTokenStore::newer_refusal() const
{
    ensure_read();
    return newer_refusal_;
}

std::vector<ApiToken> ApiTokenStore::list() const
{
    ensure_read();
    std::vector<ApiToken> out;
    out.reserve(entries_.size());
    for (const Entry& e : entries_) {
        out.push_back(e.token);
    }
    return out;
}

std::string ApiTokenStore::name_problem(std::string_view name) const
{
    ensure_read();
    const std::string_view trimmed = util::trim_view(name);
    if (trimmed.empty()) {
        return "A token needs a name.";
    }
    if (util::is_valid_utf8(trimmed) && util::utf8_length(trimmed) > k_longest_token_name) {
        return "A token's name is at most " + std::to_string(k_longest_token_name) + " characters.";
    }
    if (!util::is_printable(trimmed, k_longest_token_name)) {
        return "A token's name cannot hold control characters, or characters that are not seen.";
    }
    if (std::ranges::any_of(entries_, [&](const Entry& e) { return util::iequals(e.token.name, trimmed); })) {
        return "Another token has that name.";
    }
    return {};
}

std::optional<MadeToken> ApiTokenStore::make(std::string_view name,
                                             const std::vector<std::string>& scopes,
                                             std::string now)
{
    ensure_read();
    const auto given = scopes_from(scopes);
    if (!given || !name_problem(name).empty()) {
        return std::nullopt;
    }
    MadeToken made;
    made.secret = std::string(k_secret_prefix) + crypto::to_base64url(crypto::random_bytes(32));
    made.token.id = crypto::to_hex(crypto::random_bytes(k_id_bytes));
    made.token.name = std::string(util::trim_view(name));
    made.token.scopes = *given;
    made.token.made = std::move(now);
    auto next = entries_;
    next.push_back(Entry{made.token, crypto::sha256_hex(made.secret)});
    if (!keep(std::move(next))) {
        return std::nullopt;
    }
    return made;
}

bool ApiTokenStore::revoke(std::string_view id)
{
    ensure_read();
    auto next = entries_;
    if (std::erase_if(next, [id](const Entry& e) { return e.token.id == id; }) == 0) {
        return false;
    }
    return keep(std::move(next));
}

std::optional<ApiToken> ApiTokenStore::find(std::string_view secret) const
{
    ensure_read();
    const std::string digest = crypto::sha256_hex(secret);
    const auto it = std::ranges::find(entries_, digest, &Entry::digest);
    return it != entries_.end() ? std::optional(it->token) : std::nullopt;
}

std::optional<ApiToken> ApiTokenStore::find_id(std::string_view id) const
{
    ensure_read();
    const auto it = std::ranges::find_if(entries_, [id](const Entry& e) { return e.token.id == id; });
    return it != entries_.end() ? std::optional(it->token) : std::nullopt;
}

void ApiTokenStore::note_used(std::string_view id, std::string now)
{
    ensure_read();
    const auto it = std::ranges::find_if(entries_, [id](const Entry& e) { return e.token.id == id; });
    if (it != entries_.end() && it->token.last_used != now) {
        it->token.last_used = std::move(now);
        used_changed_ = true;
    }
}

bool ApiTokenStore::save_last_used()
{
    return !used_changed_ || keep(entries_);
}

}  // namespace seventhslide::library
