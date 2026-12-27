// File: src/platform/namedmutex_linux.cpp
#include "namedmutex.hpp"
#include "mutexname.hpp"

#include <cerrno>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>


namespace logweaver::impl {

    namespace {

        struct Shared {
            pthread_mutex_t mutex;
            bool recovery_pending;
        };

        struct File {
            int fd;
            ~File() { if (fd >= 0) close(fd); }
        };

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
            state.recovery_pending = false;
        }

    } // namespace


    std::filesystem::path detail::mutex_path(std::string_view name)
    {
        return "/dev/shm/logweaver-" + std::to_string(geteuid()) + "-" + mutex_filename(name);
    }

    struct NamedMutex::Impl {
        Shared* state{};

        void map(int fd)
        {
            void* address = mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (address == MAP_FAILED)
                check(errno, "map named mutex");
            state = static_cast<Shared*>(address);
        }

        ~Impl()
        {
            // Other processes can still be using the published mutex.
            if (state)
                munmap(state, sizeof(Shared));
        }
    };

    NamedMutex::NamedMutex(std::string_view name) : impl_(std::make_unique<Impl>())
    {
        const auto path = detail::mutex_path(name);
        constexpr int flags = O_RDWR | O_CLOEXEC | O_NOFOLLOW;
        File file{open(path.c_str(), flags)};
        if (file.fd < 0 && errno == ENOENT) {
            // Never expose a half-initialized pthread object. Death before
            // linkat discards the private inode, death after it leaves a
            // fully usable mutex. Concurrent creators publish exactly one.
            File candidate{open("/dev/shm", O_TMPFILE | O_RDWR | O_CLOEXEC, 0600)};
            if (candidate.fd < 0)
                check(errno, "create named mutex");
            if (ftruncate(candidate.fd, sizeof(Shared)) < 0)
                check(errno, "size named mutex");

            Impl temporary;
            temporary.map(candidate.fd);
            initialize(*temporary.state);
#ifdef LOGWEAVER_FAULT_INJECTION
            detail::interrupt_mutex_initialization();
#endif
            // Using /proc also supports unprivileged linkat on older kernels.
            const auto source = "/proc/self/fd/" + std::to_string(candidate.fd);
            if (linkat(AT_FDCWD, source.c_str(), AT_FDCWD, path.c_str(), AT_SYMLINK_FOLLOW) == 0) {
                std::swap(impl_->state, temporary.state);
                return;
            }
            if (errno != EEXIST)
                check(errno, "publish named mutex");
            file.fd = open(path.c_str(), flags);
        }
        if (file.fd < 0)
            check(errno, "open named mutex");
        struct stat info{};
        if (fstat(file.fd, &info) < 0)
            check(errno, "inspect named mutex");
        if (!S_ISREG(info.st_mode) || info.st_uid != geteuid() || info.st_size != sizeof(Shared))
            check(EINVAL, "invalid named mutex");
        impl_->map(file.fd);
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
            state.recovery_pending = true;
            if (pthread_mutex_consistent(&state.mutex) != 0)
                std::terminate();
        } else if (result != 0) {
            error = {result, std::system_category()};
            return Acquisition::failed;
        }
        return state.recovery_pending ? Acquisition::abandoned : Acquisition::normal;
    }

    void NamedMutex::release(bool recovery_pending) noexcept
    {
        auto& state = *impl_->state;
        state.recovery_pending = recovery_pending;
        if (pthread_mutex_unlock(&state.mutex) != 0)
            std::terminate();
    }

} // namespace logweaver::impl
