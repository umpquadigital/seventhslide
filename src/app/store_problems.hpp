#pragma once

// What the operator is told when a file this computer keeps for itself (the
// destinations, the console, the Audio Mixer's levels, how its timers run, its
// settings, the API's tokens, the addresses typed for other computers) is
// there but cannot be read, or is damaged.
//
// Such a file is never written over (library::JsonStoreFile), so what it
// holds is not lost; but nothing changed meanwhile is saved, and the operator
// should know why, once, rather than at every change. The messages go out
// through ``errorOccurred``, as every failure with no command to answer does.
// The file system's or the reader's own words go to the log.
//
// Translated in a context of their own, "StoreProblem", as they belong to no
// one class.
//
// Seam: Qt Core. Call on the thread the store is used on: the GUI thread, but
// for the timers' (TimersController).

#include <seventhslide/library/api_token_store.hpp>
#include <seventhslide/library/audio_mix_store.hpp>
#include <seventhslide/library/console_store.hpp>
#include <seventhslide/library/destination_store.hpp>
#include <seventhslide/library/machine_store.hpp>
#include <seventhslide/library/timer_run_store.hpp>
#include <seventhslide/link/reach.hpp>

#include <QString>

#include <optional>
#include <string>

namespace seventhslide::app {

/// What is wrong with ``store``'s file, for the operator: a sentence the first
/// time it is found unreadable or damaged (``JsonStoreFile::take_problem_to_tell``),
/// saying it is left as it is and what to do; nothing after that, nor while it
/// is fine.
[[nodiscard]] std::optional<QString> store_problem_to_tell(const library::DestinationStore& store);
[[nodiscard]] std::optional<QString> store_problem_to_tell(const library::ConsoleStore& store);
[[nodiscard]] std::optional<QString> store_problem_to_tell(const library::AudioMixStore& store);
[[nodiscard]] std::optional<QString> store_problem_to_tell(const library::TimerRunStore& store);
[[nodiscard]] std::optional<QString> store_problem_to_tell(const library::MachineStore& store);
[[nodiscard]] std::optional<QString> store_problem_to_tell(const library::ApiTokenStore& store);
[[nodiscard]] std::optional<QString> store_problem_to_tell(const link::Reach& reach);

/// What the operator is told when a change to ``store`` was not saved: why,
/// the first time its file refused one (``store_problem_to_tell``), and
/// nothing after that; ``could_not`` for any other failure, each time.
template <class Store>
[[nodiscard]] std::optional<QString> store_write_failure(const Store& store, QString could_not)
{
    if (!store.store_file().refusing()) {
        return could_not;
    }
    return store_problem_to_tell(store);
}

/// Keep ``mix`` in ``store`` under ``key``: nothing when it was saved;
/// otherwise what to tell the operator, empty when they have been told
/// already.
[[nodiscard]] std::optional<QString> save_mix_in(library::AudioMixStore& store,
                                                 const std::string& key,
                                                 const library::LibraryMix& mix);
/// What the operator is told when a show's levels could not be saved to
/// ``where``.
[[nodiscard]] QString mix_not_saved_to(const QString& where);

}  // namespace seventhslide::app
