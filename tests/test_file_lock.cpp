#include <catch2/catch_test_macros.hpp>

#include "test_temp_dir.hpp"

#include <seventhslide/util/file_lock.hpp>

#include <filesystem>
#include <optional>

#if !defined(_WIN32)
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using seventhslide::util::FileLock;
using Got = FileLock::Got;
namespace fs = std::filesystem;

TEST_CASE("A file lock is held by one at a time, and free again once that one goes", "[util][file_lock]")
{
    const seventhslide::test::TempDir tmp;
    const auto path = tmp.path / "app.lock";
    std::optional<FileLock> first(std::in_place);
    REQUIRE(first->take(path) == Got::Taken);
    CHECK(first->take(path) == Got::Taken);

    FileLock second;
    CHECK(second.take(path) == Got::Held);
    CHECK(second.take(path) == Got::Held);
    // The folder by another name is the same folder.
    CHECK(second.take(tmp.path / "." / "app.lock") == Got::Held);

    first.reset();
    CHECK(fs::exists(path));
    REQUIRE(second.take(path) == Got::Taken);
    FileLock third;
    CHECK(third.take(path) == Got::Held);
}

TEST_CASE("A file lock that cannot be tried is not said to be held", "[util][file_lock]")
{
    const seventhslide::test::TempDir tmp;
    FileLock lock;
    fs::create_directories(tmp.path / "folder.lock");
    CHECK(lock.take(tmp.path / "folder.lock") == Got::Failed);
    CHECK_FALSE(lock.error().empty());
    CHECK(lock.take(tmp.path / "no such folder" / "app.lock") == Got::Failed);
#if !defined(_WIN32)
    // A link is not followed to somewhere else's file.
    fs::create_symlink(tmp.path / "elsewhere", tmp.path / "link.lock");
    CHECK(lock.take(tmp.path / "link.lock") == Got::Failed);
    CHECK_FALSE(fs::exists(tmp.path / "elsewhere"));
#endif
    CHECK(lock.take(tmp.path / "app.lock") == Got::Taken);
}

// Not on Windows: a LockFileEx lock is the process's that took it, and goes
// as that process closes its handle, whoever else has one. Nothing it starts
// can hold it, so no case there could fail.
#if !defined(_WIN32)
TEST_CASE("What a program starts does not hold its file lock", "[util][file_lock]")
{
    const seventhslide::test::TempDir tmp;
    const auto path = tmp.path / "app.lock";
    std::optional<FileLock> held(std::in_place);
    REQUIRE(held->take(path) == Got::Taken);

    // cat, spawned by its full path: on macOS the spawn's copy of this process
    // is cat before posix_spawn returns. A fork's copy, or a spawn's that missed
    // along PATH, holds what this one holds a moment past the program's start,
    // a hold of its own and not the program's.
    int to[2];
    int from[2];
    REQUIRE(pipe(to) == 0);
    REQUIRE(pipe(from) == 0);
    posix_spawn_file_actions_t actions;
    REQUIRE(posix_spawn_file_actions_init(&actions) == 0);
    REQUIRE(posix_spawn_file_actions_adddup2(&actions, to[0], STDIN_FILENO) == 0);
    REQUIRE(posix_spawn_file_actions_adddup2(&actions, from[1], STDOUT_FILENO) == 0);
    for (const int fd : {to[0], to[1], from[0], from[1]}) {
        REQUIRE(posix_spawn_file_actions_addclose(&actions, fd) == 0);
    }
    char cat[] = "cat";
    char* const args[] = {cat, nullptr};
    char* const no_environment[] = {nullptr};
    pid_t child = -1;
    const int spawned = posix_spawn(&child, "/bin/cat", &actions, nullptr, args, no_environment);
    posix_spawn_file_actions_destroy(&actions);
    close(to[0]);
    close(from[1]);
    REQUIRE(spawned == 0);

    // cat echoes what it is sent: once it has, it has closed what it does not
    // keep, which posix_spawn may return before (Linux).
    const auto echoes = [&](char sent) {
        char echoed = 0;
        return write(to[1], &sent, 1) == 1 && read(from[0], &echoed, 1) == 1 && echoed == sent;
    };
    CHECK(echoes('x'));

    held.reset();
    FileLock next;
    CHECK(next.take(path) == Got::Taken);
    // Still running: its end is not what let the lock go.
    CHECK(echoes('y'));

    close(to[1]);  // the end of what cat reads
    close(from[0]);
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    // It ended as its input did, not by a crash.
    CHECK((WIFEXITED(status) && WEXITSTATUS(status) == 0));
}
#endif
