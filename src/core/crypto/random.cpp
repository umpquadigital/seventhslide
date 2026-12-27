#include "seventhslide/crypto/random.hpp"

#include "openssl_support.hpp"
#include "seventhslide/crypto/encoding.hpp"

#include <openssl/rand.h>

namespace seventhslide::crypto {

std::string random_bytes(std::size_t n)
{
    std::string out(n, '\0');
    if (n > 0) {
        openssl::check(RAND_bytes(reinterpret_cast<unsigned char*>(out.data()),
                                  static_cast<int>(n)),
                       "No random bytes could be had from the system");
    }
    return out;
}

std::string random_hex(std::size_t n)
{
    return to_hex(random_bytes(n));
}

}  // namespace seventhslide::crypto
