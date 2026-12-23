#pragma once

// The timers of a library: its own, and each service's.
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"
#include "seventhslide/model/timer.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace seventhslide::db {

class TimerRepository {
public:
    explicit TimerRepository(Database& db) : db_(db) {}

    /// Stores ``timer`` (normalized) after the others of its service, or of
    /// the library; sets its id, uid and place.
    std::int64_t create(model::Timer& timer);
    /// Writes ``timer``'s name and settings (normalized). Its service and its
    /// uid stay; its place is moved by ``reorder``. False when it is gone.
    bool update(const model::Timer& timer);
    bool remove(std::int64_t id);
    /// Put the timers of ``service_id`` (nullopt: the library's own) in the
    /// order of ``ids``, which lists every one.
    void reorder(std::optional<std::int64_t> service_id, const std::vector<std::int64_t>& ids);

    /// Keep ``timers``, in this order, as service ``service_id``'s: one with no
    /// uid is made, any other written over the one it names, and those
    /// ``removed`` (uids) go. A timer of the service in neither came by sync
    /// meanwhile: it stays, after them. One named that is gone by now is made
    /// again.
    void save_service(std::int64_t service_id, std::vector<model::Timer> timers,
                      const std::vector<std::string>& removed);

    /// Every timer: the library's own first, each list in its order.
    [[nodiscard]] std::vector<model::Timer> list_all();
    /// The timers of ``service_id`` (nullopt: the library's own), in order.
    [[nodiscard]] std::vector<model::Timer> list(std::optional<std::int64_t> service_id);

private:
    Database& db_;
};

}  // namespace seventhslide::db
