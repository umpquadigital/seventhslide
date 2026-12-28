#include "seventhslide/db/sync_outbox.hpp"

#include "seventhslide/db/query.hpp"

#include <QSqlQuery>

namespace seventhslide::db {

std::vector<MarkedRecord> marked_records(Database& db)
{
    auto q = exec(db,
                  QStringLiteral("SELECT record_table, record_key FROM sync_outbox ORDER BY record_table, record_key"),
                  {}, "read the sync outbox");
    std::vector<MarkedRecord> out;
    while (q.next()) {
        out.push_back({q.value(0).toString().toStdString(), q.value(1).toString().toStdString()});
    }
    return out;
}

}  // namespace seventhslide::db
