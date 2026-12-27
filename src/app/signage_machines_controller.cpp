#include "signage_machines_controller.hpp"

#include "entry_error.hpp"
#include "open_library.hpp"
#include "refusals.hpp"
#include "utf8_text.hpp"

#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/json/read.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/render/destination.hpp>
#include <seventhslide/signage/send.hpp>
#include <seventhslide/util/find.hpp>

#include <QLoggingCategory>
#include <QPointer>

#include <algorithm>
#include <exception>
#include <set>
#include <utility>

namespace seventhslide::app {
namespace {

Q_LOGGING_CATEGORY(lc_signage_machines, "seventhslide.signage")

using nlohmann::json;

/// How long settings just told a machine stand for what it has, until it
/// says so itself.
constexpr int k_told_ms = 10 * 1000;

}  // namespace

SignageMachinesController::SignageMachinesController(OpenLibrary& library, QObject* parent)
    : QObject(parent)
    , library_(library)
    , maker_(library,
             [this](const std::string& uid) {
                 return network_.pieces ? network_.pieces(uid) : std::filesystem::path();
             })
    , comparer_(maker_)
    , destinations_(library,
                    {.hardware = [this](const std::string& id) { return hardware_of(id); },
                     .name = [this](const std::string& id) { return name_of(id); },
                     .why_not_change = [this] { return why_not_change(); },
                     .kept = [this] { library_changed(); }},
                    this)
{
    connect(&comparer_, &EditionComparer::compared, this, &SignageMachinesController::refresh);
    connect(&destinations_, &MachineDestinations::errorOccurred, this, &SignageMachinesController::errorOccurred);
}

bool SignageMachinesController::editable() const
{
    return why_not_change().isEmpty();
}

QString SignageMachinesController::why_not_change() const
{
    if (library_.database() == nullptr) {
        return refusal::no_library();
    }
    if (library_.read_only()) {
        return tr("This library is view only on this computer, so its signage machines cannot be set "
                  "up here.");
    }
    return {};
}

void SignageMachinesController::set_network(Network network)
{
    network_ = std::move(network);
    refresh();
}

void SignageMachinesController::refresh()
try {
    std::vector<SignageMachineRow> rows;
    if (auto* db = library_.database()) {
        db::SignageRepository repo(*db);
        auto sources = read_sources(repo, db::library_uid(*db));
        forget_removed(repo, sources);
        sources.up_to_date = [this](const std::string& machine, const std::string& edition) {
            return comparer_.up_to_date(machine, edition);
        };
        rows = signage_machine_rows(sources);
        std::erase_if(told_settings_, [&](const auto& told) {
            const auto heard = sources.heard.find(told.first);
            return told.second.until.hasExpired()
                   || (heard != sources.heard.end()
                       && machine_update_settings(heard->second.status) == told.second.settings);
        });
    }
    rows_ = std::move(rows);
    QVariantList next;
    std::map<std::string, EditionComparer::Sent> sent;
    for (const auto& row : rows_) {
        next.push_back(row.shown);
        if (row.program != 0 && row.sent) {
            sent.emplace(row.machine, EditionComparer::Sent{row.program, row.sent->edition});
        }
    }
    comparer_.set_sent(std::move(sent));
    const bool editable_now = editable();
    if (next != all_ || editable_now != notified_editable_) {
        all_ = std::move(next);
        notified_editable_ = editable_now;
        emit machinesChanged();
    }
    // What a machine has may have changed, or its destinations come by sync.
    destinations_.refresh();
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
}

SignageMachineSources SignageMachinesController::read_sources(db::SignageRepository& repo, const std::string& uid)
{
    SignageMachineSources out;
    out.me = network_.me ? network_.me(uid) : std::string();
    out.members = network_.members ? network_.members(uid) : std::nullopt;
    if (network_.found) {
        out.heard = network_.found(uid);
    }
    for (auto& row : repo.list_machines()) {
        out.recorded.emplace(row.machine_id, std::move(row));
    }
    out.programs = repo.list_programs();
    // Unsealed once: each is of a signature to verify, and this runs whenever
    // a machine says anything.
    std::map<std::string, Unsealed> unsealed;
    for (const auto& [machine, row] : repo.newest_sends()) {
        auto it = unsealed_.find(row.uid);
        if (it == unsealed_.end() || it->second.sealed != row.send) {
            it = unsealed_.insert_or_assign(row.uid, unseal(row)).first;
        }
        if (it->second.send && it->second.send->machine == machine) {
            out.sent.emplace(machine, *it->second.send);
        }
        unsealed.emplace(row.uid, it->second);
    }
    unsealed_ = std::move(unsealed);
    return out;
}

SignageMachinesController::Unsealed SignageMachinesController::unseal(const db::SignageSendRow& row)
{
    try {
        return {row.send, signage::unseal_send(row.send).send};
    } catch (const std::exception& ex) {
        qCWarning(lc_signage_machines).noquote() << "A Send in the library could not be read:" << ex.what();
        return {row.send, std::nullopt};
    }
}

void SignageMachinesController::forget_removed(db::SignageRepository& repo, const SignageMachineSources& sources)
{
    if (!sources.members || !editable()) {
        return;
    }
    for (const auto& machine : repo.machines_with_rows()) {
        const auto* m = sources.members->find(machine);
        if (m != nullptr && m->removed) {
            repo.forget_machine(machine);
        }
    }
}

const SignageMachineRow* SignageMachinesController::row_of(const std::string& machine) const
{
    return util::find_by(rows_, machine, &SignageMachineRow::machine);
}

QString SignageMachinesController::name_of(const std::string& machine) const
{
    const auto* row = row_of(machine);
    return q(row != nullptr ? row->name : machine);
}

model::MachineHardware SignageMachinesController::hardware_of(const std::string& machine) const
{
    // As listed: what it said last, found or recorded.
    const auto* row = row_of(machine);
    return row != nullptr ? row->hardware : model::MachineHardware{};
}

QVariantMap SignageMachinesController::sendPlan(qint64 program_id, const QString& machine)
try {
    auto* db = library_.database();
    if (db == nullptr) {
        return {};
    }
    const auto m = machine.toStdString();
    db::SignageRepository repo(*db);
    const auto outputs = repo.load_outputs(program_id);
    const auto list = machine_destination_list(*db, machine);
    const auto& destinations = list.all();
    const auto titles = list.titles();
    auto routes = repo.load_routes(program_id, m);
    // A route to a destination the machine doesn't have shows nothing there.
    std::erase_if(routes, [&](const auto& route) {
        return std::ranges::none_of(destinations, [&](const auto& d) { return d.id.toStdString() == route.first; });
    });
    // Sent to none of these yet: each destination with a picture takes the
    // output in its place among them, in order, until either runs out; a sound
    // device plays the first output's sound.
    if (routes.empty() && !outputs.empty()) {
        std::size_t next = 0;
        for (const auto& d : destinations) {
            if (!render::destination_kind_info(d.kind).picture) {
                routes.emplace(d.id.toStdString(), outputs.front().id);
            } else if (next < outputs.size()) {
                routes.emplace(d.id.toStdString(), outputs[next++].id);
            }
        }
    }
    QVariantList output_list;
    for (const auto& oc : outputs) {
        output_list.push_back(QVariantMap{{QStringLiteral("id"), q(oc.id)}, {QStringLiteral("name"), q(oc.name)}});
    }
    QVariantList destination_list;
    for (qsizetype i = 0; i < destinations.size(); ++i) {
        const auto& d = destinations[i];
        const auto route = routes.find(d.id.toStdString());
        destination_list.push_back(
            QVariantMap{{QStringLiteral("id"), d.id},
                        {QStringLiteral("type"), render::destination_kind_name(d.kind)},
                        {QStringLiteral("name"), titles[i]},
                        {QStringLiteral("output"), route != routes.end() ? q(route->second) : QString()}});
    }
    // The live sources the machine needs a device of its own for; an NDI
    // source or a stream shows itself there.
    QVariantList source_list;
    for (const auto& v : sources(program_id, machine)) {
        const auto kind = v.toMap().value(QStringLiteral("kind")).toString().toStdString();
        if (kind != model::k_live_kind_ndi && kind != model::k_live_kind_stream) {
            source_list.push_back(v);
        }
    }
    return {{QStringLiteral("outputs"), output_list},
            {QStringLiteral("destinations"), destination_list},
            {QStringLiteral("sources"), source_list},
            {QStringLiteral("sourceChoices"), source_choices(machine)}};
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return {};
}

QVariantList SignageMachinesController::sources(qint64 program_id, const QString& machine)
try {
    QVariantList out;
    auto* db = library_.database();
    if (db == nullptr) {
        return out;
    }
    db::SignageRepository repo(*db);
    const auto mapped = repo.load_sources(program_id, machine.toStdString());
    std::set<std::string> seen;
    for (const auto& entry : repo.list_entries(program_id)) {
        if (entry.item_type != model::k_item_type_live) {
            continue;
        }
        const auto source = model::live_source_from_item_data(entry.data);
        const auto key = model::live_source_key(source);
        if (source.empty() || !seen.insert(key).second) {
            continue;
        }
        QVariant shown;
        if (const auto it = mapped.find(key); it != mapped.end()) {
            const auto there = model::live_source_from_item_data(it->second);
            shown = QVariantMap{{QStringLiteral("kind"), q(there.kind)}, {QStringLiteral("name"), q(there.name)}};
        }
        out.push_back(QVariantMap{{QStringLiteral("key"), q(key)},
                                  {QStringLiteral("kind"), q(source.kind)},
                                  {QStringLiteral("name"), q(source.name)},
                                  {QStringLiteral("mapped"), shown}});
    }
    return out;
} catch (const std::exception& ex) {
    emit errorOccurred(report_entry_error(__func__, ex));
    return {};
}

QVariantList SignageMachinesController::source_choices(const QString& machine) const
{
    QVariantList out;
    const auto hardware = hardware_of(machine.toStdString());
    const auto add = [&](std::string_view kind, const std::string& name, const std::string& label) {
        out.push_back(QVariantMap{{QStringLiteral("kind"), QString::fromUtf8(kind)},
                                  {QStringLiteral("name"), q(name)},
                                  {QStringLiteral("label"), q(label)}});
    };
    for (const auto& d : hardware.capture) {
        add(model::k_live_kind_device, d.id, d.label);
    }
    for (const auto& d : hardware.decklink) {
        add(model::k_live_kind_decklink, d.id, d.label);
    }
    for (const auto& name : hardware.ndi) {
        add(model::k_live_kind_ndi, name, name);
    }
    return out;
}

QString SignageMachinesController::source_pick(const QVariantList& named, const QVariantList& choices,
                                               const QString& key, const QString& kind, const QString& name,
                                               nlohmann::json& data) const
{
    // A source the program's entries name.
    if (std::ranges::none_of(named, [&](const QVariant& v) { return v.toMap().value(QStringLiteral("key")) == key; })) {
        return tr("The program shows no such source.");
    }
    if (kind.isEmpty()) {
        data = nullptr;
        return {};
    }
    const model::LiveSource there{kind.toStdString(), name.toStdString(), {}};
    if (there.empty()) {
        return tr("Pick what the machine shows for it.");
    }
    // A device of the machine's own, as it said it has; an NDI source or a
    // stream may be anywhere on its network.
    if (there.kind != model::k_live_kind_ndi && there.kind != model::k_live_kind_stream
        && std::ranges::none_of(choices, [&](const QVariant& v) {
               const auto c = v.toMap();
               return c.value(QStringLiteral("kind")) == kind && c.value(QStringLiteral("name")) == name;
           })) {
        return tr("The machine has no such source.");
    }
    data = model::live_item_data(there);
    return {};
}

QString SignageMachinesController::why_not_send() const
{
    if (!network_.send) {
        return tr("Sync is off on this computer, so it cannot send to a signage machine.");
    }
    if (library_.read_only()) {
        return tr("Only a computer that edits the library sends its programs to signage machines.");
    }
    if (library_.database() == nullptr) {
        return refusal::no_library();
    }
    return {};
}

QString SignageMachinesController::send(qint64 program_id, const QString& machine, const QVariantMap& routes,
                                        const QVariantMap& live)
try {
    if (const auto why = why_not_send(); !why.isEmpty()) {
        return why;
    }
    const auto m = machine.toStdString();
    // What it is sent with is what this program shows on the machine from
    // now on: kept for the next Send and automatic sending, from any computer.
    std::map<std::string, std::string> kept;
    for (auto it = routes.cbegin(); it != routes.cend(); ++it) {
        if (const auto output = it.value().toString(); !output.isEmpty()) {
            kept.emplace(it.key().toStdString(), output.toStdString());
        }
    }
    const auto known = db::SignageRepository(*library_.database()).load_machine_destinations(m);
    for (const auto& [destination, output] : kept) {
        if (std::ranges::none_of(known, [&](const json& r) {
                return seventhslide::json::str_or(r, "id") == destination;
            })) {
            return tr("That destination is no longer the machine's.");
        }
    }
    if (kept.empty()) {
        return tr("Pick the output each of the machine's destinations shows.");
    }
    // Every pick checked before anything is kept.
    const auto named = sources(program_id, machine);
    const auto choices = source_choices(machine);
    std::map<std::string, nlohmann::json> picks;
    for (auto it = live.cbegin(); it != live.cend(); ++it) {
        const auto pick = it.value().toMap();
        nlohmann::json data;
        if (auto why = source_pick(named, choices, it.key(), pick.value(QStringLiteral("kind")).toString(),
                                   pick.value(QStringLiteral("name")).toString(), data);
            !why.isEmpty()) {
            return why;
        }
        picks.emplace(it.key().toStdString(), std::move(data));
    }
    {
        db::SignageRepository repo(*library_.database());
        db::Transaction tx(*library_.database());
        repo.set_routes(program_id, m, kept);
        for (const auto& [key, data] : picks) {
            repo.set_source(program_id, m, key, data);
        }
        tx.commit();
    }
    library_changed();
    send_now(program_id, machine);
    return {};
} catch (const std::invalid_argument&) {
    return tr("The program no longer has that output.");
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

void SignageMachinesController::send_now(qint64 program_id, const QString& machine)
{
    const auto id = machine.toStdString();
    const auto uid = db::library_uid(*library_.database());
    maker_.make(program_id, id,
                [this, uid, id](std::shared_ptr<const signage::Edition> edition, const QString& why) {
                    if (!why.isEmpty()) {
                        emit errorOccurred(tr("The program could not be sent: %1").arg(why));
                        return;
                    }
                    try {
                        send_made(uid, id, std::move(edition));
                    } catch (const std::exception& ex) {
                        emit errorOccurred(report_entry_error("send", ex));
                    }
                });
}

void SignageMachinesController::send_made(const std::string& uid, const std::string& machine,
                                          std::shared_ptr<const signage::Edition> edition)
{
    // Sync went off, or another library opened, meanwhile.
    auto* now = library_.database();
    if (!network_.send || now == nullptr || db::library_uid(*now) != uid) {
        return;
    }
    const auto missing = edition->missing.size();
    const auto program = edition->index.program;
    network_.send(uid, machine, program, std::move(edition), sent());
    if (missing > 0) {
        emit errorOccurred(tr("%n file(s) the program uses are not on this computer yet: the machine passes "
                              "over what uses them until they are sent with it.",
                              nullptr, static_cast<int>(missing)));
    }
}

std::function<void(std::string)> SignageMachinesController::sent()
{
    return [self = QPointer(this)](const std::string& refused) {
        if (!self) {
            return;
        }
        if (!refused.empty()) {
            emit self->errorOccurred(QString::fromStdString(refused));
        }
        self->refresh();
    };
}

QString SignageMachinesController::stop(const QString& machine)
try {
    if (const auto why = why_not_send(); !why.isEmpty()) {
        return why;
    }
    network_.send(db::library_uid(*library_.database()), machine.toStdString(), {}, nullptr, sent());
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

void SignageMachinesController::stop_deleted(const QString& uid)
{
    if (!why_not_send().isEmpty()) {
        return;
    }
    std::vector<QString> sent_it;
    for (const auto& row : rows_) {
        if (row.sent && !row.sent->stop() && q(row.sent->program) == uid) {
            sent_it.push_back(q(row.machine));
        }
    }
    for (const auto& machine : sent_it) {
        if (const auto why = stop(machine); !why.isEmpty()) {
            emit errorOccurred(why);
        }
    }
}

QString SignageMachinesController::rename(const QString& machine, const QString& name)
try {
    if (const auto why = why_not_tell(); !why.isEmpty()) {
        return why;
    }
    const auto trimmed = name.trimmed().toStdString();
    if (trimmed.empty()) {
        return tr("Give the machine a name.");
    }
    if (!sync::is_computer_name(trimmed)) {
        return tr("A machine's name is at most %n character(s), with no line breaks or invisible characters.",
                  nullptr, static_cast<int>(sync::k_longest_computer_name));
    }
    return q(network_.rename(db::library_uid(*library_.database()), machine.toStdString(), trimmed));
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString SignageMachinesController::updateNow(const QString& machine)
try {
    if (const auto why = why_not_tell(); !why.isEmpty()) {
        return why;
    }
    const auto uid = db::library_uid(*library_.database());
    const auto id = machine.toStdString();
    const auto version = machine_update_map(status_of(uid, id)).value(QStringLiteral("version")).toString();
    return q(network_.update_now(uid, id, version.toStdString()));
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString SignageMachinesController::checkNow(const QString& machine)
try {
    if (const auto why = why_not_tell(); !why.isEmpty()) {
        return why;
    }
    return q(network_.check_updates(db::library_uid(*library_.database()), machine.toStdString()));
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString SignageMachinesController::setUpdateAutomatic(const QString& machine, bool on)
try {
    return set_updates(machine, [on](update::UpdateSettings& settings) { settings.automatic = on; });
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString SignageMachinesController::setUpdateHours(const QString& machine, const QString& from, const QString& to)
try {
    std::optional<update::UpdateHours> hours;
    if (!from.isEmpty() || !to.isEmpty()) {
        hours = update::UpdateHours::from_json({{"from", from.toStdString()}, {"to", to.toStdString()}});
        if (!hours) {
            return tr("Updates need a time to begin and another to end.");
        }
    }
    return set_updates(machine, [&hours](update::UpdateSettings& settings) { settings.hours = hours; });
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString SignageMachinesController::setUpdateChannel(const QString& machine, bool beta)
try {
    return set_updates(machine, [beta](update::UpdateSettings& settings) {
        settings.channel = beta ? update::Channel::beta : update::Channel::stable;
    });
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString SignageMachinesController::set_updates(const QString& machine,
                                               const std::function<void(update::UpdateSettings&)>& change)
{
    if (const auto why = why_not_tell(); !why.isEmpty()) {
        return why;
    }
    const auto uid = db::library_uid(*library_.database());
    const auto id = machine.toStdString();
    // Two changed at once are both of it, before it said it has the first.
    const auto told = told_settings_.find(id);
    auto settings = told != told_settings_.end() && !told->second.until.hasExpired()
                        ? told->second.settings
                        : machine_update_settings(status_of(uid, id));
    change(settings);
    auto why = q(network_.set_update_settings(uid, id, settings));
    if (why.isEmpty()) {
        told_settings_.insert_or_assign(id, ToldSettings{settings, QDeadlineTimer(k_told_ms)});
    }
    return why;
}

QString SignageMachinesController::why_not_tell() const
{
    if (!network_.update_now) {
        return tr("Sync is off on this computer, so it cannot reach a signage machine.");
    }
    return why_not_change();
}

json SignageMachinesController::status_of(const std::string& uid, const std::string& machine) const
{
    if (network_.found) {
        const auto found = network_.found(uid);
        if (const auto it = found.find(machine); it != found.end()) {
            return it->second.status;
        }
    }
    return json::object();
}

void SignageMachinesController::library_changed()
{
    comparer_.library_changed();
}

}  // namespace seventhslide::app
