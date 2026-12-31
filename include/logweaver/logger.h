// File: include/logweaver/logger.h
// SPDX-License-Identifier: Apache-2.0
#ifndef LOGWEAVER_LOGGER_H
#define LOGWEAVER_LOGGER_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && defined(LOGWEAVER_SHARED)
#  ifdef LOGWEAVER_BUILDING_CLIENT
#    define LOGWEAVER_API __declspec(dllexport)
#  else
#    define LOGWEAVER_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) && defined(LOGWEAVER_SHARED)
#  define LOGWEAVER_API __attribute__((visibility("default")))
#else
#  define LOGWEAVER_API
#endif

#ifdef __cplusplus
#  define LOGWEAVER_NOEXCEPT noexcept
extern "C" {
#else
#  define LOGWEAVER_NOEXCEPT
#endif

/* Fixed-width ABI types, independent of the compiler's enum representation. */
typedef uint8_t logweaver_severity_t;
enum {
    LOGWEAVER_SEVERITY_TRACE = 0,
    LOGWEAVER_SEVERITY_DEBUG = 1,
    LOGWEAVER_SEVERITY_INFO = 2,
    LOGWEAVER_SEVERITY_WARNING = 3,
    LOGWEAVER_SEVERITY_ERROR = 4,
    LOGWEAVER_SEVERITY_CRITICAL = 5,
    LOGWEAVER_SEVERITY_FATAL = 6,
    LOGWEAVER_SEVERITY_SYSTEM = 7 /* Reserved for internal diagnostics. */
};

typedef int32_t logweaver_status_t;
enum {
    LOGWEAVER_OK = 0,
    LOGWEAVER_INVALID_ARGUMENT = 1,
    LOGWEAVER_RECORD_TOO_LARGE = 2,
    LOGWEAVER_CONFIGURATION_ERROR = 3,
    LOGWEAVER_STORAGE_ERROR = 4,
    LOGWEAVER_COUNTER_OVERFLOW = 5,
    LOGWEAVER_PLATFORM_ERROR = 6,
    LOGWEAVER_OUT_OF_MEMORY = 7,
    LOGWEAVER_INTERNAL_ERROR = 8
};

/* Optional. The first valid write also initializes the default storage.
   Failure is retryable. Success keeps storage open until process exit.
   POSIX prefork workers may inherit the initialized client from a single-
   threaded parent. After fork from a multithreaded parent, do not call
   either API in the child before a successful exec. */
LOGWEAVER_API logweaver_status_t logweaver_initialize(void) LOGWEAVER_NOEXCEPT;

/* Lengths are bytes. Keep each range readable and unchanged until return.
   NULL is allowed for zero length. No terminators are required. Internal
   diagnostics are best effort and local only. Check the returned status. */
LOGWEAVER_API logweaver_status_t logweaver_write(
    logweaver_severity_t severity,
    const char* tag, size_t tag_size,
    const char* message, size_t message_size,
    const char* format, size_t format_size,
    const void* blob, size_t blob_size
) LOGWEAVER_NOEXCEPT;

#ifdef __cplusplus
}
#endif
#undef LOGWEAVER_NOEXCEPT

#endif
