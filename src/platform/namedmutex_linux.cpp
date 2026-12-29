// File: src/platform/namedmutex_linux.cpp
// SPDX-License-Identifier: Apache-2.0
#include "namedmutex.hpp"
#include "mutexname.hpp"

#include <atomic>
#include <cerrno>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>


namespace logweaver::impl {

    namespace {

        struct Shared {
            std::uint32_t dirty;
            std::uint32_t format;
            pthread_mutex_t mutex;
        };

        // Reject incompatible live pthread layouts on shared container volumes.
#ifdef __GLIBC__
        constexpr std::uint32_t format = 0x4C570201;
#else
        constexpr std::uint32_t format = 0x4C570202;
#endif

        void check(int error, const char* operation)
        {
            if (error)
                throw std::system_error(error, std::system_category(), operation);
        }

        void initialize(Shared& state)
        {
            pthread_mutexattr_t attr;
            check(pthread_mutexattr_init(&attr), "pthread_mutexattr_init");
            int error = pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
            if (!error)
                error = pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
            if (!error)
                error = pthread_mutex_init(&state.mutex, &attr);
            pthread_mutexattr_destroy(&attr);
            check(error, "initialize robust mutex");
            state.format = format;
        }

    } // namespace


    std::filesystem::path detail::mutex_path(std::string_view name)
    {
        return "/tmp/logweaver-" + mutex_filename(name);
    }

    struct NamedMutex::Impl {
        int fd{-1};
        Shared* state{};

        // Byte 0 serializes openers. A shared lock on byte 1 pins the native
        // object until the last mapping is gone, including across processes.
        int range_lock(off_t byte, short type, bool wait = true) const noexcept
        {
            struct flock lock{};
            lock.l_type = type;
            lock.l_whence = SEEK_SET;
            lock.l_start = byte;
            lock.l_len = 1;
            while (fcntl(fd, wait ? F_OFD_SETLKW : F_OFD_SETLK, &lock) < 0) {
                if (errno != EINTR)
                    return errno;
            }
            return 0;
        }

        ~Impl()
        {
            if (state)
                munmap(state, sizeof(Shared));
            if (fd >= 0)
                close(fd);
        }
    };

    NamedMutex::NamedMutex(std::string_view name)
        : NamedMutex(File{detail::mutex_path(name)})
    {}

    NamedMutex::NamedMutex(const File& file) : impl_(std::make_unique<Impl>())
    {
        auto& local = *impl_;
        local.fd = open(file.path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0666);
        if (local.fd < 0)
            check(errno, "open mutex file");
        check(local.range_lock(0, F_WRLCK), "serialize mutex initialization");

        struct stat info{};
        if (fstat(local.fd, &info) < 0)
            check(errno, "inspect mutex file");
        if (!S_ISREG(info.st_mode) || info.st_nlink != 1 ||
            (info.st_size && info.st_size != sizeof(Shared)))
            check(EINVAL, "invalid mutex file");

        const int pin = local.range_lock(1, F_WRLCK, false);
        if (pin && pin != EAGAIN && pin != EACCES)
            check(pin, "check mutex users");
        if (!info.st_size && (pin || ftruncate(local.fd, sizeof(Shared)) < 0))
            check(pin ? EINVAL : errno, "size mutex file");

        void* address = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, local.fd, 0);
        if (address == MAP_FAILED)
            check(errno, "map mutex file");
        local.state = static_cast<Shared*>(address);
        if (local.state->format && local.state->format != format)
            check(EINVAL, "incompatible mutex format");

        if (!pin) {
            // No process can still reference the native bytes. Preserve the
            // dirty marker, but never reuse a futex left by an earlier boot.
            local.state->format = 0;
            local.state->mutex = {};
#ifdef LOGWEAVER_STORAGE_TESTING
            detail::interrupt_mutex_initialization();
#endif
            initialize(*local.state);
        } else if (local.state->format != format) {
            check(EINVAL, "incomplete mutex initialization");
        }

        check(local.range_lock(1, F_RDLCK), "pin mutex file");
        check(local.range_lock(0, F_UNLCK), "finish mutex initialization");
    }

    NamedMutex::~NamedMutex() = default;

    NamedMutex::Acquisition NamedMutex::acquire(std::error_code& error) noexcept
    {
        auto& state = *impl_->state;
        const int result = pthread_mutex_lock(&state.mutex);
        if (result == EOWNERDEAD) {
            // Restore the native lock immediately. Unlocking an inconsistent
            // robust mutex would permanently poison it. Application recovery
            // is independent and remains pending across unsuccessful retries.
            if (pthread_mutex_consistent(&state.mutex) != 0)
                std::terminate();
        } else if (result != 0) {
            error = {result, std::system_category()};
            return Acquisition::failed;
        }
        const auto previous = std::atomic_ref(state.dirty).exchange(1, std::memory_order_relaxed);
        return result == EOWNERDEAD || previous ? Acquisition::abandoned : Acquisition::normal;
    }

    void NamedMutex::release(bool recovery_pending) noexcept
    {
        auto& state = *impl_->state;
        if (!recovery_pending)
            std::atomic_ref(state.dirty).store(0, std::memory_order_relaxed);
        if (pthread_mutex_unlock(&state.mutex) != 0)
            std::terminate();
    }

} // namespace logweaver::impl
