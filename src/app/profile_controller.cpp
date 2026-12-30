#include "profile_controller.hpp"

#include "entry_error.hpp"
#include "refusals.hpp"
#include "qml_ids.hpp"

#include <QString>
#include <QVariantMap>

#include <exception>

namespace seventhslide::app {

ProfileController::ProfileController(OpenLibrary& library, QObject* parent)
    : QObject(parent)
    , library_(library)
{
}

QVariantList ProfileController::styleProfiles() const
{
    QVariantList out;
    auto* repo = library_.profile_repository();
    if (repo == nullptr) {
        return out;
    }
    const auto active = activeProfileId();
    for (const auto& profile : repo->list_summaries()) {
        QVariantMap row;
        const auto id = qml_id(profile.id);
        row.insert(QStringLiteral("id"), id);
        row.insert(QStringLiteral("name"), QString::fromStdString(profile.name));
        row.insert(QStringLiteral("active"), id == active);
        out.push_back(row);
    }
    return out;
}

qint64 ProfileController::activeProfileId() const
{
    auto* service = library_.profile_service();
    if (service == nullptr) {
        return -1;
    }
    return qml_id(service->active_profile_id());
}

QString ProfileController::activeProfileName() const
{
    const auto active = activeProfileId();
    if (active < 0) {
        return {};
    }
    const auto profile = library_.profile_repository()->get(active);
    return profile ? QString::fromStdString(profile->name) : QString();
}

QString ProfileController::activateProfile(qint64 id)
try {
    auto* service = library_.profile_service();
    if (service == nullptr) {
        return refusal::no_library();
    }
    if (activeProfileId() == id) {
        return {};
    }
    if (!service->activate(id)) {
        return refusal::profile_gone();
    }
    emit profileSwitched();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString ProfileController::createProfile(const QString& name)
try {
    auto* service = library_.profile_service();
    if (service == nullptr) {
        return refusal::no_library();
    }
    const auto clean = name.trimmed();
    if (clean.isEmpty()) {
        return refusal::name_required();
    }
    (void)service->create_blank(clean.toStdString());
    emit profilesChanged();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString ProfileController::duplicateProfile(qint64 id)
try {
    auto* service = library_.profile_service();
    if (service == nullptr) {
        return refusal::no_library();
    }
    const auto source = library_.profile_repository()->get(id);
    if (!source) {
        return refusal::profile_gone();
    }
    if (!service->duplicate(id, tr("%1 copy").arg(QString::fromStdString(source->name)).toStdString())) {
        return refusal::profile_gone();
    }
    emit profilesChanged();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString ProfileController::renameProfile(qint64 id, const QString& name)
try {
    auto* repo = library_.profile_repository();
    if (repo == nullptr) {
        return refusal::no_library();
    }
    const auto clean = name.trimmed();
    if (clean.isEmpty()) {
        return refusal::name_required();
    }
    if (!repo->get(id)) {
        return refusal::profile_gone();
    }
    repo->rename(id, clean.toStdString());
    emit profilesChanged();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

QString ProfileController::deleteProfile(qint64 id)
try {
    auto* service = library_.profile_service();
    if (service == nullptr) {
        return refusal::no_library();
    }
    using Removal = db::StyleProfileService::Removal;
    switch (service->remove(id)) {
    case Removal::None:
        return library_.profile_repository()->get(id) ? tr("The last profile cannot be deleted.")
                                                      : refusal::profile_gone();
    case Removal::Removed:
        emit profilesChanged();
        break;
    case Removal::Switched:
        emit profileSwitched();
        break;
    }
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

} // namespace seventhslide::app
