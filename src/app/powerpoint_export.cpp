// A presentation's slides as pictures, by the PowerPoint installed here; see
// powerpoint_export.hpp.

#include "powerpoint_export.hpp"

#include <seventhslide/util/strings.hpp>

#include <QCoreApplication>

#include <algorithm>
#include <charconv>
#include <string>
#include <system_error>

#if defined(_WIN32)
#include <QByteArray>
#include <QSettings>
#include <QStringList>

#include <windows.h>
#endif

namespace seventhslide::app::powerpoint {

namespace {

namespace fs = std::filesystem;

/// ``text`` as a number when it is all digits; nullopt otherwise.
std::optional<int> whole_number(std::string_view text)
{
    if (text.empty() || !std::all_of(text.begin(), text.end(), [](char c) { return util::is_digit(c); })) {
        return std::nullopt;
    }
    int value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

#if defined(_WIN32)

/// The script PowerShell runs. ``@SOURCE@`` and ``@OUT@`` are the paths in
/// UTF-8 Base64, so nothing in a path can reach the script as code;
/// ``@WIDTH@`` and ``@HEIGHT@`` are the slide box.
///
/// - A presentation already open in PowerPoint is refused (``SSOPEN``):
///   closing it after would close the operator's own window on it.
/// - It is opened read-only and with no window, so the operator sees
///   nothing of it.
/// - Stdin is read in the background from the start. Anything on it, or its
///   end (ToolJobs closes it to stop a job), stops the export after the slide
///   it is on, so the presentation is still closed.
/// - PowerPoint is quit after only when this started it and nothing else is
///   open in it.
constexpr const char* k_script = R"PS(
$ErrorActionPreference = 'Stop'
function Text($b64) { [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($b64)) }
# Full and with backslashes, as PowerPoint names an open presentation.
$source = [IO.Path]::GetFullPath((Text '@SOURCE@'))
$out = [IO.Path]::GetFullPath((Text '@OUT@'))
$boxW = @WIDTH@
$boxH = @HEIGHT@
$stop = [Console]::OpenStandardInput().ReadAsync((New-Object byte[] 1), 0, 1)
$wasRunning = [bool](Get-Process -Name POWERPNT -ErrorAction SilentlyContinue)
$failed = $false
$app = $null
$deck = $null
try {
    $app = New-Object -ComObject PowerPoint.Application
    foreach ($open in $app.Presentations) {
        if ($open.FullName -ieq $source) { throw 'SSOPEN' }
    }
    # ReadOnly, not Untitled, WithWindow off.
    $deck = $app.Presentations.Open($source, -1, 0, 0)
    $w = $deck.PageSetup.SlideWidth
    $h = $deck.PageSetup.SlideHeight
    $scale = [Math]::Min($boxW / $w, $boxH / $h)
    $pw = [Math]::Max(1, [int][Math]::Round($w * $scale))
    $ph = [Math]::Max(1, [int][Math]::Round($h * $scale))
    $count = $deck.Slides.Count
    for ($i = 1; $i -le $count -and -not $stop.IsCompleted; $i++) {
        $slide = $deck.Slides.Item($i)
        if ($slide.SlideShowTransition.Hidden -eq 0) {
            $slide.Export((Join-Path $out ('{0}.png' -f $i)), 'PNG', $pw, $ph)
        }
        [Console]::Out.WriteLine("SSSLIDE $i $count")
        [Console]::Out.Flush()
    }
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    $failed = $true
} finally {
    if ($deck) { $deck.Close() }
    if ($app) {
        if (-not $wasRunning -and $app.Presentations.Count -eq 0) { $app.Quit() }
        [void][Runtime.InteropServices.Marshal]::ReleaseComObject($app)
    }
}
if ($failed) { exit 1 }
)PS";

QString base64_utf8(const fs::path& path)
{
    return QString::fromLatin1(QString::fromStdWString(path.wstring()).toUtf8().toBase64());
}

/// The system's own Windows PowerShell, by its whole path: never one found
/// on PATH or in the current folder.
fs::path powershell_path()
{
    wchar_t dir[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(dir, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return {};
    }
    const fs::path program =
        fs::path(std::wstring(dir, length)) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
    std::error_code ec;
    return fs::is_regular_file(program, ec) ? program : fs::path{};
}

#endif

}  // namespace

bool installed()
{
#if defined(_WIN32)
    // PowerPoint registers the COM class the script creates.
    const QSettings classes(QStringLiteral("HKEY_CLASSES_ROOT\\PowerPoint.Application"),
                            QSettings::NativeFormat);
    return classes.childGroups().contains(QStringLiteral("CLSID"), Qt::CaseInsensitive)
           && !powershell_path().empty();
#else
    return false;
#endif
}

QString file_patterns()
{
    return QStringLiteral("*.pptx *.ppt *.pptm *.ppsx *.pps *.ppsm *.potx *.pot *.potm");
}

std::optional<ToolJobSpec> export_job([[maybe_unused]] const fs::path& source,
                                      [[maybe_unused]] const fs::path& out_dir,
                                      [[maybe_unused]] std::string_view display)
{
#if defined(_WIN32)
    const fs::path program = powershell_path();
    if (program.empty()) {
        return std::nullopt;
    }
    QString script = QString::fromUtf8(k_script);
    script.replace(QStringLiteral("@SOURCE@"), base64_utf8(source));
    script.replace(QStringLiteral("@OUT@"), base64_utf8(out_dir));
    script.replace(QStringLiteral("@WIDTH@"), QString::number(k_slide_box_width));
    script.replace(QStringLiteral("@HEIGHT@"), QString::number(k_slide_box_height));
    // -EncodedCommand takes the script whole, as UTF-16LE in Base64: no
    // script file, and nothing for the command line to quote.
    const QByteArray utf16(reinterpret_cast<const char*>(script.utf16()),
                           static_cast<qsizetype>(script.size()) * 2);
    ToolJobSpec spec;
    spec.tool = std::string(k_tool);
    spec.program = program;
    spec.args = {"-NoLogo", "-NoProfile", "-NonInteractive", "-EncodedCommand",
                 utf16.toBase64().toStdString()};
    spec.display = std::string(display);
    return spec;
#else
    return std::nullopt;
#endif
}

std::optional<double> progress_of(std::string_view line)
{
    constexpr std::string_view mark = "SSSLIDE ";
    line = util::trim_view(line);
    if (!line.starts_with(mark)) {
        return std::nullopt;
    }
    line.remove_prefix(mark.size());
    const auto space = line.find(' ');
    if (space == std::string_view::npos) {
        return std::nullopt;
    }
    const auto done = whole_number(line.substr(0, space));
    const auto count = whole_number(line.substr(space + 1));
    if (!done || !count || *count <= 0) {
        return std::nullopt;
    }
    return std::clamp(static_cast<double>(*done) / static_cast<double>(*count), 0.0, 1.0);
}

QString failure_text(std::string_view stderr_tail)
{
    if (stderr_tail.find("SSOPEN") != std::string_view::npos) {
        return QCoreApplication::translate(
            "PowerPoint", "This presentation is open in PowerPoint. Close it there, then try again.");
    }
    return QCoreApplication::translate("PowerPoint",
                                       "PowerPoint could not make pictures of the slides.");
}

std::vector<SlidePicture> slide_pictures(const fs::path& out_dir)
{
    std::vector<SlidePicture> out;
    std::error_code ec;
    for (fs::directory_iterator it(out_dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& path = it->path();
        if (path.extension() != ".png") {
            continue;
        }
        if (const auto number = whole_number(path.stem().string()); number && *number > 0) {
            out.push_back({*number, path});
        }
    }
    std::sort(out.begin(), out.end(),
              [](const SlidePicture& a, const SlidePicture& b) { return a.number < b.number; });
    return out;
}

}  // namespace seventhslide::app::powerpoint
