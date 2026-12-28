#include "seventhslide/link/fetch_table.hpp"

#include <algorithm>
#include <utility>

namespace seventhslide::link {
namespace {

/// Whether ``names``, a sorted map, has a key starting with ``prefix``.
template <typename Map>
bool any_starting(const Map& names, const std::string& prefix)
{
    const auto it = names.lower_bound(prefix);
    return it != names.end() && it->first.starts_with(prefix);
}

}  // namespace

const FetchTable::Library* FetchTable::library(const std::string& uid) const
{
    const auto it = libraries_.find(uid);
    return it != libraries_.end() ? &it->second : nullptr;
}

const FetchTable::Answers* FetchTable::answers(const std::string& library, Owner by) const
{
    const auto* lib = this->library(library);
    if (lib == nullptr) {
        return nullptr;
    }
    const auto it = lib->answers.find(by);
    return it != lib->answers.end() ? &it->second : nullptr;
}

bool FetchTable::claim(const std::string& library, const std::string& item, Owner by, Time now, Stage stage)
{
    const auto [it, added] = libraries_[library].fetching.try_emplace(item, Fetch{by, stage, now});
    return added || it->second.owner == by;
}

void FetchTable::release(const std::string& library, const std::string& item, Owner by)
{
    const auto lib = libraries_.find(library);
    if (lib == libraries_.end()) {
        return;
    }
    const auto it = lib->second.fetching.find(item);
    if (it != lib->second.fetching.end() && it->second.owner == by) {
        lib->second.fetching.erase(it);
    }
}

void FetchTable::stored(const std::string& library, const std::string& item)
{
    const auto lib = libraries_.find(library);
    if (lib == libraries_.end()) {
        return;
    }
    const auto it = lib->second.fetching.find(item);
    if (it != lib->second.fetching.end() && it->second.stage == Stage::Storing) {
        lib->second.fetching.erase(it);
    }
}

std::set<std::string> FetchTable::release_all(Owner by, const std::string* library)
{
    std::set<std::string> out;
    for (auto& [uid, lib] : libraries_) {
        if (library != nullptr && uid != *library) {
            continue;
        }
        for (auto it = lib.fetching.begin(); it != lib.fetching.end();) {
            if (it->second.owner != by) {
                ++it;
                continue;
            }
            out.insert(uid);
            if (it->second.stage == Stage::Storing) {
                it->second.owner = link();
                ++it;
            } else {
                it = lib.fetching.erase(it);
            }
        }
        lib.answers.erase(by);
    }
    return out;
}

bool FetchTable::move(const std::string& library, const std::string& item, Owner by, Stage stage, Time now, Owner to)
{
    const auto lib = libraries_.find(library);
    if (lib == libraries_.end()) {
        return false;
    }
    const auto it = lib->second.fetching.find(item);
    if (it == lib->second.fetching.end() || it->second.owner != by) {
        return false;
    }
    it->second.stage = stage;
    it->second.since = now;
    if (to != nullptr) {
        it->second.owner = to;
    }
    return true;
}

void FetchTable::storing(const std::string& library, const std::string& item, Owner by, Time now)
{
    libraries_[library].fetching.insert_or_assign(item, Fetch{by, Stage::Storing, now});
}

void FetchTable::forget(const std::string& library)
{
    const auto lib = libraries_.find(library);
    if (lib == libraries_.end()) {
        return;
    }
    // What is being written ends when the write does.
    std::erase_if(lib->second.fetching, [](const auto& f) { return f.second.stage != Stage::Storing; });
    if (lib->second.fetching.empty()) {
        libraries_.erase(lib);
    } else {
        lib->second.ours.clear();
        lib->second.tried.clear();
        lib->second.failing.clear();
        lib->second.answers.clear();
    }
}

bool FetchTable::claimed(const std::string& library, const std::string& item) const
{
    return find(library, item) != nullptr;
}

const FetchTable::Fetch* FetchTable::find(const std::string& library, const std::string& item) const
{
    const auto* lib = this->library(library);
    if (lib == nullptr) {
        return nullptr;
    }
    const auto it = lib->fetching.find(item);
    return it != lib->fetching.end() ? &it->second : nullptr;
}

bool FetchTable::holds(const std::string& library, const std::string& item, Owner by, Stage stage) const
{
    const auto* fetch = find(library, item);
    return fetch != nullptr && fetch->owner == by && fetch->stage == stage;
}

std::vector<std::pair<std::string, FetchTable::Stage>> FetchTable::held_by(Owner by, const std::string& library) const
{
    std::vector<std::pair<std::string, Stage>> out;
    if (const auto* lib = this->library(library)) {
        for (const auto& [item, fetch] : lib->fetching) {
            if (fetch.owner == by) {
                out.emplace_back(item, fetch.stage);
            }
        }
    }
    return out;
}

bool FetchTable::any(Owner by, const std::string& library, const std::string& prefix, unsigned stages) const
{
    const auto* lib = this->library(library);
    if (lib == nullptr) {
        return false;
    }
    for (auto it = lib->fetching.lower_bound(prefix); it != lib->fetching.end() && it->first.starts_with(prefix);
         ++it) {
        if (it->second.owner == by && (stages & bit(it->second.stage)) != 0) {
            return true;
        }
    }
    return false;
}

bool FetchTable::any(Owner by) const
{
    return std::ranges::any_of(libraries_, [by](const auto& lib) {
        return std::ranges::any_of(lib.second.fetching, [by](const auto& f) { return f.second.owner == by; });
    });
}

bool FetchTable::empty() const
{
    return std::ranges::all_of(libraries_, [](const auto& lib) { return lib.second.fetching.empty(); });
}

void FetchTable::say(const std::string& library, Owner by, const std::string& item, Said what)
{
    libraries_[library].answers[by].said[item] |= flag(what);
}

unsigned FetchTable::said(const std::string& library, Owner by, const std::string& item) const
{
    const auto* a = answers(library, by);
    if (a == nullptr) {
        return 0;
    }
    const auto it = a->said.find(item);
    return it != a->said.end() ? it->second : 0;
}

std::size_t FetchTable::count(const std::string& library, Owner by, Said what) const
{
    const auto* a = answers(library, by);
    if (a == nullptr) {
        return 0;
    }
    return static_cast<std::size_t>(
        std::ranges::count_if(a->said, [what](const auto& s) { return (s.second & flag(what)) != 0; }));
}

namespace {

/// Take ``flags`` off every item in ``said``; whether any had them.
bool take_off(std::map<std::string, unsigned>& said, unsigned flags)
{
    bool any = false;
    for (auto it = said.begin(); it != said.end();) {
        any = any || (it->second & flags) != 0;
        it->second &= ~flags;
        it = it->second == 0 ? said.erase(it) : std::next(it);
    }
    return any;
}

}  // namespace

void FetchTable::new_have(const std::string& library, Owner by)
{
    const auto lib = libraries_.find(library);
    if (lib == libraries_.end()) {
        return;
    }
    const auto it = lib->second.answers.find(by);
    if (it == lib->second.answers.end()) {
        return;
    }
    take_off(it->second.said, flag(Said::Missing) | flag(Said::Unanswered));
    it->second.came.clear();
    it->second.quiet = false;
}

bool FetchTable::lift(const std::string& library, Owner by, const std::string& item, Said what)
{
    if ((said(library, by, item) & flag(what)) == 0) {
        return false;
    }
    auto& by_item = libraries_[library].answers[by].said;
    const auto it = by_item.find(item);
    it->second &= ~flag(what);
    if (it->second == 0) {
        by_item.erase(it);
    }
    return true;
}

void FetchTable::answered_late(const std::string& library, Owner by)
{
    const auto lib = libraries_.find(library);
    if (lib == libraries_.end()) {
        return;
    }
    const auto it = lib->second.answers.find(by);
    if (it == lib->second.answers.end()) {
        return;
    }
    // Taken as missing for want of an answer: not said missing.
    for (auto s = it->second.said.begin(); s != it->second.said.end();) {
        if ((s->second & flag(Said::Unanswered)) != 0) {
            s->second &= ~(flag(Said::Missing) | flag(Said::Unanswered));
        }
        s = s->second == 0 ? it->second.said.erase(s) : std::next(s);
    }
    it->second.quiet = false;
}

bool FetchTable::store_changed(const std::string& library, Owner by)
{
    const auto lib = libraries_.find(library);
    if (lib == libraries_.end()) {
        return false;
    }
    const auto it = lib->second.answers.find(by);
    return it != lib->second.answers.end() && take_off(it->second.said, flag(Said::NotYet));
}

void FetchTable::came(const std::string& library, Owner by, const std::string& prefix)
{
    libraries_[library].answers[by].came.insert(prefix);
}

void FetchTable::set_quiet(const std::string& library, Owner by)
{
    libraries_[library].answers[by].quiet = true;
}

bool FetchTable::quiet(const std::string& library, Owner by) const
{
    const auto* a = answers(library, by);
    return a != nullptr && a->quiet;
}

void FetchTable::not_kept(const std::string& library, const std::string& item, std::string why, Time now)
{
    auto& lib = libraries_[library];
    if (!lib.tried.empty() || !lib.failing.empty()) {
        lib.failing = why;
    }
    const bool again = lib.tried.erase(item) > 0;
    lib.ours.insert_or_assign(item, Trouble{now, std::move(why), again});
}

bool FetchTable::kept(const std::string& library, const std::string& item)
{
    const auto lib = libraries_.find(library);
    if (lib == libraries_.end()) {
        return false;
    }
    lib->second.tried.erase(item);
    return !std::exchange(lib->second.failing, {}).empty();
}

std::string FetchTable::failing(const std::string& library) const
{
    const auto* lib = this->library(library);
    return lib != nullptr ? lib->failing : std::string();
}

FetchTable::Lifted FetchTable::lift_ours(Time now, std::chrono::milliseconds soon, std::chrono::milliseconds longest)
{
    Lifted lifted;
    for (auto& [uid, lib] : libraries_) {
        std::erase_if(lib.tried, [&](const auto& each) { return now - each.second >= longest; });
        if (lib.ours.empty() && lib.tried.empty() && !std::exchange(lib.failing, {}).empty()) {
            lifted.kept.insert(uid);
        }
        for (auto it = lib.ours.begin(); it != lib.ours.end();) {
            if (now - it->second.since >= (it->second.again ? longest : soon)) {
                lifted.asked.insert(uid);
                lib.tried.insert_or_assign(it->first, now);
                it = lib.ours.erase(it);
            } else {
                ++it;
            }
        }
    }
    return lifted;
}

std::string FetchTable::trouble(const std::string& library) const
{
    const auto* lib = this->library(library);
    if (lib == nullptr) {
        return {};
    }
    const Trouble* newest = nullptr;
    for (const auto& [item, trouble] : lib->ours) {
        if (newest == nullptr || newest->since < trouble.since) {
            newest = &trouble;
        }
    }
    return newest != nullptr ? newest->why : std::string();
}

bool FetchTable::has_trouble(const std::string& library, std::initializer_list<std::string_view> but) const
{
    const auto* lib = this->library(library);
    return lib != nullptr && std::ranges::any_of(lib->ours, [&](const auto& each) {
               return std::ranges::none_of(but, [&](auto prefix) { return each.first.starts_with(prefix); });
           });
}

bool FetchTable::troubled(const std::string& library, const std::string& item) const
{
    const auto* lib = this->library(library);
    return lib != nullptr && lib->ours.contains(item);
}

bool FetchTable::blocked(const std::string& library, Owner by, const std::string& item) const
{
    return said(library, by, item) != 0 || troubled(library, item);
}

bool FetchTable::stopped(const std::string& library, Owner by, const std::string& prefix, bool in_turn) const
{
    const auto* lib = this->library(library);
    if (lib == nullptr) {
        return false;
    }
    if (in_turn && any_starting(lib->ours, prefix)) {
        return true;
    }
    const auto* a = answers(library, by);
    if (a == nullptr) {
        return false;
    }
    const auto all_stop = flag(Said::Refused) | (in_turn ? 0U : flag(Said::NotYet));
    bool missing = false;
    for (auto it = a->said.lower_bound(prefix); it != a->said.end() && it->first.starts_with(prefix); ++it) {
        if ((it->second & all_stop) != 0) {
            return true;
        }
        missing = missing || (it->second & (flag(Said::Missing) | flag(Said::Unanswered))) != 0;
    }
    return missing && !a->came.contains(prefix);
}

}  // namespace seventhslide::link
