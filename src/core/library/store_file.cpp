#include "seventhslide/library/store_file.hpp"

#include "seventhslide/util/atomic_file.hpp"
#include "seventhslide/util/read_file.hpp"

#include <system_error>
#include <utility>

namespace seventhslide::library {

namespace fs = std::filesystem;

std::string store_file_refusal(std::string_view what, const fs::path& file, const StoreFileRead& got,
                               std::string_view moved_aside, std::string_view found)
{
    const auto it = std::string(what) + ", " + file.string() + ", ";
    if (got.state == StoreFileRead::State::Unreadable) {
        return it + "cannot be read. It is left as it is. Try again by starting SeventhSlide again, or give this "
                    "user permission to read it first.";
    }
    return it + "is damaged" + (found.empty() ? "" : ": ") + std::string(found)
           + ". It is left as it is. Put it right or restore it from a backup, then start SeventhSlide again. "
             "Moved aside, "
           + std::string(moved_aside) + ".";
}

std::string store_file_refusal(std::string_view what, const fs::path& file, const nlohmann::json& version)
{
    return std::string(what) + ", " + file.string() + ", is version " + version.dump()
           + ", which this build does not read. It is left as it is. Open it with the newer SeventhSlide that "
             "wrote it.";
}

StoreFile::StoreFile(fs::path file)
    : file_(std::move(file))
{
}

StoreFileRead StoreFile::read() const
{
    StoreFileRead got;
    std::error_code ec;
    // What is there is looked at before it is opened: a folder, or a pipe
    // that would hold the read, is not the file.
    const auto status = fs::status(file_, ec);
    if (status.type() == fs::file_type::not_found) {
        got.state = StoreFileRead::State::Missing;
    } else if (ec) {
        got.state = StoreFileRead::State::Unreadable;
        got.error = ec.message();
    } else if (!fs::is_regular_file(status)) {
        got.state = StoreFileRead::State::Unreadable;
        got.error = "not a file";
    } else if (auto bytes = util::read_file(file_)) {
        got.state = StoreFileRead::State::Read;
        got.bytes = std::move(*bytes);
    } else {
        got.state = StoreFileRead::State::Unreadable;
        got.error = "it could not be opened or read";
    }
    // Found fine, a problem found later is a new one, to tell again; unless
    // the owner finds these bytes damaged after all (found_damaged).
    told_before_read_ = told_;
    if (got.usable()) {
        told_ = false;
    }
    // Not its bytes: nobody asks for them again.
    last_ = StoreFileRead{.state = got.state, .error = got.error};
    return got;
}

void StoreFile::found_damaged(std::string why) const
{
    if (!last_) {
        last_.emplace();
    }
    last_->state = StoreFileRead::State::Damaged;
    last_->error = std::move(why);
    told_ = told_before_read_;
}

bool StoreFile::write(std::string_view contents) const
{
    if (!last_ || !last_->usable()) {
        return false;
    }
    std::error_code ec;
    fs::create_directories(file_.parent_path(), ec);
    if (last_->state == StoreFileRead::State::Missing) {
        if (util::write_new_file_atomically(file_, contents, util::FileAccess::OwnerOnly) != util::NewFile::Written) {
            return false;
        }
        last_->state = StoreFileRead::State::Read;
        return true;
    }
    return util::write_file_atomically(file_, contents, util::FileAccess::OwnerOnly);
}

bool StoreFile::refusing() const noexcept
{
    return last_ && !last_->usable();
}

std::optional<StoreFileRead> StoreFile::take_problem_to_tell() const
{
    if (!last_ || last_->usable() || told_) {
        return std::nullopt;
    }
    told_ = true;
    return last_;
}

JsonStoreFile::JsonStoreFile(fs::path file)
    : file_(std::move(file))
{
}

StoreFileRead JsonStoreFile::read() const
{
    auto got = file_.read();
    if (got.state != StoreFileRead::State::Read) {
        return got;
    }
    try {
        auto doc = nlohmann::json::parse(got.bytes);
        if (doc.is_object()) {
            got.doc = std::move(doc);
            return got;
        }
        got.error = "not a JSON object";
    } catch (const nlohmann::json::exception& ex) {
        // A syntax error, or a number too large to hold.
        got.error = ex.what();
    }
    got.state = StoreFileRead::State::Damaged;
    file_.found_damaged(got.error);
    return got;
}

bool JsonStoreFile::write(const nlohmann::json& doc) const
{
    return file_.write(doc.dump(2) + '\n');
}

std::optional<StoreFileRead> JsonStoreFile::take_problem_to_tell() const
{
    if (!file_.has_read()) {
        (void)read();
    }
    return file_.take_problem_to_tell();
}

}  // namespace seventhslide::library
