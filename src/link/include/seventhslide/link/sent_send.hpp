#pragma once

// A Send (``signage/send.hpp``) as a computer of its library hands it on to
// its signage machine: read from the library's ``signage_sends`` on the
// library's thread (``LibrarySync::sends``), and offered over each
// connection with that machine (``Peer::offer_send``).
//
// Seam: core's signage module.

#include "seventhslide/signage/edition.hpp"
#include "seventhslide/signage/send.hpp"

#include <memory>
#include <set>
#include <string>

namespace seventhslide::link {

struct SentSend {
    signage::SealedSend send;
    /// The edition it sends; none for a Stop, and for one this version cannot
    /// read, which is handed to no machine.
    std::shared_ptr<const signage::Edition> edition;
    /// The files of the edition this computer has as it names them, by
    /// path: the only ones it serves. One the library has changed since, or
    /// not had yet, another computer may have.
    std::set<std::string> files;
};

}  // namespace seventhslide::link
