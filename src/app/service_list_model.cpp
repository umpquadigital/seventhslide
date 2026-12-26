#include "service_list_model.hpp"

#include <utility>

namespace seventhslide::app {

void ServiceListModel::set_services(std::vector<model::Service> services)
{
    services_ = std::move(services);
    emit servicesChanged();
}

void ServiceListModel::set_open_service_id(std::optional<std::int64_t> id)
{
    if (open_id_ == id) {
        return;
    }
    open_id_ = id;
    emit servicesChanged();
}

} // namespace seventhslide::app
