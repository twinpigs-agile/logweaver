// File: include/logweaver/logger.hpp
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "logger.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>


namespace logweaver {

    enum class Severity : std::uint8_t {
        trace = LOGWEAVER_SEVERITY_TRACE,
        debug = LOGWEAVER_SEVERITY_DEBUG,
        info = LOGWEAVER_SEVERITY_INFO,
        warning = LOGWEAVER_SEVERITY_WARNING,
        error = LOGWEAVER_SEVERITY_ERROR,
        critical = LOGWEAVER_SEVERITY_CRITICAL,
        fatal = LOGWEAVER_SEVERITY_FATAL,
        system = LOGWEAVER_SEVERITY_SYSTEM // Reserved for internal diagnostics.
    };

    enum class Status : logweaver_status_t {
        ok = LOGWEAVER_OK,
        invalid_argument = LOGWEAVER_INVALID_ARGUMENT,
        record_too_large = LOGWEAVER_RECORD_TOO_LARGE,
        configuration_error = LOGWEAVER_CONFIGURATION_ERROR,
        storage_error = LOGWEAVER_STORAGE_ERROR,
        counter_overflow = LOGWEAVER_COUNTER_OVERFLOW,
        platform_error = LOGWEAVER_PLATFORM_ERROR,
        out_of_memory = LOGWEAVER_OUT_OF_MEMORY,
        internal_error = LOGWEAVER_INTERNAL_ERROR
    };

    struct Attachment {
        std::string_view format{};
        std::span<const std::byte> blob{};
    };

    inline Status initialize() noexcept
    {
        return static_cast<Status>(logweaver_initialize());
    }

    // Keep text and attachment bytes alive, readable and stable through return.
    // Internal diagnostic loss does not change the returned operation status.
    inline Status write(Severity severity, std::string_view tag, std::string_view message,
                        Attachment attachment = {}) noexcept
    {
        return static_cast<Status>(logweaver_write(
            static_cast<logweaver_severity_t>(severity), tag.data(), tag.size(),
            message.data(), message.size(), attachment.format.data(), attachment.format.size(),
            attachment.blob.data(), attachment.blob.size()));
    }

} // namespace logweaver
