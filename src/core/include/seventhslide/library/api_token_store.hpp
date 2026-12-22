#pragma once

// The API tokens this computer has given out: one for each program that uses
// the API (a Stream Deck, a captions computer), made and revoked in Settings.
//
// A token is a secret the program keeps. This keeps only its SHA-256 digest,
// with the token's name, what it may do (its scopes), when it was made and
// when it was last used, so the file gives no one a token. Tokens are this
// computer's own and are not synced: each grants access to this computer's
// show. A token does not run out; revoking it ends it.
//
// Lives beside the library registry in the app data dir. The file is a
// ``JsonStoreFile``: one there that cannot be read or is damaged, or that a
// newer SeventhSlide wrote (``newer_refusal``), reads as no tokens, and every
// change is refused rather than written over it. While so, it is read again
// each time it is asked about, so the tokens work once it is put right or
// moved aside.
//
// When a token was last used changes in memory only (``note_used``) and is
// written by ``save_last_used``, when the app quits, and with every make and
// revoke: a program that sends a command a second would otherwise write the
// file a second.
//
// Seam: plain C++20 + std::filesystem + nlohmann/json (no Qt).

#include "seventhslide/library/store_file.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::library {

/// ``api_tokens.json`` inside the app data dir.
inline constexpr std::string_view k_api_tokens_filename = "api_tokens.json";

/// A token's scopes as the file and the API name them. Every token has
/// ``read``.
inline constexpr std::string_view k_scope_read = "read";
inline constexpr std::string_view k_scope_control = "control";
inline constexpr std::string_view k_scope_rundown = "rundown";
inline constexpr std::string_view k_scope_library = "library";
inline constexpr std::string_view k_scope_setup = "setup";

/// The longest name a token may have, in characters.
inline constexpr std::size_t k_longest_token_name = 64;

struct ApiToken {
    /// 16 lower-case hex digits, at random: names the token for revoking.
    std::string id;
    /// What the operator called it: trimmed, 1 to ``k_longest_token_name``
    /// characters, every one seen where it stands (``util::is_printable``:
    /// no control characters), and no other token's, whatever its case.
    std::string name;
    /// ``read`` first, then those given of ``control``, ``rundown`` and
    /// ``library``, in that order.
    std::vector<std::string> scopes;
    /// When it was made and last used, ISO 8601 in UTC; ``last_used`` empty
    /// when never.
    std::string made;
    std::string last_used;
};

/// A token just made, with its secret: given once, to show the operator.
struct MadeToken {
    /// ``ss_`` and 43 characters: 32 random bytes in base64url.
    std::string secret;
    ApiToken token;
};

class ApiTokenStore {
public:
    explicit ApiTokenStore(const std::filesystem::path& data_dir);

    [[nodiscard]] std::filesystem::path file() const;
    [[nodiscard]] const JsonStoreFile& store_file() const noexcept { return file_; }

    /// For this run, another running program has the file: nothing is
    /// written, so neither can undo the other's revoking. ``why`` is for the
    /// operator (``held``). The file is read again when it has changed (its
    /// time or size), so a token the other revokes stops working here too.
    void hold(std::string why);
    /// Why tokens cannot be made or revoked now, for the operator: the
    /// ``hold`` reason; empty when they can (a refused file says so through
    /// the store's problem instead).
    [[nodiscard]] const std::string& held() const noexcept { return held_; }

    /// The tokens, in the order they were made. A missing, unreadable or
    /// damaged file reads as none, as does a newer SeventhSlide's.
    [[nodiscard]] std::vector<ApiToken> list() const;
    /// Why the file is refused, for the operator, when a newer SeventhSlide
    /// wrote it (a version this build does not read): refused as a damaged
    /// one is, but not called damaged. Empty for any other.
    [[nodiscard]] const std::string& newer_refusal() const;

    /// Make a token named ``name`` that may do ``scopes`` (any of
    /// ``control`` and ``rundown``; ``read`` is always given), made at
    /// ``now`` (ISO 8601, UTC), and write it. None when the name is not
    /// one a token may have (``name_problem``), a scope is not one of these,
    /// the file is refused or held, or the write fails.
    [[nodiscard]] std::optional<MadeToken> make(std::string_view name,
                                                const std::vector<std::string>& scopes,
                                                std::string now);
    /// Why ``name`` cannot name a new token, in plain words for the
    /// operator; empty when it can.
    [[nodiscard]] std::string name_problem(std::string_view name) const;

    /// Revoke the token ``id`` and write. False when there is no such token,
    /// the file is refused or held, or the write fails.
    [[nodiscard]] bool revoke(std::string_view id);

    /// The token whose secret is ``secret``; none for one that is not a
    /// token's (wrong shape, unknown, revoked). Looked up by digest.
    [[nodiscard]] std::optional<ApiToken> find(std::string_view secret) const;
    /// The token ``id``; none when there is none.
    [[nodiscard]] std::optional<ApiToken> find_id(std::string_view id) const;

    /// Token ``id`` was used at ``now`` (ISO 8601, UTC). In memory only.
    void note_used(std::string_view id, std::string now);
    /// Write the last-used times noted since the last write. True when there
    /// was nothing to write or it was written.
    bool save_last_used();

private:
    struct Entry {
        ApiToken token;
        /// Lower-case hex SHA-256 of the token's secret.
        std::string digest;
    };

    /// When the file was last written, and its size.
    struct Stamp {
        std::filesystem::file_time_type written;
        std::uintmax_t size = 0;
        bool operator==(const Stamp&) const = default;
    };

    /// The file's stamp now; none when it is not there to look at.
    [[nodiscard]] std::optional<Stamp> stamp() const;
    /// Read the file the first time it is asked about; again each time while
    /// it is refused, and, while held, once its stamp has changed.
    void ensure_read() const;
    /// The tokens ``doc`` holds, into ``out``; or what is wrong with it, for
    /// the log.
    [[nodiscard]] static std::string read_entries(const nlohmann::json& doc, std::vector<Entry>& out);
    /// Write ``entries``, and keep them once written. False while held, the
    /// file is refused, or the write fails.
    [[nodiscard]] bool keep(std::vector<Entry> entries);

    JsonStoreFile file_;
    std::string held_;
    mutable bool read_ = false;
    /// The file's stamp as it was just before the last read.
    mutable std::optional<Stamp> read_stamp_;
    /// ``newer_refusal``.
    mutable std::string newer_refusal_;
    /// In the order they were made.
    mutable std::vector<Entry> entries_;
    /// Whether a last-used time changed since the file was written.
    bool used_changed_ = false;
};

}  // namespace seventhslide::library
