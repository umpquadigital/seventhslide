#pragma once

// The library's services, newest first (ServiceRepository::list_services), and
// which of them is open. ServiceBrowser lists them for the Services window.

#include <seventhslide/model/content.hpp>

#include <QtQml/qqmlregistration.h>
#include <QObject>

#include <cstdint>
#include <optional>
#include <vector>

namespace seventhslide::app {

class ServiceListModel : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

public:
    using QObject::QObject;

    void set_services(std::vector<model::Service> services);
    void set_open_service_id(std::optional<std::int64_t> id);
    [[nodiscard]] const std::vector<model::Service>& services() const noexcept { return services_; }
    [[nodiscard]] std::optional<std::int64_t> open_service_id() const noexcept { return open_id_; }

signals:
    /// The services changed in any way, or which of them is open.
    void servicesChanged();

private:
    std::vector<model::Service> services_;
    std::optional<std::int64_t> open_id_;
};

} // namespace seventhslide::app
