// Where the media tools are and which versions; see tools_controller.hpp.

#include "tools_controller.hpp"

#include <QVariantMap>

#include <algorithm>
#include <utility>

namespace seventhslide::app {

namespace {

/// The flag that makes ``name`` print its version and exit.
std::string version_flag(std::string_view name)
{
    return name == platform::k_tool_ytdlp ? "--version" : "-version";
}

std::string first_line(std::string_view text)
{
    const auto end = text.find_first_of("\r\n");
    return std::string{end == std::string_view::npos ? text : text.substr(0, end)};
}

} // namespace

ToolsController::ToolsController(platform::ToolSearch search, QObject* parent)
    : QObject(parent)
    , search_(std::move(search))
{
    connect(&jobs_, &ToolJobs::changed, this, &ToolsController::toolsChanged);
}

void ToolsController::set_search(platform::ToolSearch search)
{
    search_ = std::move(search);
    for (const qint64 id : probes_) {
        jobs_.cancel(id);
    }
    probes_.clear();
    tools_.clear();
    emit toolsChanged();
}

void ToolsController::refresh()
{
    // A probe still out would answer for a tool that may have moved.
    for (const qint64 id : probes_) {
        jobs_.cancel(id);
    }
    probes_.clear();
    tools_.clear();
    for (const std::string_view name : platform::k_tool_names) {
        Tool tool;
        tool.name = std::string{name};
        tool.location = platform::find_tool(name, search_);
        tools_.push_back(std::move(tool));
    }
    for (Tool& tool : tools_) {
        probe(tool);
    }
    emit toolsChanged();
}

void ToolsController::ensure_refreshed()
{
    if (!refreshed()) {
        refresh();
    }
}

std::optional<platform::ToolLocation> ToolsController::location(std::string_view name) const
{
    for (const Tool& tool : tools_) {
        if (tool.name == name) {
            return tool.location;
        }
    }
    return std::nullopt;
}

QVariantList ToolsController::tools() const
{
    QVariantList list;
    for (const Tool& tool : tools_) {
        list.push_back(QVariantMap{
            {QStringLiteral("name"), QString::fromStdString(tool.name)},
            {QStringLiteral("found"), tool.location.has_value()},
            {QStringLiteral("path"),
             tool.location ? QString::fromStdString(tool.location->path.string()) : QString{}},
            {QStringLiteral("source"),
             tool.location ? QString::fromUtf8(platform::to_string(tool.location->source))
                           : QString{}},
            {QStringLiteral("version"), QString::fromStdString(tool.version)},
            {QStringLiteral("probing"), tool.probing},
            {QStringLiteral("error"), QString::fromStdString(tool.error)},
        });
    }
    return list;
}

bool ToolsController::probing() const
{
    return std::any_of(tools_.begin(), tools_.end(),
                       [](const Tool& tool) { return tool.probing; });
}

QString ToolsController::toolsDir() const
{
    return QString::fromStdString(search_.tools_dir.string());
}

std::string ToolsController::version_lane(std::string_view name)
{
    return "version:" + std::string{name};
}

void ToolsController::probe(Tool& tool)
{
    if (!tool.location) {
        return;  // not found: no version to read
    }
    ToolJobSpec spec;
    spec.tool = version_lane(tool.name);
    spec.program = tool.location->path;
    spec.args = {version_flag(tool.name)};
    spec.capture_stdout = true;
    tool.probing = true;
    const qint64 id = jobs_.start(std::move(spec), [this, &tool](const ToolJob& job) {
        // A probe a refresh cancelled reports after the refresh's own has
        // started; it must not answer for the tool found since, and its
        // ``tool`` is gone.
        const auto out = std::find(probes_.begin(), probes_.end(), job.id);
        if (out == probes_.end()) {
            return;
        }
        probes_.erase(out);
        tool.probing = false;
        if (job.state == ToolJobState::Done) {
            tool.version = platform::parse_tool_version(first_line(job.output));
        } else if (job.state == ToolJobState::Failed) {
            tool.error = job.error;
        }
        emit toolsChanged();
    });
    probes_.push_back(id);
}

} // namespace seventhslide::app
