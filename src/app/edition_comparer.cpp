#include "edition_comparer.hpp"

#include "edition_maker.hpp"

#include <algorithm>
#include <memory>
#include <utility>

namespace seventhslide::app {
namespace {

constexpr int k_soon_ms = 300;

}  // namespace

EditionComparer::EditionComparer(EditionMaker& maker, QObject* parent) : QObject(parent), maker_(maker)
{
    soon_.setSingleShot(true);
    soon_.setInterval(k_soon_ms);
    connect(&soon_, &QTimer::timeout, this, &EditionComparer::next);
}

void EditionComparer::set_sent(std::map<std::string, Sent> sent)
{
    if (sent == sent_) {
        return;
    }
    sent_ = std::move(sent);
    std::erase_if(compared_, [this](const auto& entry) { return !sent_.contains(entry.first); });
    soon_.start();
}

void EditionComparer::library_changed()
{
    ++library_;
    soon_.start();
}

std::optional<bool> EditionComparer::up_to_date(const std::string& machine, const std::string& edition) const
{
    const auto it = compared_.find(machine);
    return it != compared_.end() && it->second.sent.edition == edition && it->second.library == library_
               ? it->second.same
               : std::nullopt;
}

void EditionComparer::next()
{
    if (running_) {
        return;
    }
    const auto due = std::ranges::find_if(sent_, [this](const auto& entry) {
        const auto was = compared_.find(entry.first);
        return was == compared_.end() || was->second.sent != entry.second || was->second.library != library_;
    });
    if (due == sent_.end()) {
        if (std::exchange(news_, false)) {
            emit compared();
        }
        return;
    }
    running_ = true;
    maker_.make(due->second.program, due->first,
                [this, machine = due->first, sent = due->second, library = library_](
                    const std::shared_ptr<const signage::Edition>& edition, const QString& /*why*/) {
                    running_ = false;
                    if (sent_.contains(machine)) {
                        // Not made, or with a file not here yet: not known.
                        compared_[machine] = {sent, library,
                                              edition && edition->missing.empty()
                                                  ? std::optional(edition->hash == sent.edition)
                                                  : std::nullopt};
                        news_ = true;
                    }
                    if (!soon_.isActive()) {
                        next();
                    }
                });
}

}  // namespace seventhslide::app
