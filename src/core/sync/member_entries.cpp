#include "member_entries.hpp"

#include "checked_json.hpp"
#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/json/parse.hpp"
#include "seventhslide/sync/signed_file.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <numeric>
#include <ranges>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace seventhslide::sync {
namespace {

using nlohmann::json;

constexpr const char* k_what = "A sync member list entry";

/// What ``text`` says, from its second line on.
std::string_view body_of(std::string_view text)
{
    const auto end = text.find('\n');
    return end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
}

/// Throws unless ``envelope`` is ``text``, signed by those its body says and
/// by them alone.
void check_first_line(const Envelope& envelope, std::string_view text)
{
    const auto& signers = member(envelope.body, "signers");
    if (!signers.is_object() || !signers.contains(k_signed_as_computer)) {
        refuse("it does not say what computer signs it");
    }
    std::vector<std::pair<std::string, std::string>> said{
        {std::string(k_signed_as_computer), text_of(signers.at(std::string(k_signed_as_computer)))}};
    for (const auto& [as, key] : signers.items()) {
        if (as != k_signed_as_computer) {
            said.emplace_back(as, text_of(key));
        }
    }
    const auto same = [](const auto& one, const Signature& s) {
        return one.first == s.as && one.second == s.key.base64();
    };
    if (!std::ranges::equal(said, envelope.signatures, same)
        || first_line(envelope.signatures) != text.substr(0, text.find('\n'))) {
        throw DamagedFile("A sync member list entry is damaged: its signatures are not those it says it has.");
    }
}

/// The entries ``body`` names.
std::vector<std::string> seen_of(const json& body, std::string_view kind)
{
    const auto& seen = member(body, "seen");
    if (!seen.is_array() || seen.size() > (kind == k_seen_kind ? k_most_seen_by_seen : k_most_seen)) {
        refuse("it does not name the entries its writer had as an entry does");
    }
    std::vector<std::string> out;
    std::set<std::string> met;
    for (const auto& one : seen) {
        out.push_back(text_of(one));
        if (!is_fingerprint(out.back()) || !met.insert(out.back()).second) {
            refuse("it names an entry by no digest, or twice");
        }
    }
    return out;
}

}  // namespace

std::string seal_entry(json body, const std::vector<std::pair<std::string_view, const crypto::SigningKey*>>& signers)
{
    // In the order the reader has them: the computer, then by the role's name.
    auto ordered = signers;
    std::ranges::sort(ordered, {}, [](const auto& s) { return std::pair(s.first != k_signed_as_computer, s.first); });
    auto& said = body["signers"] = json::object();
    for (const auto& [as, key] : ordered) {
        said[std::string(as)] = key->public_key().base64();
    }
    return seal(body, ordered);
}

EntryName entry_name(std::string_view text)
{
    const auto body = body_of(text);
    const auto said = seventhslide::json::parse_limited(body, seventhslide::json::k_max_depth);
    if (!said || !said->is_object()) {
        throw std::runtime_error("This is not a member list entry.");
    }
    return {text_of(member(*said, "machine")), number_in(*said, "sequence", 1, k_max_counter),
            crypto::sha256_hex(body)};
}

namespace detail {

bool adds_computer(std::string_view kind)
{
    return kind == "found" || kind == "join" || kind == "move";
}

const Added& MemberEntry::adds() const
{
    if (!added) {
        throw std::logic_error("Asked what computer an entry adds that adds none");
    }
    return *added;
}

MemberEntry read_entry(std::string_view library, std::string_view text)
{
    if (text.size() > k_largest_member_entry) {
        throw std::runtime_error("A sync member list entry was refused: it is larger than any is.");
    }
    MemberEntry out;
    try {
        out.envelope = unseal(text, k_what);
    } catch (const NewerFormat&) {
        throw;
    } catch (const std::runtime_error& ex) {
        // The first line is under no signature: whatever is wrong with it, or with
        // what it signs, says nothing of the entry its writer made.
        throw DamagedFile(ex.what());
    }
    const auto body = body_of(text);
    const auto& b = out.envelope.body;
    try {
        if (body.find('\0') != std::string_view::npos || seventhslide::json::repeats_a_member(body, b)) {
            refuse("it is not one piece of JSON that says each thing once");
        }
        if (const auto format = number_in(b, "format", 0, k_max_counter); format > k_member_format) {
            throw NewerFormat();
        } else if (format < k_member_format) {
            refuse("written by an older SeventhSlide: the library is to be synced anew");
        }
        check_first_line(out.envelope, text);
        if (text_of(member(b, "library")) != library) {
            refuse("it belongs to another library");
        }
        out.name = {text_of(member(b, "machine")), number_in(b, "sequence", 1, k_max_counter),
                    crypto::sha256_hex(body)};
        if (!is_machine_id(out.name.machine)) {
            refuse("it is from no computer");
        }
        out.kind = text_of(member(b, "kind"));
        out.seen = seen_of(b, out.kind);
        if (out.seen.empty() != (out.kind == "found")) {
            refuse("the founding alone rests on no other");
        }
        if (adds_computer(out.kind) != (out.name.sequence == 1)) {
            refuse("a computer comes in by its own first entry alone");
        }
        if (out.kind == "name" && text.size() > k_largest_name_entry) {
            refuse("it is larger than any is");
        }
        if (out.kind == "name" && !is_computer_name(text_of(member(b, "name")))) {
            refuse("it names its computer by no name a computer may go by");
        }
    } catch (const std::invalid_argument& ex) {
        throw std::runtime_error(std::string(k_what) + " was refused: " + ex.what() + ".");
    }
    if (out.name.sequence == 1) {
        try {
            out.added = added_by(out.envelope);
        } catch (const std::runtime_error& ex) {
            throw std::runtime_error(std::string(k_what) + " was refused: " + ex.what() + ".");
        }
        const auto names = [&](const std::string& digest) {
            return std::ranges::find(out.seen, digest) != out.seen.end();
        };
        if (!std::ranges::all_of(out.adds().invite.invite.seen, names)) {
            throw std::runtime_error("A sync member list entry was refused: it does not name what its invite does.");
        }
    }
    if (out.kind == "join") {
        out.text = std::string(text);
    }
    return out;
}

MemberEntries::MemberEntries(std::vector<Entry> read)
{
    std::unordered_map<std::string, std::size_t> index;
    for (std::size_t i = 0; i < read.size(); ++i) {
        index.emplace(read[i]->name.digest, i);
    }
    // Each is placed once, when the last of what it names is.
    std::vector<std::vector<std::size_t>> named_by(read.size());
    std::vector<std::size_t> left(read.size());
    std::vector<std::size_t> depth(read.size());
    std::vector<std::size_t> ready;
    for (std::size_t i = 0; i < read.size(); ++i) {
        left[i] = read[i]->seen.size();
        for (const auto& digest : read[i]->seen) {
            if (const auto it = index.find(digest); it != index.end()) {
                named_by[it->second].push_back(i);
            }
        }
        if (left[i] == 0) {
            ready.push_back(i);
        }
    }
    std::vector<std::size_t> placed;
    while (!ready.empty()) {
        const auto i = ready.back();
        ready.pop_back();
        placed.push_back(i);
        for (const auto later : named_by[i]) {
            depth[later] = std::max(depth[later], depth[i] + 1);
            if (--left[later] == 0) {
                ready.push_back(later);
            }
        }
    }
    const auto place = [&](std::size_t i) { return std::tie(depth[i], read[i]->name); };
    std::ranges::sort(placed, [&](std::size_t a, std::size_t b) { return place(a) < place(b); });
    for (const auto i : placed) {
        at_.emplace(read[i]->name.digest, whole_.size());
        auto& named = named_.emplace_back();
        for (const auto& digest : read[i]->seen) {
            named.push_back(at_.at(digest));
        }
        if (std::ranges::none_of(named_by[i], [&](std::size_t later) { return left[later] == 0; })) {
            ends_.push_back(read[i]->name.digest);
        }
        whole_.push_back(read[i]);
    }
    std::ranges::copy_if(read, std::back_inserter(waiting_), [&](const Entry& e) { return !find(e->name.digest); });
}

std::vector<MemberEntries::Entry> MemberEntries::of(std::string_view machine) const
{
    std::vector<Entry> out;
    for (const auto* entries : {&whole_, &waiting_}) {
        std::ranges::copy_if(*entries, std::back_inserter(out),
                             [&](const Entry& e) { return e->name.machine == machine; });
    }
    return out;
}

MemberEntries::Entry MemberEntries::find(const std::string& digest) const
{
    const auto it = at_.find(digest);
    return it != at_.end() ? whole_[it->second] : nullptr;
}

std::vector<EntryName> MemberEntries::beyond(const std::vector<std::string>& theirs) const
{
    std::vector<bool> had(whole_.size());
    std::vector<std::size_t> next;
    const auto has = [&](std::size_t i) {
        if (!had[i]) {
            had[i] = true;
            next.push_back(i);
        }
    };
    for (const auto& digest : theirs) {
        if (const auto it = at_.find(digest); it != at_.end()) {
            has(it->second);
        }
    }
    while (!next.empty()) {
        const auto i = next.back();
        next.pop_back();
        std::ranges::for_each(named_[i], has);
    }
    std::vector<EntryName> out;
    for (std::size_t i = 0; i < whole_.size(); ++i) {
        if (!had[i]) {
            out.push_back(whole_[i]->name);
        }
    }
    return out;
}

std::vector<std::string> MemberEntries::ends_but(const std::function<bool(const MemberEntry&)>& passed_over) const
{
    std::vector<bool> named(whole_.size());
    std::vector<std::string> out;
    // From the last on: what names one comes after it.
    for (std::size_t i = whole_.size(); i-- > 0;) {
        if (!named[i]) {
            if (passed_over(*whole_[i])) {
                continue;
            }
            out.push_back(whole_[i]->name.digest);
        }
        for (const auto earlier : named_[i]) {
            named[earlier] = true;
        }
    }
    return out;
}

std::vector<std::string> MemberEntries::last_of(const crypto::PublicKey& key) const
{
    std::vector<bool> named(whole_.size());
    std::vector<std::string> out;
    // From the last on: what names one comes after it.
    for (std::size_t i = whole_.size(); i-- > 0;) {
        const auto& entry = *whole_[i];
        if (entry.key() != key) {
            continue;
        }
        if (!named[i]) {
            out.push_back(entry.name.digest);
        }
        for (const auto earlier : named_[i]) {
            named[earlier] = named[earlier] || whole_[earlier]->name.machine == entry.name.machine;
        }
    }
    return out;
}

}  // namespace detail
}  // namespace seventhslide::sync
