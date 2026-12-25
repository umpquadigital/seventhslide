#pragma once

// What each field of a record that syncs may hold, as this build's schema has
// it: for whoever must judge a record another computer wrote with no library
// open. Read from the schema itself, so a column added later is known here
// without a list to keep.
//
// Seam: Qt SQL, for a library in memory while it is read.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace seventhslide::db {

enum class ColumnKind : std::uint8_t { Text, Integer, Real };

struct SyncColumn {
    std::string name;
    ColumnKind kind = ColumnKind::Text;
    bool nullable = false;
};

/// A table's rows that go with another's record (``SyncAs::Part``).
struct SyncPartColumns {
    /// In the order a document lists them (``RecordRows::read_part``).
    std::vector<SyncColumn> columns;
    /// By their places in ``columns``, each set of them that no two rows of
    /// one record hold alike.
    std::vector<std::vector<std::size_t>> unique;
};

struct SyncColumns {
    /// By table that syncs as records, then by name, every column a document
    /// of it holds (``record_fields``). One that holds a reference holds the
    /// key of the record it names there, whatever its kind here.
    std::map<std::string, std::map<std::string, SyncColumn, std::less<>>, std::less<>> fields;
    /// By part table.
    std::map<std::string, SyncPartColumns, std::less<>> parts;
};

/// The columns of this build's schema. Read at the first call, whichever
/// thread makes it; any thread may use them. Needs the Qt application.
[[nodiscard]] const SyncColumns& sync_columns();

}  // namespace seventhslide::db
