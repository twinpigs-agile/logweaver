// File: tests/platform/process.hpp
#pragma once

#include <cstdlib>
#include <string>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cerrno>
#include <pthread.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#else
#include <sys/syscall.h>
#endif
#include <sys/wait.h>
#include <unistd.h>
#endif


namespace logweaver::impl::test {

    // Start a fresh copy of the test executable. Only the test-generated
    // alphanumeric arguments are passed, with no inherited mutex handles.
    class Child {

    public:

        Child(const std::string& action, const std::string& name)
        {
#ifdef _WIN32
            wchar_t path[32768];
            if (!GetModuleFileNameW(nullptr, path, 32768))
                throw std::system_error(GetLastError(), std::system_category());
            const auto args = " --child " + action + " " + name;
            auto command = L"\"" + std::wstring(path) + L"\"" + std::wstring(args.begin(), args.end());
            STARTUPINFOW startup{};
            startup.cb = sizeof(startup);
            PROCESS_INFORMATION process{};
            if (!CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                                nullptr, nullptr, &startup, &process))
                throw std::system_error(GetLastError(), std::system_category());
            CloseHandle(process.hThread);
            handle_ = process.hProcess;
#else
#ifdef __APPLE__
            char executable[4096];
            std::uint32_t length = sizeof(executable);
            if (_NSGetExecutablePath(executable, &length))
                throw std::runtime_error("Test executable path too long");
#else
            const char* executable = "/proc/self/exe";
#endif
            pid_ = fork();
            if (pid_ < 0)
                throw std::system_error(errno, std::system_category());
            if (pid_ == 0) {
                execl(executable, "logweaver_mutex_tests", "--child",
                      action.c_str(), name.c_str(), nullptr);
                _exit(127);
            }
#endif
        }

        Child(const Child&) = delete;
        Child& operator=(const Child&) = delete;

        ~Child()
        {
#ifdef _WIN32
            CloseHandle(handle_);
#endif
        }

        int wait() const
        {
#ifdef _WIN32
            DWORD code;
            if (WaitForSingleObject(handle_, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(handle_, &code))
                return -1;
            return static_cast<int>(code);
#else
            int status;
            pid_t result;
            do {
                result = waitpid(pid_, &status, 0);
            } while (result < 0 && errno == EINTR);
            return result == pid_ && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
        }

    private:

#ifdef _WIN32
        HANDLE handle_;
#else
        pid_t pid_;
#endif
    };

    // Bypass stack unwinding so neither the guard nor its mutex is released.
    [[noreturn]] inline void die(int code)
    {
#ifdef _WIN32
        TerminateProcess(GetCurrentProcess(), code);
#endif
        std::_Exit(code);
    }

} // namespace logweaver::impl::test
