#pragma once

// How a command typed in a terminal reaches the SeventhSlide running with the
// same data folder: the server's (``seventhslide --server status``) and a
// signage machine's (``seventhslide --signage join``). A local socket, this
// user's only, beside the data (``<data>/control``; on Windows, and where
// that path is too long for a socket, a name made from the data folder's
// path). One request, one reply, each a JSON frame as the link sends them
// (``frames.hpp``). What a request asks is the host's to answer.
//
// Seam: Qt Network (QLocalServer, QLocalSocket).

#include <QLocalServer>
#include <QObject>
#include <QString>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace seventhslide::link {

/// The reply to a request that was refused or failed: ``why``, in words for
/// people.
[[nodiscard]] inline nlohmann::json failure(const std::string& why)
{
    return {{"ok", false}, {"error", why}};
}

/// The name the commands find the program running with ``data`` by; a name
/// made from the path begins with ``prefix`` ("seventhslide-server").
[[nodiscard]] QString local_control_name(const std::filesystem::path& data, std::string_view prefix);

class LocalControl final : public QObject {
    Q_OBJECT
public:
    /// How a request is answered: once, now or later, by calling ``reply``.
    using Answer = std::function<void(const nlohmann::json& request, std::function<void(nlohmann::json)> reply)>;

    explicit LocalControl(Answer answer, QObject* parent = nullptr);

    /// Take requests at ``name``. One left there is taken over: the host
    /// holds its data folder's lock, so it is from one that stopped without
    /// tidying up. Throws ``std::runtime_error`` when the socket cannot be had.
    void listen(const QString& name);

private:
    Answer answer_;
    QLocalServer local_;
};

/// Nothing takes requests at the name asked.
struct NobodyListening : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// Ask what listens at ``name`` and wait up to ``timeout_ms`` for its reply.
/// Throws ``NobodyListening`` when nothing takes it, ``std::runtime_error``
/// when what did gave no answer.
[[nodiscard]] nlohmann::json ask_local(const QString& name, const nlohmann::json& request,
                                       int timeout_ms = 120000);

}  // namespace seventhslide::link
