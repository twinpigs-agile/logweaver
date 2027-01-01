// File: src/daemon/application.cpp
// SPDX-License-Identifier: GPL-3.0-only
#include "host.hpp"
#ifdef LOGWEAVER_DAEMON_RPC
#include "queryservice.hpp"
#endif
#include "collector.hpp"
#include "offsets.hpp"

#include <algorithm>
#include "daemonconfig.hpp"
#include "diagnostics.hpp"
#include "../platform/clock.hpp"
#include "../platform/process.hpp"
#include "../storage/storage.hpp"

#include <optional>
#include <stop_token>


namespace logweaver::impl::daemon {

    namespace {

        class Diagnostics {
        public:
            Diagnostics(Storage& storage, Destination output) noexcept : storage_{storage, output} {}

            void write(const char* message, bool allow_eviction = true, bool operator_error = false) noexcept
            {
                bool inserted{};
                try {
                    inserted = append(message, allow_eviction) == RingError::none;
                } catch (...) {
                    // The append scope, including any recovery, has unwound.
                }
                if (operator_error || !inserted)
                    storage_.destination.write(operator_error ? Level::error : Level::info, message);
            }

            void failure_message(const char* message) noexcept
            {
                write(message, true, true);
            }

            void failure(const std::exception& error) noexcept
            {
                // Failed repairs already have a deferred, suppressed report.
                // Do not reacquire storage to describe that failure again.
                if (const auto* storage = dynamic_cast<const StorageError*>(&error);
                    storage && storage->during_repair())
                    return;
                failure_message(error.what());
            }

        private:
            DiagnosticStorage storage_;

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
            Storage& storage;
            Destination destination;
            Diagnostics log{storage, destination};
            DaemonConfig config;
#ifdef LOGWEAVER_DAEMON_RPC
            std::optional<QueryService> queries;
#endif
            std::unique_ptr<Database> database;
            std::optional<Collector> collector;
            bool unavailable{};
            OffsetMaintenance offsets{};

            void maintain_offsets()
            {
                offsets.poll({storage, destination});
            }

            bool wait(Host& host, std::chrono::milliseconds delay)
            {
                using namespace std::chrono;
                const auto deadline = steady_clock::now() + delay;
                for (;;) {
                    const auto wake = std::min(deadline, offsets.due());
                    const auto remaining = ceil<milliseconds>(wake - steady_clock::now());
                    if (host.wait_for_stop(std::max(milliseconds::zero(), remaining)))
                        return false;
                    maintain_offsets();
                    if (steady_clock::now() >= deadline)
                        return true;
                }
            }

            void start()
            {
                maintain_offsets();
                config = DaemonConfig::load(platform::resolve_paths());
                if (config.rpc_enabled) {
#ifdef LOGWEAVER_DAEMON_RPC
                    try {
                        queries.emplace(config.directory, destination);
                        config.sqlite.context = &*queries;
                        config.sqlite.committed = QueryService::publish;
                    } catch (...) {
                        log.failure_message("query RPC initialization failed, continuing collection");
                    }
#else
                    log.failure_message("query RPC unavailable in this build, continuing collection");
#endif
                }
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
                collector.emplace(storage, *database, destination);
#ifdef LOGWEAVER_DAEMON_RPC
                if (queries) {
                    try {
                        queries->online(database->database_state());
                    } catch (...) {
                        log.failure_message("query RPC state unavailable, continuing collection");
                    }
                }
#endif
            }

            void disconnect(const DatabaseError& error)
            {
                // A commit may have succeeded even if acknowledgement failed.
#ifdef LOGWEAVER_DAEMON_RPC
                if (queries)
                    queries->offline();
#endif
                collector.reset();
                database.reset();
                if (!unavailable) {
                    unavailable = true;
                    const Message message("database unavailable: %s", error.what());
                    log.failure_message(message.text);
                }
            }

            bool collect(Host& host)
            {
                using namespace std::chrono;
                try {
                    if (!collector)
                        connect();
                    collector->collect_once();
                    maintain_offsets();

                    // Finish each transaction before checking the budget or
                    // acting on a stop. No new pass starts during shutdown.
                    const auto start = steady_clock::now();
                    do {
                        if (host.wait_for_stop(milliseconds::zero()))
                            return false;
                        maintain_offsets();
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
#ifdef LOGWEAVER_DAEMON_RPC
                if (queries)
                    queries->offline();
#endif
                log.write("stopped", false);
            }
        };

    } // namespace

    static int run_with_storage(Host& host, Storage& storage)
    {
        Application app{storage, host.destination};
        std::stop_source stop;
        try {
            host.prepare();
            app.start();
        } catch (const ConsistencyError& error) {
            if (!error.reported)
                host.destination.write(Level::error, Message("synchronization stopped: %s", error.what()).text);
            return failure;
        } catch (const std::exception& error) {
            app.log.failure(error);
            return failure;
        }

        int result = success;
        std::stop_callback shutdown(stop.get_token(), [&]() noexcept { app.shutdown(); });
        try {
            host.ready();
            auto delay = app.unavailable ? app.config.interval : std::chrono::milliseconds{};
            while (app.wait(host, delay) && app.collect(host)) {
                delay = app.config.interval;
            }
        } catch (const ConsistencyError& error) {
            // Collector already attempted a non-evicting SYSTEM diagnostic.
            if (!error.reported)
                host.destination.write(Level::error, Message("synchronization stopped: %s", error.what()).text);
            result = failure;
        } catch (const std::exception& error) {
            app.log.failure(error);
            result = failure;
        }
        // Run shutdown on this thread, never from a signal or SCM handler.
        stop.request_stop();
        return result;
    }

    int run_application(Host& host)
    {
        PendingRecovery opening(host.destination);
        try {
            auto storage = Storage::open_default(&opening.report);
            opening.deliver();
            return run_with_storage(host, storage);
        } catch (...) {
            // The opening guard has already released. A failed repair has
            // its own detailed report. Other errors use the host's channel.
            if (opening.report.kind == RecoveryReport::Kind::failed)
                return failure;
            throw;
        }
    }

} // namespace logweaver::impl::daemon
