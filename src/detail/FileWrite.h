#pragma once

#include "cyprisme/core/Memory.h"
#include "cyprisme/core/Status.h"
#include "detail/FilePath.h"

#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

namespace cyprisme::detail {

/// Writes the whole file `filePath` (a UTF-8 name). The bytes go to a new file beside it, which takes its
/// name once complete: at any time the file is the old one or the new one, whole. With a full disk, or a
/// program that is stopped, the old one stays. A failure leaves nothing behind.
[[nodiscard]] inline Status replaceFile(std::string_view filePath, ByteSpan bytes) {
    namespace fs = std::filesystem;
    const auto write = [bytes](const fs::path& path) {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file) {
            return Status::error(StatusCode::IoError, "Failed to open the output file");
        }
        if (!bytes.empty()) {
            file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        file.close(); // the last bytes are written here: a full disk may only show now
        return file ? Status::ok() : Status::error(StatusCode::IoError, "Failed to write the output file");
    };

    try {
        std::error_code ec;
        fs::path target = utf8Path(filePath);
        if (target.empty()) {
            return Status::error(StatusCode::IoError, "Failed to open the output file");
        }
        if (fs::is_symlink(target, ec)) { // the file it leads to is replaced, not the link
            const fs::path real = fs::canonical(target, ec);
            target = ec ? target : real;
        }
        const fs::file_status status = fs::status(target, ec);
        const bool exists = fs::exists(status);
        if (exists && !fs::is_regular_file(status)) {
            return write(target); // a device, a pipe: nothing to keep (and a folder cannot be opened)
        }
        // A file that could not be written, read-only for instance, is not replaced either.
        if (exists && !std::ofstream(target, std::ios::binary | std::ios::in | std::ios::out)) {
            return Status::error(StatusCode::IoError, "Failed to open the output file");
        }

        // A name no other thread, nor another program, takes.
        static std::atomic<unsigned long long> counter{0u};
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        fs::path temporary = target;
        temporary += "." + std::to_string(now) + "-" +
                     std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + "-" +
                     std::to_string(counter.fetch_add(1u)) + ".tmp";
        Status result = write(temporary);
        if (result) {
            if (exists) {
                fs::permissions(temporary, status.permissions(), ec);
            }
            // On Windows, a file that someone reads cannot be replaced: a virus scanner or an indexer
            // lets go of it at once, a page reader (`FilePageIoBackend`) does not.
            fs::rename(temporary, target, ec);
            for (int attempt = 0; ec && attempt < 20; ++attempt) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                fs::rename(temporary, target, ec);
            }
            if (ec) {
                result = Status::error(StatusCode::IoError, "Failed to replace the output file: is it in use?");
            }
        }
        if (!result) {
            fs::remove(temporary, ec);
        }
        return result;
    } catch (const std::exception&) { // out of memory, or a name the system refuses
        return Status::error(StatusCode::IoError, "Failed to write the output file");
    }
}

} // namespace cyprisme::detail
