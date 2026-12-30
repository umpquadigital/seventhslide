#pragma once

// A write of another connection's to a library, as a sync makes one: it keeps every
// other write to that library waiting until it is ended.

#include <seventhslide/db/database.hpp>

#include <chrono>
#include <exception>
#include <filesystem>
#include <future>
#include <string>
#include <thread>

namespace seventhslide::test {

/// Under way once made, on a thread of its own.
class OtherWrite {
public:
    /// A write that does ``sql``, there for others once it is ended; with
    /// none it changes nothing.
    explicit OtherWrite(const std::filesystem::path& file, const std::string& sql = {})
        : thread_([this, file, sql] {
              try {
                  auto db = db::Database::open_file(file);
                  db.exec("BEGIN IMMEDIATE");
                  if (!sql.empty()) {
                      db.exec(sql);
                  }
                  begun_.set_value();
                  std::this_thread::sleep_for(ends_.get_future().get());
                  db.exec(sql.empty() ? "ROLLBACK" : "COMMIT");
              } catch (...) {
                  begun_.set_exception(std::current_exception());
              }
          })
    {
        try {
            begun_.get_future().get();
        } catch (...) {
            thread_.join();
            throw;
        }
    }
    OtherWrite(const OtherWrite&) = delete;
    OtherWrite& operator=(const OtherWrite&) = delete;
    ~OtherWrite() { end(); }

    /// End it ``when`` from now.
    void end_after(std::chrono::milliseconds when)
    {
        if (!ending_) {
            ending_ = true;
            ends_.set_value(when);
        }
    }
    /// End it, and wait until it has.
    void end()
    {
        end_after(std::chrono::milliseconds(0));
        if (thread_.joinable()) {
            thread_.join();
        }
    }

private:
    std::promise<void> begun_;
    std::promise<std::chrono::milliseconds> ends_;
    bool ending_ = false;
    /// Last: it uses the others.
    std::thread thread_;
};

}  // namespace seventhslide::test
