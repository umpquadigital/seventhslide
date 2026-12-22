#include <seventhslide/remote/remote_auth.hpp>

#include <seventhslide/remote/remote_http_util.hpp>

#include <QCryptographicHash>
#include <QHostAddress>
#include <QRandomGenerator>

#include <algorithm>
#include <iterator>
#include <utility>

namespace seventhslide::remote {

namespace {

/// SHA-256 of the input. Comparing digests rather than the raw strings makes
/// the comparison independent of both the content and the length of the PIN.
QByteArray digest(const QString& value)
{
    return QCryptographicHash::hash(value.toUtf8(), QCryptographicHash::Sha256);
}

/// Byte comparison that always visits every byte.
bool constant_time_equal(const QByteArray& a, const QByteArray& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    unsigned char diff = 0;
    for (qsizetype i = 0; i < a.size(); ++i) {
        diff |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
    }
    return diff == 0;
}

/// Whole seconds from ``now`` until ``until``, rounded up: a wait with part
/// of a second left still holds, and still tells the client to wait.
qint64 seconds_until(Auth::Clock::time_point until, Auth::Clock::time_point now)
{
    return until > now ? std::chrono::ceil<std::chrono::seconds>(until - now).count() : 0;
}

} // namespace

Auth::Auth(std::function<Clock::time_point()> now)
    : now_(std::move(now))
{
}

bool Auth::set_pin(const QString& pin)
{
    const QString next = pin.trimmed();
    if (next == pin_) {
        return false;
    }
    pin_ = next;
    // A device admitted under another PIN must sign in again.
    tokens_.clear();
    return true;
}

bool Auth::check_pin(const QString& candidate) const
{
    if (open_access()) {
        return true;
    }
    return constant_time_equal(digest(candidate), digest(pin_));
}

QString Auth::mint_token()
{
    QByteArray raw(32, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32*>(raw.data()),
                                          raw.size() / sizeof(quint32));
    const QString token = QString::fromLatin1(raw.toHex());
    const Clock::time_point now = now_();
    drop_ended_tokens(now);
    if (tokens_.size() >= k_max_tokens) {
        tokens_.erase(std::min_element(tokens_.begin(), tokens_.end()));
    }
    tokens_.insert(token, now + ttl_);
    return token;
}

std::optional<Auth::Clock::duration> Auth::token_remaining(const QString& token) const
{
    const auto it = tokens_.constFind(token);
    const Clock::time_point now = now_();
    if (it == tokens_.cend() || it.value() <= now) {
        return std::nullopt;
    }
    return it.value() - now;
}

bool Auth::valid_token(const QString& token)
{
    drop_ended_tokens(now_());
    return !token.isEmpty() && tokens_.contains(token);
}

void Auth::drop_ended_tokens(Clock::time_point now)
{
    tokens_.removeIf(
        [now](QHash<QString, Clock::time_point>::iterator it) { return it.value() <= now; });
}

bool Auth::allow_attempt(const QHostAddress& peer) const
{
    return lockout_remaining(peer) == 0;
}

qint64 Auth::lockout_remaining(const QHostAddress& peer) const
{
    const Clock::time_point now = now_();
    Clock::time_point until = all_wait_until(now);
    if (const auto it = attempts_.constFind(http::sender_key(peer)); it != attempts_.cend()) {
        until = std::max(until, it->locked_until);
    }
    return seconds_until(until, now);
}

Auth::Clock::time_point Auth::all_wait_until(Clock::time_point now) const
{
    // failures_ is oldest first. A window is full while it holds its
    // allowance; it has room again once the oldest of the newest
    // ``allowance`` failures leaves it.
    const auto window_frees = [this, now](std::chrono::seconds window, int allowance) {
        const auto first_in = std::find_if(failures_.begin(), failures_.end(),
                                           [&](Clock::time_point t) { return t > now - window; });
        const auto in_window = std::distance(first_in, failures_.end());
        if (in_window < allowance) {
            return now;
        }
        return *(failures_.end() - allowance) + window;
    };
    return std::max(window_frees(std::chrono::minutes(1), k_failures_per_minute),
                    window_frees(std::chrono::hours(1), k_failures_per_hour));
}

void Auth::forget(Clock::time_point now)
{
    while (!failures_.empty() && failures_.front() <= now - std::chrono::hours(1)) {
        failures_.pop_front();
    }
    for (auto it = attempts_.begin(); it != attempts_.end();) {
        if (it->last_failure <= now - k_forget_after && it->locked_until <= now) {
            it = attempts_.erase(it);
        } else {
            ++it;
        }
    }
}

void Auth::note_failure(const QHostAddress& peer)
{
    const Clock::time_point now = now_();
    forget(now);
    failures_.push_back(now);
    Attempts& a = attempts_[http::sender_key(peer)];
    ++a.failures;
    a.last_failure = now;
    // One second after the first wrong PIN, doubling with each after it.
    std::chrono::seconds wait{1};
    for (int i = 1; i < a.failures && wait < k_max_lockout; ++i) {
        wait *= 2;
    }
    a.locked_until = now + std::min(wait, k_max_lockout);
}

void Auth::note_success(const QHostAddress& peer)
{
    attempts_.remove(http::sender_key(peer));
}

} // namespace seventhslide::remote
