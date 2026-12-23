#include "seventhslide/library/computer_key.hpp"

#include "seventhslide/library/store_file.hpp"

#include <stdexcept>

namespace seventhslide::library {

std::filesystem::path computer_key_file(const std::filesystem::path& data_dir)
{
    return data_dir / std::string{k_computer_key_filename};
}

crypto::SigningKey load_computer_key(const std::filesystem::path& data_dir)
{
    const StoreFile file(computer_key_file(data_dir));
    auto got = file.read();
    if (got.state == StoreFileRead::State::Missing) {
        auto key = crypto::SigningKey::generate();
        if (file.write(key.pem())) {
            return key;
        }
        // Made by another start meanwhile, that one is the key.
        got = file.read();
        if (got.state == StoreFileRead::State::Missing) {
            throw std::runtime_error("This computer's sync key could not be written: " + file.path().string());
        }
    }
    if (got.state == StoreFileRead::State::Read) {
        if (auto key = crypto::SigningKey::from_pem(got.bytes)) {
            return *key;
        }
    }
    throw std::runtime_error(store_file_refusal("The file that keeps this computer's sync key", file.path(), got,
                                                "this computer must be invited to its libraries again",
                                                "it holds no key"));
}

}  // namespace seventhslide::library
