/* File: tests/client/c_client.c */
/* SPDX-License-Identifier: Apache-2.0 */
#include <logweaver/logger.h>

int severity_codes_match_from_c(void)
{
    return sizeof(logweaver_severity_t) == 1 &&
           LOGWEAVER_SEVERITY_TRACE == 0 && LOGWEAVER_SEVERITY_DEBUG == 1 &&
           LOGWEAVER_SEVERITY_INFO == 2 && LOGWEAVER_SEVERITY_WARNING == 3 &&
           LOGWEAVER_SEVERITY_ERROR == 4 && LOGWEAVER_SEVERITY_CRITICAL == 5 &&
           LOGWEAVER_SEVERITY_FATAL == 6 && LOGWEAVER_SEVERITY_SYSTEM == 7;
}

logweaver_status_t write_from_c(void)
{
    const unsigned char payload[] = {0, 0xff, 1, 0};
    return logweaver_write(LOGWEAVER_SEVERITY_WARNING,
                           "c\0tag", 5, "hello\0world", 11, "bytes", 5,
                           payload, sizeof(payload));
}
