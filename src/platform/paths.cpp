// File: src/platform/paths.cpp
// SPDX-License-Identifier: Apache-2.0
#include "paths.hpp"

#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif


namespace logweaver::impl::platform {

    namespace fs = std::filesystem;

    namespace {

#ifdef _WIN32
        std::wstring environment(const wchar_t* name)
        {
            std::wstring value(64, L'\0');
            for (;;) {
                SetLastError(ERROR_SUCCESS);
                const auto length = GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size()));
                if (!length) {
                    const auto error = GetLastError();
                    if (error == ERROR_ENVVAR_NOT_FOUND || error == ERROR_SUCCESS)
                        return {};
                    throw std::system_error(error, std::system_category(), "read environment");
                }
                if (length < value.size()) {
                    value.resize(length);
                    return value;
                }
                value.resize(length);
            }
        }
#else
        std::string_view environment(const char* name)
        {
            const auto value = std::getenv(name);
            return value ? value : "";
        }
#endif

    } // namespace

    fs::path executable_path()
    {
#ifdef _WIN32
        std::wstring path(MAX_PATH, L'\0');
        for (;;) {
            const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
            if (!length)
                throw std::system_error(GetLastError(), std::system_category(), "locate executable");
            if (length < path.size()) {
                path.resize(length);
                return fs::canonical(path);
            }
            path.resize(path.size() * 2);
        }
#elif defined(__APPLE__)
        std::uint32_t length = 1024;
        std::string path(length, '\0');
        if (_NSGetExecutablePath(path.data(), &length) != 0) {
            path.resize(length);
            if (_NSGetExecutablePath(path.data(), &length) != 0)
                throw std::runtime_error("Cannot locate executable");
        }
        return fs::canonical(path.c_str());
#else
        return fs::canonical("/proc/self/exe");
#endif
    }

    Paths system_paths()
    {
#ifdef _WIN32
        wchar_t folder[MAX_PATH];
        const auto result = SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, 0, folder);
        if (FAILED(result))
            throw std::system_error(result, std::system_category(), "locate common application data");
        const auto directory = fs::path(folder) / L"LogWeaver";
        return {directory, directory};
#elif defined(__APPLE__)
        const fs::path directory = "/Library/Application Support/LogWeaver";
        return {directory, directory};
#else
        return {"/etc/logweaver", "/var/lib/logweaver"};
#endif
    }

    Paths resolve_paths()
    {
#ifdef _WIN32
        const auto home = environment(L"LOGWEAVER_HOME");
        const bool portable = home.empty() && environment(L"LOGWEAVER_PORTABLE") == L"1";
#else
        const auto home = environment("LOGWEAVER_HOME");
        const bool portable = home.empty() && environment("LOGWEAVER_PORTABLE") == "1";
#endif
        fs::path directory;
        if (!home.empty())
            directory = fs::absolute(home);
        else if (portable)
            directory = executable_path().parent_path() / "logweaver";
        else
            return system_paths();

        fs::create_directories(directory);
        return {directory, directory};
    }

} // namespace logweaver::impl::platform
