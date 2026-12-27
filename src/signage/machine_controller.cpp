#include "machine_controller.hpp"

#include <seventhslide/sync/member_list.hpp>

namespace seventhslide::machine {

MachineController::MachineController(Machine& machine) : machine_(machine)
{
    connect(&machine_, &Machine::changed, this, &MachineController::changed);
}

QString MachineController::name() const
{
    return QString::fromStdString(machine_.identity().computer);
}

QStringList MachineController::hosts() const
{
    QStringList v4;
    QStringList v6;
    for (const auto& a : machine_.addresses()) {
        const auto parsed = sync::parse_address(a);
        if (!parsed) {
            continue;
        }
        const auto host = QString::fromStdString(parsed->host);
        auto& into = host.contains(QLatin1Char(':')) ? v6 : v4;
        if (!into.contains(host)) {
            into << host;
        }
    }
    return v4.isEmpty() ? v6 : v4;
}

bool MachineController::joined() const
{
    return machine_.library().has_value();
}

bool MachineController::playing() const
{
    return machine_.playing().has_value();
}

QString MachineController::installing() const
{
    return machine_.updater().state() == MachineUpdater::State::installing
               ? QString::fromStdString(machine_.updater().version())
               : QString();
}

}  // namespace seventhslide::machine
