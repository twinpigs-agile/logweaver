// File: src/platform/mappedfile_posix.cpp
// SPDX-License-Identifier: Apache-2.0
#include "mappedfile.hpp"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <limits>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>


namespace logweaver::impl {

    namespace {

        [[noreturn]] void fail(const char* operation)
        {
            throw std::system_error(errno, std::system_category(), operation);
        }

    } // namespace

    bool MappedFile::open(const std::filesystem::path& path, std::size_t create_size)
    {
        if (!bytes_.empty())
            throw std::logic_error("File already mapped");
        if (create_size > std::numeric_limits<off_t>::max())
            throw std::length_error("Storage too large");

        const int flags = O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
        struct Descriptor {
            int fd;
            ~Descriptor() { if (fd >= 0) ::close(fd); }
        } file{::open(path.c_str(), flags | (create_size ? O_CREAT | O_EXCL : 0), 0666)};
        if (file.fd < 0) {
            if (!create_size && errno == ENOENT)
                return false;
            fail("open storage");
        }

        if (create_size && ftruncate(file.fd, static_cast<off_t>(create_size)) < 0)
            fail("size new storage");
        struct stat info{};
        if (fstat(file.fd, &info) < 0)
            fail("inspect storage");
        if (!S_ISREG(info.st_mode) || info.st_nlink != 1 || info.st_size <= 0 ||
            static_cast<std::uintmax_t>(info.st_size) > std::numeric_limits<std::size_t>::max())
            throw std::invalid_argument("Expected nonempty storage with a single file name");

        const auto size = static_cast<std::size_t>(info.st_size);
        void* data = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, file.fd, 0);
        if (data == MAP_FAILED)
            fail("map storage");
        bytes_ = {static_cast<std::byte*>(data), size};
        return true;
    }

    void MappedFile::close() noexcept
    {
        if (!bytes_.empty())
            munmap(bytes_.data(), bytes_.size());
        bytes_ = {};
    }

    void MappedFile::flush() const
    {
        if (msync(bytes_.data(), bytes_.size(), MS_SYNC) < 0)
            fail("flush storage");
    }

    void MappedFile::publish(const std::filesystem::path& temporary,
                             const std::filesystem::path& destination)
    {
#ifdef __APPLE__
        if (renamex_np(temporary.c_str(), destination.c_str(), RENAME_EXCL) < 0)
#else
        if (renameat2(AT_FDCWD, temporary.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE) < 0)
#endif
            fail("publish storage");
    }

} // namespace logweaver::impl
