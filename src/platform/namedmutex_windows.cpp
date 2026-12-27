// File: src/platform/namedmutex_windows.cpp
#include "namedmutex.hpp"
#include "mutexname.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>


namespace logweaver::impl {

    namespace {

        [[noreturn]] void fail(const char* operation)
        {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
        }

        struct Handle {
            HANDLE value{};
            ~Handle()
            {
                if (value && value != INVALID_HANDLE_VALUE)
                    CloseHandle(value);
            }
        };

    } // namespace

    std::filesystem::path detail::mutex_path(std::string_view name)
    {
        const auto filename = mutex_filename(name);
        wchar_t folder[MAX_PATH];
        const auto result = SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, folder);
        if (FAILED(result))
            throw std::system_error(result, std::system_category(), "locate local application data");
        return std::filesystem::path(folder) / L"LogWeaver" / filename;
    }

    struct NamedMutex::Impl {
        Handle mutex;
        LONG* dirty{};

        ~Impl()
        {
            if (dirty)
                UnmapViewOfFile(dirty);
        }
    };

    NamedMutex::NamedMutex(std::string_view name) : impl_(std::make_unique<Impl>())
    {
        const auto path = detail::mutex_path(name);
        std::filesystem::create_directories(path.parent_path());
        Handle file{CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (file.value == INVALID_HANDLE_VALUE)
            fail("open mutex marker");

        // Tie the global kernel name to the same per-user file across sessions.
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(file.value, &info))
            fail("identify mutex marker");
        const auto key = L"Global\\LogWeaver-v1-" + std::to_wstring(info.dwVolumeSerialNumber)
                         + L"-" + std::to_wstring(info.nFileIndexHigh)
                         + L"-" + std::to_wstring(info.nFileIndexLow);
        impl_->mutex.value = CreateMutexW(nullptr, FALSE, key.c_str());
        if (!impl_->mutex.value)
            fail("create named mutex");
#ifdef LOGWEAVER_FAULT_INJECTION
        detail::interrupt_mutex_initialization();
#endif
        // The mapping extends an empty file, including one left behind by
        // an interrupted opener. Never reset an existing marker on open.
        Handle mapping{CreateFileMappingW(file.value, nullptr, PAGE_READWRITE, 0, sizeof(LONG), nullptr)};
        if (!mapping.value)
            fail("create mutex marker mapping");
        impl_->dirty = static_cast<LONG*>(MapViewOfFile(mapping.value, FILE_MAP_WRITE, 0, 0, sizeof(LONG)));
        if (!impl_->dirty)
            fail("map mutex marker");
    }

    NamedMutex::~NamedMutex() = default;

    NamedMutex::Acquisition NamedMutex::acquire(std::error_code& error) noexcept
    {
        const DWORD result = WaitForSingleObject(impl_->mutex.value, INFINITE);
        if (result != WAIT_OBJECT_0 && result != WAIT_ABANDONED) {
            error = {static_cast<int>(GetLastError()), std::system_category()};
            return Acquisition::failed;
        }
        // WAIT_ABANDONED alone is lost when the last handle disappears.
        // Publish the obligation before giving the caller access to storage.
        const LONG previous = InterlockedExchange(impl_->dirty, 1);
        return result == WAIT_ABANDONED || previous ? Acquisition::abandoned : Acquisition::normal;
    }

    void NamedMutex::release(bool recovery_pending) noexcept
    {
        if (!recovery_pending)
            InterlockedExchange(impl_->dirty, 0);
        if (!ReleaseMutex(impl_->mutex.value))
            std::terminate();
    }

} // namespace logweaver::impl
