#pragma once

// A library a church put online and an editor joined, for the tests of what syncs
// come to on several computers.

#include "member_library.hpp"
#include "record_writes.hpp"
#include "state_library.hpp"
#include "sync_history_helpers.hpp"

#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/replicated_state.hpp>

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <string>

namespace seventhslide::test {

inline const sync::RecordId k_hope{"songs", uid('1')};
inline const sync::RecordId k_joy{"songs", uid('2')};
inline const sync::RecordId k_grace{"songs", uid('3')};
inline const sync::RecordId k_peace{"songs", uid('4')};

inline void write(MemberLibrary& computer, const sync::RecordId& song, const std::string& title)
{
    REQUIRE(write_record(computer.db, song.table, song.key, {{"title", title}, {"lyrics", ""}}).written);
}

/// The title of ``song`` in ``computer``'s library; empty when it has none.
inline std::string title(MemberLibrary& computer, const sync::RecordId& song)
{
    const auto row = db::read_record(computer.db, song.table, song.key);
    return row ? row->at("title").get<std::string>() : "";
}

/// Checks that two libraries hold the same files, and the same by them.
inline void check_same(MemberLibrary& a, MemberLibrary& b)
{
    const auto one = a.whole();
    const auto other = b.whole();
    CHECK(one.absorbed == other.absorbed);
    CHECK(one.records == other.records);
    CHECK(one.values == other.values);
    CHECK(one.deletes == other.deletes);
}

/// A library the church put online, with a song in it, and Ada, an editor.
struct Parish {
    MemberLibrary church{"church", std::string(32, 'e')};
    crypto::SigningKey admin = church.found();
    MemberLibrary ada{"ada", std::string(32, 'e')};

    Parish()
    {
        write(church, k_hope, "Hope");
        REQUIRE(church.sync() == MemberLibrary::Did::Synced);
        ada.join(church, admin);
        REQUIRE(ada.sync() == MemberLibrary::Did::Synced);
        REQUIRE(title(ada, k_hope) == "Hope");
    }

    /// The church makes ``computer`` ``role`` by what it holds itself.
    void make(MemberLibrary& computer, sync::Role role)
    {
        church.log().set_role(computer.id(), role, church.held(), admin);
    }
    void remove(MemberLibrary& computer) { church.log().remove(computer.id(), church.held(), admin); }

    /// Ada sends Joy, which the church takes, and Grace, which it does not get
    /// before it makes Ada a viewer.
    void ada_is_made_a_viewer()
    {
        write(ada, k_joy, "Joy");
        REQUIRE(ada.sync() == MemberLibrary::Did::Synced);
        church.meet(ada);
        REQUIRE(church.sync() == MemberLibrary::Did::Synced);
        write(ada, k_grace, "Grace");
        REQUIRE(ada.sync() == MemberLibrary::Did::Synced);
        make(ada, sync::Role::Viewer);
    }
};

}  // namespace seventhslide::test
