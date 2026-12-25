// The media tools' jobs: one process each, read as it prints, reporting
// once from the event loop; and the controller that finds the tools and
// reads their versions. A shell script stands in for each tool.

#include <catch2/catch_test_macros.hpp>

#include "test_qt_app.hpp"
#include "fake_tool.hpp"
#include "test_temp_dir.hpp"
#include "tool_jobs.hpp"
#include "tools_controller.hpp"

#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>

#include <seventhslide/platform/tools.hpp>

#include <charconv>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using seventhslide::app::ToolJob;
using seventhslide::app::ToolJobs;
using seventhslide::app::ToolJobSpec;
using seventhslide::app::ToolJobState;
using seventhslide::app::ToolsController;
using seventhslide::platform::ToolSearch;
using seventhslide::platform::ToolSource;
using seventhslide::test::need_fake_tool;

namespace {

/// ``progress=0.25`` lines give their number.
std::optional<double> parse_progress(std::string_view line)
{
    constexpr std::string_view key = "progress=";
    if (!line.starts_with(key)) {
        return std::nullopt;
    }
    double value = 0.0;
    const auto rest = line.substr(key.size());
    if (std::from_chars(rest.data(), rest.data() + rest.size(), value).ec != std::errc{}) {
        return std::nullopt;
    }
    return value;
}

struct Report {
    bool delivered = false;
    ToolJob job;
};

ToolJobs::Finished into(Report& report)
{
    return [&report](const ToolJob& job) {
        report.delivered = true;
        report.job = job;
    };
}

bool wait_delivered(const Report& report, int ms = seventhslide::test::k_tool_wait_ms)
{
    return QTest::qWaitFor([&report] { return report.delivered; }, ms);
}

/// One job of a stand-in tool called "fake", whose body is ``script``.
struct FakeJob : private seventhslide::test::QtBootstrap {
    const seventhslide::test::TempDir tmp;
    ToolJobs jobs;
    Report report;
    ToolJobSpec spec;

    explicit FakeJob(std::string_view script)
    {
        spec.tool = "fake";
        spec.program = need_fake_tool(tmp.path, "fake", script);
    }

    qint64 start() { return jobs.start(spec, &jobs, into(report)); }
};

} // namespace

TEST_CASE("A job's progress is read as it prints, and it reports Done from the event loop",
          "[tools][jobs]")
{
    int changes = 0;
    FakeJob fake("echo progress=0.25\necho hello\necho progress=0.5\nprintf 'progress=1.0'\n");
    QObject::connect(&fake.jobs, &ToolJobs::changed, [&changes] { ++changes; });
    fake.spec.progress = parse_progress;
    fake.spec.capture_stdout = true;
    const qint64 id = fake.start();
    REQUIRE(id > 0);
    CHECK(fake.jobs.busy());
    CHECK_FALSE(fake.report.delivered);
    REQUIRE(fake.jobs.jobs().size() == 1);
    CHECK(fake.jobs.jobs()[0].state == ToolJobState::Running);
    CHECK(fake.jobs.running("fake").has_value());

    REQUIRE(wait_delivered(fake.report));
    CHECK(fake.report.job.id == id);
    CHECK(fake.report.job.state == ToolJobState::Done);
    CHECK(fake.report.job.progress == 1.0);
    CHECK(fake.report.job.error.empty());
    CHECK(fake.report.job.output == "progress=0.25\nhello\nprogress=0.5\nprogress=1.0");
    CHECK_FALSE(fake.jobs.busy());
    CHECK(fake.jobs.jobs().empty());
    CHECK(changes >= 3);
}

TEST_CASE("A job that exits with an error reports Failed with the last of its stderr",
          "[tools][jobs]")
{
    FakeJob fake("echo 'warming up' >&2\necho 'boom: no such codec' >&2\nexit 3\n");
    fake.start();
    REQUIRE(wait_delivered(fake.report));
    CHECK(fake.report.job.state == ToolJobState::Failed);
    CHECK(fake.report.job.error == "warming up\nboom: no such codec");
}

TEST_CASE("A job that exits with an error and says nothing reports its exit code",
          "[tools][jobs]")
{
    FakeJob fake("exit 7\n");
    fake.start();
    REQUIRE(wait_delivered(fake.report));
    CHECK(fake.report.job.state == ToolJobState::Failed);
    CHECK(fake.report.job.error == "Exited with code 7");
}

TEST_CASE("A program that is not there reports Failed, still from the event loop",
          "[tools][jobs]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    ToolJobs jobs;
    Report report;
    ToolJobSpec spec;
    spec.tool = "fake";
    spec.program = tmp.path / "missing";
    jobs.start(spec, &jobs, into(report));
    CHECK_FALSE(report.delivered);
    REQUIRE(wait_delivered(report));
    CHECK(report.job.state == ToolJobState::Failed);
    CHECK(report.job.error.find("Could not start") != std::string::npos);
    CHECK(report.job.error.find("missing") != std::string::npos);
    CHECK_FALSE(jobs.busy());
}

TEST_CASE("Cancelling a running job stops it and reports Cancelled", "[tools][jobs]")
{
    // Ignores a polite request; terminate ends it.
    FakeJob fake("echo progress=0.1\nsleep 30\n");
    fake.spec.progress = parse_progress;
    fake.spec.stop_input = "q";
    const qint64 id = fake.start();
    REQUIRE(QTest::qWaitFor([&fake] { return fake.jobs.jobs()[0].progress > 0.0; }, seventhslide::test::k_tool_wait_ms));
    fake.jobs.cancel(id);
    REQUIRE(wait_delivered(fake.report, ToolJobs::k_grace_ms + seventhslide::test::k_tool_wait_ms));
    CHECK(fake.report.job.state == ToolJobState::Cancelled);
    CHECK_FALSE(fake.jobs.busy());
}

TEST_CASE("A job that will not stop when asked or terminated is killed", "[tools][jobs]")
{
    // Never ends by itself, so only the kill can end the wait below.
    FakeJob fake("trap '' TERM\necho progress=0.1\nwhile :; do sleep 0.1; done\n");
    fake.spec.progress = parse_progress;
    const qint64 id = fake.start();
    REQUIRE(QTest::qWaitFor([&fake] { return fake.jobs.jobs()[0].progress > 0.0; }, seventhslide::test::k_tool_wait_ms));
    fake.jobs.cancel(id);
    REQUIRE(wait_delivered(fake.report, ToolJobs::k_grace_ms + seventhslide::test::k_tool_wait_ms));
    CHECK(fake.report.job.state == ToolJobState::Cancelled);
}

TEST_CASE("A job that stops cleanly when asked still reports Cancelled", "[tools][jobs]")
{
    // Like ffmpeg: a 'q' on stdin, and it finishes up and exits 0.
    FakeJob fake("echo progress=0.1\nread line\nexit 0\n");
    fake.spec.progress = parse_progress;
    fake.spec.stop_input = "q\n";
    const qint64 id = fake.start();
    REQUIRE(QTest::qWaitFor([&fake] { return fake.jobs.jobs()[0].progress > 0.0; }, seventhslide::test::k_tool_wait_ms));
    fake.jobs.cancel(id);
    REQUIRE(wait_delivered(fake.report));
    CHECK(fake.report.job.state == ToolJobState::Cancelled);
}

TEST_CASE("Jobs of one tool run one at a time; another tool's runs beside them",
          "[tools][jobs]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    // Each waits until a file named after its argument appears.
    const auto tool = need_fake_tool(tmp.path, "fake",
                                     "while [ ! -e \"$1\" ]; do sleep 0.05; done\n");
    ToolJobs jobs;
    Report first;
    Report second;
    Report other;
    ToolJobSpec spec;
    spec.program = tool;
    spec.tool = "a";
    spec.args = {(tmp.path / "go1").string()};
    const qint64 id1 = jobs.start(spec, &jobs, into(first));
    spec.args = {(tmp.path / "go2").string()};
    const qint64 id2 = jobs.start(spec, &jobs, into(second));
    spec.tool = "b";
    spec.args = {(tmp.path / "go3").string()};
    jobs.start(spec, &jobs, into(other));

    auto states = jobs.jobs();
    REQUIRE(states.size() == 3);
    CHECK(states[0].id == id1);
    CHECK(states[0].state == ToolJobState::Running);
    CHECK(states[1].id == id2);
    CHECK(states[1].state == ToolJobState::Queued);
    CHECK(states[2].state == ToolJobState::Running);

    std::ofstream{tmp.path / "go1"} << "";
    REQUIRE(wait_delivered(first));
    CHECK(first.job.state == ToolJobState::Done);
    CHECK_FALSE(second.delivered);
    REQUIRE(QTest::qWaitFor(
        [&jobs, id2] {
            const auto running = jobs.running("a");
            return running.has_value() && running->id == id2;
        },
        10000));

    std::ofstream{tmp.path / "go2"} << "";
    std::ofstream{tmp.path / "go3"} << "";
    REQUIRE(wait_delivered(second));
    REQUIRE(wait_delivered(other));
    CHECK(second.job.state == ToolJobState::Done);
    CHECK(other.job.state == ToolJobState::Done);
    CHECK_FALSE(jobs.busy());
}

TEST_CASE("cancel_all takes the queued jobs too, and each reports Cancelled", "[tools][jobs]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto tool = need_fake_tool(tmp.path, "fake", "sleep 30\n");
    ToolJobs jobs;
    Report first;
    Report second;
    ToolJobSpec spec{.tool = "a", .program = tool};
    jobs.start(spec, &jobs, into(first));
    jobs.start(spec, &jobs, into(second));
    REQUIRE(jobs.jobs().size() == 2);
    jobs.cancel_all();
    REQUIRE(wait_delivered(second));
    CHECK(second.job.state == ToolJobState::Cancelled);
    REQUIRE(wait_delivered(first, ToolJobs::k_grace_ms + seventhslide::test::k_tool_wait_ms));
    CHECK(first.job.state == ToolJobState::Cancelled);
    CHECK_FALSE(jobs.busy());
}

TEST_CASE("A job whose context is gone ends without its callback", "[tools][jobs]")
{
    FakeJob fake("exit 0\n");
    auto context = std::make_unique<QObject>();
    fake.jobs.start(fake.spec, context.get(), into(fake.report));
    context.reset();
    REQUIRE(QTest::qWaitFor([&fake] { return !fake.jobs.busy(); }, seventhslide::test::k_tool_wait_ms));
    CHECK_FALSE(fake.report.delivered);
}

TEST_CASE("Destroying the runner kills what is running and reports nothing", "[tools][jobs]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto tool = need_fake_tool(tmp.path, "fake", "sleep 30\n");
    Report report;
    {
        ToolJobs jobs;
        ToolJobSpec spec{.tool = "a", .program = tool};
        jobs.start(spec, &jobs, into(report));
        REQUIRE(QTest::qWaitFor([&jobs] { return jobs.running("a").has_value(); }, seventhslide::test::k_tool_wait_ms));
    }
    QTest::qWait(50);
    CHECK_FALSE(report.delivered);
}

TEST_CASE("The tools controller finds the tools and reads their versions", "[tools]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    const auto ffmpeg_path =
        need_fake_tool(tmp.path / "bin", "ffmpeg",
                       "echo 'ffmpeg version 9.9-test Copyright (c) the FFmpeg developers'\n"
                       "echo 'built with gcc'\n");
    need_fake_tool(tmp.path / "bin", "yt-dlp", "echo 2025.01.15\n");
    ToolSearch search{.tools_dir = tmp.path / "tools", .path_env = (tmp.path / "bin").string(),
                      .platform_id = seventhslide::test::tool_platform()};

    ToolsController tools{search};
    CHECK_FALSE(tools.refreshed());
    CHECK(tools.tools().isEmpty());

    tools.refresh();
    CHECK(tools.refreshed());
    REQUIRE(tools.found().size() == 3);
    CHECK(tools.found()[0].name == "ffmpeg");
    CHECK(tools.found()[1].name == "ffprobe");
    CHECK(tools.found()[2].name == "yt-dlp");
    REQUIRE(tools.location("ffmpeg").has_value());
    CHECK(tools.location("ffmpeg")->path == ffmpeg_path);
    CHECK(tools.location("ffmpeg")->source == ToolSource::System);
    CHECK_FALSE(tools.location("ffprobe").has_value());
    CHECK(tools.probing());

    REQUIRE(QTest::qWaitFor([&tools] { return !tools.probing(); }, seventhslide::test::k_tool_wait_ms));
    CHECK(tools.found()[0].version == "9.9-test");
    CHECK(tools.found()[0].error.empty());
    CHECK(tools.found()[2].version == "2025.01.15");
    CHECK(tools.found()[1].version.empty());

    const auto list = tools.tools();
    REQUIRE(list.size() == 3);
    const auto ffmpeg = list[0].toMap();
    CHECK(ffmpeg.value("name").toString() == "ffmpeg");
    CHECK(ffmpeg.value("found").toBool());
    CHECK(ffmpeg.value("version").toString() == "9.9-test");
    CHECK(ffmpeg.value("source").toString() == "system");
    CHECK(ffmpeg.value("path").toString() == QString::fromStdString(ffmpeg_path.string()));
    CHECK_FALSE(ffmpeg.value("probing").toBool());
    CHECK_FALSE(list[1].toMap().value("found").toBool());
    CHECK(tools.toolsDir() == QString::fromStdString((tmp.path / "tools").string()));
}

TEST_CASE("Refreshing while versions are read still reads each one", "[tools]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    need_fake_tool(tmp.path / "bin", "yt-dlp", "echo 2025.01.15\n");
    ToolSearch search{.tools_dir = tmp.path / "tools", .path_env = (tmp.path / "bin").string(),
                      .platform_id = seventhslide::test::tool_platform()};

    ToolsController tools{search};
    // The first refresh's probes are cancelled, and report after the
    // second's have started: they must not answer for them.
    tools.refresh();
    tools.refresh();
    REQUIRE(QTest::qWaitFor([&tools] { return !tools.probing(); }, seventhslide::test::k_tool_wait_ms));
    CHECK(tools.found()[2].version == "2025.01.15");
    CHECK(tools.found()[2].error.empty());
}

TEST_CASE("A version still being read when the search changes answers for no tool", "[tools]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    need_fake_tool(tmp.path / "bin", "yt-dlp", "echo 2025.01.15\n");
    ToolSearch search{.tools_dir = tmp.path / "tools", .path_env = (tmp.path / "bin").string(),
                      .platform_id = seventhslide::test::tool_platform()};

    ToolsController tools{search};
    tools.refresh();
    REQUIRE(tools.probing());
    tools.set_search(search);
    // toolsChanged follows each change of the jobs; an answer would add one.
    const QSignalSpy jobs_changed(&tools.jobs(), &ToolJobs::changed);
    const QSignalSpy tools_changed(&tools, &ToolsController::toolsChanged);
    REQUIRE(QTest::qWaitFor([&tools] { return !tools.jobs().busy(); },
                            seventhslide::test::k_tool_wait_ms));
    CHECK_FALSE(tools.refreshed());
    CHECK(tools.found().empty());
    CHECK(jobs_changed.size() > 0);
    CHECK(tools_changed.size() == jobs_changed.size());
}

TEST_CASE("A tool that is there but will not run is found, with its error", "[tools]")
{
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir tmp;
    need_fake_tool(tmp.path / "bin", "ffprobe", "echo 'wrong architecture' >&2\nexit 126\n");
    ToolSearch search;
    search.platform_id = seventhslide::test::tool_platform();
    search.path_env = (tmp.path / "bin").string();

    ToolsController tools{search};
    tools.refresh();
    REQUIRE(QTest::qWaitFor([&tools] { return !tools.probing(); }, seventhslide::test::k_tool_wait_ms));
    REQUIRE(tools.location("ffprobe").has_value());
    CHECK(tools.found()[1].version.empty());
    CHECK(tools.found()[1].error == "wrong architecture");

    // Refreshing after the tool is fixed reads it again.
    need_fake_tool(tmp.path / "bin", "ffprobe", "echo 'ffprobe version 7.0 Copyright'\n");
    tools.refresh();
    REQUIRE(QTest::qWaitFor([&tools] { return !tools.probing(); }, seventhslide::test::k_tool_wait_ms));
    CHECK(tools.found()[1].version == "7.0");
    CHECK(tools.found()[1].error.empty());
}
