// File: src/platform/namedmutex.hpp
#pragma once

#include <memory>
#include <string_view>
#include <system_error>


namespace logweaver::impl {

    // Non-recursive. All participants must use the same user account and
    // local namespace. Names are case-sensitive byte strings (1..80 bytes).
    // Use stable names. The small backing objects outlive the last opener
    // and must never be removed or replaced while in use.
    class NamedMutex {

    public:

        enum class Acquisition { normal, abandoned, failed };

        // Keep the mutex alive until this guard is destroyed on the acquiring
        // thread. Both normal and abandoned acquisitions give exclusive access.
        class Guard {

        public:

            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;

            ~Guard()
            {
                if (owns_lock())
                    mutex_.release(recovery_pending_);
            }

            [[nodiscard]]
            Acquisition status() const noexcept { return status_; }

            [[nodiscard]]
            bool owns_lock() const noexcept { return status_ != Acquisition::failed; }

            [[nodiscard]]
            std::error_code error() const noexcept { return error_; }

            // Call only after successful repair. Leaving an abandoned guard
            // without completing recovery passes the obligation to the next
            // owner. Completion never releases the lock or changes status().
            void complete_recovery() noexcept { recovery_pending_ = false; }

        private:

            friend class NamedMutex;

            explicit Guard(NamedMutex& mutex) noexcept
                : mutex_(mutex), status_(mutex.acquire(error_)),
                  recovery_pending_(status_ == Acquisition::abandoned)
            {}

            NamedMutex& mutex_;
            std::error_code error_{};
            Acquisition status_;
            bool recovery_pending_;
        };

        // Opens or creates the named mutex. Throws on invalid name or OS error.
        explicit NamedMutex(std::string_view name);
        ~NamedMutex();

        NamedMutex(const NamedMutex&) = delete;
        NamedMutex& operator=(const NamedMutex&) = delete;

        [[nodiscard]]
        Guard lock() noexcept { return Guard(*this); }

    private:

        struct Impl;
        std::unique_ptr<Impl> impl_;

        Acquisition acquire(std::error_code& error) noexcept;
        void release(bool recovery_pending) noexcept;
    };

} // namespace logweaver::impl
