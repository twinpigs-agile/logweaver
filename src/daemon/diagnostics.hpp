// File: src/daemon/diagnostics.hpp
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "output.hpp"
#include "../storage/storage.hpp"


namespace logweaver::impl::daemon {

    // Construct before the guard. Even if the next member fails construction,
    // its guard unwinds before this already constructed member is destroyed.
    struct PendingRecovery {
        explicit PendingRecovery(Destination output) noexcept : destination(output) {}
        PendingRecovery(const PendingRecovery&) = delete;
        PendingRecovery& operator=(const PendingRecovery&) = delete;

        ~PendingRecovery() { deliver(); }

        void deliver() noexcept
        {
            if (report.kind == RecoveryReport::Kind::unavailable) {
                destination.unavailable(report.message);
            } else if (report.kind == RecoveryReport::Kind::failed) {
                char message[160];
                std::snprintf(message, sizeof message,
                              "storage recovery failed reason=%d error=%d rings_checked=%llu",
                              int(report.reason), int(report.error), static_cast<unsigned long long>(report.checked));
                destination.write(Level::error, message);
            }
            report.kind = RecoveryReport::Kind::none;
        }

        Destination destination;
        RecoveryReport report;
    };

    // Single-operation scopes keep recovery independent of a later report.
    // The client uses Storage directly and never creates these scopes.
    struct DiagnosticStorage {
        Storage& storage;
        Destination destination;

        struct Access {
            PendingRecovery pending;
            Storage::Access guard;

            Access(Storage& storage, Destination output)
                : pending(output), guard(storage.lock(pending.report)) {}

            RingBuffers* operator->() const noexcept { return guard.operator->(); }
            RingBuffers& operator*() const noexcept { return *guard; }
            void require_recovery() noexcept { guard.require_recovery(); }
        };

        [[nodiscard]] Access lock() const { return {storage, destination}; }

        void verify(counter_t floor = 0) const
        {
            PendingRecovery pending(destination);
            storage.verify(floor, &pending.report);
        }

        // The caller owns message through return. A recovery on acquisition
        // is delivered before this operation's separate collector report.
        void report(const char* message, bool operator_error = false) const noexcept
        {
            bool inserted{};
            try {
                auto access = lock();
                inserted = Storage::report(*access, message);
            } catch (...) {
                // No diagnostic exception may replace the collector outcome.
            }
            if (operator_error)
                destination.write(Level::error, message);
            else if (!inserted)
                destination.unavailable(message);
        }
    };

} // namespace logweaver::impl::daemon
