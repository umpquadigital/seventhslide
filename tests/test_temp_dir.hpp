#pragma once

// A fresh directory for one test, removed when it goes out of scope.
//
// Its path is the real one (macOS's /var is a link to /private/var; Windows'
// temp folder may be C:\Users\RUNNER~1), as the app resolves the paths it
// keeps.

#include <QDir>
#include <QTemporaryDir>

#include <filesystem>
#include <stdexcept>
#include <string>

namespace seventhslide::test {

class TempDir {
    QTemporaryDir dir_{QDir::tempPath() + QStringLiteral("/seventhslide-test-XXXXXX")};

public:
    TempDir()
    {
        if (!dir_.isValid()) {
            throw std::runtime_error("no temporary directory: " + dir_.errorString().toStdString());
        }
    }

    const std::filesystem::path path{std::filesystem::canonical(QDir(dir_.path()).filesystemPath())};
};

}  // namespace seventhslide::test
