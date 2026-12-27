// File: src/platform/namedmutex_windows.cpp
#include "namedmutex.hpp"
#include "mutexname.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <sddl.h>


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
        const auto result = SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, 0, folder);
        if (FAILED(result))
            throw std::system_error(result, std::system_category(), "locate common application data");
        const auto directory = std::filesystem::path(folder) / L"LogWeaver";
        std::filesystem::create_directories(directory);
        return directory / filename;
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

    NamedMutex::NamedMutex(std::string_view name)
        : NamedMutex(File{detail::mutex_path(name)})
    {}

    NamedMutex::NamedMutex(const File& backing) : impl_(std::make_unique<Impl>())
    {
        Handle file{CreateFileW(backing.path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
        if (file.value == INVALID_HANDLE_VALUE)
            fail("open mutex marker");

        // Tie the global kernel name to the shared file across sessions.
        BY_HANDLE_FILE_INFORMATION info;
        if (!GetFileInformationByHandle(file.value, &info))
            fail("identify mutex marker");
        if (info.nNumberOfLinks != 1 || info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ||
            info.nFileSizeHigh || (info.nFileSizeLow && info.nFileSizeLow != sizeof(LONG)))
            throw std::invalid_argument("Invalid mutex file");
        const auto key = L"Global\\LogWeaver-v2-" + std::to_wstring(info.dwVolumeSerialNumber)
                         + L"-" + std::to_wstring(info.nFileIndexHigh)
                         + L"-" + std::to_wstring(info.nFileIndexLow);
        // File ACLs control access to the data. Sessions and services only
        // need permission to wait on and release this kernel object.
        PSECURITY_DESCRIPTOR descriptor{};
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:(A;;0x00100001;;;AU)(A;;0x00100001;;;SY)", SDDL_REVISION_1, &descriptor, nullptr))
            fail("create mutex access descriptor");
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
        impl_->mutex.value = CreateMutexExW(&security, key.c_str(), 0, SYNCHRONIZE | MUTEX_MODIFY_STATE);
        const auto error = GetLastError();
        LocalFree(descriptor);
        if (!impl_->mutex.value)
            throw std::system_error(error, std::system_category(), "create named mutex");
#ifdef LOGWEAVER_STORAGE_TESTING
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
