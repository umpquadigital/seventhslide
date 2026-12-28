#include "sync_off.hpp"

#include "entry_error.hpp"
#include "font_controller.hpp"
#include "library_controller.hpp"
#include "library_registry_controller.hpp"
#include "session_facade.hpp"

#include <seventhslide/library/library.hpp>
#include <seventhslide/library/machine_store.hpp>

#include <QCoreApplication>

#include <fstream>
#include <string>
#include <system_error>

namespace seventhslide::app {

namespace fs = std::filesystem;

fs::path arriving_mark(const fs::path& root)
{
    return library::sync_root(root) / "arriving";
}

fs::path viewing_mark(const fs::path& root)
{
    return library::sync_root(root) / "viewing";
}

fs::path told_mark(const fs::path& root)
{
    return library::sync_root(root) / "told";
}

fs::path joined_again_mark(const fs::path& root)
{
    return library::sync_root(root) / "joined_again";
}

bool set_mark(const fs::path& mark, const char* what)
{
    const bool wanted = *what != '\0';
    if (wanted) {
        std::ofstream(mark) << what;
    } else {
        std::error_code ec;
        fs::remove(mark, ec);
    }
    if (has_mark(mark) == wanted) {
        return true;
    }
    qWarning("SeventhSlide: %s could not be %s", mark.string().c_str(), wanted ? "made" : "removed");
    return false;
}

bool has_mark(const fs::path& mark)
{
    std::error_code ec;
    return fs::exists(mark, ec);
}

std::string mark_says(const fs::path& mark)
{
    std::string word;
    std::ifstream(mark) >> word;
    return word;
}

bool has_sync_folder(const fs::path& root)
{
    std::error_code ec;
    return fs::exists(library::sync_root(root), ec) || ec;
}

QString sync_is_off(SessionFacade& facade, const std::exception& why)
{
    const auto entry_of = [&facade](const std::string& id) {
        const auto* registry = facade.open_library().registry();
        return registry != nullptr ? registry->find(id) : nullptr;
    };
    facade.set_read_only_check([entry_of](const std::string& id) {
        const auto* entry = entry_of(id);
        return entry != nullptr && has_mark(viewing_mark(entry->root));
    });
    facade.libraries()->set_open_check([entry_of](const std::string& id) {
        const auto* entry = entry_of(id);
        return entry != nullptr && has_mark(arriving_mark(entry->root))
                   ? QCoreApplication::translate("SyncOff", "This library is still on its way from the other "
                                                            "computers, and sync is off. It can be opened once "
                                                            "sync is on again and it has arrived.")
                   : QString();
    });
    const auto made_here = [&facade] {
        const auto* registry = facade.open_library().registry();
        const auto* entry = registry != nullptr ? registry->active() : nullptr;
        return entry == nullptr || !has_sync_folder(entry->root);
    };
    facade.fonts()->set_may_take_shipped(made_here);
    facade.library()->set_may_take_shipped(made_here);

    const auto reason = message_for_operator(why);
    facade.set_sync_off(reason);
    // machine.json's own trouble is told with the other files' (store_problems.hpp).
    const auto* machine = facade.open_library().machine_store();
    if (machine == nullptr || !machine->store_file().refusing()) {
        facade.tell_at_start(
            QCoreApplication::translate("SyncOff", "Sync is off. %1").arg(reason));
    }
    return reason;
}

}  // namespace seventhslide::app
