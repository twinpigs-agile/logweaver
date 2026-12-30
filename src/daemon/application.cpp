// File: src/daemon/application.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "host.hpp"
#include "collector.hpp"
#include "daemonconfig.hpp"
#include "diagnostics.hpp"
#include "../platform/clock.hpp"
#include "../platform/process.hpp"
#include "../storage/storage.hpp"

#include <cstdio>
#include <optional>
#include <stop_token>


namespace logweaver::impl::daemon {

    namespace {

        class Diagnostics {
        public:
            explicit Diagnostics(Storage& storage) noexcept : storage_(storage) {}

            void write(std::string_view message, bool allow_eviction = true) noexcept
            {
                try {
                    const auto error = append(message, allow_eviction);
                    if (error == RingError::buffer_too_small)
                        std::fprintf(stderr, "logweaverd: %.*s\n", static_cast<int>(message.size()), message.data());
                    else if (error == RingError::record_too_large)
                        std::fputs("logweaverd: diagnostic record exceeds system ring capacity\n", stderr);
                    else if (error != RingError::none)
                        std::fprintf(stderr, "logweaverd: diagnostic write failed (ring error %d)\n",
                                     static_cast<int>(error));
                } catch (const std::exception& error) {
                    std::fprintf(stderr, "logweaverd: diagnostic write failed: %s\n", error.what());
                } catch (...) {
                    // Diagnostics must never change the application's exit status.
                }
            }

            void failure_message(const char* message) noexcept
            {
                std::fprintf(stderr, "logweaverd: %s\n", message);
                write(message);
            }

        private:
            Storage& storage_;

            RingError append(std::string_view message, bool allow_eviction)
            {
                // Metadata acquisition is part of the best-effort operation.
                const auto process = platform::process_info();
                LogEntry entry{
                    .monotonic_ns = platform::monotonic_ns(),
                    .pid = process.pid,
                    .tid = platform::thread_id(),
                    .hostname = process.hostname,
                    .process = process.name,
                    .tag = "logweaverd",
                    .message = message
                };
                auto access = storage_.lock();
                const auto metadata = access->metadata();
                if (!metadata) {
                    access.require_recovery();
                    return RingError::recovery_required;
                }
                entry.time_base = metadata->clock.time_base;
                const auto result = access->write_system(entry, allow_eviction);
                switch (result.error) {
                case RingError::none:
                case RingError::record_too_large:
                case RingError::buffer_too_small:
                case RingError::invalid_entry:
                case RingError::counter_overflow:
                case RingError::generation_overflow:
                    break;
                default:
                    access.require_recovery();
                }
                return result.error;
            }
        };

        struct Application {
            // Storage outlives diagnostics and all subsequent components.
            Storage storage = Storage::open_default(recovery_diagnostics);
            Diagnostics log{storage};
            DaemonConfig config;
            std::unique_ptr<Database> database;
            std::optional<Collector> collector;
            bool unavailable{};

            void start()
            {
                config = DaemonConfig::load(platform::resolve_paths());
                try {
                    // Establish the persisted counter floor before allocating
                    // an identity for the daemon's own startup event.
                    connect();
                } catch (const DatabaseError& error) {
                    log.write("started", false);
                    disconnect(error);
                    return;
                }
                log.write("started", false);
            }

            void connect()
            {
                database = open_database(config);
                collector.emplace(storage, *database);
            }

            void disconnect(const DatabaseError& error)
            {
                // A commit may have succeeded even if acknowledgement failed.
                collector.reset();
                database.reset();
                if (!unavailable) {
                    unavailable = true;
                    const auto message = std::string("database unavailable: ") + error.what();
                    log.failure_message(message.c_str());
                }
            }

            bool collect(Host& host)
            {
                using namespace std::chrono;
                try {
                    if (!collector)
                        connect();
                    collector->collect_once();

                    // Finish each transaction before checking the budget or
                    // acting on a stop. No new pass starts during shutdown.
                    const auto start = steady_clock::now();
                    do {
                        if (host.wait_for_stop(milliseconds::zero()))
                            return false;
                    } while (database->maintain() && steady_clock::now() - start < config.maintenance_budget);

                    if (unavailable) {
                        log.write("database recovered");
                        unavailable = false;
                    }
                } catch (const DatabaseError& error) {
                    disconnect(error);
                }
                return true;
            }

            void shutdown() noexcept
            {
                log.write("stopped", false);
            }
        };

    } // namespace

    int run_application(Host& host)
    {
        Application app;
        std::stop_source stop;
        try {
            host.prepare();
            app.start();
        } catch (const ConsistencyError& error) {
            std::fprintf(stderr, "logweaverd: synchronization stopped: %s\n", error.what());
            return failure;
        } catch (const std::exception& error) {
            app.log.failure_message(error.what());
            return failure;
        }

        int result = success;
        std::stop_callback shutdown(stop.get_token(), [&]() noexcept { app.shutdown(); });
        try {
            host.ready();
            auto delay = app.unavailable ? app.config.interval : std::chrono::milliseconds{};
            while (!host.wait_for_stop(delay) && app.collect(host)) {
                delay = app.config.interval;
            }
        } catch (const ConsistencyError& error) {
            // Collector already attempted a non-evicting SYSTEM diagnostic.
            std::fprintf(stderr, "logweaverd: synchronization stopped: %s\n", error.what());
            result = failure;
        } catch (const std::exception& error) {
            app.log.failure_message(error.what());
            result = failure;
        }
        // Run shutdown on this thread, never from a signal or SCM handler.
        stop.request_stop();
        return result;
    }

} // namespace logweaver::impl::daemon
