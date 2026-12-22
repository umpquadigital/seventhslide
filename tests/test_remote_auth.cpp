#include <catch2/catch_test_macros.hpp>

#include <seventhslide/remote/remote_auth.hpp>

#include <QHostAddress>

#include <chrono>
#include <cstddef>
#include <vector>

using seventhslide::remote::Auth;
using namespace std::chrono_literals;

namespace {

QHostAddress address(const char* text)
{
    return QHostAddress(QString::fromLatin1(text));
}

/// An Auth whose clock the test moves.
struct Clocked {
    Auth::Clock::time_point now{std::chrono::hours(1000)};
    Auth auth{[this] { return now; }};

    Clocked() { auth.set_pin(QStringLiteral("9999")); }

    /// A wrong PIN from ``peer``, which must be allowed to try.
    void fail(const QHostAddress& peer)
    {
        REQUIRE(auth.allow_attempt(peer));
        auth.note_failure(peer);
    }
};

} // namespace

TEST_CASE("Auth: an empty PIN means open access", "[remote]")
{
    Auth auth;
    REQUIRE(auth.open_access());
    // The settings dialog promises "leave blank for no authentication".
    REQUIRE(auth.check_pin(QString{}));
    REQUIRE(auth.check_pin(QStringLiteral("anything")));
}

TEST_CASE("Auth: a set PIN admits only itself", "[remote]")
{
    Auth auth;
    auth.set_pin(QStringLiteral("4321"));
    REQUIRE_FALSE(auth.open_access());
    REQUIRE(auth.check_pin(QStringLiteral("4321")));
    REQUIRE_FALSE(auth.check_pin(QStringLiteral("4320")));
    REQUIRE_FALSE(auth.check_pin(QStringLiteral("43210")));
    REQUIRE_FALSE(auth.check_pin(QString{}));
}

TEST_CASE("Auth: tokens are minted and honoured", "[remote]")
{
    Auth auth;
    auth.set_pin(QStringLiteral("1234"));

    const QString token = auth.mint_token();
    REQUIRE_FALSE(token.isEmpty());
    REQUIRE(auth.valid_token(token));
    REQUIRE_FALSE(auth.valid_token(QStringLiteral("not-a-token")));
    REQUIRE_FALSE(auth.valid_token(QString{}));
}

TEST_CASE("Auth: a token ends when Auth's clock has run its lifetime", "[remote]")
{
    // The clock the rate limit reads, not the computer's: setting the
    // computer's clock neither ends a token early nor keeps it longer.
    Clocked c;
    c.auth.set_token_ttl(1h);
    const QString token = c.auth.mint_token();
    CHECK(c.auth.token_remaining(token) == Auth::Clock::duration(1h));
    c.now += 1h - 1s;
    CHECK(c.auth.valid_token(token));
    CHECK(c.auth.token_remaining(token) == Auth::Clock::duration(1s));
    c.now += 1s;
    CHECK_FALSE(c.auth.valid_token(token));
    CHECK_FALSE(c.auth.token_remaining(token).has_value());
}

TEST_CASE("Auth: past the tokens it holds, one more drops the one that ends first", "[remote]")
{
    Clocked c;
    std::vector<QString> tokens;
    for (int i = 0; i <= Auth::k_max_tokens; ++i) {
        tokens.push_back(c.auth.mint_token());
        c.now += 1s;
    }
    CHECK_FALSE(c.auth.valid_token(tokens.front()));
    for (std::size_t i = 1; i < tokens.size(); ++i) {
        INFO("token " << i);
        CHECK(c.auth.valid_token(tokens[i]));
    }
}

TEST_CASE("Auth: changing the PIN invalidates issued tokens", "[remote]")
{
    Auth auth;
    REQUIRE(auth.set_pin(QStringLiteral("1111")));
    const QString token = auth.mint_token();
    REQUIRE(auth.valid_token(token));

    // A device admitted under the old PIN must not survive the change.
    REQUIRE(auth.set_pin(QStringLiteral("2222")));
    REQUIRE_FALSE(auth.valid_token(token));

    // Clearing the PIN is also a change, and also revokes.
    const QString second = auth.mint_token();
    REQUIRE(auth.set_pin(QString{}));
    REQUIRE_FALSE(auth.valid_token(second));
}

TEST_CASE("Auth: forgetting every sign-in ends every token, and keeps the PIN", "[remote]")
{
    // The web remote was turned off: no phone stays signed in for when it
    // is turned on again.
    Auth auth;
    auth.set_pin(QStringLiteral("1111"));
    const QString first = auth.mint_token();
    const QString second = auth.mint_token();
    auth.forget_tokens();
    CHECK_FALSE(auth.valid_token(first));
    CHECK_FALSE(auth.valid_token(second));
    CHECK(auth.check_pin(QStringLiteral("1111")));
    CHECK(auth.valid_token(auth.mint_token()));
}

TEST_CASE("Auth: setting the same PIN again changes nothing", "[remote]")
{
    Auth auth;
    auth.set_pin(QStringLiteral("1111"));
    const QString token = auth.mint_token();
    // Saved again as it was, or with the spaces the field trims.
    REQUIRE_FALSE(auth.set_pin(QStringLiteral("1111")));
    REQUIRE_FALSE(auth.set_pin(QStringLiteral(" 1111 ")));
    REQUIRE(auth.valid_token(token));
}

TEST_CASE("Auth: each wrong PIN locks its address out for twice as long as the one before",
          "[remote]")
{
    Clocked c;
    const QHostAddress peer = address("192.168.1.50");

    // From the first wrong PIN: one second, then two, four ...
    c.fail(peer);
    CHECK_FALSE(c.auth.allow_attempt(peer));
    CHECK(c.auth.lockout_remaining(peer) == 1);
    c.now += 1s;
    c.fail(peer);
    CHECK(c.auth.lockout_remaining(peer) == 2);
    c.now += 2s;
    c.fail(peer);
    CHECK(c.auth.lockout_remaining(peer) == 4);

    // ... up to the most an operator who mistyped is kept waiting.
    for (int i = 0; i < 12; ++i) {
        c.now += 15min;
        c.fail(peer);
    }
    CHECK(c.auth.lockout_remaining(peer) == Auth::k_max_lockout.count());

    // A correct PIN clears the record so the operator is not left locked out.
    c.auth.note_success(peer);
    CHECK(c.auth.allow_attempt(peer));
    CHECK(c.auth.lockout_remaining(peer) == 0);
}

TEST_CASE("Auth: a lockout holds for its whole second", "[remote]")
{
    Clocked c;
    const QHostAddress peer = address("192.168.1.51");
    c.fail(peer);
    // A tenth of the second gone, as when the next guess arrives: still
    // locked, and the client is told to wait one second, not zero.
    c.now += 100ms;
    REQUIRE_FALSE(c.auth.allow_attempt(peer));
    REQUIRE(c.auth.lockout_remaining(peer) == 1);
    c.now += 900ms;
    REQUIRE(c.auth.allow_attempt(peer));
}

TEST_CASE("Auth: backoff is tracked per address", "[remote]")
{
    Clocked c;
    const QHostAddress attacker = address("192.168.1.99");
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            c.now += 10s;
        }
        c.fail(attacker);
    }
    REQUIRE_FALSE(c.auth.allow_attempt(attacker));
    // Another device on the network is not held back by it, nor is the next
    // IPv4 address, which a device could take for itself.
    REQUIRE(c.auth.allow_attempt(address("192.168.1.20")));
    REQUIRE(c.auth.allow_attempt(address("192.168.1.100")));
    // The same address seen through a port that takes IPv6 too.
    REQUIRE_FALSE(c.auth.allow_attempt(address("::ffff:192.168.1.99")));
}

TEST_CASE("Auth: wrong PINs from anywhere in one IPv6 /64 share one backoff", "[remote]")
{
    // A device makes itself any number of addresses in its network's /64.
    Clocked c;
    c.fail(address("fd00:1:2:3::1"));
    for (int i = 2; i <= 50; ++i) {
        const QHostAddress next(QStringLiteral("fd00:1:2:3::%1").arg(i, 0, 16));
        INFO("address " << next.toString().toStdString());
        CHECK_FALSE(c.auth.allow_attempt(next));
    }
    c.now += 1s;
    c.fail(address("fd00:1:2:3:abcd::9"));
    CHECK(c.auth.lockout_remaining(address("fd00:1:2:3::50")) == 2);
    // Another /64 is another network.
    CHECK(c.auth.allow_attempt(address("fd00:1:2:4::1")));
    // Link-local addresses on every interface are one network.
    c.fail(address("fe80::1"));
    CHECK_FALSE(c.auth.allow_attempt(address("fe80::2")));
}

TEST_CASE("Auth: past the wrong PINs allowed a minute from all addresses, every address waits",
          "[remote]")
{
    Clocked c;
    // Each from an address of its own, as from a device taking IPv4 aliases.
    for (int i = 0; i < Auth::k_failures_per_minute; ++i) {
        c.fail(address(QStringLiteral("10.0.%1.1").arg(i).toLatin1().constData()));
    }
    const QHostAddress newcomer = address("10.1.0.1");
    REQUIRE_FALSE(c.auth.allow_attempt(newcomer));
    CHECK(c.auth.lockout_remaining(newcomer) == 60);
    c.now += 59s;
    CHECK(c.auth.lockout_remaining(newcomer) == 1);
    c.now += 1s;
    CHECK(c.auth.allow_attempt(newcomer));
}

TEST_CASE("Auth: past the wrong PINs allowed an hour from all addresses, every address waits",
          "[remote]")
{
    Clocked c;
    // Within each minute's allowance, all hour long.
    int sent = 0;
    for (int i = 0; sent < Auth::k_failures_per_hour; ++i) {
        c.fail(address(QStringLiteral("10.0.%1.%2").arg(i / 200).arg(i % 200 + 1)
                           .toLatin1().constData()));
        ++sent;
        c.now += 30s;
    }
    const QHostAddress newcomer = address("10.1.0.1");
    REQUIRE_FALSE(c.auth.allow_attempt(newcomer));
    // Until the first of them is an hour old.
    const Auth::Clock::time_point first_at{std::chrono::hours(1000)};
    CHECK(c.auth.lockout_remaining(newcomer)
          == std::chrono::ceil<std::chrono::seconds>(first_at + 1h - c.now).count());
    c.now = first_at + 1h;
    CHECK(c.auth.allow_attempt(newcomer));
}

TEST_CASE("Auth: an address whose last wrong PIN is an hour old is forgotten", "[remote]")
{
    Clocked c;
    const QHostAddress peer = address("192.168.1.60");
    for (int i = 0; i < 5; ++i) {
        c.fail(peer);
        c.now += 1min;
    }
    // Remembered within the hour: the next lock is longer still.
    c.now += 30min;
    c.fail(peer);
    CHECK(c.auth.lockout_remaining(peer) == 32);
    // Forgotten after it: the next wrong PIN locks it as the first did.
    c.now += 1h;
    c.fail(peer);
    CHECK(c.auth.lockout_remaining(peer) == 1);
}
