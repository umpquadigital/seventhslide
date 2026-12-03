#pragma once

// Whether what each signage machine was sent is what this computer would
// send it now: Up to date, or Changes not sent.
//
// Worked out by making each machine's edition (EditionMaker), one machine at
// a time, when what it was sent or the library changed; a moment after, as
// changes come many at once.
//
// Seam: Qt Core. Call on the GUI thread.

#include <QObject>
#include <QTimer>

#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace seventhslide::app {

class EditionMaker;

class EditionComparer final : public QObject {
    Q_OBJECT

public:
    /// What a machine was sent: edition ``edition`` of program ``program``.
    struct Sent {
        std::int64_t program = 0;
        std::string edition;

        friend bool operator==(const Sent&, const Sent&) = default;
    };

    /// Compares with what ``maker``, which outlives it, makes.
    explicit EditionComparer(EditionMaker& maker, QObject* parent = nullptr);

    /// What each machine was sent, by machine: those of programs the library
    /// has.
    void set_sent(std::map<std::string, Sent> sent);
    /// The library changed, here or by sync.
    void library_changed();

    /// Whether edition ``edition`` is what this computer would send
    /// ``machine``; none while that is not known.
    [[nodiscard]] std::optional<bool> up_to_date(const std::string& machine, const std::string& edition) const;

signals:
    /// What ``up_to_date`` says may have changed.
    void compared();

private:
    /// Compare the next machine there is to compare.
    void next();

    EditionMaker& maker_;
    std::map<std::string, Sent> sent_;
    /// Bumped as the library changes.
    std::uint64_t library_ = 0;
    /// What came of a machine's last comparison: of ``sent``, with the
    /// library as it was (``library``); ``same`` none when not known.
    struct Compared {
        Sent sent;
        std::uint64_t library = 0;
        std::optional<bool> same;
    };
    std::map<std::string, Compared> compared_;
    bool running_ = false;
    bool news_ = false;
    QTimer soon_;
};

}  // namespace seventhslide::app
