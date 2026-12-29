// File: src/platform/mappedfile.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <span>


namespace logweaver::impl {

    // A writable shared mapping. A zero size opens an existing regular file
    // at its actual size. A positive size always creates a new file exclusively.
    class MappedFile {

    public:

        MappedFile() = default;
        ~MappedFile() { close(); }

        MappedFile(const MappedFile&) = delete;
        MappedFile& operator=(const MappedFile&) = delete;

        // Only a missing file on an existing-only open returns false.
        [[nodiscard]]
        bool open(const std::filesystem::path& path, std::size_t create_size = 0);

        std::span<std::byte> bytes() const noexcept { return bytes_; }
        void close() noexcept;
        void flush() const;

        // Atomic same-directory publication. Never replace an existing file.
        static void publish(const std::filesystem::path& temporary,
                            const std::filesystem::path& destination);

    private:

        std::span<std::byte> bytes_;
    };

} // namespace logweaver::impl
