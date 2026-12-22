#include "store_problems.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QtLogging>

namespace seventhslide::app {
namespace {

using State = library::StoreFileRead::State;

QString shown(const library::JsonStoreFile& file)
{
    return QDir::toNativeSeparators(QString::fromStdU16String(file.path().u16string()));
}

/// ``file``'s problem not told yet, logged in the file system's or the
/// reader's words.
std::optional<State> take(const library::JsonStoreFile& file)
{
    const auto problem = file.take_problem_to_tell();
    if (!problem) {
        return std::nullopt;
    }
    qWarning("SeventhSlide: %s is left as it is, and nothing is saved in it: %s",
             qPrintable(shown(file)), problem->error.c_str());
    return problem->state;
}

/// ``file``'s problem not told yet, worded by ``damaged`` or ``unreadable``
/// (each with ``%1`` for the file).
std::optional<QString> tell(const library::JsonStoreFile& file,
                            const char* damaged,
                            const char* unreadable)
{
    const auto state = take(file);
    if (!state) {
        return std::nullopt;
    }
    const char* text = *state == State::Damaged ? damaged : unreadable;
    return QCoreApplication::translate("StoreProblem", text).arg(shown(file));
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

std::optional<QString> store_problem_to_tell(const library::TimerRunStore& store)
{
    return tell(store.store_file(),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps how this computer's timers run, %1, is "
                                  "damaged. It is left as it is, and running timers are lost when "
                                  "SeventhSlide closes until the file is put right or moved aside."),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps how this computer's timers run, %1, cannot be "
                                  "read. It is left as it is, and running timers are lost when "
                                  "SeventhSlide closes until the file can be read or is moved aside."));
}

std::optional<QString> store_problem_to_tell(const library::MachineStore& store)
{
    if (!take(store.store_file())) {
        return std::nullopt;
    }
    return QString::fromStdString(store.load_error()) + u' '
           + QCoreApplication::translate("StoreProblem",
                                         "Until then sync is off, and changes to this computer's settings last "
                                         "only until SeventhSlide is closed.");
}

std::optional<QString> store_problem_to_tell(const library::ApiTokenStore& store)
{
    // Read as no tokens, so every program that uses one is refused: the
    // operator should know why. Its tokens are read first: a file that is
    // JSON can still be damaged as a list of tokens, or a newer build's.
    if (const auto& newer = store.newer_refusal(); !newer.empty()) {
        // Not damaged: the newer SeventhSlide that wrote it reads it.
        if (!take(store.store_file())) {
            return std::nullopt;
        }
        return QString::fromStdString(newer) + u' '
               + QCoreApplication::translate("StoreProblem",
                                             "No token works in this build, and none can be made or revoked.");
    }
    return tell(store.store_file(),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps this computer's API tokens, %1, is damaged. It "
                                  "is left as it is, and until the file is put right or moved aside "
                                  "no token works, and none can be made or revoked."),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps this computer's API tokens, %1, cannot be read. "
                                  "It is left as it is, and until the file can be read or is moved "
                                  "aside no token works, and none can be made or revoked."));
}

std::optional<QString> store_problem_to_tell(const link::Reach& reach)
{
    return tell(reach.store_file(),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps the addresses typed for other computers, %1, is "
                                  "damaged. It is left as it is, and addresses are not kept until the "
                                  "file is put right or moved aside."),
                QT_TRANSLATE_NOOP("StoreProblem",
                                  "The file that keeps the addresses typed for other computers, %1, "
                                  "cannot be read. It is left as it is, and addresses are not kept "
                                  "until the file can be read or is moved aside."));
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
