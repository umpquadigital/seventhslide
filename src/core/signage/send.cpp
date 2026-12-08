#include "seventhslide/signage/send.hpp"

#include "seventhslide/crypto/encoding.hpp"
#include "seventhslide/crypto/random.hpp"
#include "seventhslide/sync/envelope.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <QDateTime>
#include <QString>
#include <QTimeZone>

#include <optional>
#include <stdexcept>
#include <tuple>

namespace seventhslide::signage {
namespace {

using nlohmann::json;

/// A Send's time: to the millisecond, in UTC, fixed width.
constexpr auto k_time_format = "yyyy-MM-ddTHH:mm:ss.zzzZ";
/// Its length.
constexpr std::size_t k_time_length = 24;

std::string text_of(const json& j, const char* key)
{
    const auto it = j.find(key);
    if (it == j.end() || !it->is_string()) {
        throw std::runtime_error(std::string("A Send has no ") + key + ".");
    }
    return it->get<std::string>();
}

std::optional<QDateTime> time_of(std::string_view t)
{
    if (t.size() != k_time_length || !t.ends_with('Z')) {
        return std::nullopt;
    }
    // In UTC as it is read: read as this computer's own time, one in an hour
    // its clocks skip would be none.
    const auto text = QString::fromUtf8(t);
    const auto day = QDate::fromString(text.left(10), Qt::ISODate);
    const auto clock = QTime::fromString(text.mid(11, 12), Qt::ISODateWithMs);
    if (!day.isValid() || !clock.isValid()) {
        return std::nullopt;
    }
    return QDateTime(day, clock, QTimeZone::UTC);
}

std::string text_of_time(const QDateTime& t)
{
    return t.toUTC().toString(QString::fromLatin1(k_time_format)).toStdString();
}

}  // namespace

bool newer(const Send& a, const Send& b)
{
    return std::tie(a.sent_at, a.sender, a.uid) > std::tie(b.sent_at, b.sender, b.uid);
}

std::string send_time_now()
{
    return text_of_time(QDateTime::currentDateTimeUtc());
}

std::string send_time_from_now(std::int64_t ms)
{
    return text_of_time(QDateTime::currentDateTimeUtc().addMSecs(ms));
}

std::string send_time_after(std::string_view t)
{
    const auto read = time_of(t);
    if (!read) {
        throw std::invalid_argument("Not a Send's time: " + std::string(t));
    }
    return text_of_time(read->addMSecs(1));
}

std::string next_send_time(std::string_view newest)
{
    auto now = send_time_now();
    if (!newest.empty() && newest >= now) {
        return send_time_after(newest);
    }
    return now;
}

bool is_ahead(std::string_view t, std::int64_t now_ms)
{
    const auto read = time_of(t);
    return read && read->toMSecsSinceEpoch() > now_ms + k_send_ahead_ms;
}

bool is_send_time(std::string_view t)
{
    // Read back as written: nothing that reads as a time another way.
    const auto read = time_of(t);
    return read && text_of_time(*read) == t;
}

json send_to_json(const Send& send)
{
    return {{"uid", send.uid},           {"library", send.library}, {"machine", send.machine},
            {"program", send.program},   {"edition", send.edition}, {"sent_at", send.sent_at},
            {"sender", send.sender}};
}

Send send_from_json(const json& j)
{
    if (!j.is_object()) {
        throw std::runtime_error("A Send is not an object.");
    }
    Send out;
    out.uid = text_of(j, "uid");
    out.library = text_of(j, "library");
    out.machine = text_of(j, "machine");
    out.program = text_of(j, "program");
    out.edition = text_of(j, "edition");
    out.sent_at = text_of(j, "sent_at");
    out.sender = text_of(j, "sender");
    // A row's uid is of a library uid's form.
    if (!sync::is_library_uid(out.uid) || !sync::is_library_uid(out.library) || !sync::is_machine_id(out.machine)
        || !sync::is_machine_id(out.sender)) {
        throw std::runtime_error("A Send names something not of its form.");
    }
    if (out.program.empty() != out.edition.empty()
        || (!out.program.empty() && (!sync::is_library_uid(out.program) || !sync::is_part_name(out.edition)))) {
        throw std::runtime_error("A Send names a program and an edition that are not of their form.");
    }
    if (!is_send_time(out.sent_at)) {
        throw std::runtime_error("A Send's time is not of its form.");
    }
    return out;
}

std::string seal_send(const Send& send, const crypto::SigningKey& key)
{
    return sync::seal(send_to_json(send), {{sync::k_signed_as_computer, &key}});
}

std::string new_send_uid()
{
    return crypto::to_hex(crypto::random_bytes(16));
}

db::SignageSendRow send_row(const Send& send, const crypto::SigningKey& key, const Edition* edition)
{
    return {send.uid,
            send.machine,
            send.sent_at,
            send.sender,
            seal_send(send, key),
            edition != nullptr ? edition_to_json(*edition).dump() : std::string()};
}

SealedSend unseal_send(std::string_view text)
{
    const auto envelope = sync::unseal(text, "A signage Send");
    const auto* key = envelope.signed_as(sync::k_signed_as_computer);
    if (key == nullptr) {
        throw std::runtime_error("A signage Send is not signed by a computer.");
    }
    return {send_from_json(envelope.body), *key, std::string(text)};
}

}  // namespace seventhslide::signage
