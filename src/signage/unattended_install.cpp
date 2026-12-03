// Updates installed with nobody there; see unattended_install.hpp.

#include "seventhslide/machine/unattended_install.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/update/signed_release.hpp>
#include <seventhslide/update/staged_update.hpp>
#include <seventhslide/util/atomic_file.hpp>
#include <seventhslide/version.hpp>

#include <QCoreApplication>
#include <QProcess>
#include <QStringList>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <iostream>
#include <system_error>
#include <utility>

namespace seventhslide::machine {
namespace {

namespace fs = std::filesystem;

/// Far more than any of the small files kept beside a package holds.
constexpr std::size_t k_max_text = 4096;
/// More than any package: a file without end is not one.
constexpr std::int64_t k_max_package_bytes = 4LL * 1024 * 1024 * 1024;

[[nodiscard]] QString q(const std::string& s)
{
    return QString::fromStdString(s);
}

[[nodiscard]] std::string first_line(const std::string& text)
{
    return text.substr(0, text.find('\n'));
}

/// The kind of package ``name`` is, as the helper is told it; empty for none.
[[nodiscard]] std::string kind_of(const std::string& name)
{
    switch (update::installer_for(name)) {
    case update::Installer::deb:
        return "deb";
    case update::Installer::rpm:
        return "rpm";
    default:
        return {};
    }
}

/// Closes what it holds.
class File {
public:
    explicit File(int fd) : fd_(fd) {}
    ~File()
    {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    File(File&&) = delete;
    File& operator=(File&&) = delete;
    [[nodiscard]] int get() const noexcept { return fd_; }

private:
    int fd_;
};

/// Copy the plain file ``from``, which a user may be changing, to ``to``, a
/// new file where none can, as long as what was copied has the digest
/// ``sha256``.
[[nodiscard]] bool copy_checked(const fs::path& from, const fs::path& to, const std::string& sha256)
{
    // Opened without waiting, should it be a pipe, then looked at.
    const File in(::open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
    struct stat what {};
    if (in.get() < 0 || ::fstat(in.get(), &what) != 0 || !S_ISREG(what.st_mode)) {
        return false;
    }
    const File out(::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644));
    if (out.get() < 0) {
        return false;
    }
    crypto::Sha256 hash;
    std::int64_t copied = 0;
    std::array<char, 256 * 1024> buffer;
    while (true) {
        const auto n = ::read(in.get(), buffer.data(), buffer.size());
        if (n == 0) {
            break;
        }
        if (n < 0 || (copied += n) > k_max_package_bytes) {
            return false;
        }
        hash.update({buffer.data(), static_cast<std::size_t>(n)});
        for (ssize_t written = 0; written < n;) {
            const auto w = ::write(out.get(), buffer.data() + written, static_cast<std::size_t>(n - written));
            if (w <= 0) {
                return false;
            }
            written += w;
        }
    }
    return ::fsync(out.get()) == 0 && hash.finish_hex() == sha256;
}

/// The SeventhSlide package installed (``InstallStaged::installed``): a
/// package of ``kind``.
[[nodiscard]] std::string package_installed(const std::string& kind)
{
    QProcess query;
    if (kind == "deb") {
        query.start(QStringLiteral("/usr/bin/dpkg-query"),
                    {QStringLiteral("-W"), QStringLiteral("-f=${Version}"), QStringLiteral("seventhslide")});
    } else {
        query.start(QStringLiteral("/usr/bin/rpm"),
                    {QStringLiteral("-q"), QStringLiteral("--qf"), QStringLiteral("%{VERSION}-%{RELEASE}"),
                     QStringLiteral("seventhslide")});
    }
    if (!query.waitForFinished() || query.exitStatus() != QProcess::NormalExit || query.exitCode() != 0) {
        return {};
    }
    return query.readAllStandardOutput().trimmed().toStdString();
}

/// Keep the version running, staged and signed with ``key``, to go back to
/// from ``version``: whole, or not at all.
[[nodiscard]] bool keep_replaced(const InstallStaged& o, const crypto::MinisignKey& key,
                                 const update::Version& version)
{
    const auto package = update::check_staged(o.staging, o.running, o.package_file, key);
    if (!package) {
        return false;
    }
    const auto making = o.kept / "trial.new";
    std::error_code ec;
    fs::remove_all(making, ec);
    if (!fs::create_directory(making, ec)) {
        return false;
    }
    const bool whole = copy_checked(package->path, making / ("replaced." + kind_of(o.package_file)), package->sha256)
                       && util::write_file_atomically(making / "version", version.text() + "\n")
                       && util::write_file_atomically(making / "replaced", o.running.text() + "\n")
                       && util::write_file_atomically(making / "starts", "0\n")
                       && util::write_file_atomically(making / "before", o.installed() + "\n");
    if (whole) {
        fs::rename(making, o.kept / "trial", ec);
    }
    if (!whole || ec) {
        fs::remove_all(making, ec);
        return false;
    }
    return true;
}

}  // namespace

ServiceInstaller::ServiceInstaller(update::Version running) : ServiceInstaller(std::move(running), Options{}) {}

ServiceInstaller::ServiceInstaller(update::Version running, Options options)
    : running_(std::move(running)), options_(std::move(options))
{
    if (options_.set_up) {
        std::error_code ec;
        fs::create_directories(options_.staging, ec);
    }
}

std::string ServiceInstaller::why_not() const
{
    if (!options_.set_up || ::access(options_.staging.c_str(), W_OK) != 0) {
        return "This machine was not set up to update itself. Update it by hand.";
    }
    return {};
}

void ServiceInstaller::install(std::function<void(std::string)> done)
{
    start(k_update_service, [this, done = std::move(done)](bool installed) {
        if (installed) {
            done({});
            return;
        }
        const auto why = update::read_plain_file(options_.kept / "failed", k_max_text);
        done(why && !first_line(*why).empty() ? first_line(*why) : "The update could not be installed.");
    });
}

bool ServiceInstaller::on_trial() const
{
    return version_in(options_.kept / "trial" / "version") == running_;
}

void ServiceInstaller::passed(std::function<void(bool kept)> done)
{
    start(k_passed_service, std::move(done));
}

std::optional<update::Version> ServiceInstaller::went_back_from() const
{
    return version_in(options_.kept / "went-back");
}

std::optional<update::Version> ServiceInstaller::version_in(const fs::path& file) const
{
    const auto text = update::read_plain_file(file, k_max_text);
    return text ? update::parse_version(first_line(*text)) : std::nullopt;
}

void ServiceInstaller::start(std::string_view service, std::function<void(bool)> done)
{
    QStringList arguments;
    for (std::size_t i = 1; i < options_.start.size(); ++i) {
        arguments << q(options_.start[i]);
    }
    arguments << QString::fromUtf8(service);
    auto* process = new QProcess(&processes_);
    process->setProcessChannelMode(QProcess::ForwardedChannels);
    QObject::connect(process, &QProcess::finished, process, [process, done](int status, QProcess::ExitStatus how) {
        process->deleteLater();
        done(how == QProcess::NormalExit && status == 0);
    });
    QObject::connect(process, &QProcess::errorOccurred, process, [process, done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {  // any other ends it, and is told then
            process->deleteLater();
            done(false);
        }
    });
    process->start(q(options_.start.front()), arguments);
}

std::string install_staged(InstallStaged o)
{
    const auto kind = kind_of(o.package_file);
    if (!o.key || kind.empty()) {
        return "This build of SeventhSlide cannot update itself.";
    }
    if (!o.installed) {
        o.installed = [kind] { return package_installed(kind); };
    }
    const auto request = update::staged_request(o.staging);
    if (!request) {
        return "No update is staged.";
    }
    // Installed by hand meanwhile: the machine starts again as it.
    if (request->version == o.running) {
        return {};
    }
    if (!(request->version > o.running)) {
        return "SeventhSlide " + request->version.text() + " is not newer than " + o.running.text() + ".";
    }
    const auto package = update::check_staged(o.staging, request->version, o.package_file, *o.key);
    if (!package) {
        return "SeventhSlide " + request->version.text() + " was not signed with SeventhSlide's release key.";
    }
    // Without the version it replaces, nothing is there to go back to: not
    // the one an earlier update kept either.
    std::error_code ec;
    fs::remove_all(o.kept / "trial", ec);
    if (request->replaces && (*request->replaces != o.running || !keep_replaced(o, *o.key, request->version))) {
        return "The version to go back to could not be kept: the disk may be full.";
    }
    const int status = QProcess::execute(q(o.helper), {q(package->path.string()), q(package->sha256), q(kind)});
    if (status != 0) {
        fs::remove_all(o.kept / "trial", ec);
        return "SeventhSlide " + request->version.text() + " could not be installed. The system's log says why.";
    }
    fs::remove(o.kept / "went-back", ec);
    if (fs::exists(o.kept / "trial", ec)) {
        (void)util::write_file_atomically(o.kept / "trial" / "installed", o.installed() + "\n");
    }
    return {};
}

bool asks_for_install_update(int argc, char** argv)
{
    return argc > 1 && std::string(argv[1]) == "--install-update";
}

int run_install_update(int argc, char** argv)
{
    const QCoreApplication app(argc, argv);
    if (argc != 2 || ::geteuid() != 0) {
        std::cerr << "seventhslide --install-update is for a signage machine's own service, as root.\n";
        return 2;
    }
    ::umask(022);
    InstallStaged options;
    const auto version = update::parse_version(version_string());
    options.running = version.value_or(update::Version{});
    // A build of no release's version cannot tell what is newer.
    if (version && update_check_enabled()) {
        options.package_file = package_file();
    }
    options.key = update::release_key();
    std::error_code ec;
    fs::create_directories(options.kept, ec);
    fs::remove(options.kept / "failed", ec);
    const auto why = install_staged(options);
    if (why.empty()) {
        return 0;
    }
    std::cerr << why << '\n';
    (void)util::write_file_atomically(options.kept / "failed", why + "\n");
    return 1;
}

}  // namespace seventhslide::machine
