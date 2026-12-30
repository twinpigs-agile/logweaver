// File: src/storage/storage.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "../platform/mappedfile.hpp"
#include "../platform/namedmutex.hpp"
#include "../ringbuffer/ringbuffers.hpp"

#include <stdexcept>
#include <vector>


namespace logweaver::impl {

    class StorageError : public std::runtime_error {
    public:
        explicit StorageError(RingError error)
            : std::runtime_error("Storage operation failed"), error_(error)
        {}

        [[nodiscard]]
        RingError error() const noexcept { return error_; }

    private:
        RingError error_;
    };

    // Optional owner policy, installed before the first recovery. The client
    // leaves both callbacks empty. They run under the lock and must not reenter.
    struct RecoveryDiagnostics {
        void (*unavailable)(std::string_view) noexcept{};
        void (*failed)(RingError, const CollectionRepair&) noexcept{};
    };

    // The file and its .lw-lock companion share a directory and lifetime.
    // Do not replace, resize or unlink either while any process has it open.
    // Each instance owns its mapping. Access and all borrowed views must end
    // before the instance is destroyed. Acquisition is non-recursive.
    class Storage {

    public:

        // Empty sizes mean open existing only. Otherwise the supplied partition
        // must match an existing file and is also the fallback for repair.
        // OS errors throw std::system_error. Unrecoverable ring errors throw
        // StorageError on open or lock. No failed access grants a view.
        // An omitted mapping selects ring zero on creation and discovers the
        // persisted mapping on reopen. An explicit mapping must match.
        explicit Storage(const std::filesystem::path& path, RingBuffers::Sizes sizes = {},
                         std::optional<SeverityMapping> mapping = std::nullopt,
                         RecoveryDiagnostics diagnostics = {});

        // Open events.lw. Only creation reads logweaver.conf or uses defaults.
        [[nodiscard]]
        static Storage open_default(RecoveryDiagnostics diagnostics = {});

        // Explicit settings bypass logweaver.conf and must match an existing file.
        [[nodiscard]]
        static Storage open_default(RingBuffers::Sizes sizes,
                                    std::optional<SeverityMapping> mapping = std::nullopt);

        // Resolve the same location but never create events.lw.
        [[nodiscard]]
        static Storage open_existing();

        class Access {
        public:
            Access(const Access&) = delete;
            Access& operator=(const Access&) = delete;

            RingBuffers* operator->() const noexcept { return &buffers_; }
            RingBuffers& operator*() const noexcept { return buffers_; }

            // Recovery has already completed successfully before access is granted.
            bool was_abandoned() const noexcept
            {
                return guard_.status() == NamedMutex::Acquisition::abandoned;
            }

            // Pass suspected damage to the next acquirer, even on normal exit.
            void require_recovery() noexcept { guard_.require_recovery(); }

        private:
            friend class Storage;
            explicit Access(Storage& storage);

            NamedMutex::Guard guard_;
            RingBuffers& buffers_;
        };

        [[nodiscard]]
        Access lock() { return Access(*this); }

        // Immediately check the live mapping, repair damage and publish any
        // externally established counter floor under the same lock.
        void verify(counter_t floor = 0);

        // Caller already holds the mutex. Never recurse into lock or repair.
        // False means the local SYSTEM report was dropped without eviction.
        [[nodiscard]]
        static bool report(RingBuffers& buffers, std::string_view message) noexcept;

    private:
        struct CanonicalPath {
            std::filesystem::path value;
            std::filesystem::path config_file{};
        };
        Storage(CanonicalPath path, RingBuffers::Sizes sizes, std::optional<SeverityMapping> mapping,
                RecoveryDiagnostics diagnostics);
        void recover(counter_t floor = 0);

        NamedMutex mutex_;
        MappedFile file_;
        RingBuffers buffers_{{}};
        std::vector<std::uint64_t> sizes_;
        std::optional<SeverityMapping> mapping_;
        RecoveryDiagnostics diagnostics_;
        bool recovery_failed_{};
    };

} // namespace logweaver::impl
