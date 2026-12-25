#include "seventhslide/db/timer_names.hpp"

#include "seventhslide/canvas/object.hpp"
#include "seventhslide/db/json_codec.hpp"
#include "seventhslide/db/query.hpp"

#include <nlohmann/json.hpp>

#include <QSet>
#include <QSqlQuery>
#include <QVariant>

#include <algorithm>

namespace seventhslide::db {
namespace {

using nlohmann::json;

/// What reads, from each table that holds designs, a name and a JSON text that
/// may hold clocks. A row with no name of its own is called what its JSON is.
constexpr const char* k_document_tables[] = {
    "SELECT '', data FROM outputs WHERE instr(data, 'clock_timer') > 0 ORDER BY order_num, id",
    "SELECT '', data FROM signage_outputs WHERE instr(data, 'clock_timer') > 0 ORDER BY program_id, order_num, id",
    "SELECT name, data FROM style_profiles WHERE instr(data, 'clock_timer') > 0 ORDER BY sort_order, id",
    "SELECT name, document FROM freeform_items WHERE instr(document, 'clock_timer') > 0 ORDER BY name, id",
    "SELECT s.name, i.data FROM service_items i JOIN services s ON s.id = i.service_id "
    "WHERE instr(i.data, 'clock_timer') > 0 ORDER BY s.id, i.id",
    "SELECT p.name, e.data FROM signage_entries e JOIN signage_programs p ON p.id = e.program_id "
    "WHERE instr(e.data, 'clock_timer') > 0 ORDER BY p.id, e.id",
};

/// Whether ``j`` is or holds a clock that follows the timer ``key`` names.
/// No deeper than ``parse_json_text`` reads.
bool looks_for(const json& j, canvas::ClockFollows follows, const QString& key)
{
    if (j.is_object()) {
        const auto timer = j.find("clock_timer");
        const auto mode = j.find("clock_mode");
        if (timer != j.end() && timer->is_object() && mode != j.end() && mode->is_string()
            && canvas::from_string<canvas::ClockMode>(mode->get_ref<const std::string&>())
                   == canvas::ClockMode::Timer) {
            const auto clock = timer->get<canvas::ClockTimer>();
            if (clock.follows == follows && timer_name_key(clock.name) == key) {
                return true;
            }
        }
    }
    return j.is_structured()
           && std::ranges::any_of(j, [&](const json& part) { return looks_for(part, follows, key); });
}

}  // namespace

QString timer_name_key(std::string_view name)
{
    return QString::fromUtf8(name).trimmed().toCaseFolded();
}

std::string shared_timer_name(const std::vector<model::Timer>& timers)
{
    QSet<QString> taken;
    for (const auto& timer : timers) {
        const auto key = timer_name_key(timer.name);
        if (!key.isEmpty() && taken.contains(key)) {
            return timer.name;
        }
        taken.insert(key);
    }
    return {};
}

std::vector<std::string> clocks_looking_for(Database& db, canvas::ClockFollows follows, std::string_view name)
{
    std::vector<std::string> out;
    const auto key = timer_name_key(name);
    if (key.isEmpty()) {
        return out;
    }
    for (const auto* sql : k_document_tables) {
        auto q = exec(db, QString::fromLatin1(sql), {}, "look for a timer's clocks");
        while (q.next()) {
            const auto document = parse_json_text(q.value(1).toString(), json::object());
            auto called = q.value(0).toString().toStdString();
            if (called.empty() && document.is_object()) {
                const auto own = document.find("name");
                called = own != document.end() && own->is_string() ? own->get<std::string>() : std::string();
            }
            if (std::ranges::find(out, called) == out.end() && looks_for(document, follows, key)) {
                out.push_back(std::move(called));
            }
        }
    }
    return out;
}

}  // namespace seventhslide::db
