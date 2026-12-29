// File: src/platform/namedmutex_macos.cpp
// SPDX-License-Identifier: Apache-2.0
#include "namedmutex.hpp"
#include "mutexname.hpp"

#include <atomic>
#include <cerrno>
#include <fcntl.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>


namespace logweaver::impl {

    std::filesystem::path detail::mutex_path(std::string_view name)
    {
        return "/tmp/logweaver-" + mutex_filename(name);
    }

    // Darwin has no robust process-shared pthread mutex. Each acquisition
    // takes a separate open-file-description lock, even within one process.
    // Process exit closes it automatically. A pthread exit hook also drops
    // the lock on thread exit without clearing the dirty marker.
    struct NamedMutex::Impl {
        std::filesystem::path path;
        std::uint32_t* dirty{};
        dev_t device{};
        ino_t inode{};
        pthread_key_t key{};
        int owner{-1};

        static void abandon(void* value) noexcept
        {
            auto& self = *static_cast<Impl*>(value);
            close(self.owner);
        }

        Impl()
        {
            const auto error = pthread_key_create(&key, abandon);
            if (error)
                throw std::system_error(error, std::system_category(), "create lock exit hook");
        }

        ~Impl()
        {
            pthread_key_delete(key);
            if (dirty)
                munmap(dirty, sizeof(*dirty));
        }
    };

    NamedMutex::NamedMutex(std::string_view name)
        : NamedMutex(File{detail::mutex_path(name)})
    {}

    NamedMutex::NamedMutex(const File& file) : impl_(std::make_unique<Impl>())
    {
        impl_->path = file.path;
        struct Descriptor {
            int fd;
            ~Descriptor() { if (fd >= 0) close(fd); }
        } file_handle{open(file.path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0666)};
        const auto fd = file_handle.fd;
        struct stat info{};
        if (fd < 0 || fstat(fd, &info) < 0)
            throw std::system_error(errno, std::system_category(), "open mutex marker");
        if (!S_ISREG(info.st_mode) || info.st_nlink != 1 ||
            (info.st_size && info.st_size != sizeof(std::uint32_t)))
            throw std::invalid_argument("Invalid mutex marker");
#ifdef LOGWEAVER_STORAGE_TESTING
        detail::interrupt_mutex_initialization();
#endif
        if (!info.st_size && ftruncate(fd, sizeof(std::uint32_t)) < 0)
            throw std::system_error(errno, std::system_category(), "size mutex marker");
        void* ptr = mmap(nullptr, sizeof(std::uint32_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (ptr == MAP_FAILED)
            throw std::system_error(errno, std::system_category(), "map mutex marker");
        impl_->dirty = static_cast<std::uint32_t*>(ptr);
        impl_->device = info.st_dev;
        impl_->inode = info.st_ino;
    }

    NamedMutex::~NamedMutex() = default;

    NamedMutex::Acquisition NamedMutex::acquire(std::error_code& error) noexcept
    {
        const int fd = open(impl_->path.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        const auto failed = [&](int code) {
            error = {code, std::system_category()};
            if (fd >= 0)
                close(fd);
            return Acquisition::failed;
        };
        struct stat info{};
        if (fd < 0 || fstat(fd, &info) < 0)
            return failed(errno);
        if (info.st_dev != impl_->device || info.st_ino != impl_->inode)
            return failed(ESTALE);
        while (flock(fd, LOCK_EX) < 0)
            if (errno != EINTR)
                return failed(errno);

        impl_->owner = fd;
        if (int code = pthread_setspecific(impl_->key, impl_.get()))
            return failed(code);
        return std::atomic_ref(*impl_->dirty).exchange(1) ? Acquisition::abandoned : Acquisition::normal;
    }

    void NamedMutex::release(bool recovery_pending) noexcept
    {
        if (!recovery_pending)
            std::atomic_ref(*impl_->dirty).store(0);
        if (pthread_setspecific(impl_->key, nullptr) || close(impl_->owner))
            std::terminate();
    }

} // namespace logweaver::impl
