#pragma once

// The public half of SeventhSlide's release key, which every release's
// checksums are signed with (signed_release.hpp): the base64 line of a
// minisign public key, as `tools/sign_release.py public-key` prints it.
//
// The owner makes the key and keeps its secret half offline, never in the
// repository or its workflows (docs/BUILDING.md, "Signing a release"). Until
// it is set here a build has no key, cannot tell a release it may trust,
// and so does not check for updates; tools/release_version.py refuses to
// build a release without it.

#include <string_view>

namespace seventhslide::update {

inline constexpr std::string_view k_release_key = "";

} // namespace seventhslide::update
