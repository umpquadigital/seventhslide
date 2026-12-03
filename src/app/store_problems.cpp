#include "store_problems.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QtLogging>

namespace seventhslide::app {
namespace {

using State = library::StoreFileRead::State;

/// ``file``'s problem not told yet, worded by ``damaged`` or ``unreadable``
/// (each with ``%1`` for the file), and logged in the file system's or the
/// reader's words.
std::optional<QString> tell(const library::JsonStoreFile& file,
                            const char* damaged,
                            const char* unreadable)
{
    const auto problem = file.take_problem_to_tell();
    if (!problem) {
        return std::nullopt;
    }
    const auto shown = QDir::toNativeSeparators(QString::fromStdU16String(file.path().u16string()));
    qWarning("SeventhSlide: %s is left as it is, and nothing is saved in it: %s",
             qPrintable(shown), problem->error.c_str());
    const char* text = problem->state == State::Damaged ? damaged : unreadable;
    return QCoreApplication::translate("StoreProblem", text).arg(shown);
}

}  // namespace

std::optional<QString> store_problem_to_tell(const library::DestinationStore& store)
{
    return tell(store.store_file(),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps this computer's output destinations, %1, is "
                                  "damaged. It is left as it is, and changes to them are not saved "
                                  "until the file is put right or moved aside."),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps this computer's output destinations, %1, "
                                  "cannot be read. It is left as it is, and changes to them are not "
                                  "saved until the file can be read or is moved aside."));
}

std::optional<QString> store_problem_to_tell(const library::ConsoleStore& store)
{
    return tell(store.store_file(),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps this computer's Preview stacks, %1, is "
                                  "damaged. It is left as it is, and changes to them are not saved "
                                  "until the file is put right or moved aside."),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps this computer's Preview stacks, %1, cannot be "
                                  "read. It is left as it is, and changes to them are not saved "
                                  "until the file can be read or is moved aside."));
}

std::optional<QString> store_problem_to_tell(const library::AudioMixStore& store)
{
    return tell(store.store_file(),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps this computer's Audio Mixer levels, %1, is "
                                  "damaged. It is left as it is, and changes to them are not saved "
                                  "until the file is put right or moved aside."),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps this computer's Audio Mixer levels, %1, "
                                  "cannot be read. It is left as it is, and changes to them are not "
                                  "saved until the file can be read or is moved aside."));
}

std::optional<QString> save_mix_in(library::AudioMixStore& store,
                                   const std::string& key,
                                   const library::LibraryMix& mix)
{
    if (store.save(key, mix)) {
        return std::nullopt;
    }
    return store_write_failure(store,
                               mix_not_saved_to(QString::fromStdString(store.file().string())))
        .value_or(QString());
}

QString mix_not_saved_to(const QString& where)
{
    return QCoreApplication::translate("StoreProblem", "Could not save the Audio Mixer's levels to %1")
        .arg(where);
}

}  // namespace seventhslide::app
