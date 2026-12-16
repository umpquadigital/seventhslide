#include <seventhslide/render/application_end.hpp>

#include <QCoreApplication>
#include <QtGlobal>

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace seventhslide::render {
namespace {

/// How long the application's end waits, for everything together.
constexpr auto k_limit = std::chrono::seconds(5);

struct Wait {
    const char* what;
    std::function<bool(std::chrono::milliseconds)> finish;
};

struct Waits {
    std::mutex mu;
    std::vector<Wait> list;
};

/// Never destroyed, as what it holds outlives the application.
Waits& waits()
{
    static auto* const w = new Waits;
    return *w;
}

/// The post routine: each wait in turn, in the time left.
void finish_all()
{
    std::vector<Wait> list;
    {
        const std::lock_guard lock(waits().mu);
        list = waits().list;
    }
    const auto until = std::chrono::steady_clock::now() + k_limit;
    for (const Wait& wait : list) {
        const auto left = std::max(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       until - std::chrono::steady_clock::now()),
                                   std::chrono::milliseconds(0));
        if (!wait.finish(left)) {
            qWarning("SeventhSlide: %s as the program ended", wait.what);
        }
    }
}

}  // namespace

void wait_at_application_end(const char* what,
                             std::function<bool(std::chrono::milliseconds)> finish)
{
    const std::lock_guard lock(waits().mu);
    if (waits().list.empty()) {
        qAddPostRoutine(&finish_all);
    }
    waits().list.push_back({what, std::move(finish)});
}

}  // namespace seventhslide::render
