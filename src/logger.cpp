// File: src/logger.cpp
// SPDX-License-Identifier: Apache-2.0
#include <logweaver/logger.hpp>

#include "platform/clock.hpp"
#include "platform/process.hpp"
#include "storage/config.hpp"
#include "storage/storage.hpp"

#include <limits>
#include <new>


namespace logweaver::impl {

    namespace {

        struct Client {
            platform::ProcessInfo process = platform::process_info();
            Storage storage = Storage::open_default();

            Client()
            {
                // Register last. After success the PID address must remain
                // valid for the process lifetime, including across forks.
                platform::register_pid_refresh(process.pid);
            }
        };

        Client& client()
        {
            // Local static initialization serializes the first call and retries
            // if construction throws. Deliberately keep the client alive so
            // earlier-constructed statics can still log from their destructors.
            static Client* const instance = new Client;
            return *instance;
        }

        template<class Operation>
        logweaver_status_t invoke(Operation operation) noexcept
        {
            try {
                return static_cast<logweaver_status_t>(operation());
            } catch (const std::bad_alloc&) {
                return LOGWEAVER_OUT_OF_MEMORY;
            } catch (const ConfigError&) {
                return LOGWEAVER_CONFIGURATION_ERROR;
            } catch (const std::invalid_argument&) {
                return LOGWEAVER_STORAGE_ERROR;
            } catch (const std::system_error&) {
                return LOGWEAVER_PLATFORM_ERROR;
            } catch (const std::runtime_error&) {
                return LOGWEAVER_STORAGE_ERROR;
            } catch (...) {
                return LOGWEAVER_INTERNAL_ERROR;
            }
        }

        Status append(Severity severity, std::string_view tag,
                      std::string_view message, Attachment attachment)
        {
            auto& instance = client();
            const auto& process = instance.process;
            touch_memory(as_blob(tag), process.page_size);
            touch_memory(as_blob(message), process.page_size);
            touch_memory(as_blob(attachment.format), process.page_size);
            touch_memory(attachment.blob, process.page_size);

            LogEntry entry{
                .severity = severity,
                .monotonic_ns = platform::monotonic_ns(),
                .pid = process.pid,
                .tid = platform::thread_id(),
                .hostname = process.hostname,
                .process = process.name,
                .tag = tag,
                .message = message,
                .format = attachment.format,
                .blob = attachment.blob
            };
            auto access = instance.storage.lock();
            switch (access->write_current(entry).error) {
            case RingError::none:
                return Status::ok;
            case RingError::record_too_large:
                return Status::record_too_large;
            case RingError::invalid_entry:
            case RingError::overlapping_source:
                return Status::invalid_argument;
            case RingError::counter_overflow:
            case RingError::generation_overflow:
                return Status::counter_overflow;
            default:
                access.require_recovery();
                return Status::storage_error;
            }
        }

    } // namespace

} // namespace logweaver::impl


extern "C" logweaver_status_t logweaver_initialize() noexcept
{
    return logweaver::impl::invoke([] {
        logweaver::impl::client();
        return logweaver::Status::ok;
    });
}

extern "C" logweaver_status_t logweaver_write(
    logweaver_severity_t severity,
    const char* tag, size_t tag_size,
    const char* message, size_t message_size,
    const char* format, size_t format_size,
    const void* blob, size_t blob_size
) noexcept
{
    using namespace logweaver::impl;
    const auto level = static_cast<Severity>(severity);
    if (!valid_severity(level) || level == Severity::system ||
        (!tag && tag_size) || (!message && message_size) ||
        (!format && format_size) || (!blob && blob_size))
        return LOGWEAVER_INVALID_ARGUMENT;
    if (tag_size > std::numeric_limits<string_size_t>::max() ||
        message_size > std::numeric_limits<message_size_t>::max() ||
        format_size > std::numeric_limits<string_size_t>::max() ||
        blob_size > std::numeric_limits<blob_size_t>::max())
        return LOGWEAVER_RECORD_TOO_LARGE;

    return invoke([&] {
        return append(level, {tag ? tag : "", tag_size}, {message ? message : "", message_size},
                      {{format ? format : "", format_size}, {static_cast<const std::byte*>(blob), blob_size}});
    });
}
