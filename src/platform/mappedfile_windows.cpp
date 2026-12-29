// File: src/platform/mappedfile_windows.cpp
// SPDX-License-Identifier: Apache-2.0
#include "mappedfile.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <limits>


namespace logweaver::impl {

    namespace {

        struct Handle {
            HANDLE value;
            ~Handle()
            {
                if (value && value != INVALID_HANDLE_VALUE)
                    CloseHandle(value);
            }
        };

        [[noreturn]] void fail(const char* operation)
        {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
        }

    } // namespace

    bool MappedFile::open(const std::filesystem::path& path, std::size_t create_size)
    {
        if (!bytes_.empty())
            throw std::logic_error("File already mapped");
        if (create_size > std::numeric_limits<LONGLONG>::max())
            throw std::length_error("Storage too large");

        Handle file{CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                create_size ? CREATE_NEW : OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
        if (file.value == INVALID_HANDLE_VALUE) {
            if (!create_size && GetLastError() == ERROR_FILE_NOT_FOUND)
                return false;
            fail("open storage");
        }
        if (create_size) {
            LARGE_INTEGER length{};
            length.QuadPart = static_cast<LONGLONG>(create_size);
            if (!SetFilePointerEx(file.value, length, nullptr, FILE_BEGIN) || !SetEndOfFile(file.value))
                fail("size new storage");
        }

        BY_HANDLE_FILE_INFORMATION info{};
        LARGE_INTEGER length{};
        if (!GetFileInformationByHandle(file.value, &info) || !GetFileSizeEx(file.value, &length))
            fail("inspect storage");
        if (info.nNumberOfLinks != 1 || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            length.QuadPart <= 0 || static_cast<ULONGLONG>(length.QuadPart) > std::numeric_limits<std::size_t>::max())
            throw std::invalid_argument("Expected nonempty storage with a single file name");

        Handle mapping{CreateFileMappingW(file.value, nullptr, PAGE_READWRITE, 0, 0, nullptr)};
        if (!mapping.value)
            fail("create storage mapping");
        const auto size = static_cast<std::size_t>(length.QuadPart);
        void* data = MapViewOfFile(mapping.value, FILE_MAP_WRITE, 0, 0, size);
        if (!data)
            fail("map storage");
        bytes_ = {static_cast<std::byte*>(data), size};
        return true;
    }

    void MappedFile::close() noexcept
    {
        if (!bytes_.empty())
            UnmapViewOfFile(bytes_.data());
        bytes_ = {};
    }

    void MappedFile::flush() const
    {
        if (!FlushViewOfFile(bytes_.data(), bytes_.size()))
            fail("flush storage");
    }

    void MappedFile::publish(const std::filesystem::path& temporary,
                             const std::filesystem::path& destination)
    {
        if (!MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH))
            fail("publish storage");
    }

} // namespace logweaver::impl
