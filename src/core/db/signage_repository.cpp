#include "seventhslide/db/signage_repository.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/db/json_codec.hpp"
#include "seventhslide/db/list_order.hpp"
#include "seventhslide/db/query.hpp"
#include "seventhslide/json/read.hpp"

#include <nlohmann/json.hpp>

#include <QDateTime>
#include <QSqlQuery>
#include <QVariant>

#include <algorithm>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace seventhslide::db {
namespace {

// The program columns program_from_row reads, in its order.
constexpr QLatin1StringView k_program_columns{
    "id, uid, name, created_at, time_zone, stacks, stack_type_defaults, stack_loops, "
    "theme_priority, mix, auto_send"};

// The entry columns entry_from_row reads, in its order.
constexpr QLatin1StringView k_entry_columns{
    "id, uid, item_type, data, starts_at, ends_at, speed_ms"};

[[nodiscard]] nlohmann::json loops_to_json(const std::map<std::string, bool, std::less<>>& loops)
{
    auto out = nlohmann::json::object();
    for (const auto& [stack, loop] : loops) {
        out[stack] = loop;
    }
    return out;
}

[[nodiscard]] std::map<std::string, bool, std::less<>> loops_from_json(const nlohmann::json& j)
{
    std::map<std::string, bool, std::less<>> out;
    if (!j.is_object()) {
        return out;
    }
    for (const auto& [stack, loop] : j.items()) {
        if (loop.is_boolean()) {
            out.emplace(stack, loop.get<bool>());
        }
    }
    return out;
}

/// The stacks and their type defaults as the library's settings read them.
void read_stacks(const QVariant& stacks_text,
                 const QVariant& defaults_text,
                 model::SignageProgram& program)
{
    const auto stacks = parse_json_text(stacks_text.toString(), nlohmann::json::array());
    std::vector<model::StackDef> defs;
    if (stacks.is_array()) {
        defs = stacks.get<std::vector<model::StackDef>>();
    }
    program.stacks = model::normalize_stacks(std::move(defs));
    const auto defaults = parse_json_text(defaults_text.toString(), nlohmann::json::object());
    program.stack_type_defaults = model::normalize_type_defaults(
        defaults.is_object() ? model::StackTypeDefaults::from_json(defaults)
                             : model::StackTypeDefaults{},
        program.stacks);
}

[[nodiscard]] model::SignageProgram program_from_row(const QSqlQuery& q)
{
    model::SignageProgram p;
    p.id = q.value(0).toLongLong();
    p.uid = q.value(1).toString().toStdString();
    p.name = q.value(2).toString().toStdString();
    p.created_at = q.value(3).toString().toStdString();
    p.time_zone = q.value(4).toString().toStdString();
    read_stacks(q.value(5), q.value(6), p);
    p.stack_loops = loops_from_json(parse_json_text(q.value(7).toString(), nlohmann::json::object()));
    p.theme_priority = model::normalize_theme_priority(
        json::strings_in(parse_json_text(q.value(8).toString(), nlohmann::json::array())));
    p.mix = library::LibraryMix::from_json(
        parse_json_text(q.value(9).toString(), nlohmann::json::object()));
    p.auto_send = q.value(10).toBool();
    return p;
}

[[nodiscard]] model::SignageEntry entry_from_row(const QSqlQuery& q)
{
    model::SignageEntry e;
    e.id = q.value(0).toLongLong();
    e.uid = q.value(1).toString().toStdString();
    e.item_type = q.value(2).toString().toStdString();
    e.data = parse_json_text(q.value(3).toString(), nlohmann::json::object());
    if (!e.data.is_object()) {
        e.data = nlohmann::json::object();
    }
    e.starts_at = q.value(4).toString().toStdString();
    e.ends_at = q.value(5).toString().toStdString();
    e.speed_ms = q.value(6).toLongLong();
    return e;
}

/// What a program output's row keeps: everything but its id, which is the
/// row's uid.
[[nodiscard]] nlohmann::json output_data(const model::OutputConfig& oc)
{
    auto data = oc.to_persist_dict();
    data.erase("id");
    return data;
}

/// The list a program's entries keep their order in.
[[nodiscard]] OrderedList entries_of(std::int64_t program_id)
{
    return {"signage_entries", "order_num", "program_id", program_id};
}

[[nodiscard]] const OrderedList& programs_list()
{
    static const OrderedList list{"signage_programs", "sort_order", {}, std::nullopt};
    return list;
}

}  // namespace

model::SignageProgram SignageRepository::create_program(model::SignageProgram program)
{
    Transaction tx(db_);
    const auto sort_order = next_order(db_, programs_list());
    if (program.created_at.empty()) {
        program.created_at =
            QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss")).toStdString();
    }
    program.stacks = model::normalize_stacks(std::move(program.stacks));
    program.stack_type_defaults =
        model::normalize_type_defaults(program.stack_type_defaults, program.stacks);
    program.theme_priority = model::normalize_theme_priority(std::move(program.theme_priority));
    exec(db_,
         QStringLiteral("INSERT INTO signage_programs (name, sort_order, created_at, time_zone, "
                        "stacks, stack_type_defaults, stack_loops, theme_priority, mix, auto_send) "
                        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"),
         {sql_text(program.name), static_cast<qint64>(sort_order), sql_text(program.created_at),
          sql_text(program.time_zone), json_to_qstring(nlohmann::json(program.stacks)),
          json_to_qstring(program.stack_type_defaults.to_json()), json_to_qstring(loops_to_json(program.stack_loops)),
          json_to_qstring(nlohmann::json(program.theme_priority)),
          json_to_qstring(program.mix.to_json()), program.auto_send ? 1 : 0},
         "create a program");
    program.id = db_.last_insert_id();
    save_outputs(program.id, program.outputs);
    const auto orders = insert_orders(db_, entries_of(program.id), std::nullopt,
                                      static_cast<int>(program.entries.size()));
    for (std::size_t i = 0; i < program.entries.size(); ++i) {
        program.entries[i] = insert_entry(program.id, std::move(program.entries[i]), orders[i]);
    }
    auto q = exec(db_, QStringLiteral("SELECT uid FROM signage_programs WHERE id = ?"),
                  {static_cast<qint64>(program.id)}, "read a program's uid");
    if (q.next()) {
        program.uid = q.value(0).toString().toStdString();
    }
    tx.commit();
    return program;
}

std::vector<SignageProgramRow> SignageRepository::list_programs()
{
    auto q = exec(db_,
                  QStringLiteral("SELECT p.id, p.uid, p.name, p.created_at, p.time_zone, p.auto_send, "
                                 "(SELECT COUNT(*) FROM signage_entries e WHERE e.program_id = p.id) "
                                 "FROM signage_programs p ORDER BY p.sort_order ASC, p.uid ASC"),
                  {}, "list programs");
    std::vector<SignageProgramRow> out;
    while (q.next()) {
        out.push_back({q.value(0).toLongLong(), q.value(1).toString().toStdString(),
                       q.value(2).toString().toStdString(), q.value(3).toString().toStdString(),
                       q.value(4).toString().toStdString(), q.value(5).toBool(), q.value(6).toLongLong()});
    }
    return out;
}

std::optional<model::SignageProgram> SignageRepository::get_program(std::int64_t id)
{
    auto program = program_settings(id);
    if (program) {
        program->outputs = load_outputs(id);
        program->entries = list_entries(id);
    }
    return program;
}

std::optional<model::SignageProgram> SignageRepository::program_settings(std::int64_t id)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT ") + k_program_columns
                      + QStringLiteral(" FROM signage_programs WHERE id = ?"),
                  {static_cast<qint64>(id)}, "read a program");
    if (!q.next()) {
        return std::nullopt;
    }
    return program_from_row(q);
}

bool SignageRepository::delete_program(std::int64_t id)
{
    auto q = exec(db_, QStringLiteral("DELETE FROM signage_programs WHERE id = ?"),
                  {static_cast<qint64>(id)}, "delete a program");
    return q.numRowsAffected() > 0;
}

void SignageRepository::reorder_programs(const std::vector<std::int64_t>& ordered_ids)
{
    reorder_rows(db_, programs_list(), ordered_ids);
}

void SignageRepository::set_column(std::int64_t id, const char* column, const QVariant& value)
{
    exec(db_,
         QStringLiteral("UPDATE signage_programs SET %1 = ? WHERE id = ?").arg(QLatin1String(column)),
         {value, static_cast<qint64>(id)}, "set a program's setting");
}

void SignageRepository::rename_program(std::int64_t id, std::string_view name)
{
    set_column(id, "name", sql_text(name));
}

void SignageRepository::set_time_zone(std::int64_t id, std::string_view time_zone)
{
    set_column(id, "time_zone", sql_text(time_zone));
}

void SignageRepository::set_stacks(std::int64_t id,
                                   std::vector<model::StackDef> stacks,
                                   model::StackTypeDefaults type_defaults)
{
    const auto defs = model::normalize_stacks(std::move(stacks));
    const auto defaults = model::normalize_type_defaults(std::move(type_defaults), defs);
    // Both or neither: type defaults name the stacks.
    Transaction tx(db_);
    set_column(id, "stacks", json_to_qstring(nlohmann::json(defs)));
    set_column(id, "stack_type_defaults", json_to_qstring(defaults.to_json()));
    tx.commit();
}

void SignageRepository::set_stack_loops(std::int64_t id,
                                        const std::map<std::string, bool, std::less<>>& loops)
{
    set_column(id, "stack_loops", json_to_qstring(loops_to_json(loops)));
}

void SignageRepository::set_theme_priority(std::int64_t id, std::vector<std::string> priority)
{
    set_column(id, "theme_priority",
               json_to_qstring(nlohmann::json(model::normalize_theme_priority(std::move(priority)))));
}

void SignageRepository::set_mix(std::int64_t id, const library::LibraryMix& mix)
{
    set_column(id, "mix", json_to_qstring(mix.to_json()));
}

void SignageRepository::set_auto_send(std::int64_t id, bool on)
{
    set_column(id, "auto_send", on ? 1 : 0);
}

std::set<std::string> SignageRepository::auto_send_programs()
{
    auto q = exec(db_, QStringLiteral("SELECT uid FROM signage_programs WHERE auto_send <> 0"), {},
                  "list the programs whose changes are sent by themselves");
    std::set<std::string> out;
    while (q.next()) {
        out.insert(q.value(0).toString().toStdString());
    }
    return out;
}

void SignageRepository::save_outputs(std::int64_t program_id,
                                     const std::vector<model::OutputConfig>& outputs)
{
    std::set<std::string, std::less<>> ids;
    for (const auto& oc : outputs) {
        if (!model::is_program_output_id(oc.id)) {
            throw std::invalid_argument("A program's output needs an id of its own: " + oc.id);
        }
        if (!ids.insert(oc.id).second) {
            throw std::invalid_argument("Two of a program's outputs have one id: " + oc.id);
        }
    }

    struct Row {
        std::int64_t id = 0;
        std::int64_t order = 0;
        QString data;
    };
    Transaction tx(db_);
    {
        // An id is one output's in the whole library, not only in a program.
        auto taken = prepare(db_,
                             QStringLiteral("SELECT 1 FROM signage_outputs WHERE uid = ? AND "
                                            "program_id <> ?"),
                             "check a program output's id");
        for (const auto& id : ids) {
            exec(taken, {sql_text(id), static_cast<qint64>(program_id)}, "check a program output's id");
            if (taken.next()) {
                throw std::invalid_argument("Another program's output has this id: " + id);
            }
        }
    }
    std::unordered_map<std::string, Row> had;
    {
        auto q = exec(db_,
                      QStringLiteral("SELECT uid, id, order_num, data FROM signage_outputs "
                                     "WHERE program_id = ?"),
                      {static_cast<qint64>(program_id)}, "read a program's outputs");
        while (q.next()) {
            had.emplace(q.value(0).toString().toStdString(),
                        Row{q.value(1).toLongLong(), q.value(2).toLongLong(), q.value(3).toString()});
        }
    }
    {
        auto remove_output = prepare(
            db_, QStringLiteral("DELETE FROM signage_outputs WHERE id = ?"),
            "remove a program's output");
        for (const auto& [uid, row] : had) {
            if (!ids.contains(uid)) {
                exec(remove_output, {static_cast<qint64>(row.id)}, "remove a program's output");
            }
        }
    }

    // The outputs it had keep as many of their numbers as their new order
    // lets them; each new one takes a number between its neighbours'.
    std::vector<std::int64_t> kept_now;
    for (const auto& oc : outputs) {
        if (const auto it = had.find(oc.id); it != had.end()) {
            kept_now.push_back(it->second.order);
        }
    }
    const auto kept_wanted = reordered(kept_now);
    std::vector<std::optional<std::int64_t>> numbers;
    for (std::size_t i = 0, k = 0; i < outputs.size(); ++i) {
        numbers.push_back(had.contains(outputs[i].id) ? std::optional(kept_wanted[k++]) : std::nullopt);
    }
    for (std::size_t i = 0; i < numbers.size(); ++i) {
        if (numbers[i]) {
            continue;
        }
        std::optional<std::int64_t> low;
        for (auto j = i; j > 0 && !low; --j) {
            low = numbers[j - 1];
        }
        std::optional<std::int64_t> high;
        for (auto j = i + 1; j < numbers.size() && !high; ++j) {
            high = numbers[j];
        }
        const auto between = orders_between(low, high, 1);
        if (!between) {
            // No room: every output a gap apart, in the order wanted.
            for (std::size_t j = 0; j < numbers.size(); ++j) {
                numbers[j] = static_cast<std::int64_t>(j) * k_order_gap;
            }
            break;
        }
        numbers[i] = between->front();
    }

    auto update = prepare(db_,
                          QStringLiteral("UPDATE signage_outputs SET order_num = ?, data = ? "
                                         "WHERE id = ?"),
                          "save a program's output");
    auto insert = prepare(db_,
                          QStringLiteral("INSERT INTO signage_outputs (program_id, order_num, data, "
                                         "uid) VALUES (?, ?, ?, ?)"),
                          "add a program's output");
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        const auto& oc = outputs[i];
        const auto data = json_to_qstring(output_data(oc));
        const auto order = static_cast<qint64>(*numbers[i]);
        if (const auto it = had.find(oc.id); it != had.end()) {
            // Written only when it changed: a write marks it to sync.
            if (it->second.order != order || it->second.data != data) {
                exec(update, {order, data, static_cast<qint64>(it->second.id)},
                     "save a program's output");
            }
        } else {
            exec(insert, {static_cast<qint64>(program_id), order, data, sql_text(oc.id)},
                 "add a program's output");
        }
    }
    tx.commit();
}

std::vector<model::OutputConfig> SignageRepository::load_outputs(std::int64_t program_id)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT uid, data FROM signage_outputs WHERE program_id = ? "
                                 "ORDER BY order_num ASC, uid ASC"),
                  {static_cast<qint64>(program_id)}, "load a program's outputs");
    std::vector<model::OutputConfig> out;
    while (q.next()) {
        auto oc = model::OutputConfig::from_dict(
            parse_json_text(q.value(1).toString(), nlohmann::json::object()));
        oc.id = q.value(0).toString().toStdString();
        out.push_back(std::move(oc));
    }
    return out;
}

model::SignageEntry SignageRepository::add_entry(std::int64_t program_id,
                                                 model::SignageEntry entry,
                                                 std::optional<int> at_index)
{
    Transaction tx(db_);
    const auto orders = insert_orders(db_, entries_of(program_id), at_index, 1);
    auto stored = insert_entry(program_id, std::move(entry), orders.front());
    tx.commit();
    return stored;
}

model::SignageEntry SignageRepository::insert_entry(std::int64_t program_id,
                                                    model::SignageEntry entry,
                                                    std::int64_t order)
{
    if (!entry.data.is_object()) {
        entry.data = nlohmann::json::object();
    }
    exec(db_,
         QStringLiteral("INSERT INTO signage_entries (program_id, order_num, item_type, data, "
                        "starts_at, ends_at, speed_ms) VALUES (?, ?, ?, ?, ?, ?, ?)"),
         {static_cast<qint64>(program_id), static_cast<qint64>(order), sql_text(entry.item_type),
          json_to_qstring(entry.data), sql_text(entry.starts_at), sql_text(entry.ends_at),
          static_cast<qint64>(std::max<std::int64_t>(entry.speed_ms, 0))},
         "add an entry");
    auto stored = get_entry(program_id, db_.last_insert_id());
    if (!stored) {
        throw std::runtime_error("An entry just added cannot be read");
    }
    return std::move(*stored);
}

bool SignageRepository::remove_entry(std::int64_t entry_id)
{
    auto q = exec(db_, QStringLiteral("DELETE FROM signage_entries WHERE id = ?"),
                  {static_cast<qint64>(entry_id)}, "remove an entry");
    return q.numRowsAffected() > 0;
}

void SignageRepository::reorder_entries(std::int64_t program_id,
                                        const std::vector<std::int64_t>& ordered_entry_ids)
{
    reorder_rows(db_, entries_of(program_id), ordered_entry_ids);
}

void SignageRepository::replace_entry_data(std::int64_t entry_id, const nlohmann::json& data)
{
    exec(db_, QStringLiteral("UPDATE signage_entries SET data = ? WHERE id = ?"),
         {json_to_qstring(data.is_object() ? data : nlohmann::json::object()),
          static_cast<qint64>(entry_id)},
         "replace an entry's copy");
}

void SignageRepository::set_entry_times(std::int64_t entry_id,
                                        std::string_view starts_at,
                                        std::string_view ends_at)
{
    exec(db_, QStringLiteral("UPDATE signage_entries SET starts_at = ?, ends_at = ? WHERE id = ?"),
         {sql_text(starts_at), sql_text(ends_at), static_cast<qint64>(entry_id)},
         "set an entry's times");
}

void SignageRepository::set_entry_speed(std::int64_t entry_id, std::int64_t speed_ms)
{
    exec(db_, QStringLiteral("UPDATE signage_entries SET speed_ms = ? WHERE id = ?"),
         {static_cast<qint64>(std::max<std::int64_t>(speed_ms, 0)), static_cast<qint64>(entry_id)},
         "set an entry's speed");
}

std::optional<model::SignageEntry> SignageRepository::get_entry(std::int64_t program_id, std::int64_t entry_id)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT ") + k_entry_columns
                      + QStringLiteral(" FROM signage_entries WHERE id = ? AND program_id = ?"),
                  {static_cast<qint64>(entry_id), static_cast<qint64>(program_id)}, "read an entry");
    if (!q.next()) {
        return std::nullopt;
    }
    return entry_from_row(q);
}

std::vector<model::SignageEntry> SignageRepository::list_entries(std::int64_t program_id)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT ") + k_entry_columns
                      + QStringLiteral(" FROM signage_entries WHERE program_id = ? "
                                       "ORDER BY order_num ASC, uid ASC"),
                  {static_cast<qint64>(program_id)}, "list a program's entries");
    std::vector<model::SignageEntry> out;
    while (q.next()) {
        out.push_back(entry_from_row(q));
    }
    return out;
}

std::vector<model::SignageMachine> SignageRepository::list_machines()
{
    auto q = exec(db_,
                  QStringLiteral("SELECT machine_id, name, hardware, reported_at FROM signage_machines "
                                 "ORDER BY machine_id"),
                  {}, "list the signage machines");
    std::vector<model::SignageMachine> out;
    while (q.next()) {
        out.push_back({q.value(0).toString().toStdString(), q.value(1).toString().toStdString(),
                       model::MachineHardware::from_json(
                           parse_json_text(q.value(2).toString(), nlohmann::json::object())),
                       q.value(3).toString().toStdString()});
    }
    return out;
}

std::optional<model::SignageMachine> SignageRepository::machine(std::string_view machine_id)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT machine_id, name, hardware, reported_at FROM signage_machines "
                                 "WHERE machine_id = ?"),
                  {sql_text(machine_id)}, "read a signage machine");
    if (!q.next()) {
        return std::nullopt;
    }
    return model::SignageMachine{q.value(0).toString().toStdString(), q.value(1).toString().toStdString(),
                                 model::MachineHardware::from_json(
                                     parse_json_text(q.value(2).toString(), nlohmann::json::object())),
                                 q.value(3).toString().toStdString()};
}

bool SignageRepository::record_machine(const model::SignageMachine& machine)
{
    if (const auto now = this->machine(machine.machine_id);
        now && now->name == machine.name && now->hardware == machine.hardware) {
        return false;
    }
    exec(db_,
         QStringLiteral("INSERT INTO signage_machines (machine_id, name, hardware, reported_at) "
                        "VALUES (?, ?, ?, ?) ON CONFLICT(machine_id) DO UPDATE SET "
                        "name = excluded.name, hardware = excluded.hardware, "
                        "reported_at = excluded.reported_at"),
         {sql_text(machine.machine_id), sql_text(machine.name), json_to_qstring(machine.hardware.to_json()),
          sql_text(machine.reported_at)},
         "record a signage machine");
    return true;
}

void SignageRepository::forget_machine(std::string_view machine_id)
{
    Transaction tx(db_);
    for (const auto* table :
         {"signage_routes", "signage_destinations", "signage_sources", "signage_sends", "signage_machines"}) {
        exec(db_, QStringLiteral("DELETE FROM %1 WHERE machine_id = ?").arg(QLatin1StringView(table)),
             {sql_text(machine_id)}, "forget a signage machine");
    }
    tx.commit();
}

void SignageRepository::add_send(const SignageSendRow& row)
{
    Transaction tx(db_);
    exec(db_,
         QStringLiteral("INSERT INTO signage_sends (machine_id, sent_at, sender, send, edition, uid) "
                        "VALUES (?, ?, ?, ?, ?, ?)"),
         {sql_text(row.machine_id), sql_text(row.sent_at), sql_text(row.sender), sql_text(row.send),
          sql_text(row.edition), sql_text(row.uid)},
         "keep a Send");
    exec(db_,
         QStringLiteral("DELETE FROM signage_sends WHERE machine_id = ? AND (sent_at, sender, uid) < (?, ?, ?)"),
         {sql_text(row.machine_id), sql_text(row.sent_at), sql_text(row.sender), sql_text(row.uid)},
         "let go of older Sends");
    tx.commit();
}

void SignageRepository::remove_send(std::string_view uid)
{
    exec(db_, QStringLiteral("DELETE FROM signage_sends WHERE uid = ?"), {sql_text(uid)}, "let go of a Send");
}

std::optional<SignageSendRow> SignageRepository::newest_send(std::string_view machine_id, bool with_edition)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT uid, machine_id, sent_at, sender, send, %1 FROM signage_sends "
                                 "WHERE machine_id = ? ORDER BY sent_at DESC, sender DESC, uid DESC LIMIT 1")
                      .arg(with_edition ? QStringLiteral("edition") : QStringLiteral("''")),
                  {sql_text(machine_id)}, "read a machine's newest Send");
    if (!q.next()) {
        return std::nullopt;
    }
    return SignageSendRow{q.value(0).toString().toStdString(), q.value(1).toString().toStdString(),
                          q.value(2).toString().toStdString(), q.value(3).toString().toStdString(),
                          q.value(4).toString().toStdString(), q.value(5).toString().toStdString()};
}

std::map<std::string, SignageSendRow> SignageRepository::newest_sends()
{
    auto q = exec(db_,
                  QStringLiteral("SELECT uid, machine_id, sent_at, sender, send FROM signage_sends "
                                 "ORDER BY machine_id, sent_at DESC, sender DESC, uid DESC"),
                  {}, "read the newest Sends");
    std::map<std::string, SignageSendRow> out;
    while (q.next()) {
        auto machine = q.value(1).toString().toStdString();
        if (out.contains(machine)) {
            continue;  // an older one
        }
        out.emplace(machine, SignageSendRow{q.value(0).toString().toStdString(), machine,
                                            q.value(2).toString().toStdString(), q.value(3).toString().toStdString(),
                                            q.value(4).toString().toStdString(), {}});
    }
    return out;
}

std::vector<nlohmann::json> SignageRepository::load_machine_destinations(std::string_view machine_id)
{
    auto q = exec(db_, QStringLiteral("SELECT destination, data FROM signage_destinations WHERE machine_id = ?"),
                  {sql_text(machine_id)}, "load a machine's destinations");
    std::vector<nlohmann::json> out;
    while (q.next()) {
        // A row of no shape (another build's, come by sync) is none.
        auto record = parse_json_text(q.value(1).toString(), nlohmann::json());
        if (!record.is_object()) {
            continue;
        }
        record["id"] = q.value(0).toString().toStdString();
        out.push_back(std::move(record));
    }
    // In the order they were put in, then by label and id: alike on every
    // computer.
    std::ranges::sort(out, {}, [](const nlohmann::json& r) {
        return std::tuple(json::int_or(r, "order", 0), json::str_or(r, "label"), json::str_or(r, "id"));
    });
    return out;
}

void SignageRepository::save_machine_destination(std::string_view machine_id, const nlohmann::json& record)
{
    const auto id = record.is_object() ? json::str_or(record, "id") : std::string();
    if (id.empty()) {
        throw std::invalid_argument("A destination has an id");
    }
    exec(db_,
         QStringLiteral("INSERT INTO signage_destinations (machine_id, destination, data) VALUES (?, ?, ?) "
                        "ON CONFLICT(machine_id, destination) DO UPDATE SET data = excluded.data "
                        "WHERE data IS NOT excluded.data"),
         {sql_text(machine_id), sql_text(id), json_to_qstring(record)}, "save a machine's destination");
}

void SignageRepository::remove_machine_destination(std::string_view machine_id, std::string_view destination)
{
    Transaction tx(db_);
    for (const auto* table : {"signage_routes", "signage_destinations"}) {
        exec(db_,
             QStringLiteral("DELETE FROM %1 WHERE machine_id = ? AND destination = ?").arg(QLatin1StringView(table)),
             {sql_text(machine_id), sql_text(destination)}, "remove a machine's destination");
    }
    tx.commit();
}

std::map<std::string, std::string> SignageRepository::load_routes(std::int64_t program_id,
                                                                  std::string_view machine_id)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT r.destination, o.uid FROM signage_routes r "
                                 "JOIN signage_outputs o ON o.id = r.output_id "
                                 "WHERE r.program_id = ? AND r.machine_id = ?"),
                  {static_cast<qint64>(program_id), sql_text(machine_id)}, "load a program's routes");
    std::map<std::string, std::string> out;
    while (q.next()) {
        out.emplace(q.value(0).toString().toStdString(), q.value(1).toString().toStdString());
    }
    return out;
}

void SignageRepository::set_routes(std::int64_t program_id, std::string_view machine_id,
                                   const std::map<std::string, std::string>& routes)
{
    // The program's outputs, by id.
    std::map<std::string, qint64, std::less<>> outputs;
    {
        auto q = exec(db_, QStringLiteral("SELECT uid, id FROM signage_outputs WHERE program_id = ?"),
                      {static_cast<qint64>(program_id)}, "find a program's outputs");
        while (q.next()) {
            outputs.emplace(q.value(0).toString().toStdString(), q.value(1).toLongLong());
        }
    }
    for (const auto& [destination, output] : routes) {
        if (destination.empty() || !outputs.contains(output)) {
            throw std::invalid_argument("The program has no such output");
        }
    }
    Transaction tx(db_);
    // Each row kept as it is when it is unchanged, so only what changed syncs.
    {
        auto q = exec(db_,
                      QStringLiteral("SELECT r.destination, o.uid FROM signage_routes r "
                                     "JOIN signage_outputs o ON o.id = r.output_id "
                                     "WHERE r.program_id = ? AND r.machine_id = ?"),
                      {static_cast<qint64>(program_id), sql_text(machine_id)}, "load a program's routes");
        std::vector<std::string> gone;
        while (q.next()) {
            const auto destination = q.value(0).toString().toStdString();
            if (!routes.contains(destination)) {
                gone.push_back(destination);
            }
        }
        if (!gone.empty()) {
            auto clear = prepare(db_,
                                 QStringLiteral("DELETE FROM signage_routes WHERE program_id = ? "
                                                "AND machine_id = ? AND destination = ?"),
                                 "clear a program's route");
            for (const auto& destination : gone) {
                exec(clear,
                     {static_cast<qint64>(program_id), sql_text(machine_id), sql_text(destination)},
                     "clear a program's route");
            }
        }
    }
    auto set = prepare(db_,
                       QStringLiteral("INSERT INTO signage_routes (program_id, machine_id, "
                                      "destination, output_id) VALUES (?, ?, ?, ?) "
                                      "ON CONFLICT(program_id, machine_id, destination) DO UPDATE "
                                      "SET output_id = excluded.output_id "
                                      "WHERE output_id IS NOT excluded.output_id"),
                       "set a program's route");
    for (const auto& [destination, output] : routes) {
        exec(set,
             {static_cast<qint64>(program_id), sql_text(machine_id), sql_text(destination),
              outputs.find(output)->second},
             "set a program's route");
    }
    tx.commit();
}

std::map<std::string, nlohmann::json> SignageRepository::load_destinations(std::int64_t program_id,
                                                                           std::string_view machine_id)
{
    const auto routes = load_routes(program_id, machine_id);
    std::map<std::string, nlohmann::json> out;
    for (auto record : load_machine_destinations(machine_id)) {
        const auto route = routes.find(json::str_or(record, "id"));
        if (route == routes.end()) {
            continue;  // left dark by this program
        }
        record["output"] = route->second;
        auto& list = out[route->second];
        if (!list.is_array()) {
            list = nlohmann::json::array();
        }
        list.push_back(std::move(record));
    }
    return out;
}

std::map<std::string, nlohmann::json> SignageRepository::load_sources(std::int64_t program_id,
                                                                      std::string_view machine_id)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT source, data FROM signage_sources WHERE program_id = ? AND machine_id = ?"),
                  {static_cast<qint64>(program_id), sql_text(machine_id)}, "load a machine's sources");
    std::map<std::string, nlohmann::json> out;
    while (q.next()) {
        // A row of no shape (another build's, come by sync) sets nothing.
        const auto data = parse_json_text(q.value(1).toString(), nlohmann::json());
        auto source = json::str_or(data, "source");
        auto shows = json::object_or_empty(data, "shows");
        if (!shows.empty() && q.value(0).toString().toStdString() == crypto::sha256_hex(source)) {
            out.emplace(std::move(source), std::move(shows));
        }
    }
    return out;
}

void SignageRepository::set_source(std::int64_t program_id, std::string_view machine_id,
                                   std::string_view source, const nlohmann::json& data)
{
    const auto key = crypto::sha256_hex(source);
    if (!data.is_object()) {
        exec(db_,
             QStringLiteral("DELETE FROM signage_sources WHERE program_id = ? AND machine_id = ? AND source = ?"),
             {static_cast<qint64>(program_id), sql_text(machine_id), sql_text(key)},
             "clear a machine's source");
        return;
    }
    exec(db_,
         QStringLiteral("INSERT INTO signage_sources (program_id, machine_id, source, data) VALUES (?, ?, ?, ?) "
                        "ON CONFLICT(program_id, machine_id, source) DO UPDATE SET data = excluded.data "
                        "WHERE data IS NOT excluded.data"),
         {static_cast<qint64>(program_id), sql_text(machine_id), sql_text(key),
          json_to_qstring(nlohmann::json{{"source", source}, {"shows", data}})},
         "set a machine's source");
}

}  // namespace seventhslide::db
