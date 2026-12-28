#include "fault_store.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/util/atomic_file.hpp>
#include <seventhslide/util/read_file.hpp>

#include <algorithm>
#include <charconv>
#include <exception>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <type_traits>

namespace seventhslide::test {

namespace {

using sync::Numbered;

const char* folder_of(Numbered kind)
{
    switch (kind) {
    case Numbered::Changes:
        return "changes";
    case Numbered::Log:
        return "log";
    }
    return "changes";
}

/// What the folder calls a file of ``kind`` in its messages.
const char* what_of(Numbered kind)
{
    switch (kind) {
    case Numbered::Changes:
        return "A sync change file";
    case Numbered::Log:
        return "A shared log entry";
    }
    return "A sync file";
}

constexpr const char* k_dropped_what = "How far a sync folder's change files were let go of";

bool is_listing(StoreOp op)
{
    return op == StoreOp::Machines || op == StoreOp::Sequences || op == StoreOp::Snapshots || op == StoreOp::Parts
           || op == StoreOp::AdminKeys;
}

bool is_remove(StoreOp op)
{
    return op == StoreOp::RemoveSnapshot || op == StoreOp::RemovePart;
}

/// Whether the folder fails ``op`` as ``fault`` when the disk under it does
/// (``Fault``).
bool folder_can(Fault fault, StoreOp op)
{
    switch (fault) {
    case Fault::Unreadable:
        return true;
    case Fault::WriteFails:
        return is_write(op) || op == StoreOp::DropChangesThrough || is_remove(op) || is_set_aside(op);
    case Fault::LandedThenFails:
        return is_write(op) || op == StoreOp::DropChangesThrough;
    case Fault::Vanished:
        return is_read(op) || is_set_aside(op);
    case Fault::Damaged:
    case Fault::MisRead:
        return is_read(op);
    case Fault::Slow:
    case Fault::Held:
        return true;
    }
    return false;
}

/// FNV-1a: the same on every platform, as ``std::hash`` is not.
std::uint64_t hash_of(std::string_view text)
{
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (const char c : text) {
        h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ULL;
    }
    return h;
}

[[noreturn]] void unlistable_folder(const std::filesystem::path& folder)
{
    throw sync::StoreUnreadable("A sync folder could not be read: " + folder.string() + " (" + denied() + ")");
}

/// ``c``, changed to another of its kind: a digit to a digit, a hex
/// letter to a hex letter, a letter to a letter, in its case.
char other_of_kind(char c)
{
    const auto next = [&](char last, char before_last) { return c == last ? before_last : static_cast<char>(c + 1); };
    if (c >= '0' && c <= '9') {
        return next('9', '8');
    }
    if (c >= 'a' && c <= 'f') {
        return next('f', 'e');
    }
    if (c >= 'g' && c <= 'z') {
        return next('z', 'y');
    }
    if (c >= 'A' && c <= 'F') {
        return next('F', 'E');
    }
    return next('Z', 'Y');
}

/// Whether ``text[at]`` is a letter or digit, and not one a backslash makes
/// an escape (``\n``).
bool plain_letter(std::string_view text, std::size_t at)
{
    const char c = text[at];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
        return false;
    }
    std::size_t slashes = 0;
    while (slashes < at && text[at - slashes - 1] == '\\') {
        ++slashes;
    }
    return slashes % 2 == 0;
}

/// The plain letter or digit of ``text[from, to)`` nearest its middle, at or
/// after it first; ``to`` for none.
std::size_t middle_letter(std::string_view text, std::size_t from, std::size_t to)
{
    const auto middle = from + (to - from) / 2;
    for (auto i = middle; i < to; ++i) {
        if (plain_letter(text, i)) {
            return i;
        }
    }
    for (auto i = middle; i > from; --i) {
        if (plain_letter(text, i - 1)) {
            return i - 1;
        }
    }
    return to;
}

/// ``text`` with one byte changed, its length kept (``Damage::Changed``): in
/// its longest JSON string value if it has one, else anywhere.
std::string changed(std::string text)
{
    // The string values: each quoted run not followed by ``:``.
    std::size_t best_from = 0;
    std::size_t best_to = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '"') {
            continue;
        }
        auto end = i + 1;
        while (end < text.size() && text[end] != '"') {
            end += text[end] == '\\' ? 2 : 1;
        }
        if (end >= text.size()) {
            break;
        }
        const auto after = text.find_first_not_of(" \t\r\n", end + 1);
        const bool key = after != std::string::npos && text[after] == ':';
        if (!key && end - (i + 1) > best_to - best_from && middle_letter(text, i + 1, end) != end) {
            best_from = i + 1;
            best_to = end;
        }
        i = end;
    }
    const auto at = best_to > best_from ? middle_letter(text, best_from, best_to) : middle_letter(text, 0, text.size());
    if (at < text.size()) {
        text[at] = other_of_kind(text[at]);
    } else if (!text.empty()) {
        text[text.size() / 2] = static_cast<char>(text[text.size() / 2] ^ 1);
    }
    return text;
}

/// ``text`` damaged as ``damage`` says.
std::string damaged(std::string text, Damage damage)
{
    if (damage == Damage::Cut) {
        text.resize(text.size() / 2);
        return text;
    }
    return changed(std::move(text));
}

/// The file ``file`` damaged on the disk, for good.
void damage_file(const std::filesystem::path& file, Damage damage)
{
    auto text = util::read_file(file);
    if (!text) {
        return;
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    const auto bad = damaged(std::move(*text), damage);
    out.write(bad.data(), static_cast<std::streamsize>(bad.size()));
}

/// Whether ``file`` is in its folder.
bool there(const std::filesystem::path& file)
{
    std::error_code ec;
    return std::filesystem::exists(file, ec);
}

/// Whether ``shows`` looks at the disk for ``rule``'s fault.
bool looks(const FaultRule& rule)
{
    return rule.fault == Fault::WriteFails || rule.fault == Fault::LandedThenFails || rule.fault == Fault::Vanished
           || rule.fault == Fault::Damaged || rule.fault == Fault::MisRead;
}

}  // namespace

std::string denied()
{
    return std::make_error_code(std::errc::permission_denied).message();
}

std::string numbered_file_name(std::int64_t number)
{
    std::string digits = std::to_string(number);
    return std::string(digits.size() < 10 ? 10 - digits.size() : 0, '0') + digits + ".json";
}

std::string entry_file_name(std::int64_t number, const std::string& digest)
{
    auto name = numbered_file_name(number);
    return name.insert(name.size() - std::string_view(".json").size(), "-" + digest);
}

std::uint64_t splitmix(std::uint64_t x)
{
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

bool under_path(std::string_view path, std::string_view under)
{
    return under.empty() || path == under || (under.ends_with('/') && path.starts_with(under));
}

bool is_read(StoreOp op)
{
    return op == StoreOp::Read || op == StoreOp::ReadSnapshot || op == StoreOp::ReadPart
           || op == StoreOp::ReadAdminKey;
}

bool is_write(StoreOp op)
{
    return op == StoreOp::Write || op == StoreOp::WriteSnapshot || op == StoreOp::WritePart
           || op == StoreOp::WriteAdminKey;
}

bool is_set_aside(StoreOp op)
{
    return op == StoreOp::SetAside || op == StoreOp::SetAsideSnapshot || op == StoreOp::SetAsidePart;
}

std::string op_name(StoreOp op)
{
    return std::string(util::name_of(k_store_ops, op));
}

std::string fault_name(Fault fault)
{
    static constexpr util::Named<Fault> k_names[] = {
        {Fault::Unreadable, "Unreadable"},
        {Fault::WriteFails, "WriteFails"},
        {Fault::LandedThenFails, "LandedThenFails"},
        {Fault::Vanished, "Vanished"},
        {Fault::Damaged, "Damaged"},
        {Fault::MisRead, "MisRead"},
        {Fault::Slow, "Slow"},
        {Fault::Held, "Held"},
    };
    static_assert(in_order(k_names, Fault::Held));
    return std::string(util::name_of(k_names, fault));
}

const char* role_name(StoreRole role)
{
    switch (role) {
    case StoreRole::Link:
        return "link";
    case StoreRole::Library:
        return "library";
    case StoreRole::Hold:
        return "hold";
    }
    return "?";
}

void Scoped::end()
{
    if (plan_ != nullptr) {
        for (const int id : ids_) {
            plan_->remove(id);
        }
        plan_ = nullptr;
    }
}

FaultPlan::FaultPlan(std::uint64_t seed) : seed_(seed), window_(std::this_thread::get_id()) {}

int FaultPlan::add(FaultRule rule)
{
    if (rule.fault) {
        if (rule.ops.empty()) {
            for (const auto& [op, name] : k_store_ops) {
                if (folder_can(*rule.fault, op)) {
                    rule.ops.push_back(op);
                }
            }
        }
        for (const auto op : rule.ops) {
            if (!folder_can(*rule.fault, op)) {
                throw std::invalid_argument("A sync folder does not fail " + op_name(op) + " as "
                                            + fault_name(*rule.fault));
            }
        }
    }
    const std::lock_guard lock(mutex_);
    const int id = next_id_++;
    if (looks(rule)) {
        ++looking_;
    }
    rules_.push_back({id, std::move(rule), {}, {}});
    return id;
}

Scoped FaultPlan::scoped(FaultRule rule)
{
    return {*this, {add(std::move(rule))}};
}

void FaultPlan::remove(int id)
{
    const std::lock_guard lock(mutex_);
    std::erase_if(rules_, [&](const Rule& r) {
        if (r.id != id) {
            return false;
        }
        if (looks(r.rule)) {
            --looking_;
        }
        return true;
    });
}

void FaultPlan::clear()
{
    const std::lock_guard lock(mutex_);
    rules_.clear();
    looking_ = 0;
    let_through_ = std::max(let_through_, turns_);
    ++cleared_;
    let_go_.notify_all();
}

void FaultPlan::let(int n)
{
    const std::lock_guard lock(mutex_);
    let_through_ += n;
    let_go_.notify_all();
}

void FaultPlan::let_all()
{
    const std::lock_guard lock(mutex_);
    let_through_ = std::max(let_through_, turns_);
    let_go_.notify_all();
}

int FaultPlan::held() const
{
    const std::lock_guard lock(mutex_);
    return static_cast<int>(std::max(0LL, turns_ - let_through_));
}

template <class Count>
int FaultPlan::count(Count&& counted) const
{
    const std::lock_guard lock(mutex_);
    return static_cast<int>(std::ranges::count_if(calls_, std::forward<Count>(counted)));
}

int FaultPlan::calls(StoreOp op, std::string_view under) const
{
    return count([&](const Call& c) { return c.op == op && under_path(c.path, under); });
}

int FaultPlan::done(StoreOp op, std::string_view under) const
{
    return count([&](const Call& c) { return c.op == op && c.over && under_path(c.path, under); });
}

int FaultPlan::on_window_thread(StoreOp op, std::string_view under) const
{
    return count([&](const Call& c) { return c.op == op && c.window_thread && under_path(c.path, under); });
}

bool FaultPlan::asks_of(StoreOp op) const
{
    const std::lock_guard lock(mutex_);
    return std::ranges::any_of(rules_, [op](const Rule& r) {
        return r.rule.ops.empty() || std::ranges::find(r.rule.ops, op) != r.rule.ops.end();
    });
}

int FaultPlan::fired(int rule) const
{
    const std::lock_guard lock(mutex_);
    if (rule >= 0) {
        return fired_.contains(rule) ? fired_.at(rule) : 0;
    }
    int n = 0;
    for (const auto& [id, count] : fired_) {
        n += count;
    }
    return n;
}

int FaultPlan::passed(int rule) const
{
    const std::lock_guard lock(mutex_);
    return passed_.contains(rule) ? passed_.at(rule) : 0;
}

std::vector<Touched> FaultPlan::touched() const
{
    const std::lock_guard lock(mutex_);
    return touched_;
}

std::vector<Call> FaultPlan::calls_made() const
{
    const std::lock_guard lock(mutex_);
    return calls_;
}

std::vector<std::size_t> FaultPlan::log_writes() const
{
    const std::lock_guard lock(mutex_);
    return log_writes_;
}

std::string FaultPlan::trace() const
{
    const auto all = calls_made();
    std::ostringstream out;
    const auto start = all.empty() ? std::chrono::steady_clock::time_point{} : all.front().begun;
    std::map<std::thread::id, int> threads;
    for (const auto& c : all) {
        const auto ms = std::chrono::duration<double, std::milli>(c.begun - start).count();
        const int thread = threads.try_emplace(c.thread, static_cast<int>(threads.size())).first->second;
        out << std::fixed << std::setprecision(1) << "+" << ms << "ms " << role_name(c.store) << " "
            << (c.window_thread ? std::string("window") : "thread " + std::to_string(thread)) << " " << op_name(c.op)
            << " " << c.path << " (" << c.root.string() << ")";
        if (c.fault) {
            out << " [" << fault_name(*c.fault) << ", rule " << c.rule << "]";
        }
        if (c.op == StoreOp::DropChangesThrough) {
            out << " through " << c.through;
        }
        if (!c.over) {
            out << " -> running";
        } else if (!c.threw.empty()) {
            out << " -> threw " << c.threw << ": " << c.message;
        } else {
            out << " -> returned";
            if (c.answer) {
                out << (*c.answer ? " true" : " false");
            }
        }
        if (c.op == StoreOp::DropChangesThrough || is_set_aside(c.op)) {
            out << "; still there:";
            for (const auto& p : c.still_there) {
                out << " " << p;
            }
        }
        out << "\n";
    }
    return out.str();
}

bool FaultPlan::chance(const Rule& rule, StoreOp op, const std::string& path, int k) const
{
    if (rule.rule.chance >= 1.0) {
        return true;
    }
    if (rule.rule.chance <= 0.0) {
        return false;
    }
    auto x = splitmix(seed_);
    x = splitmix(x ^ static_cast<std::uint64_t>(rule.id));
    x = splitmix(x ^ static_cast<std::uint64_t>(op));
    x = splitmix(x ^ hash_of(path));
    x = splitmix(x ^ static_cast<std::uint64_t>(k));
    const double u = static_cast<double>(x >> 11) * 0x1.0p-53;
    return u < rule.rule.chance;
}

FaultPlan::Meeting FaultPlan::begin(StoreOp op, const std::string& path, std::span<const std::string> within,
                                    const std::filesystem::path& root, StoreRole store,
                                    const std::function<bool(Fault)>& shows)
{
    const std::lock_guard lock(mutex_);
    Meeting meeting;
    Call call;
    call.op = op;
    call.path = path;
    call.root = root;
    call.store = store;
    call.thread = std::this_thread::get_id();
    call.window_thread = call.thread == window_;
    call.begun = std::chrono::steady_clock::now();
    const int k = earlier_[{op, path, store, root}]++;
    for (auto& r : rules_) {
        const auto& rule = r.rule;
        // The call's own path, or a folder it lists in it.
        int in = -2;
        if (under_path(path, rule.under)) {
            in = -1;
        } else {
            for (std::size_t i = 0; i < within.size(); ++i) {
                if (under_path(within[i], rule.under)) {
                    in = static_cast<int>(i);
                    break;
                }
            }
        }
        const bool matches = (rule.ops.empty() || std::ranges::find(rule.ops, op) != rule.ops.end()) && in >= -1
                             && (rule.stores.empty() || std::ranges::find(rule.stores, store) != rule.stores.end());
        // The first rule that fails the call decides how; a later one with a
        // fault is not asked.
        if (!matches || (rule.fault && meeting.fault)) {
            continue;
        }
        auto& [seen, fired] = rule.each_path ? r.by_path[path] : r.counts;
        ++seen;
        if (seen <= rule.skip || (rule.times >= 0 && fired >= rule.times) || !chance(r, op, path, k)) {
            continue;
        }
        if (rule.fault && (*rule.fault == Fault::Slow || *rule.fault == Fault::Held) && call.window_thread) {
            ++passed_[r.id];
            continue;
        }
        // One the folder answers whatever the disk is let by, uncounted.
        if (rule.fault && !shows(*rule.fault)) {
            continue;
        }
        ++fired;
        ++fired_[r.id];
        if (rule.before) {
            meeting.before.push_back(rule.before);
        }
        if (rule.fault) {
            meeting.fault = rule.fault;
            meeting.rule = r.id;
            meeting.slow = rule.slow;
            meeting.damage = rule.damage;
            meeting.within = in;
            call.fault = rule.fault;
            call.rule = r.id;
        }
    }
    // Its turn now, under the lock: ``let_all`` and ``clear`` from here on
    // let it go, though it is not waiting yet; a ``clear`` from here on cuts
    // a slow call short.
    if (meeting.fault == Fault::Held) {
        meeting.turn = ++turns_;
    }
    meeting.cleared = cleared_;
    meeting.call = calls_.size();
    calls_.push_back(std::move(call));
    return meeting;
}

void FaultPlan::end(std::size_t call, Call outcome)
{
    const std::lock_guard lock(mutex_);
    auto& c = calls_.at(call);
    c.ended = std::chrono::steady_clock::now();
    c.over = true;
    c.answer = outcome.answer;
    c.threw = std::move(outcome.threw);
    c.message = std::move(outcome.message);
    c.through = outcome.through;
    c.still_there = std::move(outcome.still_there);
}

void FaultPlan::hold(long long turn)
{
    std::unique_lock lock(mutex_);
    let_go_.wait(lock, [&] { return turn <= let_through_; });
}

void FaultPlan::slow(std::chrono::milliseconds time, long long cleared)
{
    std::unique_lock lock(mutex_);
    let_go_.wait_for(lock, time, [&] { return cleared_ != cleared; });
}

void FaultPlan::touch(const std::filesystem::path& root, const std::string& path, StoreOp op, Fault fault,
                      StoreRole store)
{
    const std::lock_guard lock(mutex_);
    touched_.push_back({root, path, op, fault, store, std::chrono::steady_clock::now()});
}

FaultStore::FaultStore(std::shared_ptr<sync::SyncStore> inner, std::filesystem::path root,
                       std::shared_ptr<FaultPlan> plan, StoreRole role)
    : inner_(std::move(inner)), root_(std::move(root)), plan_(plan ? std::move(plan) : std::make_shared<FaultPlan>()),
      role_(role)
{
}

FaultStore::FaultStore(const std::shared_ptr<sync::FolderStore>& folder, std::shared_ptr<FaultPlan> plan,
                       StoreRole role)
    : FaultStore(folder, folder->root(), std::move(plan), role)
{
}

FaultStore::FaultStore(const std::filesystem::path& root, std::shared_ptr<FaultPlan> plan, StoreRole role)
    : FaultStore(std::make_shared<sync::FolderStore>(root), root, std::move(plan), role)
{
}

bool FaultStore::answered_without_writing(const Target& t) const
{
    if (t.op == StoreOp::WritePart) {
        // The same bytes there: kept as they are.
        if (!there(t.file)) {
            return false;
        }
        const auto had = util::read_file(t.file);
        return had && *had == t.contents;
    }
    if (t.replaces) {
        return false;
    }
    if (there(t.file)) {
        return true;  // AlreadyThere
    }
    if (t.change > 0) {
        // A change file let go of is not taken again; one whose mark cannot
        // be read, the folder says so itself.
        try {
            return t.change <= inner_->dropped_through(t.file.parent_path().filename().string());
        } catch (const std::exception&) {
            return true;
        }
    }
    return false;
}

FaultStore::Look FaultStore::look(const Target& t) const
{
    if (!t.valid) {
        return {};
    }
    return {.there = there(t.file), .answered = is_write(t.op) && answered_without_writing(t)};
}

bool FaultStore::shows(const Target& t, Fault fault, const std::optional<Look>& seen)
{
    if (!t.valid) {
        return false;  // the folder refuses it first
    }
    if (!seen) {
        return true;
    }
    switch (fault) {
    case Fault::WriteFails:
    case Fault::LandedThenFails:
        if (is_write(t.op)) {
            return !seen->answered;
        }
        if (is_remove(t.op) || is_set_aside(t.op)) {
            return seen->there;  // one not there is gone, as asked
        }
        return true;
    case Fault::Vanished:
    case Fault::Damaged:
    case Fault::MisRead:
        return seen->there;
    case Fault::Unreadable:
    case Fault::Slow:
    case Fault::Held:
        break;
    }
    return true;
}

template <class Result, class Forward>
Result FaultStore::meet(const Target& target, const FaultPlan::Meeting& meeting, Call& call, Forward&& forward)
{
    const auto op = target.op;
    const auto fault = *meeting.fault;
    // Looked at again, once the ``before`` hooks have run: what the folder
    // answers itself by now is its own.
    if (!shows(target, fault, look(target))) {
        return forward();
    }
    switch (fault) {
    case Fault::Unreadable:
        if (is_listing(op)) {
            unlistable_folder(meeting.within >= 0 ? target.within_files.at(static_cast<std::size_t>(meeting.within))
                                                  : target.file);
        }
        if (op == StoreOp::KeepPart || is_remove(op)) {
            if constexpr (std::is_same_v<Result, bool>) {
                return false;
            }
        }
        if (is_set_aside(op)) {
            if constexpr (std::is_void_v<Result>) {
                return;
            }
        }
        if (target.change > 0) {
            // A change file's ``dropped``, read first.
            throw sync::StoreUnreadable(std::string(k_dropped_what) + " could not be read: "
                                        + (target.file.parent_path() / "dropped").string());
        }
        if (is_write(op)) {
            throw std::runtime_error(target.what + " could not be written: " + target.file.string());
        }
        throw sync::StoreUnreadable(target.what + " could not be read: " + target.file.string());
    case Fault::WriteFails:
        if (is_remove(op)) {
            if constexpr (std::is_same_v<Result, bool>) {
                return false;
            }
        }
        if (is_set_aside(op)) {
            if constexpr (std::is_void_v<Result>) {
                return;
            }
        }
        if (op == StoreOp::DropChangesThrough) {
            throw std::runtime_error("A sync folder could not note the files it let go of: "
                                     + target.file.parent_path().string());
        }
        throw std::runtime_error(target.what + " could not be written: " + target.file.string());
    case Fault::LandedThenFails:
        if (op == StoreOp::DropChangesThrough) {
            // The mark, as the folder writes it first; then its listing of
            // the files to go fails, and none goes.
            const auto place = target.file.parent_path();
            const auto through = std::max(call.through, inner_->dropped_through(place.filename().string()));
            std::error_code ec;
            std::filesystem::create_directories(place, ec);
            if (!util::write_file_atomically(target.file, std::to_string(through))) {
                throw std::runtime_error("A sync folder could not note the files it let go of: " + place.string());
            }
            unlistable_folder(place);
        }
        forward();
        throw std::runtime_error(target.what + " could not be written: " + target.file.string());
    case Fault::Vanished: {
        std::error_code ec;
        std::filesystem::remove(target.file, ec);
        plan_->touch(root_, target.path, op, fault, role_);
        if (is_set_aside(op)) {
            if constexpr (std::is_void_v<Result>) {
                return;
            }
        }
        return forward();
    }
    case Fault::Damaged:
        damage_file(target.file, meeting.damage);
        plan_->touch(root_, target.path, op, fault, role_);
        return forward();
    case Fault::MisRead:
        if constexpr (std::is_same_v<Result, std::string>) {
            auto whole = forward();
            plan_->touch(root_, target.path, op, fault, role_);
            return damaged(std::move(whole), meeting.damage);
        }
        break;
    case Fault::Slow:
    case Fault::Held:
        break;
    }
    return forward();
}

template <class Result, class Forward>
Result FaultStore::run(const Target& target, Forward&& forward)
{
    return run<Result>(target, std::forward<Forward>(forward), [](Call&) {});
}

template <class Result, class Forward, class After>
Result FaultStore::run(const Target& target, Forward&& forward, After&& after)
{
    // The disk, looked at before the plan's lock, and only while a rule may
    // need it.
    std::optional<Look> seen;
    if (plan_->looking_.load() > 0) {
        seen = look(target);
    }
    const auto meeting = plan_->begin(target.op, target.path, target.within, root_, role_,
                                      [&](Fault fault) { return shows(target, fault, seen); });
    Call outcome;
    outcome.through = target.through;
    const auto finish = [&] {
        after(outcome);
        plan_->end(meeting.call, std::move(outcome));
    };
    const auto threw = [&](const char* type, const std::exception& ex) {
        outcome.threw = type;
        outcome.message = ex.what();
        finish();
    };
    try {
        for (const auto& before : meeting.before) {
            before(target.op, target.path);
        }
        if (meeting.fault == Fault::Slow) {
            plan_->slow(meeting.slow, meeting.cleared);
        } else if (meeting.fault == Fault::Held) {
            plan_->hold(meeting.turn);
        }
        const bool faulted = meeting.fault && *meeting.fault != Fault::Slow && *meeting.fault != Fault::Held;
        if constexpr (std::is_void_v<Result>) {
            if (faulted) {
                meet<Result>(target, meeting, outcome, forward);
            } else {
                forward();
            }
            finish();
        } else {
            Result result = faulted ? meet<Result>(target, meeting, outcome, forward) : forward();
            if constexpr (std::is_same_v<Result, bool>) {
                outcome.answer = result;
            }
            finish();
            return result;
        }
    } catch (const sync::StoreUnreadable& ex) {
        threw("StoreUnreadable", ex);
        throw;
    } catch (const sync::AlreadyThere& ex) {
        threw("AlreadyThere", ex);
        throw;
    } catch (const std::invalid_argument& ex) {
        threw("invalid_argument", ex);
        throw;
    } catch (const std::runtime_error& ex) {
        threw("runtime_error", ex);
        throw;
    } catch (const std::exception& ex) {
        threw("exception", ex);
        throw;
    } catch (...) {
        outcome.threw = "exception";
        finish();
        throw;
    }
}

namespace {

/// What a set-aside left: its file, if still in its folder.
template <class Target>
auto left_there(const Target& t)
{
    return [&t](Call& call) {
        if (there(t.file)) {
            call.still_there.push_back(t.path);
        }
    };
}

/// A numbered file, as the plan names it.
std::string numbered(Numbered kind, std::string_view machine, std::int64_t sequence)
{
    return std::string(folder_of(kind)) + "/" + std::string(machine) + "/" + std::to_string(sequence);
}

std::string snapshot_path(const sync::SnapshotName& name)
{
    return "snapshot_index/" + name.machine + "/" + std::to_string(name.files);
}

bool valid_name(const sync::SnapshotName& name)
{
    return sync::is_machine_id(name.machine) && name.files >= 1;
}

constexpr const char* k_snapshot_what = "A sync snapshot";
constexpr const char* k_part_what = "A snapshot's part";
constexpr const char* k_admin_key_what = "A sync locked admin key";

}  // namespace

// Each call: what it is about, then on to the folder's store.

std::vector<std::string> FaultStore::machines(Numbered kind)
{
    const Target t{
        .op = StoreOp::Machines, .path = std::string(folder_of(kind)) + "/", .file = root_ / folder_of(kind)};
    return run<std::vector<std::string>>(t, [&] { return inner_->machines(kind); });
}

std::vector<std::int64_t> FaultStore::sequences(Numbered kind, std::string_view machine)
{
    const std::string m(machine);
    const Target t{.op = StoreOp::Sequences,
                   .path = std::string(folder_of(kind)) + "/" + m + "/",
                   .file = root_ / folder_of(kind) / m,
                   .valid = sync::is_machine_id(machine)};
    return run<std::vector<std::int64_t>>(t, [&] { return inner_->sequences(kind, machine); });
}

FaultStore::Target FaultStore::numbered_target(StoreOp op, Numbered kind, std::string_view machine,
                                               std::int64_t sequence) const
{
    return {.op = op,
            .path = numbered(kind, machine, sequence),
            .file = root_ / folder_of(kind) / std::string(machine) / numbered_file_name(sequence),
            .what = what_of(kind),
            .valid = sync::is_machine_id(machine) && sequence >= 1};
}

std::string FaultStore::read(Numbered kind, std::string_view machine, std::int64_t sequence)
{
    return run<std::string>(numbered_target(StoreOp::Read, kind, machine, sequence),
                            [&] { return inner_->read(kind, machine, sequence); });
}

void FaultStore::write(Numbered kind, std::string_view machine, std::int64_t sequence, std::string_view contents)
{
    auto t = numbered_target(StoreOp::Write, kind, machine, sequence);
    t.change = kind == Numbered::Changes ? sequence : 0;
    run<void>(t, [&] { inner_->write(kind, machine, sequence, contents); });
}

std::vector<util::NewFile> FaultStore::write_log(std::span<const sync::LogFile> entries)
{
    {
        const std::lock_guard lock(plan_->mutex_);
        plan_->log_writes_.push_back(entries.size());
    }
    if (plan_->asks_of(StoreOp::Write)) {
        return SyncStore::write_log(entries);
    }
    auto out = inner_->write_log(entries);
    for (std::size_t i = 0; i < entries.size(); ++i) {
        try {
            run<void>(numbered_target(StoreOp::Write, Numbered::Log, entries[i].machine, entries[i].sequence), [&] {
                if (out[i] == util::NewFile::There) {
                    throw sync::AlreadyThere("A shared log entry is there already");
                }
                if (out[i] == util::NewFile::Failed) {
                    throw std::runtime_error("A shared log entry could not be written");
                }
            });
        } catch (const std::runtime_error&) {  // NOLINT(bugprone-empty-catch): noted, and in ``out``
        }
    }
    return out;
}

void FaultStore::set_aside(Numbered kind, std::string_view machine, std::int64_t sequence)
{
    const auto t = numbered_target(StoreOp::SetAside, kind, machine, sequence);
    run<void>(t, [&] { inner_->set_aside(kind, machine, sequence); }, left_there(t));
}

std::vector<sync::EntryName> FaultStore::entries()
{
    const Target t{.op = StoreOp::Machines, .path = "members/", .file = root_ / "members"};
    return run<std::vector<sync::EntryName>>(t, [&] { return inner_->entries(); });
}

FaultStore::Target FaultStore::entry_target(StoreOp op, const sync::EntryName& name) const
{
    return {.op = op,
            .path = "members/" + name.machine + "/" + std::to_string(name.sequence),
            .file = root_ / "members" / name.machine / entry_file_name(name.sequence, name.digest),
            .what = "A sync member list entry",
            .valid = sync::is_machine_id(name.machine) && name.sequence >= 1 && sync::is_fingerprint(name.digest)};
}

std::string FaultStore::read_entry(const sync::EntryName& name)
{
    return run<std::string>(entry_target(StoreOp::Read, name), [&] { return inner_->read_entry(name); });
}

void FaultStore::write_entry(const sync::EntryName& name, std::string_view contents)
{
    run<void>(entry_target(StoreOp::Write, name), [&] { inner_->write_entry(name, contents); });
}

void FaultStore::replace_entry(const sync::EntryName& name, std::string_view contents)
{
    auto t = entry_target(StoreOp::Write, name);
    t.replaces = true;
    run<void>(t, [&] { inner_->replace_entry(name, contents); });
}

void FaultStore::set_aside_entry(const sync::EntryName& name)
{
    const auto t = entry_target(StoreOp::SetAside, name);
    run<void>(t, [&] { inner_->set_aside_entry(name); }, left_there(t));
}

FaultStore::Target FaultStore::snapshot_target(StoreOp op, const sync::SnapshotName& name) const
{
    return {.op = op,
            .path = snapshot_path(name),
            .file = root_ / "snapshot_index" / name.machine / numbered_file_name(name.files),
            .what = k_snapshot_what,
            .valid = valid_name(name)};
}

void FaultStore::set_aside_snapshot(const sync::SnapshotName& name)
{
    const auto t = snapshot_target(StoreOp::SetAsideSnapshot, name);
    run<void>(t, [&] { inner_->set_aside_snapshot(name); }, left_there(t));
}

void FaultStore::drop_changes_through(std::string_view machine, std::int64_t sequence)
{
    const std::string m(machine);
    const Target t{.op = StoreOp::DropChangesThrough,
                   .path = "changes/" + m + "/dropped",
                   .file = root_ / "changes" / m / "dropped",
                   .what = k_dropped_what,
                   .through = sequence,
                   .valid = sync::is_machine_id(machine) && sequence >= 1};
    run<void>(
        t, [&] { inner_->drop_changes_through(machine, sequence); },
        [&](Call& call) {
            // The change files up to it still in the folder, read from the
            // disk itself.
            std::error_code ec;
            for (std::filesystem::directory_iterator it(root_ / "changes" / m, ec), end; !ec && it != end;
                 it.increment(ec)) {
                const auto& file = it->path();
                std::int64_t n = 0;
                const auto stem = file.stem().string();
                const auto [at, parse_ec] = std::from_chars(stem.data(), stem.data() + stem.size(), n);
                if (file.extension() == ".json" && parse_ec == std::errc{} && at == stem.data() + stem.size()
                    && n <= sequence) {
                    call.still_there.push_back(numbered(Numbered::Changes, machine, n));
                }
            }
            std::ranges::sort(call.still_there);
        });
}

std::int64_t FaultStore::dropped_through(std::string_view machine)
{
    const std::string m(machine);
    const Target t{.op = StoreOp::DroppedThrough,
                   .path = "changes/" + m + "/dropped",
                   .file = root_ / "changes" / m / "dropped",
                   .what = k_dropped_what,
                   .valid = sync::is_machine_id(machine)};
    return run<std::int64_t>(t, [&] { return inner_->dropped_through(machine); });
}

std::vector<sync::SnapshotName> FaultStore::snapshots()
{
    Target t{.op = StoreOp::Snapshots, .path = "snapshot_index/", .file = root_ / "snapshot_index"};
    // The folders the listing reaches in it, in the order it does.
    std::vector<std::string> machines;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(t.file, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code dir_ec;
        if (const auto name = it->path().filename().string(); it->is_directory(dir_ec) && sync::is_machine_id(name)) {
            machines.push_back(name);
        }
    }
    std::ranges::sort(machines);
    for (const auto& m : machines) {
        t.within.push_back("snapshot_index/" + m + "/");
        t.within_files.push_back(t.file / m);
    }
    return run<std::vector<sync::SnapshotName>>(t, [&] { return inner_->snapshots(); });
}

std::string FaultStore::read_snapshot(const sync::SnapshotName& name)
{
    return run<std::string>(snapshot_target(StoreOp::ReadSnapshot, name), [&] { return inner_->read_snapshot(name); });
}

void FaultStore::write_snapshot(const sync::SnapshotName& name, std::string_view contents)
{
    run<void>(snapshot_target(StoreOp::WriteSnapshot, name), [&] { inner_->write_snapshot(name, contents); });
}

bool FaultStore::remove_snapshot(const sync::SnapshotName& name)
{
    return run<bool>(snapshot_target(StoreOp::RemoveSnapshot, name), [&] { return inner_->remove_snapshot(name); });
}

std::vector<sync::PartFile> FaultStore::parts()
{
    const Target t{.op = StoreOp::Parts, .path = "snapshot_parts/", .file = root_ / "snapshot_parts"};
    return run<std::vector<sync::PartFile>>(t, [&] { return inner_->parts(); });
}

FaultStore::Target FaultStore::part_target(StoreOp op, std::string_view sha256, std::string_view contents) const
{
    const std::string s(sha256);
    return {.op = op,
            .path = "snapshot_parts/" + s,
            .file = root_ / "snapshot_parts" / (s + ".json"),
            .what = k_part_what,
            .valid = sync::is_part_name(sha256),
            .contents = contents};
}

bool FaultStore::keep_part(std::string_view sha256)
{
    return run<bool>(part_target(StoreOp::KeepPart, sha256), [&] { return inner_->keep_part(sha256); });
}

std::string FaultStore::read_part(std::string_view sha256)
{
    return run<std::string>(part_target(StoreOp::ReadPart, sha256), [&] { return inner_->read_part(sha256); });
}

void FaultStore::write_part(std::string_view sha256, std::string_view contents)
{
    auto t = part_target(StoreOp::WritePart, sha256, contents);
    // Bytes not what the name says: refused first.
    t.valid = t.valid && crypto::sha256_hex(contents) == sha256;
    run<void>(t, [&] { inner_->write_part(sha256, contents); });
}

void FaultStore::write_checked_part(std::string_view sha256, std::string_view contents)
{
    run<void>(part_target(StoreOp::WritePart, sha256, contents),
              [&] { inner_->write_checked_part(sha256, contents); });
}

bool FaultStore::remove_part(std::string_view sha256, std::filesystem::file_time_type touched_before)
{
    return run<bool>(part_target(StoreOp::RemovePart, sha256),
                     [&] { return inner_->remove_part(sha256, touched_before); });
}

void FaultStore::set_aside_part(std::string_view sha256)
{
    const auto t = part_target(StoreOp::SetAsidePart, sha256);
    run<void>(t, [&] { inner_->set_aside_part(sha256); }, left_there(t));
}

std::vector<std::string> FaultStore::admin_keys()
{
    const Target t{.op = StoreOp::AdminKeys, .path = "admin_keys/", .file = root_ / "admin_keys"};
    return run<std::vector<std::string>>(t, [&] { return inner_->admin_keys(); });
}

FaultStore::Target FaultStore::admin_key_target(StoreOp op, std::string_view fingerprint) const
{
    const std::string f(fingerprint);
    return {.op = op,
            .path = "admin_keys/" + f,
            .file = root_ / "admin_keys" / (f + ".json"),
            .what = k_admin_key_what,
            .valid = sync::is_fingerprint(fingerprint)};
}

std::string FaultStore::read_admin_key(std::string_view fingerprint)
{
    return run<std::string>(admin_key_target(StoreOp::ReadAdminKey, fingerprint),
                            [&] { return inner_->read_admin_key(fingerprint); });
}

void FaultStore::write_admin_key(std::string_view fingerprint, std::string_view contents)
{
    run<void>(admin_key_target(StoreOp::WriteAdminKey, fingerprint),
              [&] { inner_->write_admin_key(fingerprint, contents); });
}

Scoped unlistable(FaultPlan& plan, std::string under)
{
    return plan.scoped({.under = std::move(under), .fault = Fault::Unreadable});
}

std::function<std::shared_ptr<sync::SyncStore>(std::shared_ptr<sync::FolderStore>, StoreRole)>
faulty(std::shared_ptr<FaultPlan> plan)
{
    return [plan = std::move(plan)](std::shared_ptr<sync::FolderStore> folder, StoreRole role) {
        return std::make_shared<FaultStore>(folder, plan, role);
    };
}

}  // namespace seventhslide::test
