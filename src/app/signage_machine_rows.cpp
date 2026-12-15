#include "signage_machine_rows.hpp"

#include <seventhslide/json/read.hpp>
#include <seventhslide/update/releases.hpp>
#include <seventhslide/version.hpp>

#include <QString>
#include <QStringList>
#include <QVariantList>

#include <algorithm>
#include <set>
#include <utility>

namespace seventhslide::app {
namespace {

[[nodiscard]] QString q(const std::string& s)
{
    return QString::fromStdString(s);
}

[[nodiscard]] QVariantList devices(const std::vector<model::MachineHardware::Device>& list)
{
    QVariantList out;
    for (const auto& d : list) {
        out.push_back(QVariantMap{{QStringLiteral("id"), q(d.id)}, {QStringLiteral("label"), q(d.label)}});
    }
    return out;
}

[[nodiscard]] QVariantMap hardware_map(const model::MachineHardware& h)
{
    QVariantList displays;
    for (const auto& d : h.displays) {
        displays.push_back(QVariantMap{{QStringLiteral("key"), q(d.key)}, {QStringLiteral("label"), q(d.label)}});
    }
    QStringList ndi;
    for (const auto& name : h.ndi) {
        ndi << q(name);
    }
    return {{QStringLiteral("displays"), displays},
            {QStringLiteral("sound"), devices(h.sound)},
            {QStringLiteral("capture"), devices(h.capture)},
            {QStringLiteral("decklink"), devices(h.decklink)},
            {QStringLiteral("ndi"), ndi}};
}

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

/// A row as it is put together.
class RowMaker {
public:
    RowMaker(const SignageMachineSources& sources, const std::string& id) : s_(sources)
    {
        if (const auto it = s_.recorded.find(id); it != s_.recorded.end()) {
            recorded_ = &it->second;
        }
        if (const auto it = s_.heard.find(id); it != s_.heard.end()) {
            heard_ = &it->second;
        }
        member_ = s_.members ? s_.members->find(id) : nullptr;
        row_.machine = id;
    }

    [[nodiscard]] SignageMachineRow make() &&
    {
        put("machine", q(row_.machine));
        add_name();
        add_reached();
        add_hardware();
        add_updates();
        add_sent();
        add_playing();
        row_.shown = std::move(shown_);
        return std::move(row_);
    }

private:
    void put(const char* key, QVariant value) { shown_.insert(QString::fromLatin1(key), std::move(value)); }

    /// It is heard, in this computer's own protocol: what it says is known.
    [[nodiscard]] bool said() const { return heard_ != nullptr && !heard_->other_protocol; }

    void add_name()
    {
        row_.name = member_ != nullptr ? member_->name : std::string();
        if (row_.name.empty() && recorded_ != nullptr) {
            row_.name = recorded_->name;
        }
        if (row_.name.empty()) {
            row_.name = row_.machine;
        }
        put("name", q(row_.name));
    }

    void add_reached()
    {
        put("found", heard_ != nullptr && heard_->connected);
        put("heardThrough", heard_ != nullptr ? q(heard_->through) : QString());
        put("heardAt", heard_ != nullptr ? q(heard_->at) : QString());
        put("onList", member_ != nullptr);
        put("reportedAt", recorded_ != nullptr ? q(recorded_->reported_at) : QString());
        put("otherProtocol", heard_ != nullptr && heard_->other_protocol);
    }

    void add_hardware()
    {
        // Of one that speaks another protocol nothing is known now: what it
        // has stays as it was last recorded.
        if (said()) {
            row_.hardware = model::SignageMachine::from_status(row_.machine, heard_->status, {}).hardware;
        } else if (recorded_ != nullptr) {
            row_.hardware = recorded_->hardware;
        }
        put("hardware", hardware_map(row_.hardware));
        QStringList cannot;
        if (said()) {
            for (const auto& c : json::strings_or_empty(heard_->status, "cannot")) {
                cannot << q(c);
            }
        }
        put("cannot", cannot);
    }

    void add_updates()
    {
        const auto app = heard_ != nullptr ? json::str_or(heard_->status, "app") : std::string();
        put("app", q(app));
        put("versions", beside_ours(app));
        put("update", heard_ != nullptr ? machine_update_map(heard_->status) : QVariantMap());
        const auto settings =
            heard_ != nullptr ? machine_update_settings(heard_->status) : update::UpdateSettings{};
        put("updateAutomatic", settings.automatic);
        put("updateHours", hours_map(settings.hours));
    }

    [[nodiscard]] const db::SignageProgramRow* program(const std::string& uid) const
    {
        const auto it = std::ranges::find(s_.programs, uid, &db::SignageProgramRow::uid);
        return it != s_.programs.end() ? &*it : nullptr;
    }

    /// What the library last sent it.
    void add_sent()
    {
        QVariant sent;
        QVariant up_to_date;
        if (const auto it = s_.sent.find(row_.machine); it != s_.sent.end()) {
            const auto& send = it->second;
            const auto* of = send.stop() ? nullptr : program(send.program);
            const auto* from = s_.members ? s_.members->find(send.sender) : nullptr;
            row_.sent = send;
            row_.program = of != nullptr ? of->id : 0;
            sent = QVariantMap{{QStringLiteral("send"), q(send.uid)},
                               {QStringLiteral("stop"), send.stop()},
                               {QStringLiteral("programId"), static_cast<qint64>(row_.program)},
                               {QStringLiteral("program"), q(send.program)},
                               {QStringLiteral("edition"), q(send.edition)},
                               {QStringLiteral("name"), of != nullptr ? q(of->name) : QString()},
                               {QStringLiteral("fromName"),
                                q(from != nullptr && !from->name.empty() ? from->name : send.sender)},
                               {QStringLiteral("sentAt"), q(send.sent_at)},
                               {QStringLiteral("mine"), !s_.me.empty() && send.sender == s_.me},
                               {QStringLiteral("gone"), !send.stop() && of == nullptr}};
            if (of != nullptr && s_.up_to_date) {
                if (const auto same = s_.up_to_date(row_.machine, send.edition)) {
                    up_to_date = *same;
                }
            }
        }
        put("sent", sent);
        put("upToDate", up_to_date);
    }

    /// What it plays, as it said.
    void add_playing()
    {
        QVariant playing;
        QVariant fetching;
        bool delivered = false;
        if (heard_ != nullptr) {
            const auto& status = heard_->status;
            if (const auto* said = json::find(status, "playing"); said != nullptr && said->is_object()) {
                const auto uid = json::str_or(*said, "program");
                const auto* of = program(uid);
                const auto send = json::str_or(*said, "send");
                const auto edition = json::str_or(*said, "edition");
                playing = QVariantMap{{QStringLiteral("programId"), of != nullptr ? qint64{of->id} : qint64{0}},
                                      {QStringLiteral("program"), q(uid)},
                                      {QStringLiteral("edition"), q(edition)},
                                      {QStringLiteral("name"), q(json::str_or(*said, "name"))},
                                      {QStringLiteral("fromName"), q(json::str_or(*said, "from_name"))},
                                      {QStringLiteral("receivedAt"), q(json::str_or(*said, "received_at"))},
                                      {QStringLiteral("send"), q(send)}};
                delivered = row_.sent && !row_.sent->stop()
                            && (send == row_.sent->uid || edition == row_.sent->edition);
            } else {
                delivered = row_.sent && row_.sent->stop();
            }
            if (const auto f = json::object_or_empty(status, "fetching"); f.contains("parts")) {
                fetching = QVariantMap{{QStringLiteral("parts"), json::int_or(f, "parts", 0)},
                                       {QStringLiteral("files"), json::int_or(f, "files", 0)}};
            }
        }
        put("playing", playing);
        put("fetching", fetching);
        put("delivered", delivered);
        put("problem", heard_ != nullptr ? q(json::str_or(heard_->status, "problem")) : QString());
    }

    const SignageMachineSources& s_;
    const model::SignageMachine* recorded_ = nullptr;
    const MachineHeard* heard_ = nullptr;
    const sync::Member* member_ = nullptr;
    SignageMachineRow row_;
    QVariantMap shown_;
};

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
        out.push_back(RowMaker(sources, id).make());
    }
    std::ranges::stable_sort(out, [](const SignageMachineRow& a, const SignageMachineRow& b) {
        return q(a.name).localeAwareCompare(q(b.name)) < 0;
    });
    return out;
}

}  // namespace seventhslide::app
