#include "signage_machine_rows.hpp"

#include "utf8_text.hpp"

#include <seventhslide/json/read.hpp>
#include <seventhslide/update/releases.hpp>
#include <seventhslide/util/find.hpp>
#include <seventhslide/version.hpp>

#include <QString>

#include <algorithm>
#include <set>

namespace seventhslide::app {
namespace {

[[nodiscard]] QVariant hours_map(const std::optional<update::UpdateHours>& hours)
{
    if (!hours) {
        return {};
    }
    return QVariantMap{{QStringLiteral("from"), q(update::clock_text(hours->from))},
                       {QStringLiteral("to"), q(update::clock_text(hours->to))}};
}

/// SeventhSlide ``app`` beside the one this computer runs.
[[nodiscard]] QString beside_ours(const std::string& app)
{
    const auto theirs = update::parse_version(app);
    const auto ours = update::parse_version(version_string());
    if (!theirs || !ours) {
        return {};
    }
    return *theirs < *ours   ? QStringLiteral("older")
           : *theirs > *ours ? QStringLiteral("newer")
                             : QStringLiteral("same");
}

/// The machines known: their ids.
[[nodiscard]] std::set<std::string> known_machines(const SignageMachineSources& s)
{
    std::set<std::string> ids;
    for (const auto& [id, row] : s.recorded) {
        ids.insert(id);
    }
    for (const auto& [id, heard] : s.heard) {
        ids.insert(id);
    }
    if (s.members) {
        for (const auto& [id, m] : s.members->members) {
            if (!sync::holds_library(m.role)) {
                ids.insert(id);
            }
        }
        // One removed from the list is gone, wherever its row is let go.
        std::erase_if(ids, [&](const std::string& id) {
            const auto* m = s.members->find(id);
            return m != nullptr && m->removed;
        });
    }
    return ids;
}

/// What ``sent`` was, as the page has it; ``program`` is what it plays, null
/// for none here.
[[nodiscard]] QVariantMap sent_map(const SignageMachineSources& s, const signage::Send& sent,
                                   const db::SignageProgramRow* program)
{
    const auto* from = s.members ? s.members->find(sent.sender) : nullptr;
    return {{QStringLiteral("stop"), sent.stop()},
            {QStringLiteral("programId"), static_cast<qint64>(program != nullptr ? program->id : 0)},
            {QStringLiteral("name"), program != nullptr ? q(program->name) : QString()},
            {QStringLiteral("fromName"), q(from != nullptr && !from->name.empty() ? from->name : sent.sender)},
            {QStringLiteral("sentAt"), q(sent.sent_at)},
            {QStringLiteral("mine"), !s.me.empty() && sent.sender == s.me},
            {QStringLiteral("gone"), !sent.stop() && program == nullptr}};
}

/// Whether a machine plays ``sent``, as its ``status`` says.
[[nodiscard]] bool delivered(const nlohmann::json& status, const signage::Send& sent)
{
    const auto* said = json::find(status, "playing");
    if (said == nullptr || !said->is_object()) {
        return sent.stop();
    }
    return !sent.stop()
           && (json::str_or(*said, "send") == sent.uid || json::str_or(*said, "edition") == sent.edition);
}

[[nodiscard]] SignageMachineRow make_row(const SignageMachineSources& s, const std::string& id)
{
    const auto recorded_it = s.recorded.find(id);
    const auto* recorded = recorded_it != s.recorded.end() ? &recorded_it->second : nullptr;
    const auto heard_it = s.heard.find(id);
    const bool is_heard = heard_it != s.heard.end();
    const auto heard = is_heard ? heard_it->second : MachineHeard{};
    const auto* member = s.members ? s.members->find(id) : nullptr;

    SignageMachineRow row;
    row.machine = id;
    row.name = member != nullptr ? member->name : std::string();
    if (row.name.empty() && recorded != nullptr) {
        row.name = recorded->name;
    }
    if (row.name.empty()) {
        row.name = id;
    }
    // Of one that speaks another protocol nothing is known now: what it has
    // stays as it was last recorded.
    if (is_heard && !heard.other_protocol) {
        row.hardware = model::SignageMachine::from_status(id, heard.status, {}).hardware;
    } else if (recorded != nullptr) {
        row.hardware = recorded->hardware;
    }

    QVariant sent;
    QVariant up_to_date;
    if (const auto it = s.sent.find(id); it != s.sent.end()) {
        const auto& send = it->second;
        const auto* program =
            send.stop() ? nullptr : util::find_by(s.programs, send.program, &db::SignageProgramRow::uid);
        row.sent = send;
        sent = sent_map(s, send, program);
        if (program != nullptr) {
            row.program = program->id;
            if (const auto same = s.up_to_date ? s.up_to_date(id, send.edition) : std::nullopt) {
                up_to_date = *same;
            }
        }
    }

    const auto app = json::str_or(heard.status, "app");
    const auto settings = machine_update_settings(heard.status);
    row.shown = {
        {QStringLiteral("machine"), q(id)},
        {QStringLiteral("name"), q(row.name)},
        {QStringLiteral("found"), heard.connected},
        {QStringLiteral("heardThrough"), q(heard.through)},
        {QStringLiteral("heardAt"), q(heard.at)},
        {QStringLiteral("reportedAt"), recorded != nullptr ? q(recorded->reported_at) : QString()},
        {QStringLiteral("otherProtocol"), heard.other_protocol},
        {QStringLiteral("app"), q(app)},
        {QStringLiteral("versions"), beside_ours(app)},
        {QStringLiteral("update"), machine_update_map(heard.status)},
        {QStringLiteral("updateAutomatic"), settings.automatic},
        {QStringLiteral("updateHours"), hours_map(settings.hours)},
        {QStringLiteral("sent"), sent},
        {QStringLiteral("upToDate"), up_to_date},
        {QStringLiteral("fetching"), json::object_or_empty(heard.status, "fetching").contains("parts")},
        {QStringLiteral("delivered"), is_heard && row.sent && delivered(heard.status, *row.sent)},
        {QStringLiteral("problem"), q(json::str_or(heard.status, "problem"))},
    };
    return row;
}

}  // namespace

QVariantMap machine_update_map(const nlohmann::json& status)
{
    const auto* said = json::find(status, "update");
    if (said == nullptr || !said->is_object()) {
        return {};
    }
    QVariantMap out;
    for (const auto* key : {"state", "version", "why", "from", "channel", "checked", "trouble"}) {
        out.insert(QString::fromLatin1(key), q(json::str_or(*said, key)));
    }
    out.insert(QStringLiteral("checking"), json::bool_or(*said, "checking", false));
    return out;
}

update::UpdateSettings machine_update_settings(const nlohmann::json& status)
{
    const auto* said = json::find(status, "update_settings");
    return said != nullptr ? update::UpdateSettings::from_json(*said).value_or(update::UpdateSettings{})
                           : update::UpdateSettings{};
}

std::vector<SignageMachineRow> signage_machine_rows(const SignageMachineSources& sources)
{
    std::vector<SignageMachineRow> out;
    for (const auto& id : known_machines(sources)) {
        out.push_back(make_row(sources, id));
    }
    std::ranges::stable_sort(out, [](const SignageMachineRow& a, const SignageMachineRow& b) {
        return q(a.name).localeAwareCompare(q(b.name)) < 0;
    });
    return out;
}

}  // namespace seventhslide::app
