/*------------------------------------------------------------------------------
-- The MIT License (MIT)
--
-- Copyright © 2026, Laboratory of Plasma Physics- CNRS
--
-- Permission is hereby granted, free of charge, to any person obtaining a copy
-- of this software and associated documentation files (the “Software”), to deal
-- in the Software without restriction, including without limitation the rights
-- to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
-- of the Software, and to permit persons to whom the Software is furnished to do
-- so, subject to the following conditions:
--
-- The above copyright notice and this permission notice shall be included in all
-- copies or substantial portions of the Software.
--
-- THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
-- INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
-- PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
-- HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
-- OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
-- SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
-------------------------------------------------------------------------------*/
#pragma once

#include <cstddef>
#include <filesystem>

#if defined(_WIN32)
#if !defined(NOMINMAX)
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

// Helpers to make sure a saved file is on the disk, not only in the OS cache.
namespace cdf::io::disk_sync
{

#if defined(_WIN32)

// The OS cache is shared by every handle of a file: flushing through a new handle writes what
// the std::fstream handle left there.
[[nodiscard]] inline bool flush_file(const std::filesystem::path& path)
{
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    const bool flushed = FlushFileBuffers(file) != 0;
    return (CloseHandle(file) != 0) && flushed;
}

#else

// Bytes written between two calls to start_writeback, see man sync_file_range(2).
inline constexpr std::size_t writeback_step = 8 * 1024 * 1024;

// Asks the kernel to start writing this range to the disk, without waiting: the disk works
// while the rest of the file is produced, and the final fsync only waits for the tail.
inline void start_writeback(
    [[maybe_unused]] int fd, [[maybe_unused]] std::size_t offset, [[maybe_unused]] std::size_t size)
{
#if defined(__linux__)
    // Only a hint: its errors also come out of the final fsync, which is the one checked.
    (void)::sync_file_range(fd, static_cast<off_t>(offset), static_cast<off_t>(size),
        SYNC_FILE_RANGE_WRITE);
#endif
}

// macOS fsync leaves the data in the drive's own cache: F_FULLFSYNC flushes it too
// (man fsync(2) on macOS). Some file systems refuse F_FULLFSYNC, fsync is then the best left.
[[nodiscard]] inline bool flush_fd(int fd)
{
#if defined(__APPLE__)
    if (::fcntl(fd, F_FULLFSYNC) == 0)
        return true;
#endif
    return ::fsync(fd) == 0;
}

// A new file's name lives in its directory: without this, a crash can lose the whole file even
// though its content is on the disk (man fsync(2)).
[[nodiscard]] inline bool flush_parent_directory(const std::filesystem::path& path)
{
    const auto parent = path.has_parent_path() ? path.parent_path() : std::filesystem::path { "." };
    const int fd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd == -1)
        return false;
    const bool flushed = flush_fd(fd);
    return (::close(fd) == 0) && flushed;
}

#endif

}
