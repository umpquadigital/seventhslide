#include <catch2/catch_test_macros.hpp>

#include "test_temp_dir.hpp"

#include <seventhslide/util/file_lock.hpp>

#include <filesystem>
#include <optional>

#if !defined(_WIN32)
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

#if !defined(_WIN32)
TEST_CASE("What a program starts does not hold its file lock", "[util][file_lock]")
{
    const seventhslide::test::TempDir tmp;
    const auto path = tmp.path / "app.lock";
    std::optional<FileLock> held(std::in_place);
    REQUIRE(held->take(path) == Got::Taken);

    // cat echoes what it is sent: once it has, it is cat, and the program it
    // was started from has no part in it.
    int to[2];
    int from[2];
    REQUIRE(pipe(to) == 0);
    REQUIRE(pipe(from) == 0);
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        dup2(to[0], STDIN_FILENO);
        dup2(from[1], STDOUT_FILENO);
        for (const int fd : {to[0], to[1], from[0], from[1]}) {
            close(fd);
        }
        execlp("cat", "cat", static_cast<char*>(nullptr));
        _exit(1);
    }
    close(to[0]);
    close(from[1]);
    char echoed = 0;
    const bool started = write(to[1], "x", 1) == 1 && read(from[0], &echoed, 1) == 1;

    held.reset();
    FileLock next;
    const auto got = next.take(path);

    close(to[1]);  // the end of what cat reads
    close(from[0]);
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    CHECK(started);
    CHECK(echoed == 'x');
    CHECK(got == Got::Taken);
}
#endif
