#include "tools_controller.hpp"

#include <seventhslide/util/find.hpp>
#include <seventhslide/util/strings.hpp>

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

} // namespace

ToolsController::ToolsController(platform::ToolSearch search, QObject* parent)
    : QObject(parent)
    , search_(std::move(search))
{
}

void ToolsController::set_search(platform::ToolSearch search)
{
    search_ = std::move(search);
    for (const Tool& tool : tools_) {
        jobs_.cancel(tool.probe);
    }
    tools_.clear();
    emit toolsChanged();
}

void ToolsController::refresh()
{
    for (const Tool& tool : tools_) {
        jobs_.cancel(tool.probe);
    }
    tools_.clear();
    for (const std::string_view name : platform::k_tool_names) {
        tools_.push_back({.name = std::string{name}, .location = platform::find_tool(name, search_)});
        probe(tools_.back());
    }
    emit toolsChanged();
}

void ToolsController::ensure_refreshed()
{
    if (!refreshed()) {
        refresh();
    }
}

std::optional<std::filesystem::path> ToolsController::location(std::string_view name) const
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
             tool.location ? QString::fromStdString(tool.location->string()) : QString{}},
            {QStringLiteral("version"), QString::fromStdString(tool.version)},
            {QStringLiteral("probing"), tool.probe != 0},
            {QStringLiteral("error"), QString::fromStdString(tool.error)},
        });
    }
    return list;
}

bool ToolsController::probing() const
{
    return std::ranges::any_of(tools_, [](const Tool& tool) { return tool.probe != 0; });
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
    spec.program = *tool.location;
    spec.args = {version_flag(tool.name)};
    spec.capture_stdout = true;
    tool.probe = jobs_.start(std::move(spec), this, [this](const ToolJob& job) {
        Tool* probed = util::find_by(tools_, job.id, &Tool::probe);
        if (probed == nullptr) {
            return;  // Its tool went with a refresh or another search.
        }
        probed->probe = 0;
        if (job.state == ToolJobState::Done) {
            probed->version = platform::parse_tool_version(util::first_line(job.output));
        } else if (job.state == ToolJobState::Failed) {
            probed->error = job.error;
        }
        emit toolsChanged();
    });
}

} // namespace seventhslide::app
