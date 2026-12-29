// File: src/platform/process.cpp
// SPDX-License-Identifier: Apache-2.0
#include "process.hpp"
#include "paths.hpp"

#include <cerrno>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#endif


namespace logweaver::impl::platform {

#ifndef _WIN32
    void register_pid_refresh(std::uint64_t& pid)
    {
        // Publish the address before installing the handler. In the child,
        // update just the private PID copy without entering the singleton
        // initialization guard or touching any process-shared state.
        static std::uint64_t* cached_pid{};
        cached_pid = &pid;
        const auto refresh = []() noexcept {
            *cached_pid = static_cast<std::uint64_t>(getpid());
        };
        if (const auto error = pthread_atfork(nullptr, nullptr, refresh)) {
            cached_pid = nullptr;
            throw std::system_error(error, std::system_category(), "register logger fork handler");
        }
    }
#endif

    ProcessInfo process_info()
    {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        wchar_t host[256];
        DWORD length = 256;
        if (!GetComputerNameExW(ComputerNameDnsHostname, host, &length))
            throw std::system_error(GetLastError(), std::system_category(), "read hostname");
        const auto utf8 = [](const std::filesystem::path& path) {
            const auto text = path.u8string();
            return std::string(reinterpret_cast<const char*>(text.data()), text.size());
        };
        return {GetCurrentProcessId(), utf8(host), utf8(executable_path().filename()), info.dwPageSize};
#else
        const auto page_size = sysconf(_SC_PAGESIZE);
        if (page_size <= 0)
            throw std::system_error(errno ? errno : EINVAL, std::system_category(), "read page size");
        char host[256]{};
        if (gethostname(host, sizeof(host)) != 0)
            throw std::system_error(errno, std::system_category(), "read hostname");
        host[sizeof(host) - 1] = '\0';
        return {static_cast<std::uint64_t>(getpid()), host, executable_path().filename().native(),
                static_cast<std::size_t>(page_size)};
#endif
    }

    std::uint64_t thread_id()
    {
#ifdef _WIN32
        return GetCurrentThreadId();
#elif defined(__APPLE__)
        std::uint64_t tid{};
        if (const auto error = pthread_threadid_np(nullptr, &tid))
            throw std::system_error(error, std::system_category(), "read thread id");
        return tid;
#else
        return static_cast<std::uint64_t>(syscall(SYS_gettid));
#endif
    }

} // namespace logweaver::impl::platform
