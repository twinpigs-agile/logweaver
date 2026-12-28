// File: src/daemon/application.cpp
#include "host.hpp"
#include "../platform/clock.hpp"
#include "../platform/process.hpp"
#include "../storage/storage.hpp"

#include <cstdio>
#include <stop_token>


namespace logweaver::impl::daemon {

    namespace {

        class Diagnostics {
        public:
            explicit Diagnostics(Storage& storage) noexcept : storage_(storage) {}

            void write(std::string_view message) noexcept
            {
                try {
                    const auto error = append(message);
                    if (error == RingError::record_too_large)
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

            RingError append(std::string_view message)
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
                const auto result = access->write_system(entry);
                switch (result.error) {
                case RingError::none:
                case RingError::record_too_large:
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
            Storage storage = Storage::open_default();
            Diagnostics log{storage};

            void start()
            {
                log.write("started");
            }

            void shutdown() noexcept
            {
                log.write("stopped");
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
        } catch (const std::exception& error) {
            app.log.failure_message(error.what());
            return failure;
        }

        int result = success;
        std::stop_callback shutdown(stop.get_token(), [&]() noexcept { app.shutdown(); });
        try {
            host.ready();
            host.wait_for_stop();
        } catch (const std::exception& error) {
            app.log.failure_message(error.what());
            result = failure;
        }
        // Run shutdown on this thread, never from a signal or SCM handler.
        stop.request_stop();
        return result;
    }

} // namespace logweaver::impl::daemon
