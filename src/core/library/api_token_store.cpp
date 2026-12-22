#include "seventhslide/library/api_token_store.hpp"

#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/crypto/random.hpp"
#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/util/strings.hpp"
#include "seventhslide/util/text_encoding.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <string>
#include <system_error>
#include <utility>

namespace seventhslide::library {
namespace {

constexpr int k_store_version = 1;
constexpr std::string_view k_what = "The file that keeps this computer's API tokens";
constexpr std::string_view k_secret_prefix = "ss_";
/// ``ss_`` and 32 bytes in base64url.
constexpr std::size_t k_secret_length = k_secret_prefix.size() + 43;
constexpr std::size_t k_id_bytes = 8;
/// Every scope a token may hold, in the order a token lists them.
constexpr std::array<std::string_view, 5> k_scopes{k_scope_read, k_scope_control, k_scope_rundown,
                                                       k_scope_library, k_scope_setup};

[[nodiscard]] bool is_lower_hex(std::string_view text, std::size_t length)
{
    return text.size() == length && std::ranges::all_of(text, util::is_lower_hex_digit);
}

/// Whether ``secret`` has a token's shape. One that has not is no token's,
/// and is not hashed.
[[nodiscard]] bool has_secret_shape(std::string_view secret)
{
    if (secret.size() != k_secret_length || !secret.starts_with(k_secret_prefix)) {
        return false;
    }
    return std::ranges::all_of(secret.substr(k_secret_prefix.size()),
                               [](char c) { return util::is_alnum(c) || c == '-' || c == '_'; });
}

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

[[nodiscard]] const std::string* string_at(const nlohmann::json& in, const char* key)
{
    const auto it = in.find(key);
    return it != in.end() && it->is_string() ? &it->get_ref<const std::string&>() : nullptr;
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

void ApiTokenStore::hold(std::string why)
{
    held_ = std::move(why);
}

std::optional<ApiTokenStore::Stamp> ApiTokenStore::stamp() const
{
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(file_.path(), ec);
    if (ec) {
        return std::nullopt;
    }
    const auto size = std::filesystem::file_size(file_.path(), ec);
    if (ec) {
        return std::nullopt;
    }
    return Stamp{written, size};
}

void ApiTokenStore::ensure_read() const
{
    // Refused, it is read again until it is put right or moved aside; held,
    // when the other program has written it (a token revoked there). Only
    // a held store looks at the file each time: a cheap look, not a read.
    if (read_ && !file_.refusing() && (held_.empty() || stamp() == read_stamp_)) {
        return;
    }
    read_ = true;
    entries_.clear();
    newer_refusal_.clear();
    // Taken before the read: a write during it shows at the next look.
    read_stamp_ = stamp();
    const auto got = file_.read();
    // Missing: no token made yet. Unreadable: none, and the file refuses
    // every write until it is read again.
    if (got.state != StoreFileRead::State::Read) {
        return;
    }
    // A newer SeventhSlide's is not damaged: that one reads it.
    const auto version = got.doc.find("version");
    if (version != got.doc.end() && version->is_number_integer() && *version > k_store_version) {
        file_.found_damaged("version " + version->dump());
        newer_refusal_ = store_file_refusal(k_what, file_.path(), *version);
        return;
    }
    std::vector<Entry> entries;
    if (const std::string wrong = read_entries(got.doc, entries); !wrong.empty()) {
        file_.found_damaged(wrong);
        return;
    }
    entries_ = std::move(entries);
}

std::string ApiTokenStore::read_entries(const nlohmann::json& doc, std::vector<Entry>& out)
{
    const auto version = doc.find("version");
    if (version == doc.end() || *version != k_store_version) {
        return "its version is not one this build reads";
    }
    const auto tokens = doc.find("tokens");
    if (tokens == doc.end()) {
        return {};
    }
    if (!tokens->is_array()) {
        return "its tokens are not a list";
    }
    // Every token or none: one dropped would be lost at the next write, and
    // the program that holds it locked out.
    for (const auto& entry : *tokens) {
        const std::string wrong = "token " + std::to_string(out.size() + 1) + " is not one";
        if (!entry.is_object()) {
            return wrong;
        }
        const auto* id = string_at(entry, "id");
        const auto* name = string_at(entry, "name");
        const auto* digest = string_at(entry, "digest");
        const auto* made = string_at(entry, "made");
        const auto* last_used = string_at(entry, "last_used");
        const auto scopes = entry.find("scopes");
        if (id == nullptr || !is_lower_hex(*id, k_id_bytes * 2) || name == nullptr || name->empty()
            || !util::is_printable(*name, k_longest_token_name) || digest == nullptr
            || !is_lower_hex(*digest, 64) || made == nullptr
            || (entry.contains("last_used") && last_used == nullptr) || scopes == entry.end()
            || !scopes->is_array()
            || !std::ranges::all_of(*scopes, [](const nlohmann::json& s) { return s.is_string(); })) {
            return wrong;
        }
        const auto given = scopes_from(scopes->get<std::vector<std::string>>());
        if (!given || *given != scopes->get<std::vector<std::string>>()) {
            return wrong;
        }
        if (std::ranges::any_of(out, [&](const Entry& e) { return e.token.id == *id; })) {
            return "token " + *id + " is there twice";
        }
        out.push_back(Entry{ApiToken{*id, *name, *given, *made, last_used ? *last_used : std::string()},
                            *digest});
    }
    return {};
}

bool ApiTokenStore::keep(std::vector<Entry> entries)
{
    if (!held_.empty()) {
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
    if (!given || !name_problem(name).empty() || !held_.empty() || file_.refusing()) {
        return std::nullopt;
    }
    MadeToken made;
    try {
        made.secret = std::string(k_secret_prefix) + crypto::to_base64url(crypto::random_bytes(32));
        do {
            made.token.id = crypto::to_hex(crypto::random_bytes(k_id_bytes));
        } while (find_id(made.token.id));
    } catch (const std::exception&) {
        return std::nullopt;  // the system has no random bytes to give
    }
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
    if (!has_secret_shape(secret)) {
        return std::nullopt;
    }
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
