#pragma once

// A signed file of the store: a first line saying who signed it, then what
// was signed (the body), byte for byte as it was written:
//
//     {"format":3,"signatures":[{"as":"computer","key":"<base64>","signature":"<base64>"}]}
//     {...the body...}
//
// What is signed says what the file is, so that a signature given for one
// file is none for any other:
//
//     SeventhSlide <kind>
//     computer
//     <name>
//     <SHA-256 of the body's bytes, in hex>
//
// The digest is of the bytes as they came, never of what this computer's JSON
// library would write of them, so computers of any version agree on every
// signature. With its signature the digest is the file's **stamp**: it proves
// to a computer that does not have the file that its writer wrote this
// content under this name.
//
// The first line itself is under no signature: whoever passes a file on can
// spoil it. So it has one form to the byte, for every version there is: what a
// later one adds is said in the body. Whatever is wrong with it is damage
// (``DamagedFile``), which says nothing of the file its writer made; another
// computer may have it whole. What is wrong in a body its writer did sign is
// for its reader.
//
// Seam: the crypto module.

#include "seventhslide/crypto/signing.hpp"

#include <stdexcept>
#include <string>
#include <string_view>

namespace seventhslide::sync {

/// What a file is. Neither part holds a line break, which the signed text is
/// told apart by.
struct FileName {
    /// The kind of file ("change file").
    std::string_view kind;
    /// Which one of its kind, its library's uid included.
    std::string name;
};

/// The file is not as its writer made it: it was cut or changed on the way or
/// here, or it is another file than its name says.
struct DamagedFile : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// A file as its writer made it that says what no computer takes.
struct RefusedFile : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// Where a file is from, as its body says. The computer's name and the time are
/// for people: nothing goes by them.
struct FileOrigin {
    /// The library's uid.
    std::string library;
    /// The name its writer goes by; empty for none.
    std::string computer;
    /// When it was written (``now_utc``).
    std::string time;

    friend bool operator==(const FileOrigin&, const FileOrigin&) = default;
};

/// What proves a file's content without the file. Two of one content are told
/// by their digests: a key may sign one text in more ways than one.
struct Stamp {
    /// The SHA-256 of the body, 64 lower-case hex digits.
    std::string digest;
    /// The file's signature, in base64.
    std::string signature;

    friend bool operator==(const Stamp&, const Stamp&) = default;
};

/// A file read, its signature checked.
struct SignedFile {
    /// Into the text it was read from.
    std::string_view body;
    /// The key that signed it. Whether it is the writer's is for who knows
    /// the members. A key other than the one they have for the writer is
    /// damage too, as anyone can sign a body anew.
    crypto::PublicKey key;
    Stamp stamp;
};

/// ``body`` as the text of the file ``file``, signed with ``key``.
[[nodiscard]] std::string sign_file(const FileName& file, std::string_view body, const crypto::SigningKey& key);

/// Read ``text``, the file ``file``, and check its signature. Throws
/// ``DamagedFile`` when it is not one, is larger than a store's files are, or
/// its signature is not of this file or not its key's.
[[nodiscard]] SignedFile read_signed(const FileName& file, std::string_view text);

/// Whether ``stamp`` is ``key``'s for the file ``file``.
[[nodiscard]] bool is_stamp(const crypto::PublicKey& key, const Stamp& stamp, const FileName& file);

/// Whether two files, each read by ``read_signed``, hold the same body,
/// whoever signed them.
[[nodiscard]] bool same_content(std::string_view a, std::string_view b);

}  // namespace seventhslide::sync
