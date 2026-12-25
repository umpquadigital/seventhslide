#pragma once

// Auth - PIN gate, session tokens, rate limiting of wrong PINs.
//
// An empty PIN admits every device on the LAN. A set PIN gates both the web
// app and the WebSocket.
//
// A token lasts its lifetime by Auth's clock, the app's own steady clock: a
// change to the computer's clock does not move it, and on Linux and macOS
// time the computer sleeps does not count.
//
// This is plain HTTP. The PIN controls access; it does not encrypt anything.
//
// A PIN may be as short as six digits, so the rate limit is what keeps it
// from being guessed: each address (an IPv6 /64 counts as one) waits after
// every wrong PIN, twice as long as after the one before, and all addresses
// together get only so many wrong PINs a minute and an hour.

#include <QHash>
#include <QString>

#include <chrono>
#include <deque>
#include <functional>
#include <optional>

QT_BEGIN_NAMESPACE
class QHostAddress;
QT_END_NAMESPACE

namespace seventhslide::remote {

class Auth {
public:
    using Clock = std::chrono::steady_clock;

    /// How long an issued token stays valid, unless set_token_ttl says.
    static constexpr std::chrono::seconds k_token_ttl{12 * 60 * 60};
    /// Tokens held at once. Minting one more drops the one that ends first.
    static constexpr int k_max_tokens = 64;
    /// Upper bound on one address's wait, so a locked-out operator recovers.
    static constexpr std::chrono::seconds k_max_lockout{15 * 60};
    /// Wrong PINs taken from all addresses together within any minute, and
    /// within any hour. Past either, every address waits.
    static constexpr int k_failures_per_minute = 20;
    static constexpr int k_failures_per_hour = 100;
    /// An address's wrong PINs are forgotten once its last is this old.
    static constexpr std::chrono::hours k_forget_after{1};

    /// ``now`` is the clock the rate limit and the tokens read.
    explicit Auth(std::function<Clock::time_point()> now = &Clock::now);

    /// Replace the PIN (trimmed). Any change - including clearing it -
    /// invalidates every token already issued. True when it changed.
    bool set_pin(const QString& pin);
    [[nodiscard]] bool open_access() const noexcept { return pin_.isEmpty(); }

    /// Whether ``candidate`` is the PIN set: with none set, ask
    /// ``open_access`` instead. Always compares the full length, in constant
    /// time, so a timing observer learns nothing about the prefix.
    [[nodiscard]] bool check_pin(const QString& candidate) const;

    /// How long tokens minted from now on stay valid.
    void set_token_ttl(std::chrono::seconds ttl) noexcept { ttl_ = ttl; }

    [[nodiscard]] QString mint_token();
    /// End every token issued: the web remote was turned off.
    void forget_tokens() { tokens_.clear(); }
    /// True when the token is known and unexpired. Sweeps expired entries.
    [[nodiscard]] bool valid_token(const QString& token);
    /// How long ``token`` stays valid; nullopt for one that is not valid
    /// (never issued, ended, or dropped).
    [[nodiscard]] std::optional<Clock::duration> token_remaining(const QString& token) const;

    /// False while ``peer`` must wait before it may enter a PIN.
    [[nodiscard]] bool allow_attempt(const QHostAddress& peer) const;
    void note_failure(const QHostAddress& peer);
    void note_success(const QHostAddress& peer);
    /// Seconds ``peer`` must wait before it may try again, rounded up; 0
    /// when it may try now.
    [[nodiscard]] qint64 lockout_remaining(const QHostAddress& peer) const;

private:
    struct Attempts {
        int failures = 0;
        Clock::time_point last_failure;
        Clock::time_point locked_until;
    };

    /// Drop the tokens that have ended.
    void drop_ended_tokens(Clock::time_point now);
    /// When every address may try again; ``now`` or earlier when it may now.
    [[nodiscard]] Clock::time_point all_wait_until(Clock::time_point now) const;
    /// Drop what is older than the rate limit looks back.
    void forget(Clock::time_point now);

    std::function<Clock::time_point()> now_;
    QString pin_;
    std::chrono::seconds ttl_ = k_token_ttl;
    QHash<QString, Clock::time_point> tokens_;  ///< token -> when it ends
    /// By http::sender_key. An entry is made only by a wrong PIN that was
    /// allowed, so with failures_ this holds at most an hour's allowance.
    QHash<QString, Attempts> attempts_;
    /// When each wrong PIN of the last hour came, oldest first.
    std::deque<Clock::time_point> failures_;
};

} // namespace seventhslide::remote
