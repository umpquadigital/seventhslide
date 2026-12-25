#include <catch2/catch_test_macros.hpp>

#include "test_temp_dir.hpp"

#include <seventhslide/platform/paths.hpp>
#include <seventhslide/util/leaf_filename.hpp>

#include <QByteArray>
#include <QtGlobal>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using seventhslide::platform::PathEnvironment;
using seventhslide::platform::Paths;
using seventhslide::platform::k_app_name;
using seventhslide::platform::k_data_dir_env;

namespace {

PathEnvironment make_env(std::map<std::string, std::string> vars,
                         fs::path home,
                         std::string platform)
{
    PathEnvironment env;
    env.platform_id = std::move(platform);
    env.home_dir = [home] { return home; };
    env.get_env = [vars = std::move(vars)](std::string_view name) -> std::optional<std::string> {
        const auto it = vars.find(std::string{name});
        if (it == vars.end()) {
            return std::nullopt;
        }
        return it->second;
    };
    return env;
}

/// An environment variable set to ``value`` until this goes, then as it was.
class SetVariable {
public:
    SetVariable(const char* name, const char* value)
        : name_(name)
        , before_(qgetenv(name))
    {
        qputenv(name, value);
    }
    ~SetVariable()
    {
        if (before_.isNull()) {
            qunsetenv(name_);
        } else {
            qputenv(name_, before_);
        }
    }
    SetVariable(const SetVariable&) = delete;
    SetVariable& operator=(const SetVariable&) = delete;

private:
    const char* name_;
    QByteArray before_;
};

} // namespace

TEST_CASE("path_is_within accepts parent and descendants", "[paths]")
{
    const seventhslide::test::TempDir tmp_dir;
    const auto& tmp = tmp_dir.path;
    fs::create_directories(tmp / "child" / "deep");
    const auto parent = tmp;
    const auto child = tmp / "child" / "deep" / "file.txt";
    {
        std::ofstream out{child};
        out << "x";
    }

    REQUIRE(Paths::path_is_within(parent, parent));
    REQUIRE(Paths::path_is_within(child, parent));
    REQUIRE(Paths::path_is_within(tmp / "child", parent));
}

TEST_CASE("path_is_within rejects escape via ..", "[paths]")
{
    const seventhslide::test::TempDir tmp_dir;
    const auto& tmp = tmp_dir.path;
    fs::create_directories(tmp / "sandbox");
    fs::create_directories(tmp / "outside");

    REQUIRE_FALSE(Paths::path_is_within(tmp / "outside" / "x", tmp / "sandbox"));
    REQUIRE_FALSE(Paths::path_is_within(tmp / "sandbox" / ".." / "outside", tmp / "sandbox"));
}

TEST_CASE("platform_data_dir is the platform's own folder for an app's data", "[paths]")
{
    struct Case {
        const char* platform;
        std::map<std::string, std::string> vars;
        const char* home;
        fs::path folder;
    };
    const std::vector<Case> cases{
        {"linux", {{"XDG_DATA_HOME", "/xdg/data"}}, "/home/test", "/xdg/data"},
        {"linux", {}, "/home/test", "/home/test/.local/share"},
        {"windows",
         {{"APPDATA", "C:/Users/test/AppData/Roaming"}},
         "C:/Users/test",
         "C:/Users/test/AppData/Roaming"},
        {"macos", {}, "/Users/test", "/Users/test/Library/Application Support"},
    };
    for (const auto& c : cases) {
        INFO(c.platform << ", expecting " << c.folder.string());
        const Paths paths{make_env(c.vars, c.home, c.platform)};
        CHECK(paths.platform_data_dir() == c.folder / std::string{k_app_name});
    }
}

TEST_CASE("SEVENTHSLIDE_DATA_DIR override wins and expands ~", "[paths]")
{
    Paths paths{make_env({{std::string{k_data_dir_env}, "~/CustomData"}},
                         "/home/test",
                         "linux")};
    const auto got = paths.data_dir();
    REQUIRE(got == fs::absolute(fs::path{"/home/test/CustomData"}));
}

TEST_CASE("ensure_data_dir creates override directory", "[paths]")
{
    const seventhslide::test::TempDir tmp;
    const auto target = tmp.path / "data";  // not there yet

    Paths paths{make_env({{std::string{k_data_dir_env}, target.string()}},
                         "/home/test",
                         "linux")};

    REQUIRE(paths.ensure_data_dir());
    const fs::path out = paths.data_dir();
    REQUIRE(out == fs::absolute(target));
    REQUIRE(fs::is_directory(out));
}

TEST_CASE("ensure_data_dir says no to a folder that cannot be looked at", "[paths]")
{
    const seventhslide::test::TempDir tmp;
    // Longer than a file's name can be: even asking whether it is there fails.
    const auto target = tmp.path / std::string(300, 'a');
    const Paths paths{make_env({{std::string{k_data_dir_env}, target.string()}}, "/home/test", "linux")};
    CHECK_FALSE(paths.ensure_data_dir());
}

TEST_CASE("system Paths resolves a real data dir path", "[paths][system]")
{
    Paths paths;
    const auto dir = paths.data_dir();
    REQUIRE_FALSE(dir.empty());
    const bool looks_like_app_data =
        dir.string().find(std::string{k_app_name}) != std::string::npos
        || std::getenv(std::string{k_data_dir_env}.c_str()) != nullptr;
    REQUIRE(looks_like_app_data);
}

TEST_CASE("A variable set to nothing counts as not set", "[paths][system]")
{
    const std::string data_dir(k_data_dir_env);
    {
        const SetVariable none(data_dir.c_str(), "");
        const Paths paths;
        CHECK(paths.data_dir() == paths.platform_data_dir());
    }
    const auto linux_dir = [] {
        auto env = PathEnvironment::system();
        env.platform_id = "linux";
        return Paths(std::move(env)).platform_data_dir();
    };
    const SetVariable xdg("XDG_DATA_HOME", "");
    {
        const SetVariable home("HOME", "/home/test");
        const SetVariable profile("USERPROFILE", "/home/test");
        CHECK(linux_dir() == fs::path{"/home/test/.local/share"} / std::string{k_app_name});
    }
    const SetVariable home("HOME", "");
    const SetVariable profile("USERPROFILE", "");
    CHECK(linux_dir().is_absolute());
}

TEST_CASE("leaf_filename keeps the last path element and refuses non-names", "[paths]")
{
    using seventhslide::util::leaf_filename;
    REQUIRE(leaf_filename("Café Intro (1).mp4") == "Café Intro (1).mp4");
    REQUIRE(leaf_filename("../../etc/passwd") == "passwd");
    REQUIRE(leaf_filename("/abs/dir/a.png") == "a.png");
    REQUIRE(leaf_filename("").empty());
    REQUIRE(leaf_filename(".").empty());
    REQUIRE(leaf_filename("..").empty());
    REQUIRE(leaf_filename("dir/..").empty());
    REQUIRE(leaf_filename("dir/").empty());
}
